#include <jni.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>
#include <atomic>
#include <mutex>
#include <string>

#include "common/RepGame.hpp"
#include "common/constants_sim.hpp"

#if defined( REPGAME_BRIDGE_ANDROID )
#include <android/asset_manager.h>
#include <android/asset_manager_jni.h>
#include <dlfcn.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#endif

static RepGame repgame;

extern "C" {

#if defined( REPGAME_BRIDGE_ANDROID )
// The scene server is librt4_export_scene.so — the aarch64 rt4-export-scene
// binary staged by `make android-bridge` into jniLibs so the APK extracts it
// into nativeLibraryDir (useLegacyPackaging on the bridge flavor), where exec
// works. The APK's bundled cache assets (STORED, uncompressed) are described
// to the child as a --cache-manifest of byte ranges inside the APK. This only
// sets the env — repgame.init's start_scene_server_from_env binds the socket
// and spawns the child.
static void start_bridge_scene_server( JNIEnv *env, const char *files_dir, jobject assets ) {
    AAssetManager *mgr = AAssetManager_fromJava( env, assets );
    if ( mgr == nullptr ) {
        pr_debug( "bridge: AAssetManager_fromJava failed" );
        return;
    }
    const std::string manifest_path = std::string( files_dir ) + "/rt4_cache_manifest.txt";
    FILE *manifest = fopen( manifest_path.c_str(), "w" );
    if ( manifest == nullptr ) {
        pr_debug( "bridge: can't write %s: %s", manifest_path.c_str(), strerror( errno ) );
        return;
    }
    int count = 0;
    std::string apk_path;
    auto add_asset = [&]( const char *name ) {
        const std::string path = std::string( "cache/" ) + name;
        AAsset *asset = AAssetManager_open( mgr, path.c_str(), AASSET_MODE_RANDOM );
        if ( asset == nullptr ) {
            return; // the staged cache only has the idx files that exist
        }
        off64_t start = 0, length = 0;
        int fd = AAsset_openFileDescriptor64( asset, &start, &length );
        AAsset_close( asset );
        if ( fd < 0 ) {
            pr_debug( "bridge: %s has no file descriptor (compressed in the APK?)", name );
            return;
        }
        if ( apk_path.empty() ) {
            // Every cache asset is a range of the same APK; learn its path once.
            char link[64];
            char target[512];
            snprintf( link, sizeof( link ), "/proc/self/fd/%d", fd );
            const ssize_t n = readlink( link, target, sizeof( target ) - 1 );
            if ( n > 0 ) {
                target[n] = '\0';
                apk_path = target;
            }
        }
        close( fd );
        if ( apk_path.empty() ) {
            pr_debug( "bridge: %s: can't resolve the asset's backing path", name );
            return;
        }
        fprintf( manifest, "%s %s %lld %lld\n", name, apk_path.c_str(), (long long)start, (long long)length );
        count++;
    };
    add_asset( "main_file_cache.dat2" );
    for ( int i = 0; i <= 255; i++ ) {
        char name[64];
        snprintf( name, sizeof( name ), "main_file_cache.idx%d", i );
        add_asset( name );
    }
    add_asset( "xteas.json" );
    fclose( manifest );
    if ( count == 0 ) {
        pr_debug( "bridge: no cache assets found in the APK" );
        return;
    }
    // The binary sits next to this library in nativeLibraryDir.
    Dl_info info;
    if ( dladdr( (void *)&start_bridge_scene_server, &info ) == 0 || info.dli_fname == nullptr ) {
        pr_debug( "bridge: dladdr failed; can't locate librt4_export_scene.so" );
        return;
    }
    std::string exe = info.dli_fname;
    if ( exe.find( "!/" ) != std::string::npos ) {
        pr_debug( "bridge: native libs are not extracted (%s); can't exec the scene server", exe.c_str() );
        return;
    }
    exe = exe.substr( 0, exe.rfind( '/' ) ) + "/librt4_export_scene.so";
    if ( access( exe.c_str(), X_OK ) != 0 ) {
        pr_debug( "bridge: %s not executable: %s", exe.c_str(), strerror( errno ) );
        return;
    }
    setenv( "REPGAME_2009SCAPE", ( std::string( "unix:" ) + files_dir + "/r4scene.sock" ).c_str(), 1 );
    setenv( "REPGAME_2009SCAPE_SERVER", exe.c_str(), 1 );
    setenv( "REPGAME_2009SCAPE_CACHE", manifest_path.c_str(), 1 );
    // The child inherits RT4_SCENE_CACHE_MB and the voxel mapping env.
    setenv( "RT4_VOXEL_SCALE", "2", 1 );
    setenv( "RT4_BASE_Y", "64", 1 );
    setenv( "RT4_FLAT_Y", "64", 1 );
    setenv( "RT4_VERTICAL_SCALE", "2", 1 );
    setenv( "RT4_SCENE_CACHE_MB", "256", 1 );
    pr_debug( "bridge: scene server env set: %s, %d cache regions in %s", exe.c_str(), count, manifest_path.c_str() );
}
#endif

static double now_ms( void ) {
    struct timespec res;
    clock_gettime( CLOCK_MONOTONIC, &res );
    return 1000.0 * res.tv_sec + ( double )res.tv_nsec / 1e6;
}

static inline long long now_us( void ) {
    struct timespec res;
    clock_gettime( CLOCK_MONOTONIC, &res );
    return ( long long )res.tv_sec * 1000000LL + ( long long )res.tv_nsec / 1000LL;
}

// Double ms (see the tick loop: UPS_RATE doesn't divide 1000 evenly).
double next_game_step;

// The engine is init-once: globalGameState is process-global, so a
// second onSurfaceCreated in the same process (a second Activity
// instance created before the first dies, a recreated EGL context) can
// never re-init. g_engine_state is claimed *before* init() runs —
// observed logs show the second surface arriving on a different GL
// thread while the first init is still in-flight, so a flag set after
// init() returns is too late. Anything other than ENGINE_READY makes
// the JNI entry points below no-op.
enum EngineState { ENGINE_NEW = 0, ENGINE_STARTING = 1, ENGINE_READY = 2, ENGINE_DEAD = 3 };
static std::atomic<int> g_engine_state{ ENGINE_NEW };

// RepGame::cleanup() is not re-entrant: its clean_up_done flag is only
// set when teardown finishes, so concurrent calls (e.g. the GL-thread
// restart path racing a dying Activity's onSurfaceDestroyed) both enter
// and double-join the terrain worker threads. Serialize it — the first
// caller runs the save/teardown and later callers wait for it to
// finish, so the process never exits mid-save.
static std::mutex g_cleanup_mutex;
static bool g_cleanup_done = false;

static void cleanup_once( ) {
    std::lock_guard<std::mutex> lock( g_cleanup_mutex );
    if ( !g_cleanup_done ) {
        repgame.cleanup( );
        g_cleanup_done = true;
    }
}

JNIEXPORT jboolean JNICALL Java_com_repkap11_repgame_RepGameJNIWrapper_onSurfaceCreated( JNIEnv *env, jobject obj, jstring files_dir_java, jobject assets ) {
    int prior = g_engine_state.exchange( ENGINE_STARTING );
    if ( prior != ENGINE_NEW ) {
        pr_debug( "GL surface recreated in a live process; engine can't re-init — saving and restarting" );
        // A completed init can save+teardown; a still-running init can't
        // be safely cleaned, so just mark dead — the relaunching process
        // exit takes the half-initialized engine down with it.
        if ( prior == ENGINE_READY ) {
            cleanup_once( );
        }
        g_engine_state = ENGINE_DEAD;
        return JNI_FALSE;
    }
    pr_debug( "################################# START #################################" );
    pr_debug( "Using OpenGL Version:%s", glGetString( GL_VERSION ) );
    const char *files_dir = env->GetStringUTFChars( files_dir_java, 0 );

#if defined( REPGAME_BRIDGE_ANDROID )
    start_bridge_scene_server( env, files_dir, assets );
    const std::string world_name = std::string( files_dir ) + "/BridgeStream";
    repgame.init( world_name.c_str(), false, "127.0.0.1", true );
#else
    const std::string world_name = std::string( files_dir ) + "/World1";
    repgame.init( world_name.c_str(), true, "repkap11.com", true );
    // repgame.init( world_name.c_str(), true, "192.168.1.8", true );
#endif
    env->ReleaseStringUTFChars( files_dir_java, files_dir );
    // A second surface that arrived mid-init already latched ENGINE_DEAD
    // — don't resurrect it.
    int expected = ENGINE_STARTING;
    g_engine_state.compare_exchange_strong( expected, ENGINE_READY );
    next_game_step = now_ms( );
    return JNI_TRUE;
}

JNIEXPORT void JNICALL Java_com_repkap11_repgame_RepGameJNIWrapper_onSurfaceDestroyed( JNIEnv *env, jobject obj ) {
    // ENGINE_NEW means a surface was destroyed before one was ever
    // created — nothing to tear down.
    if ( g_engine_state.load( ) != ENGINE_NEW ) {
        cleanup_once( );
    }
    g_engine_state = ENGINE_DEAD;
}

static int current_screen_width = 0;
static int current_screen_height = 0;

JNIEXPORT void JNICALL Java_com_repkap11_repgame_RepGameJNIWrapper_onSizeChanged( JNIEnv *env, jobject obj, jint width, jint height ) {
    if ( g_engine_state.load( ) != ENGINE_READY ) {
        return;
    }
    current_screen_width = width;
    current_screen_height = height;
    repgame.changeSize( ( int )width, ( int )height );
}

JNIEXPORT void JNICALL Java_com_repkap11_repgame_RepGameJNIWrapper_onDrawFrame( JNIEnv *env, jobject obj ) {
    // Held for the whole frame so a restart-path cleanup_once() on another
    // GL thread can't tear down the engine mid-frame; the state check runs
    // under the lock because that path leaves READY before cleaning up.
    std::lock_guard<std::mutex> lock( g_cleanup_mutex );
    if ( g_engine_state.load( ) != ENGINE_READY ) {
        return;
    }
    const double now = now_ms( );
    int computer_is_too_slow_limit = 10; // max number of advances per render, if you can't get 20 fps, slow the game's UPS
    int num_ticks_in_frame = 0;
    // Double ms — an integer-ms step at UPS_RATE 144 truncates to 6 ms and
    // runs the sim ~16% fast.
    constexpr double time_step_ms = 1000.0 / static_cast<double>( UPS_RATE );
    const long long t_tick_start = now_us( );
    while ( ( ( ( next_game_step - now ) <= 0 ) ) && ( computer_is_too_slow_limit-- ) ) {
        repgame.tick( );
        num_ticks_in_frame++;
        next_game_step += time_step_ms; // count 1 game tick done
    }
    const long long us_tick = now_us( ) - t_tick_start;
    // pr_debug( "slow:%d num_ticks_in_frame:%d fps:%f", computer_is_too_slow_limit, num_ticks_in_frame, ( float )( UPS_RATE ) / ( float )num_ticks_in_frame );

    // Interpolation factor between the last executed tick and the next scheduled tick.
    const double render_now = now_ms( );
    float alpha = static_cast<float>( ( render_now - ( next_game_step - time_step_ms ) ) / time_step_ms );
    if ( alpha < 0.0f ) {
        alpha = 0.0f;
    } else if ( alpha > 1.0f ) {
        alpha = 1.0f;
    }

    repgame.apply_frame_look( );
    repgame.clear( );
    repgame.draw( alpha );

    static int fps_frame_count = 0;
    static long fps_last_report_time = now_ms( );
    static long long acc_tick = 0;
    static long long acc_render = 0;
    static long long acc_world_draw = 0;
    static long long acc_ui_draw = 0;
    static long long acc_total_draw = 0;
    static int acc_remeshed = 0;
    static int max_drawable = 0;
    fps_frame_count++;
    acc_tick += us_tick;
    acc_render += repgame.profiling.us_render;
    acc_world_draw += repgame.profiling.us_world_draw;
    acc_ui_draw += repgame.profiling.us_ui_draw;
    acc_total_draw += repgame.profiling.us_total_draw;
    acc_remeshed += repgame.profiling.num_chunks_remeshed;
    if ( repgame.profiling.num_drawable_chunks > max_drawable ) {
        max_drawable = repgame.profiling.num_drawable_chunks;
    }
    const long fps_now = now_ms( );
    const long fps_elapsed = fps_now - fps_last_report_time;
    if ( fps_elapsed >= 1000 ) {
        const float fps = static_cast<float>( fps_frame_count * 1000 ) / static_cast<float>( fps_elapsed );
        const float inv_frames = 1.0f / static_cast<float>( fps_frame_count );
        pr_debug( "FPS: %.1f | tick:%.2fms render:%.2fms worldDraw:%.2fms ui:%.2fms totalDraw:%.2fms | chunks:%d remeshed:%d ticks/frame:%.1f",
            fps,
            acc_tick * inv_frames / 1000.0f,
            acc_render * inv_frames / 1000.0f,
            acc_world_draw * inv_frames / 1000.0f,
            acc_ui_draw * inv_frames / 1000.0f,
            acc_total_draw * inv_frames / 1000.0f,
            max_drawable,
            acc_remeshed,
            ( float )num_ticks_in_frame );
        fps_frame_count = 0;
        fps_last_report_time = fps_now;
        acc_tick = acc_render = acc_world_draw = acc_ui_draw = acc_total_draw = 0;
        acc_remeshed = 0;
        max_drawable = 0;
    }
}

// All input arrives as raw touches: Java forwards every MotionEvent here
// (on the GL thread via GLSurfaceView.queueEvent) and the shared C++
// TouchControls module handles control routing, hit testing and taps.
JNIEXPORT void JNICALL Java_com_repkap11_repgame_RepGameJNIWrapper_touchEvent( JNIEnv *env, jobject obj, jint phase, jlong id, jfloat x, jfloat y ) {
    if ( g_engine_state.load( ) != ENGINE_READY ) {
        return;
    }
    repgame.touch_event( static_cast<TouchPhase>( phase ), static_cast<int64_t>( id ), x, y );
}

JNIEXPORT void JNICALL Java_com_repkap11_repgame_RepGameJNIWrapper_backPressed( JNIEnv *env, jobject obj ) {
    if ( g_engine_state.load( ) != ENGINE_READY ) {
        return;
    }
    repgame.getInputState( ).backPressed( );
}

// Soft-keyboard state, polled once per frame by the renderer: on an edge
// the activity shows or hides the IME on the UI thread. The WASM build
// does the same for its hidden <input> via repgame_wasm_wants_text.
JNIEXPORT jboolean JNICALL Java_com_repkap11_repgame_RepGameJNIWrapper_wantsText( JNIEnv *env, jobject obj ) {
    if ( g_engine_state.load( ) != ENGINE_READY ) {
        return JNI_FALSE;
    }
    const Input &in = repgame.getInputState( );
    return ( in.text_input_active || in.search_focused ) ? JNI_TRUE : JNI_FALSE;
}

// Committed text from the IME — the same routing as WASM's
// repgame_wasm_text: the modal capture (chat / sign edit) drains
// text_chars; the focused creative search box takes printable ASCII.
// Called on the GL thread (the InputConnection posts via queueEvent).
JNIEXPORT void JNICALL Java_com_repkap11_repgame_RepGameJNIWrapper_text( JNIEnv *env, jobject obj, jstring utf8 ) {
    if ( g_engine_state.load( ) != ENGINE_READY ) {
        return;
    }
    const char *chars = env->GetStringUTFChars( utf8, nullptr );
    if ( chars == nullptr ) {
        return;
    }
    Input &in = repgame.getInputState( );
    if ( in.text_input_active ) {
        in.textInput( chars );
    } else if ( in.search_focused ) {
        for ( const unsigned char *p = reinterpret_cast<const unsigned char *>( chars ); //
              *p >= 32 && *p <= 126 && in.search_chars_len < ( int )sizeof( in.search_chars ); p++ ) {
            in.search_chars[ in.search_chars_len++ ] = static_cast<char>( *p );
        }
    }
    env->ReleaseStringUTFChars( utf8, chars );
}

// Soft-keyboard editing keys: k=0 backspace, k=1 enter — the same codes
// as WASM's repgame_wasm_text_key. Whichever capture owns the keyboard
// drains the matching counter.
JNIEXPORT void JNICALL Java_com_repkap11_repgame_RepGameJNIWrapper_textKey( JNIEnv *env, jobject obj, jint k ) {
    if ( g_engine_state.load( ) != ENGINE_READY ) {
        return;
    }
    Input &in = repgame.getInputState( );
    if ( k == 0 ) {
        if ( in.text_input_active ) {
            in.text_backspaces++;
        } else if ( in.search_focused && in.search_backspaces < ( int )sizeof( in.search_chars ) ) {
            in.search_backspaces++;
        }
    } else if ( k == 1 ) {
        if ( in.text_input_active ) {
            in.text_enters++;
        } else if ( in.search_focused ) {
            in.search_close = true;
        }
    }
}

JNIEXPORT jboolean JNICALL Java_com_repkap11_repgame_RepGameJNIWrapper_shouldExit( JNIEnv *env, jobject obj ) {
    return repgame.shouldExit( ) ? JNI_TRUE : JNI_FALSE;
}

} // End Extern C
