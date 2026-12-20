#include <math.h>
#include <time.h>
#include <unistd.h>
#include <stdlib.h>
#include <chrono>

#include "common/RepGame.hpp"
#include "common/harness/results.hpp"
#include "common/utils/env_config.hpp"
#include "common/utils/frame_stats.hpp"
#include "common/rep_tests.hpp"
#include "common/vendor/stb_image.hpp"
#include "common/constants_sim.hpp"
#include "common/constants_render.hpp"
#include "binary_blobs.hpp"
#ifdef REPGAME_LINUX
#include "linux/wayland_cursor_warp.hpp"
#endif
#if defined( REPGAME_OPENXR )
#include "linux/openxr.hpp"
#include <string.h>
#endif

static RepGameState *globalGameState;

// Set by the SIGINT/SIGTERM handler; the main loop polls it each frame.
// Kept separate from Input::exitGame so the handler only needs one
// async-signal-safe store. (Also compiled into the Windows build, which
// never sets it.)
static volatile int exit_signal_received = 0;
static SDL_Window *sdl_window = nullptr;
static SDL_GLContext sdl_context = nullptr;

// Hardware vsync (sync SDL_GL_SwapWindow to the display refresh). Defaults on
// to cap FPS at the refresh rate; the 'v' key toggles it at runtime via
// input.toggle_vsync.
static bool hw_vsync_enabled = true;

// The same icon the Android launcher uses (bitmaps/icons/icon_512.png),
// embedded as a blob by CMake and shown in the OS title bar/task switcher.
// The window decoration is all this covers on Windows — the .exe file icon
// comes from the windres resource in CMakeLists.txt.
MK_BLOB( icons, window_icon, png );

static void repgame_set_window_icon( ) {
    int w = 0, h = 0, n = 0;
    unsigned char *pixels = stbi_load_from_memory( reinterpret_cast<unsigned char *>( window_icon.source ), window_icon.length, &w, &h, &n, 4 );
    if ( pixels == nullptr ) {
        pr_debug( "Window icon PNG decode failed: %s", stbi_failure_reason( ) );
        return;
    }
    SDL_Surface *icon = SDL_CreateSurfaceFrom( w, h, SDL_PIXELFORMAT_RGBA32, pixels, w * 4 );
    if ( icon == nullptr ) {
        pr_debug( "Window icon surface failed: %s", SDL_GetError( ) );
    } else if ( !SDL_SetWindowIcon( sdl_window, icon ) ) {
        pr_debug( "SDL_SetWindowIcon failed: %s", SDL_GetError( ) );
    }
    SDL_DestroySurface( icon );
    stbi_image_free( pixels );
}

static void repgame_apply_vsync( ) {
    if ( !SDL_GL_SetSwapInterval( hw_vsync_enabled ? 1 : 0 ) ) {
        pr_debug( "SDL_GL_SetSwapInterval(%d) failed: %s", hw_vsync_enabled ? 1 : 0, SDL_GetError( ) );
    }
}

#ifdef REPGAME_LINUX
#include <signal.h>
#include <execinfo.h>
// Opt-in crash aid (REPGAME_CRASH_BACKTRACE): dump faulting address and a
// native backtrace to stderr, then re-raise for the default disposition.
// backtrace_symbols_fd may malloc once — the trade is worth it for a
// debug-only handler that keeps release timing untouched until the fault.
static void repgame_linux_crash_handler( int sig, siginfo_t *info, void * ) {
    char header[160];
    const int n = snprintf( header, sizeof( header ),
                            "\n*** fatal signal %d at %p — backtrace:\n", sig, info->si_addr );
    if ( n > 0 ) {
        const ssize_t wr = write( STDERR_FILENO, header, static_cast<size_t>( n ) );
        (void)wr;
    }
    void *frames[64];
    const int count = backtrace( frames, 64 );
    backtrace_symbols_fd( frames, count, STDERR_FILENO );
    signal( sig, SIG_DFL );
    raise( sig );
}

static void repgame_linux_signal_handler( int sig ) {
    if ( exit_signal_received ) {
        // Second signal during cleanup: restore the default disposition and
        // re-raise so a hung shutdown can still be force-killed.
        signal( sig, SIG_DFL );
        raise( sig );
    }
    exit_signal_received = 1;
}

void repgame_linux_install_signal_handlers( ) {
    // SDL_Init installed its own SIGINT/SIGTERM handlers; replace them so a
    // signal requests a clean shutdown (main loop exits → cleanup() joins
    // the terrain threads) instead of killing the process mid-write.
    // SA_RESTART keeps interrupted syscalls from failing with EINTR — the
    // flag is polled every frame anyway.
    struct sigaction action = {};
    action.sa_handler = repgame_linux_signal_handler;
    sigemptyset( &action.sa_mask );
    action.sa_flags = SA_RESTART;
    sigaction( SIGINT, &action, nullptr );
    sigaction( SIGTERM, &action, nullptr );
    if ( env_is_set( "REPGAME_CRASH_BACKTRACE" ) ) {
        struct sigaction crash = {};
        crash.sa_sigaction = repgame_linux_crash_handler;
        sigemptyset( &crash.sa_mask );
        crash.sa_flags = SA_SIGINFO;
        sigaction( SIGSEGV, &crash, nullptr );
        sigaction( SIGBUS, &crash, nullptr );
        sigaction( SIGABRT, &crash, nullptr );
    }
}
#endif

void repgame_linux_process_sdl_events( RepGame &repgame ) {
    SDL_Event event;
    Input &input = repgame.getInputState( );
    // Capture mode: ignore user input entirely (the camera is scripted), but
    // still honor window resize/close.
    const bool capture = RepGame::capture_mode( );
    while ( SDL_PollEvent( &event ) ) {
        bool handledMouse = false;
        bool handledKeyboard = false;
#if SUPPORTS_IMGUI_OVERLAY
        if ( !capture ) {
            imgui_overlay_handle_sdl2_event( &globalGameState->ui.imgui, &event, &handledMouse, &handledKeyboard );
        }
#endif
        if ( capture && event.type != SDL_EVENT_WINDOW_RESIZED && event.type != SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED && event.type != SDL_EVENT_WINDOW_CLOSE_REQUESTED ) {
            continue;
        }
        switch ( event.type ) {
            case SDL_EVENT_KEY_DOWN:
            case SDL_EVENT_KEY_UP:
                if ( handledKeyboard ) {
                    break;
                }
                input.keysInput( event.key.key, event.type == SDL_EVENT_KEY_DOWN );
                break;
            case SDL_EVENT_TEXT_INPUT:
                input.textInput( event.text.text );
                break;
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
                // Drawable pixel size changed (resize, fullscreen mode set,
                // moved between HiDPI displays): data1/data2 are already the
                // pixel dimensions the GL viewport must use.
                repgame.changeSize( event.window.data1, event.window.data2 );
                break;
            case SDL_EVENT_WINDOW_RESIZED:
                // Logical size changed — query the drawable pixel size so
                // HiDPI scaling doesn't leave a stale strip outside the
                // (smaller) logical-size viewport.
                {
                    int pw, ph;
                    SDL_GetWindowSizeInPixels( sdl_window, &pw, &ph );
                    repgame.changeSize( pw, ph );
                }
                break;
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                input.exitGame = true;
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_MOUSE_BUTTON_UP:
                if ( handledMouse ) {
                    break;
                }
                input.mouseInput( event.button.button, event.type == SDL_EVENT_MOUSE_BUTTON_UP );
                break;
            case SDL_EVENT_MOUSE_WHEEL:
                if ( handledMouse ) {
                    break;
                }
                input.mouseWheel( static_cast<int>( event.wheel.x ), static_cast<int>( event.wheel.y ) );
                break;
            case SDL_EVENT_MOUSE_MOTION:
                if ( handledMouse ) {
                    break;
                }
                input.lookMove( event.motion.xrel, event.motion.yrel );
                input.mousePosition( static_cast<int>( event.motion.x ), static_cast<int>( event.motion.y ) );
                break;
            default:
                break;
        }
    }
    if ( input.toggle_vsync ) {
        input.toggle_vsync = false;
        hw_vsync_enabled = !hw_vsync_enabled;
        repgame_apply_vsync( );
        pr_debug( "HW vsync: %s", hw_vsync_enabled ? "on" : "off" );
    }
}

bool startsWith( const char *pre, const char *str ) {
    return strncmp( pre, str, strlen( pre ) ) == 0;
}

void main_loop_full( RepGame &repgame );
#if defined( REPGAME_OPENXR )
void main_loop_vr( RepGame &repgame, OpenXRSession &xr );
#endif

int repgame_sdl2_main( const char *world_path, const char *host, const bool connect_multi, const int test_argc, const char *const *test_argv ) {
    if ( test_argv != nullptr ) {
        return rep_tests_start( test_argc, test_argv );
    }
    // Stable app_id/WM_CLASS so Wayland and X11 shells can match the window
    // to our .desktop entry (and icon). Must equal the flatpak app-id and the
    // desktop file name; GNOME/Wayland ignores SDL_SetWindowIcon entirely.
    if ( !SDL_SetAppMetadata( "RepGame", nullptr, "com.repkap11.repgame" ) ) {
        pr_debug( "SDL_SetAppMetadata failed: %s", SDL_GetError( ) );
    }
    // Video driver hint is set in main() (RepGameLinux.cpp) before the first
    // SDL_Init, since SDL_Init is idempotent and locks in the driver early.
    if ( !SDL_Init( SDL_INIT_VIDEO ) ) {
        pr_debug( "Unable to initialize SDL: %s", SDL_GetError( ) ); /* Or die on error */
        repgame_fatal( );
    }
    // Audio is optional: with no reachable backend (e.g. a sandbox without an
    // audio socket) audio_init's device open fails and the game runs silent.
    if ( !SDL_InitSubSystem( SDL_INIT_AUDIO ) ) {
        pr_debug( "SDL audio unavailable: %s", SDL_GetError( ) );
    }
    pr_debug( "SDL video driver: %s (hint=%s)", SDL_GetCurrentVideoDriver( ), SDL_GetHint( SDL_HINT_VIDEO_DRIVER ) );
    // Apply the system pointer-acceleration curve to relative (mouse-look)
    // motion so the desktop feels the same as browser builds, which can't
    // get raw deltas on Linux. A normal-priority hint, so the
    // SDL_MOUSE_RELATIVE_SYSTEM_SCALE env var still overrides it (=0: raw).
    SDL_SetHint( SDL_HINT_MOUSE_RELATIVE_SYSTEM_SCALE, "1" );

#if defined( REPGAME_GLES )
    SDL_GL_SetAttribute( SDL_GL_CONTEXT_MAJOR_VERSION, 3 );
    SDL_GL_SetAttribute( SDL_GL_CONTEXT_MINOR_VERSION, 2 );
    SDL_GL_SetAttribute( SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES );
#else
    SDL_GL_SetAttribute( SDL_GL_CONTEXT_MAJOR_VERSION, 3 );
    SDL_GL_SetAttribute( SDL_GL_CONTEXT_MINOR_VERSION, 3 );
    // next line as per: http://stackoverflow.com/questions/11961116/opengl-3-x-context-creation-using-sdl2-on-osx-macbook-air-2012
    SDL_GL_SetAttribute( SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE );

    // The block selection outline used to use glDrawElementsInstanced( GL_LINES, ...)
    // with glLineWidth, which is deprecated in OpenGL 3.3+ core profile. It has been
    // replaced with a screen-space wireframe shader using GL_TRIANGLES, so the
    // forward-compatible flag can now be enabled to enforce a strict core profile.
    SDL_GL_SetAttribute( SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG );
#endif

    /* Turn on double buffering with a 24bit Z buffer.
     * You may need to change this to 16 or 32 for your system */
    SDL_GL_SetAttribute( SDL_GL_RED_SIZE, 8 );
    SDL_GL_SetAttribute( SDL_GL_GREEN_SIZE, 8 );
    SDL_GL_SetAttribute( SDL_GL_BLUE_SIZE, 8 );
    SDL_GL_SetAttribute( SDL_GL_DOUBLEBUFFER, 1 );
    SDL_GL_SetAttribute( SDL_GL_DEPTH_SIZE, 24 );
    SDL_GL_SetAttribute( SDL_GL_STENCIL_SIZE, 8 );

#if defined( REPGAME_OPENXR )
    // OpenXR binds via XrGraphicsBindingEGLMNDX, so the SDL GL context must
    // be EGL (not GLX). REPGAME_VR=0 forces the flat path entirely.
    const char *vr_env = env_get( "REPGAME_VR" );
    const bool vr_disabled = ( vr_env && strcmp( vr_env, "0" ) == 0 ) || env_is_set( "REPGAME_CAPTURE" );
    // Probe the runtime before window creation: while a session runs the
    // window only mirrors eye 0, and an MSAA default framebuffer both wastes
    // a resolve and makes that 1-sample -> N-sample mirror blit illegal
    // (GL_INVALID_OPERATION) — so no window MSAA when VR will be active.
    OpenXRSession xr;
    const bool vr_active = !vr_disabled && xr.init( );
    if ( !vr_disabled ) {
        SDL_SetHint( SDL_HINT_VIDEO_FORCE_EGL, "1" );
    }
#else
    const bool vr_active = false;
#endif

#if SUPPORTS_FRAME_BUFFER
    // Request MSAA on the default framebuffer so LOW quality gets edge AA.
    // MEDIUM+ already gets MSAA in the FBO (see MSAA_SAMPLES in
    // constants.hpp); a multisample window adds a second resolve there,
    // which is cheap.
    // Note: an older build requested 0 here because some drivers allocated
    // odd sample counts and the swap-time resolve made the ImGui overlay
    // flicker. With a clean 4x this doesn't reproduce; if a driver ever
    // shows it again, REPGAME_WINDOW_MSAA=0 goes back to 0 samples.
    static const bool window_msaa = env_bool( "REPGAME_WINDOW_MSAA", true );
    SDL_GL_SetAttribute( SDL_GL_MULTISAMPLEBUFFERS, window_msaa && !vr_active ? 1 : 0 );
    SDL_GL_SetAttribute( SDL_GL_MULTISAMPLESAMPLES, window_msaa && !vr_active ? MSAA_SAMPLES : 0 );
#endif
    int default_width = DEFAULT_WINDOW_WIDTH;
    int default_height = DEFAULT_WINDOW_HEIGHT;
    Uint64 window_flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_FULLSCREEN;
    // REPGAME_WINDOW_SIZE=WxH opens a windowed (non-fullscreen) window at
    // that size — under the offscreen driver this also sets the real
    // drawable size, so rep-dbg screenshots are faithful at any aspect.
    if ( const char *size_env = env_get( "REPGAME_WINDOW_SIZE" ) ) {
        int w = 0, h = 0;
        if ( sscanf( size_env, "%dx%d", &w, &h ) == 2 && w > 0 && h > 0 ) {
            default_width = w;
            default_height = h;
            window_flags &= ~SDL_WINDOW_FULLSCREEN;
        } else {
            pr_debug( "REPGAME_WINDOW_SIZE=%s is invalid (want WxH)", size_env );
        }
    }

    // SDL3's SDL_GetPrimaryDisplay() queries GNOME DBus / picks the best
    // display on Wayland (where there's no native "primary" concept). Allow
    // overriding via REPGAME_DISPLAY env var (0-based index into display list).
    SDL_DisplayID display_id = SDL_GetPrimaryDisplay( );
    if ( const char *display_env = env_get( "REPGAME_DISPLAY" ) ) {
        int parsed = atoi( display_env );
        int count = 0;
        const SDL_DisplayID *displays = SDL_GetDisplays( &count );
        if ( parsed >= 0 && parsed < count ) {
            display_id = displays[ parsed ];
        } else {
            pr_debug( "REPGAME_DISPLAY=%s is invalid (have %d displays), using primary", display_env, count );
        }
    }
    int window_x = SDL_WINDOWPOS_CENTERED_DISPLAY( display_id );
    int window_y = SDL_WINDOWPOS_CENTERED_DISPLAY( display_id );

    // Pass the position at creation so the fullscreen window is born on the
    // chosen display. Moving it afterwards with SDL_SetWindowPosition hangs
    // SDL 3.4 on X11 (recursive fullscreen re-sync that never settles).
    const SDL_PropertiesID window_props = SDL_CreateProperties( );
    SDL_SetStringProperty( window_props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, "RepGame" );
    SDL_SetNumberProperty( window_props, SDL_PROP_WINDOW_CREATE_X_NUMBER, window_x );
    SDL_SetNumberProperty( window_props, SDL_PROP_WINDOW_CREATE_Y_NUMBER, window_y );
    SDL_SetNumberProperty( window_props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, default_width );
    SDL_SetNumberProperty( window_props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, default_height );
    SDL_SetNumberProperty( window_props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, window_flags );
    sdl_window = SDL_CreateWindowWithProperties( window_props );
    SDL_DestroyProperties( window_props );
    if ( !sdl_window ) {
        pr_debug( "Creating the SDL window failed: %s", SDL_GetError( ) );
        repgame_fatal( );
    }
    repgame_set_window_icon( );
    pr_debug( "Window on display: %d", SDL_GetDisplayForWindow( sdl_window ) );
    sdl_context = SDL_GL_CreateContext( sdl_window );
    if ( !sdl_context ) {
        pr_debug( "Creating the SDL context failed: %s", SDL_GetError( ) );
        repgame_fatal( );
    }

    const char *opengl_version = reinterpret_cast<const char *>( glGetString( GL_VERSION ) );
    pr_debug( "Using OpenGL Version:%s", opengl_version );
    const char *opengl_renderer = reinterpret_cast<const char *>( glGetString( GL_RENDERER ) );
    const bool supportsAnisotropicFiltering = !startsWith( "llvmpipe", opengl_renderer );
    pr_debug( "Using OpenGL Renderer:%s", opengl_renderer );
    const char *opengl_vendor = reinterpret_cast<const char *>( glGetString( GL_VENDOR ) );
    pr_debug( "Using OpenGL Vendor:%s", opengl_vendor );

#if !defined( REPGAME_GLES )
    glewExperimental = GL_TRUE;
    if ( GLenum glew_err = glewInit( ) ) {
        // glewInit() calls glxewInit() on Unix, which fails with
        // GLEW_ERROR_NO_GLX_DISPLAY (4) when SDL created an EGL context
        // (e.g. the Wayland video driver). The core GL function pointers
        // are already loaded by that point (glewContextInit succeeded), so
        // this particular error is harmless — the game doesn't use GLX.
        if ( glew_err != GLEW_ERROR_NO_GLX_DISPLAY ) {
            pr_debug( "GLEW init failed: %s (driver=%s)", glewGetErrorString( glew_err ), SDL_GetCurrentVideoDriver( ) );
            repgame_fatal( ); // or handle the error in a nicer way
        }
        pr_debug( "GLEW init: GLX unavailable on %s, using EGL-loaded core functions", SDL_GetCurrentVideoDriver( ) );
    }
#endif
    ignoreErrors( );
    RepGame *repgamePrt = new RepGame( );
    RepGame &repgame = *repgamePrt;
    globalGameState = repgame.init( world_path, connect_multi, host, supportsAnisotropicFiltering );
#if SUPPORTS_IMGUI_OVERLAY
    imgui_overlay_attach_to_window( &globalGameState->ui.imgui, sdl_window, sdl_context );
#endif

    repgame_apply_vsync( );

#if !defined( REPGAME_GLES )
    if ( !GLEW_VERSION_3_3 ) { // check that the machine supports the OpenGL 3.3
        pr_debug( "GLEW version wrong" );
        repgame_fatal( ); // or handle the error in a nicer way
    }
#endif
    // Size the viewport/FBO from the actual GL drawable, not the requested
    // window size: with SDL_WINDOW_FULLSCREEN the drawable is the display
    // mode (and on HiDPI it can differ from the logical size). Rendering to a
    // viewport larger than the drawable leaves a stale strip at the edges.
#if defined( REPGAME_OPENXR )
    if ( vr_active && xr.create_session( ) ) {
        repgame.changeSize( xr.eye_width( ), xr.eye_height( ) );
        repgame.set_vr_active( true );
        SDL_GL_SetSwapInterval( 0 );
        main_loop_vr( repgame, xr );
        xr.destroy( );
    } else {
        if ( !vr_disabled ) {
            pr_debug( "VR unavailable, running flat" );
        }
#endif
        {
            int drawable_w, drawable_h;
            SDL_GetWindowSizeInPixels( sdl_window, &drawable_w, &drawable_h );
            repgame.changeSize( drawable_w, drawable_h );
        }
        main_loop_full( repgame );
#if defined( REPGAME_OPENXR )
    }
#endif
    if ( exit_signal_received ) {
        results::note_exit_reason( "signal" );
    }
    repgame.cleanup( );
    delete repgamePrt;
    SDL_GL_DestroyContext( sdl_context );
    SDL_DestroyWindow( sdl_window );
    SDL_Quit( );
    return 0;
}

static inline long long now_us( ) {
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( );
}

int is_locking_pointer = 0;
void repgame_linux_process_window_and_pointer_state( RepGame &repgame ) {
    int width, height;
    const bool should_lock_pointer = repgame.should_lock_pointer( );
    if ( should_lock_pointer != is_locking_pointer ) {
        SDL_GetWindowSize( sdl_window, &width, &height );
        const int center_x = width / 2;
        const int center_y = height / 2;
#if ALLOW_GRAB_MOUSE
        if ( should_lock_pointer ) {
            // Closing inventory → entering gameplay: warp to center, then
            // enable relative mode. On X11 this centers the cursor; on
            // Wayland the warp may fail but relative mode hides the cursor
            // anyway, so the visual result is the same.
            SDL_WarpMouseInWindow( sdl_window, static_cast<float>( center_x ), static_cast<float>( center_y ) );
            SDL_SetWindowRelativeMouseMode( sdl_window, true );
        } else {
            // Opening inventory → leaving gameplay: exit relative mode
            // first (SDL destroys its zwp_locked_pointer_v1), then warp.
            SDL_SetWindowRelativeMouseMode( sdl_window, false );
#ifdef REPGAME_LINUX
            // On GNOME Wayland, SDL_WarpMouseInWindow uses wp_pointer_warp_v1
            // which Mutter only honors while a mouse button is held, so it
            // silently fails. Use the zwp_pointer_constraints_v1 lock→hint→
            // unlock approach directly: Mutter warps the cursor to the hint
            // position when the one-shot lock is destroyed.
            {
                SDL_PropertiesID props = SDL_GetWindowProperties( sdl_window );
                struct wl_display *wl_dpy = static_cast<struct wl_display *>( SDL_GetPointerProperty( props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr ) );
                struct wl_surface *wl_surf = static_cast<struct wl_surface *>( SDL_GetPointerProperty( props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr ) );
                if ( !wayland_warp_cursor( wl_dpy, wl_surf, center_x, center_y ) )
#endif
                {
                    // Not Wayland, no pointer constraints support, or non-Linux:
                    // use SDL warp (works on X11 and Windows).
                    SDL_WarpMouseInWindow( sdl_window, static_cast<float>( center_x ), static_cast<float>( center_y ) );
                }
#ifdef REPGAME_LINUX
            }
#endif
        }
#endif
        // Warping does not always generate a MOUSE_MOTION event, so update
        // the inventory's absolute click position manually.
        repgame.getInputState( ).mousePosition( center_x, center_y );
        is_locking_pointer = should_lock_pointer;
    }
    // SDL text events only fire while text input is active; sync it to the
    // sign editor's capture flag here so open/close needs no SDL access.
    static bool text_input_started = false;
    const bool text_active = repgame.getInputState( ).text_input_active;
    if ( text_active != text_input_started ) {
        if ( text_active ) {
            SDL_StartTextInput( sdl_window );
        } else {
            SDL_StopTextInput( sdl_window );
        }
        text_input_started = text_active;
    }
}

#ifdef REPGAME_SW_VSYNC
#define SW_VSYNC_ENABLED 1
#else
#define SW_VSYNC_ENABLED 0
#endif

// Shared by the flat and VR main loops: fixed-step tick bookkeeping plus the
// once-per-second performance report. next_game_step is on the SDL_GetTicksNS
// clock (nanoseconds — the integer-ms step truncated at UPS_RATE 144 and the
// sim ran ~16% fast, visible as the sun snapping back on each WORLD_TIME).
struct MainLoopStats {
    double next_game_step;
    long fps_last_report_time;
    long fps_frame_count;
    long long acc_render;
    long long acc_world_draw;
    long long acc_ui_draw;
    long long acc_total_draw;
    long long acc_swap;
    long long acc_tick;
    long long fps_last_frame_us = 0;
    FrameTimeStats frame_stats;
};

// Peel SDL_EVENT_MOUSE_MOTION events off the queue once per rendered frame so
// look applies at render rate instead of waiting for the next 144 Hz tick.
// ONLY motion events are taken — buttons/keys/wheel stay queued for the
// per-tick poll (clicks and one-tick input latches rely on per-tick polling).
static void repgame_linux_drain_look_motion( RepGame &repgame ) {
    if ( !repgame.should_lock_pointer( ) ) {
        return;
    }
    Input &input = repgame.getInputState( );
    SDL_PumpEvents( );
    SDL_Event events[ 32 ];
    int n;
    while ( ( n = SDL_PeepEvents( events, 32, SDL_GETEVENT, SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_MOTION ) ) > 0 ) {
        for ( int i = 0; i < n; i++ ) {
            input.lookMove( events[ i ].motion.xrel, events[ i ].motion.yrel );
            input.mousePosition( static_cast<int>( events[ i ].motion.x ), static_cast<int>( events[ i ].motion.y ) );
        }
    }
}

// Run all due fixed-step ticks (SDL events + pointer state are pumped before
// each tick) and return the render interpolation alpha.
static float main_loop_ticks( RepGame &repgame, MainLoopStats &stats ) {
    constexpr double time_step_ns = 1e9 / static_cast<double>( UPS_RATE );
    const double now = static_cast<double>( SDL_GetTicksNS( ) );

    int computer_is_too_slow_limit = 10; // max number of advances per render, if you can't get 20 fps, slow the game's UPS

    // Loop until all steps are executed or computer_is_too_slow_limit is reached
    // int num_ticks_in_frame = 0;
    while ( ( ( ( stats.next_game_step - now ) <= 0 ) ) && ( computer_is_too_slow_limit-- ) ) {
        repgame_linux_process_sdl_events( repgame );
        repgame_linux_process_window_and_pointer_state( repgame );
        const long long t_tick = now_us( );
        repgame.tick( );
        repgame.profiling.us_tick = now_us( ) - t_tick;
        // num_ticks_in_frame++;
        stats.next_game_step += time_step_ns; // count 1 game tick done
    }
    // pr_debug( "slow:%d num_ticks_in_frame:%d fps:%f", computer_is_too_slow_limit, num_ticks_in_frame, ( float )( UPS_RATE ) / ( float )num_ticks_in_frame );

    // Interpolation factor: how far we are between the last executed tick
    // (at next_game_step - time_step_ns) and the next scheduled tick (next_game_step).
    const double render_now = static_cast<double>( SDL_GetTicksNS( ) );
    float alpha = static_cast<float>( ( render_now - ( stats.next_game_step - time_step_ns ) ) / time_step_ns );
    if ( alpha < 0.0f ) {
        alpha = 0.0f;
    } else if ( alpha > 1.0f ) {
        alpha = 1.0f;
    }
    return alpha;
}

// Accumulate the per-frame profiling fields and print the FPS line once a
// second. Same numbers in flat and VR (us_swap stays whatever the mirror
// blit measured, 0 when mirroring is off).
static void main_loop_fps_log( RepGame &repgame, MainLoopStats &stats ) {
    stats.fps_frame_count++;
    // Wall-clock delta between rendered frames feeds the rolling
    // avg/1%-low/0.1%-low stats (first call has no previous frame).
    const long long frame_us = now_us( );
    if ( stats.fps_last_frame_us != 0 ) {
        stats.frame_stats.add_frame( static_cast<float>( frame_us - stats.fps_last_frame_us ) / 1e6f );
    }
    stats.fps_last_frame_us = frame_us;
    // Accumulate phase times so the report prints per-frame averages.
    stats.acc_render += repgame.profiling.us_render;
    stats.acc_world_draw += repgame.profiling.us_world_draw;
    stats.acc_ui_draw += repgame.profiling.us_ui_draw;
    stats.acc_total_draw += repgame.profiling.us_total_draw;
    stats.acc_swap += repgame.profiling.us_swap;
    stats.acc_tick += repgame.profiling.us_tick;
    const long fps_now = static_cast<long>( SDL_GetTicks( ) );
    const long fps_elapsed = fps_now - stats.fps_last_report_time;
    if ( fps_elapsed >= 1000 ) {
        const float fps = static_cast<float>( stats.fps_frame_count * 1000 ) / static_cast<float>( fps_elapsed );
        const double n = stats.fps_frame_count;
        const FrameTimeStats::Summary &fs = stats.frame_stats.summary( );
        pr_debug( "FPS:%5.1f  1%%: %5.1f  0.1%%: %5.1f | us/frame: tick=%.0f render=%.0f world_draw=%.0f ui=%.0f total_draw=%.0f swap=%.0f",
                  fps, fs.low1_fps, fs.low01_fps,
                  stats.acc_tick / n, stats.acc_render / n, stats.acc_world_draw / n,
                  stats.acc_ui_draw / n, stats.acc_total_draw / n, stats.acc_swap / n );
        stats.fps_frame_count = 0;
        stats.fps_last_report_time = fps_now;
        stats.acc_render = stats.acc_world_draw = stats.acc_ui_draw = stats.acc_total_draw = stats.acc_swap = stats.acc_tick = 0;
    }
}

void main_loop_full( RepGame &repgame ) {

    MainLoopStats stats = { static_cast<double>( SDL_GetTicksNS( ) ), // initial value
                            static_cast<long>( SDL_GetTicks( ) ),
                            0, 0, 0, 0, 0, 0, 0, 0, { } };

    while ( !repgame.shouldExit( ) && !exit_signal_received ) {
        const double now = static_cast<double>( SDL_GetTicksNS( ) );

        if ( ( ( stats.next_game_step - now ) <= 0 ) || !SW_VSYNC_ENABLED ) {
            // Look is sampled at one fixed phase per frame — right after the
            // previous SDL_GL_SwapWindow returned, before the tick loop — so
            // the sample time vs vblank is constant regardless of how many
            // ticks this frame owes.
            repgame_linux_drain_look_motion( repgame );
            repgame.apply_frame_look( );
            const float alpha = main_loop_ticks( repgame, stats );

            repgame.clear( );
            repgame.draw( alpha );
            const long long t_swap = now_us( );
            SDL_GL_SwapWindow( sdl_window );
            repgame.profiling.us_swap = now_us( ) - t_swap;

            main_loop_fps_log( repgame, stats );
        } else {
            SDL_DelayNS( static_cast<Uint64>( stats.next_game_step - now ) );
        }
    }
}

#if defined( REPGAME_OPENXR )
// REPGAME_VR_MIRROR (default 1, 0 under REPGAME_STEAMFRAME where nothing
// displays the window) blits the left eye to the window framebuffer.
static bool vr_mirror_enabled( ) {
#if defined( REPGAME_STEAMFRAME )
    const bool default_mirror = false;
#else
    const bool default_mirror = true;
#endif
    const char *env = env_get( "REPGAME_VR_MIRROR" );
    return env ? env[ 0 ] != '0' : default_mirror;
}

void main_loop_vr( RepGame &repgame, OpenXRSession &xr ) {
    MainLoopStats stats = { static_cast<double>( SDL_GetTicksNS( ) ),
                            static_cast<long>( SDL_GetTicks( ) ),
                            0, 0, 0, 0, 0, 0, 0, 0, { } };
    RenderView views[ 2 ] = {};
    bool exit_requested = false;
    long exit_deadline = 0;
    const bool mirror = vr_mirror_enabled( );

    while ( !exit_signal_received ) {
        bool xr_exit = false;
        xr.poll_events( xr_exit );
        if ( repgame.shouldExit( ) || xr_exit ) {
            xr.request_exit( );
            if ( !exit_requested ) {
                exit_requested = true;
                exit_deadline = static_cast<long>( SDL_GetTicks( ) ) + 2000;
            }
        }
        if ( exit_requested ) {
            // Keep polling until the runtime reports the session ended (or a
            // ~2s timeout) so xrEndSession can land cleanly.
            if ( !xr.is_running( ) || static_cast<long>( SDL_GetTicks( ) ) > exit_deadline ) {
                break;
            }
            repgame_linux_process_sdl_events( repgame );
            SDL_Delay( 10 );
            continue;
        }

        if ( !xr.is_running( ) ) {
            // Session not ready/hidden: keep the window's event queue drained.
            repgame_linux_process_sdl_events( repgame );
            SDL_Delay( 10 );
            continue;
        }

        bool should_render = false;
        glm::quat head( 1.0f, 0.0f, 0.0f, 0.0f );
        glm::vec3 head_pos( 0.0f );
        if ( !xr.begin_frame( views, should_render, head, head_pos ) ) {
            repgame_linux_process_sdl_events( repgame );
            SDL_Delay( 10 );
            continue;
        }
        repgame.set_vr_head( head, head_pos );
        VrControllerInput vin;
        xr.sync_input( vin );
        repgame.set_vr_input( vin );
        // Same fixed-phase look sample as the flat loop (see main_loop_full):
        // after frame begin, before the tick loop.
        repgame_linux_drain_look_motion( repgame );
        repgame.apply_frame_look( );
        const float alpha = main_loop_ticks( repgame, stats );
        if ( repgame.consume_vr_haptic( ) ) {
            xr.haptic_pulse( 0.5f, 0.02f );
        }
        if ( should_render ) {
            repgame.draw_vr( alpha, views, 2 );
            // UI quad layer: render the game UI into this frame's UI
            // swapchain image and queue its placement for end_frame.
            unsigned int ui_fbo = 0;
            int ui_w = 0, ui_h = 0;
            if ( xr.ui_target( ui_fbo, ui_w, ui_h ) ) {
                repgame.draw_vr_ui( ui_fbo, ui_w, ui_h );
                xr.set_ui_layer( repgame.get_vr_ui_layer( ) );
            }
            if ( mirror ) {
                const long long t_swap = now_us( );
                int window_w = 0, window_h = 0;
                SDL_GetWindowSizeInPixels( sdl_window, &window_w, &window_h );
                glBindFramebuffer( GL_READ_FRAMEBUFFER, views[ 0 ].fbo );
                glBindFramebuffer( GL_DRAW_FRAMEBUFFER, 0 );
                glViewport( 0, 0, window_w, window_h );
                glBlitFramebuffer( 0, 0, views[ 0 ].width, views[ 0 ].height, 0, 0, window_w, window_h, GL_COLOR_BUFFER_BIT, GL_LINEAR );
                glBindFramebuffer( GL_READ_FRAMEBUFFER, 0 );
                SDL_GL_SwapWindow( sdl_window );
                repgame.profiling.us_swap = now_us( ) - t_swap;
            }
        }
        xr.end_frame( );
        main_loop_fps_log( repgame, stats );
    }
}
#endif // REPGAME_OPENXR
