#include "common/audio.hpp"
#include "common/audio_synth.hpp"
#include "common/block_definitions.hpp"
#include "common/dimension_profile.hpp"
#include "common/utils/env_config.hpp"

#include <stdio.h>
#include <string.h>

// Per-material dig pools (see tools/sounds_manifest.txt). Grouped by the
// Minecraft sound type of each block; default is stone, which also covers
// metal blocks, ores, furnaces, pistons and redstone components.
static const char *block_material( int block_id ) {
    switch ( block_id ) {
    // Soil + vegetation (leaves, flowers, crops, TNT) -> grass
    case GRASS:

    case SNOWY_GRASS:
    case MYCELIUM:

    case PODZOL:

    case TNT:


    case WEB:
    case FIRE:
    case OAK_LEAVES:
    case BIRCH_LEAVES:
    case SPRUCE_LEAVES:
    case JUNGLE_LEAVES:
    case RED_FLOWER:
    case DANDELION:
    case BLUE_ORCHID:
    case POPPY:
    case LARGE_BLUE_FLOWER:
    case PEONY:
    case AZURE_BLUET:
    case RED_TULIP:
    case ORANGE_TULIP:
    case WHITE_TULIP:
    case PINK_TULIP:
    case SMALL_SUNFLOWER:
    case SUNFLOWER:
    case LILY_OF_THE_VALLEY:
    case OAK_SAPLING:
    case JUNGLE_SAPLING:
    case BIRCH_SAPLING:
    case DARK_OAK_SAPLING:
    case FAT_OAK_SAPLING:
    case ACACIA_SAPLING:
    case DEADBUSH:
    case DARK_DEAD_SAPLING:
    case GARBAGE_SAPLING:
    case BIRCH_SAPLING_IN_POT:
    case OAK_SAPLING_IN_POT:
    case LIGHT_DEAD_SAPLING_IN_POT:
    case SPRUCE_SAPLING_IN_POT:
    case DARK_OAK_SAPLING_IN_POT:
    case WHITE_FLOWER_SAPLING_IN_POT:
    case RED_FLOWER_IN_POT:
    case GRASS_TUFT:
    case SHORT_GRASS:
    case TALL_GRASS:
    case TALL_GRASS_UPPER:
    case FERN:
    case GRASS_TUFT4:
    case WHEAT_0:
    case WHEAT_1:
    case WHEAT_2:
    case WHEAT_3:
    case WHEAT_4:
    case WHEAT_5:
    case WHEAT_6:
    case WHEAT_7:
    case CARROT_0:
    case CARROT_1:
    case CARROT_2:
    case CARROT_3:
    case CARROT_4:
    case POTATOES:
    case POTATOES_1:
    case POTATOES_2:
    case POTATOES_3:
    case BEETROOT_0:
    case BEETROOT_1:
    case BEETROOT_2:
    case BEETROOTS:
    case REEDS:
    case MELON_STEM:
    case CHORUS_PLANT:
    case CHORUS_FLOWER:
    case CHORUS_2:
    case RED_MUSHROOM:
    case BROWN_MUSHROOM:
    case RED_MUSHROOM_IN_POT:
        return "grass";
    case DIRT:
    case GRAVEL:
        return "gravel";
    case SAND:
    case RED_SAND:
        return "sand";
    case SNOW:
        return "snow";
    // Logs, planks, wooden parts, chests, work stations, torches
    case OAK_PLANKS:
    case OAK_LOG:

    case OAK_SLAB:
    case DOUBLE_STONE_SLAB:

    case SPRUCE_PLANKS:
    case BIRCH_PLANKS:
    case JUNGLE_PLANKS:
    case ACACIA_PLANKS:
    case DARK_OAK_PLANKS:
    case BIRCH_LOG:

    case JUNGLE_LOG:

    case ACACIA_LOG:

    case DARK_OAK_LOG:
    case SPRUCE_SLAB:
    case BIRCH_SLAB:
    case JUNGLE_SLAB:
    case ACACIA_SLAB:
    case DARK_OAK_SLAB:
    case WOODEN_BUTTON:
    case SPRUCE_BUTTON:
    case BIRCH_BUTTON:
    case JUNGLE_BUTTON:
    case ACACIA_BUTTON:
    case DARK_OAK_BUTTON:
    case SPRUCE_PRESSURE_PLATE:
    case BIRCH_PRESSURE_PLATE:
    case JUNGLE_PRESSURE_PLATE:
    case ACACIA_PRESSURE_PLATE:
    case DARK_OAK_PRESSURE_PLATE:
    case CRAFTING_TABLE:


    case BOOKSHELF:
    case BED:
    case TORCH:
    case BURNT_OUT_TORCH:
    case BLACK_TORCH:
    case BLUE_TORCH:
    case FLOWER_POT:
    case CACTUS_IN_POT:


    case CHEST:
    case DOUBLE_CHEST_LEFT_LATCH:
    case DOUBLE_CHEST_RIGHT_LATCH:





        return "wood";
    // Sea life -> coral
    case TUBE_CORAL:
    case TUBE_CORAL_FAN:
    case BUBBLE_CORAL:
    case PURPLE_CORAL2:
    case BUBBLE_CORAL_FAN:
    case FIRE_CORAL:
    case FIRE_CORAL_FAN:
    case HORN_CORAL:
    case HORN_CORAL_FAN:
    case SEAGRASS:
    case UNDERWATER_TUFT_TALL:
    case KELP:
        return "coral";
    // Glass + glowstone + lamps shatter
    case GLASS:
    case GLASS_PANE:
    case BLACK_STAINED_GLASS:
    case BLUE_STAINED_GLASS:
    case BROWN_STAINED_GLASS:
    case LIGHT_BLUE_STAINED_GLASS:
    case GRAY_STAINED_GLASS:
    case GREEN_STAINED_GLASS:
    case LIME_STAINED_GLASS:
    case GLASS_TINT_GREEN:
    case GLASS_PALE_BLUE:
    case WHITE_STAINED_GLASS:
    case GLOWSTONE:
    case REDSTONE_LAMP:
    case LIT_REDSTONE_LAMP:
        return "glass";
    // Wool + carpets -> cloth
    case BLACK_CARPET:
    case BLACK_WOOL:
    case BLACK_WOOL_DOUBLE_SLAB:
    case BLACK_WOOL_SLAB:
    case BLACK_WOOL_STAIRS:
    case BLUE_CARPET:
    case BLUE_WOOL:
    case BLUE_WOOL_DOUBLE_SLAB:
    case BLUE_WOOL_SLAB:
    case BLUE_WOOL_STAIRS:
    case BROWN_CARPET:
    case BROWN_WOOL:
    case BROWN_WOOL_DOUBLE_SLAB:
    case BROWN_WOOL_SLAB:
    case BROWN_WOOL_STAIRS:
    case CARPET:
    case CYAN_CARPET:
    case CYAN_WOOL:
    case CYAN_WOOL_DOUBLE_SLAB:
    case CYAN_WOOL_SLAB:
    case CYAN_WOOL_STAIRS:
    case GRAY_CARPET:
    case GRAY_WOOL:
    case GRAY_WOOL_DOUBLE_SLAB:
    case GRAY_WOOL_SLAB:
    case GRAY_WOOL_STAIRS:
    case GREEN_CARPET:
    case GREEN_WOOL:
    case GREEN_WOOL_DOUBLE_SLAB:
    case GREEN_WOOL_SLAB:
    case GREEN_WOOL_STAIRS:
    case LIGHT_BLUE_CARPET:
    case LIGHT_BLUE_WOOL:
    case LIGHT_BLUE_WOOL_DOUBLE_SLAB:
    case LIGHT_BLUE_WOOL_SLAB:
    case LIGHT_BLUE_WOOL_STAIRS:
    case LIGHT_GRAY_CARPET:
    case LIGHT_GRAY_WOOL:
    case LIGHT_GRAY_WOOL_DOUBLE_SLAB:
    case LIGHT_GRAY_WOOL_SLAB:
    case LIGHT_GRAY_WOOL_STAIRS:
    case LIME_CARPET:
    case LIME_WOOL:
    case LIME_WOOL_DOUBLE_SLAB:
    case LIME_WOOL_SLAB:
    case LIME_WOOL_STAIRS:
    case MAGENTA_CARPET:
    case MAGENTA_WOOL:
    case MAGENTA_WOOL_DOUBLE_SLAB:
    case MAGENTA_WOOL_SLAB:
    case MAGENTA_WOOL_STAIRS:
    case ORANGE_CARPET:
    case ORANGE_WOOL:
    case ORANGE_WOOL_DOUBLE_SLAB:
    case ORANGE_WOOL_SLAB:
    case ORANGE_WOOL_STAIRS:
    case PINK_CARPET:
    case PINK_WOOL:
    case PINK_WOOL_DOUBLE_SLAB:
    case PINK_WOOL_SLAB:
    case PINK_WOOL_STAIRS:
    case PURPLE_CARPET:
    case PURPLE_WOOL:
    case PURPLE_WOOL_DOUBLE_SLAB:
    case PURPLE_WOOL_SLAB:
    case PURPLE_WOOL_STAIRS:
    case RED_CARPET:
    case RED_WOOL:
    case RED_WOOL_DOUBLE_SLAB:
    case RED_WOOL_SLAB:
    case RED_WOOL_STAIRS:
    case WHITE_CARPET:
    case WHITE_WOOL:
    case WHITE_WOOL_DOUBLE_SLAB:
    case WHITE_WOOL_SLAB:
    case WHITE_WOOL_STAIRS:
    case WOOL:
    case YELLOW_CARPET:
    case YELLOW_WOOL:
    case YELLOW_WOOL_DOUBLE_SLAB:
    case YELLOW_WOOL_SLAB:
    case YELLOW_WOOL_STAIRS:
        return "cloth";
    // Mud + moss -> wet grass
    case MOSS_BLOCK:
    case MOSS_CARPET:
    case MUD:
    case MUDDY_MANGROVE_ROOTS:
    case PALE_MOSS_CARPET:
        return "wet_grass";
    // Nether terrain + woods
    case NETHERRACK:
        return "netherrack";
    case CRIMSON_NYLIUM:
    case WARPED_NYLIUM:
        return "nylium";
    case SOUL_SAND:
        return "soul_sand";
    case SOUL_SOIL:
        return "soul_soil";
    case BASALT:
    case POLISHED_BASALT:
    case SMOOTH_BASALT:
        return "basalt";
    case CHISELED_NETHER_BRICKS:
    case CRACKED_NETHER_BRICKS:
    case NETHER_BRICK:
    case NETHER_BRICK_DOUBLE_SLAB:
    case NETHER_BRICK_FENCE:
    case NETHER_BRICK_SLAB:
    case NETHER_BRICK_STAIRS:
    case NETHER_BRICK_WALL:
    case RED_NETHER_BRICK:
    case RED_NETHER_BRICK_DOUBLE_SLAB:
    case RED_NETHER_BRICK_SLAB:
    case RED_NETHER_BRICK_STAIRS:
    case RED_NETHER_BRICK_WALL:
        return "nether_bricks";
    case NETHER_GOLD_ORE:
    case QUARTZ_ORE:
        return "nether_ore";
    case NETHERITE_BLOCK:
        return "netherite";
    case ANCIENT_DEBRIS:
        return "ancient_debris";
    case CRIMSON_BUTTON:
    case CRIMSON_DOOR:
    case CRIMSON_DOOR_UPPER:
    case CRIMSON_DOUBLE_SLAB:
    case CRIMSON_FENCE:
    case CRIMSON_FENCE_GATE:
    case CRIMSON_HANGING_SIGN:
    case CRIMSON_HYPHAE:
    case CRIMSON_PLANKS:
    case CRIMSON_PRESSURE_PLATE:
    case CRIMSON_SHELF:
    case CRIMSON_SLAB:
    case CRIMSON_STAIRS:
    case CRIMSON_STANDING_SIGN:
    case CRIMSON_STEM:
    case CRIMSON_TRAPDOOR:
    case CRIMSON_WALL_SIGN:
    case STRIPPED_CRIMSON_HYPHAE:
    case STRIPPED_CRIMSON_STEM:
    case STRIPPED_WARPED_HYPHAE:
    case STRIPPED_WARPED_STEM:
    case WARPED_BUTTON:
    case WARPED_DOOR:
    case WARPED_DOOR_UPPER:
    case WARPED_DOUBLE_SLAB:
    case WARPED_FENCE:
    case WARPED_FENCE_GATE:
    case WARPED_HANGING_SIGN:
    case WARPED_HYPHAE:
    case WARPED_PLANKS:
    case WARPED_PRESSURE_PLATE:
    case WARPED_SHELF:
    case WARPED_SLAB:
    case WARPED_STAIRS:
    case WARPED_STANDING_SIGN:
    case WARPED_STEM:
    case WARPED_TRAPDOOR:
    case WARPED_WALL_SIGN:
        return "stem";
    case CRIMSON_FUNGUS:
    case WARPED_FUNGUS:
        return "fungus";
    case CRIMSON_ROOTS:
    case HANGING_ROOTS:
    case MANGROVE_ROOTS:
    case WARPED_ROOTS:
        return "roots";
    case NETHER_SPROUTS:
        return "nether_sprouts";
    case NETHER_WART_1:
    case NETHER_WART_2:
    case NETHER_WART_3:
    case NETHER_WART_BLOCK:
    case WARPED_WART_BLOCK:
        return "netherwart";
    case BONE_BLOCK:
        return "bone_block";
    case SHROOMLIGHT:
        return "shroomlight";
    // Plants + misc materials
    case BAMBOO:
    case BAMBOO_IN_POT:
    case BAMBOO_SAPLING:
        return "bamboo";
    case CAVE_VINES:
    case CAVE_VINES_BODY_WITH_BERRIES:
    case CAVE_VINES_HEAD_WITH_BERRIES:
    case TWISTING_VINES:
    case VINE:
    case WEEPING_VINES:
        return "vine";
    case SWEET_BERRY_BUSH:
        return "sweet_berry_bush";
    case WATERLILY:
        return "waterlily";
    case CHAIN:
    case COPPER_CHAIN:
    case EXPOSED_COPPER_CHAIN:
    case OXIDIZED_COPPER_CHAIN:
    case WAXED_COPPER_CHAIN:
    case WAXED_EXPOSED_COPPER_CHAIN:
    case WAXED_OXIDIZED_COPPER_CHAIN:
    case WAXED_WEATHERED_COPPER_CHAIN:
    case WEATHERED_COPPER_CHAIN:
        return "chain";
    case COPPER_LANTERN:
    case EXPOSED_COPPER_LANTERN:
    case LANTERN:
    case OXIDIZED_COPPER_LANTERN:
    case SEALANTERN:
    case SOUL_LANTERN:
    case WAXED_COPPER_LANTERN:
    case WAXED_EXPOSED_COPPER_LANTERN:
    case WAXED_OXIDIZED_COPPER_LANTERN:
    case WAXED_WEATHERED_COPPER_LANTERN:
    case WEATHERED_COPPER_LANTERN:
        return "lantern";
    case HONEYCOMB_BLOCK:
    case HONEY_BLOCK:
        return "honey";
    case SCAFFOLDING:
        return "scaffold";
    case LADDER:
        return "ladder";
    default:
        return "stone";
    }
}

// Builds "<prefix>_<material>" in a small rotating buffer — safe because the
// caller (audio_play_sfx) only strcmps the name during the call.
static const char *block_pool( const char *prefix, const char *material ) {
    static char bufs[ 2 ][ 32 ];
    static int which = 0;
    char *buf = bufs[ which++ & 1 ];
    snprintf( buf, sizeof( bufs[ 0 ] ), "%s_%s", prefix, material );
    return buf;
}

const char *audio_block_dig_pool( int block_id ) {
    const char *mat = block_material( block_id );
    // The glass break pool is named "glass" (not "dig_glass") in the manifest,
    // and the pack has no dig/ladder — ladder digs sound like wood.
    if ( strcmp( mat, "glass" ) == 0 ) {
        return "glass";
    }
    if ( strcmp( mat, "ladder" ) == 0 ) {
        mat = "wood";
    }
    return block_pool( "dig", mat );
}

const char *audio_block_place_pool( int block_id ) {
    const char *mat = block_material( block_id );
    // The pack has no glass-place "tink" files — random/glass* is the break
    // shatter — so glass-type blocks place with the generic stone dig sound.
    return strcmp( mat, "glass" ) == 0 ? "dig_stone" : audio_block_dig_pool( block_id );
}

const char *audio_block_step_pool( int block_id ) {
    const char *mat = block_material( block_id );
    // No glass footstep files in the pack — glass steps sound like stone.
    if ( strcmp( mat, "glass" ) == 0 ) {
        return "step_stone";
    }
    // Materials with no step set in the pack fall back to the closest
    // existing pool — soft things step like grass, hard things like stone.
    if ( strcmp( mat, "fungus" ) == 0 || strcmp( mat, "sweet_berry_bush" ) == 0 || strcmp( mat, "waterlily" ) == 0 ) {
        return "step_grass";
    }
    if ( strcmp( mat, "ancient_debris" ) == 0 || strcmp( mat, "lantern" ) == 0 ) {
        return "step_stone";
    }
    return block_pool( "step", mat );
}

#if defined( REPGAME_AUDIO )

#include <atomic>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <time.h>
#include <unordered_map>
#include <vector>

#include "common/RepGame.hpp" // capture_mode
#include "common/RepGameSDL2.hpp" // SDL3 headers; SDL2 headers on WASM (its own backend below)
#include "common/Logging.hpp"
#include "common/constants_sim.hpp"
// Decls only — the impl lives in vendor/stb_vorbis.cpp. The NO_* defines
// must match it so declarations and definitions agree.
#define STB_VORBIS_HEADER_ONLY
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#define STB_VORBIS_NO_INTEGER_CONVERSION
#if defined( __GNUC__ ) || defined( __clang__ )
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wtautological-compare"
#endif
#include "common/vendor/stb_vorbis.hpp"
#if defined( __GNUC__ ) || defined( __clang__ )
#pragma GCC diagnostic pop
#endif
// Generated at build time into out/include (see tools/convert_sounds.sh gen):
// MK_BLOB decls per manifest entry + MUSIC_TRACKS[] / SFX_SOUNDS[] tables.
#include "sounds_manifest.hpp"

// Music is streamed: decoded float frames are pulled out of stb_vorbis on
// demand (the SDL3 audio thread via the music stream's get-callback; on WASM
// the device mix callback, which Emscripten runs on the main thread — see
// audio_mix_cb). One-shot SFX are fully decoded once; each play either binds
// a fresh stream to the device (SDL3 mixes all bound streams itself) or
// claims a voice slot the mix callback sums (WASM — SDL2 has no bindable
// device streams).
namespace {

SDL_AudioDeviceID audio_device = 0;
SDL_AudioSpec device_spec;
stb_vorbis *music_vorbis = nullptr;

bool audio_enabled = false;
bool music_enabled = true;
float music_gain = 1.0f;
float sfx_gain = 1.0f;

// Track scheduling: the audio thread sets music_want when it runs out of
// track; the game thread (audio_tick) picks the next index and hands it over
// through next_track. music_skip is the reverse direction: the game thread
// asks the audio thread to cut the in-flight track (dimension change).
std::atomic<int> next_track{ -1 };
std::atomic<bool> music_want{ false };
std::atomic<int> current_track{ -1 }; // audio thread writes, game thread reads
std::atomic<bool> music_skip{ false };
int last_track = -1;
int last_music_set = -1;
long gap_until_tick = 0;
long gap_min_ticks = 0;
long gap_span_ticks = 0;

struct SfxPcm {
    float *data = nullptr;
    int frames = 0;
    int channels = 0;
    int rate = 0;
    bool decoded = false;
};
std::vector<SfxPcm> sfx_cache;

// Tracked plays get a nonzero id the caller can cut early with
// audio_sfx_stop (long loop clips). Ids are monotonic, never reused —
// a handle that outlives its play goes stale and stops harmlessly.
uint64_t tracked_next_id = 1;

// Volume env reads live in env_config.hpp (env_music_volume/env_sfx_volume)
// — the pause-menu steppers and init share them.

#if defined( REPGAME_WASM )

// --- SDL2 (Emscripten) backend ------------------------------------------------
// Emscripten's audio driver runs the device callback on the browser main
// thread from a ScriptProcessorNode (ProvidesOwnCallbackThread — there is no
// audio thread, and SDL_LockAudio is a no-op), so the callback, audio_tick
// and audio_play_sfx all run sequentially on one thread. SDL2 also has no
// device-bound streams, so audio_mix_cb mixes music + SFX itself. Sound data
// is not embedded (MK_BLOB is empty on WASM): MUSIC_TRACKS/SFX_SOUNDS carry
// "sounds/<name>.ogg" paths into the WASMFS preload instead of blobs.

unsigned char *music_file_data = nullptr; // kept alive while music_vorbis reads it
SDL_AudioStream *music_cvt = nullptr;     // source -> device format converter

// Fixed voice slots: data points into sfx_cache (not owned); data == nullptr
// marks the slot free.
struct SfxVoice {
    const float *data = nullptr;
    int frames = 0;
    int pos = 0;
    float gain = 1.0f;
    uint64_t tracked_id = 0; // nonzero while a tracked play owns the voice
    bool stopping = false;   // audio_sfx_stop'd: fade out, then free
};
SfxVoice voices[ 32 ];

static unsigned char *file_read_all( const char *path, int *out_len ) {
    FILE *f = fopen( path, "rb" );
    if ( !f ) {
        return nullptr;
    }
    fseek( f, 0, SEEK_END );
    const long len = ftell( f );
    fseek( f, 0, SEEK_SET );
    unsigned char *buf = ( unsigned char * )malloc( len > 0 ? len : 1 );
    if ( fread( buf, 1, len, f ) != ( size_t )len ) {
        free( buf );
        fclose( f );
        return nullptr;
    }
    fclose( f );
    *out_len = ( int )len;
    return buf;
}

static void music_close_track( ) {
    if ( music_vorbis ) {
        stb_vorbis_close( music_vorbis );
        music_vorbis = nullptr;
    }
    free( music_file_data );
    music_file_data = nullptr;
    if ( music_cvt ) {
        SDL_FreeAudioStream( music_cvt );
        music_cvt = nullptr;
    }
    current_track.store( -1 );
    music_want.store( true );
}

// Open the next queued track file as the current vorbis stream.
static void music_open_track( int idx ) {
    const MusicTrackEntry *track = &MUSIC_TRACKS[ idx ];
    int len = 0;
    int err = 0;
    music_file_data = file_read_all( track->path, &len );
    music_vorbis = music_file_data ? stb_vorbis_open_memory( music_file_data, len, &err, NULL ) : nullptr;
    if ( !music_vorbis ) {
        pr_debug( "audio: vorbis open failed for '%s' (%s) err=%d", track->title, track->path, err );
        free( music_file_data );
        music_file_data = nullptr;
        music_want.store( true );
        return;
    }
    const stb_vorbis_info info = stb_vorbis_get_info( music_vorbis );
    music_cvt = SDL_NewAudioStream( AUDIO_F32, info.channels, info.sample_rate,
                                    device_spec.format, device_spec.channels, device_spec.freq );
    if ( !music_cvt ) {
        pr_debug( "audio: converter create failed for '%s' (%s)", track->title, SDL_GetError( ) );
        stb_vorbis_close( music_vorbis );
        music_vorbis = nullptr;
        free( music_file_data );
        music_file_data = nullptr;
        music_want.store( true );
        return;
    }
    last_track = idx;
    current_track.store( idx );
    pr_debug( "audio: now playing %s", track->title );
}

// Device callback (main thread on Emscripten): sum the music stream (vorbis
// decoded through the rate converter) and every active SFX voice into the
// output buffer.
static void SDLCALL audio_mix_cb( void *userdata, Uint8 *stream, int len ) {
    memset( stream, 0, len );
    float *out = ( float * )stream;
    const int floats_total = len / ( int )sizeof( float );

    static float src_buf[ 4096 ];
    static float mix_buf[ 4096 ];
    int filled = 0;
    while ( filled < floats_total ) {
        if ( music_skip.exchange( false ) ) {
            music_close_track( );
        }
        if ( !music_vorbis ) {
            const int idx = next_track.exchange( -1 );
            if ( idx < 0 ) {
                music_want.store( true );
                break;
            }
            music_open_track( idx );
            if ( !music_vorbis ) {
                break;
            }
        }
        if ( SDL_AudioStreamAvailable( music_cvt ) <= 0 ) {
            // Converter ran dry — push more vorbis frames into it.
            const stb_vorbis_info info = stb_vorbis_get_info( music_vorbis );
            int want_src = ( int )( sizeof( src_buf ) / sizeof( float ) );
            want_src -= want_src % info.channels;
            const int got = stb_vorbis_get_samples_float_interleaved( music_vorbis, info.channels, src_buf, want_src );
            if ( got > 0 ) {
                if ( SDL_AudioStreamPut( music_cvt, src_buf, got * info.channels * ( int )sizeof( float ) ) < 0 ) {
                    music_close_track( );
                    continue;
                }
            } else {
                SDL_AudioStreamFlush( music_cvt );
                if ( SDL_AudioStreamAvailable( music_cvt ) <= 0 ) {
                    // Track fully decoded and drained — move on.
                    music_close_track( );
                }
            }
            continue;
        }
        int want = floats_total - filled;
        const int avail = SDL_AudioStreamAvailable( music_cvt ) / ( int )sizeof( float );
        if ( want > avail ) {
            want = avail;
        }
        const int buf_cap = ( int )( sizeof( mix_buf ) / sizeof( float ) );
        if ( want > buf_cap ) {
            want = buf_cap;
        }
        const int got_bytes = SDL_AudioStreamGet( music_cvt, mix_buf, want * ( int )sizeof( float ) );
        if ( got_bytes <= 0 ) {
            break;
        }
        const int n = got_bytes / ( int )sizeof( float );
        for ( int i = 0; i < n; i++ ) {
            out[ filled + i ] += mix_buf[ i ] * music_gain;
        }
        filled += n;
    }

    const int frames_total = floats_total / device_spec.channels;
    for ( SfxVoice &v : voices ) {
        if ( !v.data ) {
            continue;
        }
        int n_frames = v.frames - v.pos;
        if ( n_frames > frames_total ) {
            n_frames = frames_total;
        }
        const float *src = v.data + v.pos * device_spec.channels;
        const int n = n_frames * device_spec.channels;
        const float g = sfx_gain * v.gain;
        for ( int i = 0; i < n; i++ ) {
            out[ i ] += src[ i ] * g;
        }
        v.pos += n_frames;
        if ( v.stopping ) {
            // ~80 ms of tail at the usual ~10 ms callback cadence.
            v.gain *= 0.7f;
            if ( v.gain < 0.01f ) {
                v.pos = v.frames;
            }
        }
        if ( v.pos >= v.frames ) {
            v.data = nullptr;
            v.tracked_id = 0;
            v.stopping = false;
        }
    }
}

// Decode a whole SFX file and convert it to the device format up front, so
// mixing in the callback is a plain sum.
static bool sfx_decode( int idx, SfxPcm *out ) {
    int len = 0;
    int err = 0;
    unsigned char *file_data = file_read_all( SFX_SOUNDS[ idx ].path, &len );
    stb_vorbis *v = file_data ? stb_vorbis_open_memory( file_data, len, &err, NULL ) : nullptr;
    if ( !v ) {
        pr_debug( "audio: vorbis open failed for sfx '%s' (%s) err=%d", SFX_SOUNDS[ idx ].base, SFX_SOUNDS[ idx ].path, err );
        free( file_data );
        return false;
    }
    const stb_vorbis_info info = stb_vorbis_get_info( v );
    const int total_frames = ( int )stb_vorbis_stream_length_in_samples( v );
    float *raw = ( float * )malloc( total_frames * info.channels * sizeof( float ) );
    const int got = stb_vorbis_get_samples_float_interleaved( v, info.channels, raw, total_frames * info.channels );
    stb_vorbis_close( v );
    free( file_data );
    if ( got <= 0 ) {
        free( raw );
        return false;
    }
    SDL_AudioStream *cvt = SDL_NewAudioStream( AUDIO_F32, info.channels, info.sample_rate,
                                             device_spec.format, device_spec.channels, device_spec.freq );
    if ( !cvt ) {
        pr_debug( "audio: converter create failed for sfx '%s' (%s)", SFX_SOUNDS[ idx ].base, SDL_GetError( ) );
        free( raw );
        return false;
    }
    SDL_AudioStreamPut( cvt, raw, got * info.channels * ( int )sizeof( float ) );
    SDL_AudioStreamFlush( cvt );
    free( raw );
    const int avail = SDL_AudioStreamAvailable( cvt );
    out->data = ( float * )malloc( avail > 0 ? avail : 1 );
    const int got_bytes = SDL_AudioStreamGet( cvt, out->data, avail );
    SDL_FreeAudioStream( cvt );
    if ( got_bytes <= 0 ) {
        free( out->data );
        out->data = nullptr;
        return false;
    }
    out->frames = got_bytes / ( int )sizeof( float ) / device_spec.channels;
    out->channels = device_spec.channels;
    out->rate = device_spec.freq;
    out->decoded = true;
    return out->frames > 0;
}

#else

SDL_AudioStream *music_stream = nullptr;

// A bound one-shot stream. `fade` runs 1→0 while `stopping`; the stream
// is released when the fade hits 0 or the clip drains naturally.
struct TrackedSfx {
    uint64_t id;
    SDL_AudioStream *s;
    float gain; // gain set at play time (sfx_gain * play gain)
    float fade;
    bool stopping;
};
std::vector<TrackedSfx> tracked_sfx;

// audio thread: open the next queued blob as the current vorbis stream.
static void music_open_track( int idx ) {
    const MusicTrackEntry *track = &MUSIC_TRACKS[ idx ];
    int err = 0;
    music_vorbis = stb_vorbis_open_memory( ( const unsigned char * )track->blob->source, track->blob->length, &err, NULL );
    if ( !music_vorbis ) {
        pr_debug( "audio: vorbis open failed for '%s' err=%d", track->title, err );
        music_want.store( true );
        return;
    }
    const stb_vorbis_info info = stb_vorbis_get_info( music_vorbis );
    const SDL_AudioSpec src = { SDL_AUDIO_F32, ( Uint8 )info.channels, ( int )info.sample_rate };
    SDL_SetAudioStreamFormat( music_stream, &src, &device_spec );
    last_track = idx;
    current_track.store( idx );
    pr_debug( "audio: now playing %s", track->title );
}

// audio thread: feed the music stream when the device drains it.
static void SDLCALL music_feed( void *userdata, SDL_AudioStream *stream, int additional_amount, int total_amount ) {
    static float buf[ 4096 * 2 ];
    int floats_wanted = additional_amount / ( int )sizeof( float );
    while ( floats_wanted > 0 ) {
        if ( music_skip.exchange( false ) && music_vorbis ) {
            stb_vorbis_close( music_vorbis );
            music_vorbis = nullptr;
            current_track.store( -1 );
        }
        if ( !music_vorbis ) {
            const int idx = next_track.exchange( -1 );
            if ( idx < 0 ) {
                music_want.store( true );
                break;
            }
            music_open_track( idx );
            if ( !music_vorbis ) {
                break;
            }
        }
        const stb_vorbis_info info = stb_vorbis_get_info( music_vorbis );
        int want = floats_wanted - ( floats_wanted % info.channels );
        if ( want <= 0 ) {
            break;
        }
        const int buf_floats = ( int )( sizeof( buf ) / sizeof( float ) );
        if ( want > buf_floats ) {
            want = buf_floats;
        }
        const int got = stb_vorbis_get_samples_float_interleaved( music_vorbis, info.channels, buf, want );
        if ( got <= 0 ) {
            stb_vorbis_close( music_vorbis );
            music_vorbis = nullptr;
            current_track.store( -1 );
            continue;
        }
        SDL_PutAudioStreamData( stream, buf, got * info.channels * ( int )sizeof( float ) );
        floats_wanted -= got * info.channels;
    }
}

// game thread: decode a whole SFX blob to float PCM (SFX are short).
static bool sfx_decode( int idx, SfxPcm *out ) {
    const BinaryBlob *blob = SFX_SOUNDS[ idx ].blob;
    int err = 0;
    stb_vorbis *v = stb_vorbis_open_memory( ( const unsigned char * )blob->source, blob->length, &err, NULL );
    if ( !v ) {
        pr_debug( "audio: vorbis open failed for sfx '%s' err=%d", SFX_SOUNDS[ idx ].base, err );
        return false;
    }
    const stb_vorbis_info info = stb_vorbis_get_info( v );
    const int total_frames = ( int )stb_vorbis_stream_length_in_samples( v );
    out->data = ( float * )malloc( total_frames * info.channels * sizeof( float ) );
    out->frames = stb_vorbis_get_samples_float_interleaved( v, info.channels, out->data, total_frames * info.channels );
    out->channels = info.channels;
    out->rate = info.sample_rate;
    out->decoded = true;
    stb_vorbis_close( v );
    return out->frames > 0;
}

#endif

// Picks a random pool variant and returns its decoded PCM, or nullptr
// when the pool is unknown or fails to decode.
static const SfxPcm *sfx_pool_pcm( const char *base_name ) {
    // Synthetic pools have no manifest variants: weather_wind is generated
    // on first use (audio_synth_wind) at the device format — valid for
    // both backends since they only read data/frames/channels/rate.
    if ( strcmp( base_name, "weather_wind" ) == 0 ) {
        static SfxPcm wind_pcm[ WIND_VARIANTS ];
        static int wind_generated = 0;
        // Generate every variant up front: the pick below may land on any.
        for ( ; wind_generated < WIND_VARIANTS; ) {
            SfxPcm &pcm = wind_pcm[ wind_generated ];
            pcm.frames = WIND_CLIP_SECONDS * device_spec.freq;
            pcm.channels = device_spec.channels;
            pcm.rate = device_spec.freq;
            pcm.data = ( float * )malloc( ( size_t )pcm.frames * ( size_t )pcm.channels * sizeof( float ) );
            audio_synth_wind( pcm.data, pcm.frames, pcm.channels, pcm.rate, 0xB17DF00Du + ( uint32_t )wind_generated );
            pcm.decoded = true;
            wind_generated++;
        }
        return &wind_pcm[ rand( ) % WIND_VARIANTS ];
    }
    int variants[ 32 ];
    int num_variants = 0;
    const int num_sfx = ( int )sfx_cache.size( );
    for ( int i = 0; i < num_sfx && num_variants < ( int )( sizeof( variants ) / sizeof( variants[ 0 ] ) ); i++ ) {
        if ( strcmp( SFX_SOUNDS[ i ].base, base_name ) == 0 ) {
            variants[ num_variants++ ] = i;
        }
    }
    if ( num_variants == 0 ) {
        pr_debug( "audio: no sfx variants for '%s'", base_name );
        return nullptr;
    }
    const int idx = variants[ rand( ) % num_variants ];
    SfxPcm &pcm = sfx_cache[ idx ];
    if ( !pcm.decoded && !sfx_decode( idx, &pcm ) ) {
        pr_debug( "audio: decode failed for sfx '%s'", SFX_SOUNDS[ idx ].base );
        return nullptr;
    }
    return &pcm;
}

} // namespace

void audio_init( ) {
    if ( !env_bool( "REPGAME_AUDIO", true ) || RepGame::capture_mode( ) ) {
        return;
    }
    srand( ( unsigned )time( NULL ) );
    if ( !env_bool( "REPGAME_MUSIC", true ) ) {
        music_enabled = false;
    }
    // Startup gains; RepGame::init re-applies the Input-owned values right
    // after this (a saved player.dat volume wins over the env default).
    music_gain = env_music_volume( );
    sfx_gain = env_sfx_volume( );
    // Seconds of silence between tracks, uniform in [gap/4, gap].
    // REPGAME_MUSIC_GAP=0 = continuous shuffle.
    const float gap_s = env_float( "REPGAME_MUSIC_GAP", 240.0f );
    gap_min_ticks = ( long )( gap_s * 0.25f * UPS_RATE );
    gap_span_ticks = ( long )( gap_s * 0.75f * UPS_RATE ) + 1;

#if defined( REPGAME_WASM )
    // Emscripten's SDL2 backend forces the device rate to the AudioContext
    // sample rate and only supports AUDIO_F32; want.samples sizes the
    // ScriptProcessorNode buffer. The context starts suspended — SDL2
    // resumes it automatically once the user has interacted with the page.
    SDL_AudioSpec want;
    SDL_zero( want );
    want.freq = 48000;
    want.format = AUDIO_F32;
    want.channels = 2;
    want.samples = 512;
    want.callback = audio_mix_cb;
    audio_device = SDL_OpenAudioDevice( NULL, 0, &want, &device_spec, 0 );
    if ( !audio_device ) {
        pr_debug( "audio: no playback device (%s), running silent", SDL_GetError( ) );
        return;
    }

    const int num_sfx = ( int )( sizeof( SFX_SOUNDS ) / sizeof( SFX_SOUNDS[ 0 ] ) ) - 1; // NULL terminator row
    sfx_cache.resize( num_sfx > 0 ? num_sfx : 0 );

    audio_enabled = true;
    music_want.store( true );
    SDL_PauseAudioDevice( audio_device, 0 );
    pr_debug( "audio: device %dHz %dch, %d music tracks, %d sfx", device_spec.freq, device_spec.channels,
              ( int )( sizeof( MUSIC_TRACKS ) / sizeof( MUSIC_TRACKS[ 0 ] ) ) - 1, num_sfx );
#else
    // Open the device directly, NOT via SDL_OpenAudioDeviceStream — a device
    // opened by that call refuses any further stream bindings, so the
    // one-shot SFX streams could never be bound and were always silent.
    // A small device buffer keeps SFX latency low (driver default can be
    // ~100ms on PipeWire/PulseAudio, which is audible on water splashes).
    SDL_SetHint( SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "512" );
    const SDL_AudioSpec want = { SDL_AUDIO_F32, 2, 48000 };
    audio_device = SDL_OpenAudioDevice( SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &want );
    if ( !audio_device ) {
        pr_debug( "audio: no playback device (%s), running silent", SDL_GetError( ) );
        return;
    }
    SDL_GetAudioDeviceFormat( audio_device, &device_spec, NULL );
    music_stream = SDL_CreateAudioStream( &want, &device_spec );
    if ( !music_stream ) {
        pr_debug( "audio: stream create failed (%s), running silent", SDL_GetError( ) );
        SDL_CloseAudioDevice( audio_device );
        audio_device = 0;
        return;
    }
    SDL_SetAudioStreamGetCallback( music_stream, music_feed, NULL );
    if ( !SDL_BindAudioStream( audio_device, music_stream ) ) {
        pr_debug( "audio: music bind failed (%s), running silent", SDL_GetError( ) );
        SDL_DestroyAudioStream( music_stream );
        music_stream = nullptr;
        SDL_CloseAudioDevice( audio_device );
        audio_device = 0;
        return;
    }
    SDL_SetAudioStreamGain( music_stream, music_gain );

    const int num_sfx = ( int )( sizeof( SFX_SOUNDS ) / sizeof( SFX_SOUNDS[ 0 ] ) ) - 1; // NULL terminator row
    sfx_cache.resize( num_sfx > 0 ? num_sfx : 0 );

    audio_enabled = true;
    music_want.store( true );
    SDL_ResumeAudioDevice( audio_device );
    pr_debug( "audio: device %dHz %dch, %d music tracks, %d sfx", device_spec.freq, device_spec.channels,
              ( int )( sizeof( MUSIC_TRACKS ) / sizeof( MUSIC_TRACKS[ 0 ] ) ) - 1, num_sfx );
#endif
}

void audio_tick( long tick_number, const int music_set, const bool in_cave ) {
    if ( !audio_enabled ) {
        return;
    }
    const int num_music = ( int )( sizeof( MUSIC_TRACKS ) / sizeof( MUSIC_TRACKS[ 0 ] ) ) - 1;
    // Tracks eligible in this dimension's music set (nether rotates its own
    // list).
    int set_tracks[ 32 ];
    int num_set = 0;
    for ( int i = 0; i < num_music && num_set < 32; i++ ) {
        if ( MUSIC_TRACKS[ i ].set == music_set ) {
            set_tracks[ num_set++ ] = i;
        }
    }
    // Old-set music never survives a dimension change: drop a queued pick
    // the audio thread hasn't taken yet and ask it (music_skip) to cut the
    // in-flight track. Polled every tick — the audio thread may have claimed
    // an old-set next_track in the same instant the set flipped.
    int queued = next_track.load( );
    if ( queued >= 0 && MUSIC_TRACKS[ queued ].set != music_set &&
         next_track.compare_exchange_strong( queued, -1 ) ) {
        music_want.store( true );
    }
    const int cur = current_track.load( );
    if ( cur >= 0 && MUSIC_TRACKS[ cur ].set != music_set ) {
        music_skip.store( true );
    }
    // On the change edge, shorten the inter-track gap so the new set starts
    // promptly — unless the new set is already the one playing/queued.
    if ( music_set != last_music_set ) {
        const bool new_set_coming =
            ( cur >= 0 && MUSIC_TRACKS[ cur ].set == music_set ) ||
            ( queued >= 0 && MUSIC_TRACKS[ queued ].set == music_set );
        last_music_set = music_set;
        const long soon = tick_number + 2 * UPS_RATE;
        if ( !new_set_coming && ( gap_until_tick == 0 || gap_until_tick > soon ) ) {
            gap_until_tick = soon;
        }
    }
    if ( music_enabled && num_set > 0 && music_want.load( ) && next_track.load( ) < 0 ) {
        if ( gap_until_tick == 0 ) {
            // The first track starts after a few seconds (world still loading);
            // later tracks wait out the full random gap.
            const long delay = last_track < 0 ? 3 * UPS_RATE
                                              : gap_min_ticks + ( gap_span_ticks > 0 ? rand( ) % gap_span_ticks : 0 );
            gap_until_tick = tick_number + delay;
        }
        if ( tick_number >= gap_until_tick ) {
            int idx = set_tracks[ rand( ) % num_set ];
            if ( num_set > 1 && idx == last_track ) {
                idx = set_tracks[ ( rand( ) % ( num_set - 1 ) + 1 ) % num_set ];
            }
            gap_until_tick = 0;
            music_want.store( false );
            next_track.store( idx );
        }
    }
    // Nether ambience: sparse mood/addition one-shots while the player is in
    // the nether set. They're mood sounds (no source position) so plain
    // pools played on a slow random timer is the whole feature.
    static long nether_mood_at = 0;
    static long nether_addition_at = 0;
    if ( music_set == DIM_MUSIC_NETHER ) {
        if ( nether_mood_at == 0 ) {
            nether_mood_at = tick_number + 5 * UPS_RATE;
        }
        if ( tick_number >= nether_mood_at ) {
            audio_play_sfx_gain( "nether_mood", 0.8f );
            nether_mood_at = tick_number + ( 30 + rand( ) % 45 ) * UPS_RATE;
        }
        if ( nether_addition_at == 0 ) {
            nether_addition_at = tick_number + 3 * UPS_RATE;
        }
        if ( tick_number >= nether_addition_at ) {
            audio_play_sfx( "nether_addition" );
            nether_addition_at = tick_number + ( 6 + rand( ) % 14 ) * UPS_RATE;
        }
    } else {
        nether_mood_at = 0;
        nether_addition_at = 0;
    }
    // Cave ambience: the same mood trick, keyed off the caller's skylight
    // probe — sky 0 at the head cell means fully enclosed (deep cave or
    // unlit interior). Overworld only: the nether band always reads sky 0
    // and has its own mood pool. The timer resets when the player steps
    // back into the open, so each entry starts with a short delay rather
    // than a leftover deadline.
    static long cave_mood_at = 0;
    if ( in_cave && music_set == DIM_MUSIC_OVERWORLD ) {
        if ( cave_mood_at == 0 ) {
            cave_mood_at = tick_number + 10 * UPS_RATE;
        }
        if ( tick_number >= cave_mood_at ) {
            audio_play_sfx( "cave" );
            cave_mood_at = tick_number + ( 60 + rand( ) % 60 ) * UPS_RATE;
        }
    } else {
        cave_mood_at = 0;
    }
#if !defined( REPGAME_WASM )
    // Reap finished plays: once a flushed stream has no queued input and
    // no converted output left, the device already consumed every sample.
    // Stopped plays fade their gain to 0 first — a hard unbind clicks.
    // (WASM voices free themselves in the mix callback — nothing to reap.)
    for ( size_t i = 0; i < tracked_sfx.size( ); ) {
        TrackedSfx &t = tracked_sfx[ i ];
        bool dead = false;
        if ( t.stopping ) {
            t.fade -= 0.15f; // ~50 ms at UPS_RATE
            if ( t.fade <= 0.0f ) {
                dead = true;
            } else {
                SDL_SetAudioStreamGain( t.s, t.gain * t.fade );
            }
        } else if ( SDL_GetAudioStreamQueued( t.s ) == 0 && SDL_GetAudioStreamAvailable( t.s ) == 0 ) {
            dead = true;
        }
        if ( dead ) {
            SDL_UnbindAudioStream( t.s );
            SDL_DestroyAudioStream( t.s );
            tracked_sfx[ i ] = tracked_sfx.back( );
            tracked_sfx.pop_back( );
        } else {
            i++;
        }
    }
#endif
}

void audio_play_sfx( const char *base_name ) {
    audio_play_sfx_handle( base_name, 1.0f );
}

void audio_play_sfx_gain( const char *base_name, float gain, float pitch_jitter ) {
    audio_play_sfx_handle( base_name, gain, pitch_jitter );
}

uint64_t audio_play_sfx_handle( const char *base_name, float gain, float pitch_jitter ) {
    // Below AUDIO_SFX_MIN_GAIN a play is inaudible anyway (silenced distant
    // plays past the audio_distance_gain cutoff land here too) — don't burn
    // a stream/voice on it.
    if ( !audio_enabled || gain < AUDIO_SFX_MIN_GAIN ) {
        return 0;
    }
    // Same-pool retrigger throttle: a pool restarting within
    // AUDIO_SFX_RETRIGGER_MS at no louder gain is a burst artifact (a crowd
    // of mobs stepping on the same tick), not a new sound. The entry is
    // only stamped when a play actually starts (below).
    static std::unordered_map<std::string, std::pair<uint64_t, float>> sfx_last_start;
    const uint64_t now_ms = ( uint64_t )SDL_GetTicks( );
    const auto last = sfx_last_start.find( base_name );
    if ( last != sfx_last_start.end( ) &&
         audio_sfx_throttled( last->second.first, last->second.second, now_ms, gain, AUDIO_SFX_RETRIGGER_MS ) ) {
        return 0;
    }
#if defined( REPGAME_WASM )
    // Voice budget: past AUDIO_SFX_MAX_ACTIVE non-fading plays, either drop
    // the new play (it's no louder than the quietest) or fade-stop the
    // quietest voice — the mix callback finishes the fade and frees it.
    {
        float active_gains[ 32 ];
        int active_idx[ 32 ];
        int n_active = 0;
        for ( int i = 0; i < ( int )( sizeof( voices ) / sizeof( voices[ 0 ] ) ); i++ ) {
            if ( voices[ i ].data && !voices[ i ].stopping ) {
                active_gains[ n_active ] = voices[ i ].gain;
                active_idx[ n_active ] = i;
                n_active++;
            }
        }
        const int victim = audio_sfx_pick_victim( active_gains, n_active, gain, AUDIO_SFX_MAX_ACTIVE );
        if ( victim == -2 ) {
            return 0;
        }
        if ( victim >= 0 ) {
            voices[ active_idx[ victim ] ].stopping = true;
        }
    }
#else
    // Same budget on the bound streams: the audio_tick reap loop fades a
    // stopping stream out over ~50 ms, then unbinds it.
    {
        float active_gains[ 64 ];
        int active_idx[ 64 ];
        int n_active = 0;
        for ( size_t i = 0; i < tracked_sfx.size( ) && n_active < ( int )( sizeof( active_idx ) / sizeof( active_idx[ 0 ] ) ); i++ ) {
            if ( !tracked_sfx[ i ].stopping ) {
                active_gains[ n_active ] = tracked_sfx[ i ].gain;
                active_idx[ n_active ] = ( int )i;
                n_active++;
            }
        }
        const int victim = audio_sfx_pick_victim( active_gains, n_active, sfx_gain * gain, AUDIO_SFX_MAX_ACTIVE );
        if ( victim == -2 ) {
            return 0;
        }
        if ( victim >= 0 ) {
            tracked_sfx[ active_idx[ victim ] ].stopping = true;
        }
    }
#endif
    const SfxPcm *pcm = sfx_pool_pcm( base_name );
    if ( pcm == nullptr ) {
        return 0;
    }
#if defined( REPGAME_WASM )
    // pitch_jitter is ignored on WASM — voices play the source-rate PCM
    // directly and the mix callback does no resampling.
    ( void )pitch_jitter;
    // Claim a free voice slot; the mix callback plays the (already
    // device-format) PCM. Voices point into the cache — no copy.
    for ( SfxVoice &v : voices ) {
        if ( !v.data ) {
            const uint64_t id = tracked_next_id++;
            v.data = pcm->data;
            v.frames = pcm->frames;
            v.pos = 0;
            v.gain = gain;
            v.tracked_id = id;
            v.stopping = false;
            sfx_last_start[ base_name ] = { now_ms, gain };
            return id;
        }
    }
    pr_debug( "audio: no free voice for sfx '%s'", base_name );
    return 0;
#else
    const SDL_AudioSpec src = { SDL_AUDIO_F32, ( Uint8 )pcm->channels, pcm->rate };
    SDL_AudioStream *s = SDL_CreateAudioStream( &src, &device_spec );
    if ( !s ) {
        pr_debug( "audio: stream create failed: %s", SDL_GetError( ) );
        return 0;
    }
    if ( pitch_jitter > 0.0f ) {
        // Uniform j in [-jitter, jitter] — same rand() source as the
        // variant pick in sfx_pool_pcm (never the MobManager sim rng).
        const float j = pitch_jitter * ( 2.0f * ( float )rand( ) / ( float )RAND_MAX - 1.0f );
        SDL_SetAudioStreamFrequencyRatio( s, 1.0f + j );
    }
    const float full_gain = sfx_gain * gain;
    SDL_SetAudioStreamGain( s, full_gain );
    if ( !SDL_PutAudioStreamData( s, pcm->data, pcm->frames * pcm->channels * ( int )sizeof( float ) ) ) {
        pr_debug( "audio: put failed for sfx '%s': %s", base_name, SDL_GetError( ) );
        SDL_DestroyAudioStream( s );
        return 0;
    }
    SDL_FlushAudioStream( s );
    if ( !SDL_BindAudioStream( audio_device, s ) ) {
        pr_debug( "audio: bind failed for sfx '%s': %s", base_name, SDL_GetError( ) );
        SDL_DestroyAudioStream( s );
        return 0;
    }
    const uint64_t id = tracked_next_id++;
    tracked_sfx.push_back( TrackedSfx{ id, s, full_gain, 1.0f, false } );
    sfx_last_start[ base_name ] = { now_ms, gain };
    return id;
#endif
}

void audio_sfx_stop( const uint64_t handle ) {
    if ( handle == 0 ) {
        return;
    }
#if defined( REPGAME_WASM )
    for ( SfxVoice &v : voices ) {
        if ( v.tracked_id == handle ) {
            v.stopping = true;
        }
    }
#else
    for ( TrackedSfx &t : tracked_sfx ) {
        if ( t.id == handle ) {
            t.stopping = true;
        }
    }
#endif
}

bool audio_sfx_playing( const uint64_t handle ) {
    if ( handle == 0 ) {
        return false;
    }
#if defined( REPGAME_WASM )
    for ( const SfxVoice &v : voices ) {
        if ( v.tracked_id == handle ) {
            return v.data != nullptr && !v.stopping;
        }
    }
    return false;
#else
    for ( const TrackedSfx &t : tracked_sfx ) {
        if ( t.id == handle ) {
            return !t.stopping;
        }
    }
    return false;
#endif
}

void audio_set_music_gain( float gain ) {
    music_gain = gain;
#if !defined( REPGAME_WASM )
    if ( music_stream ) {
        SDL_SetAudioStreamGain( music_stream, gain );
    }
#endif
}

void audio_set_sfx_gain( float gain ) {
    sfx_gain = gain;
}

const char *audio_current_track_title( ) {
    const int idx = current_track.load( );
    return idx < 0 ? nullptr : MUSIC_TRACKS[ idx ].title;
}

void audio_cleanup( ) {
#if defined( REPGAME_WASM )
    if ( audio_device ) {
        SDL_CloseAudioDevice( audio_device ); // stops the mix callback first
        audio_device = 0;
    }
    music_close_track( );
    for ( SfxVoice &v : voices ) {
        v.data = nullptr;
        v.tracked_id = 0;
    }
#else
    for ( TrackedSfx &t : tracked_sfx ) {
        SDL_UnbindAudioStream( t.s );
        SDL_DestroyAudioStream( t.s );
    }
    tracked_sfx.clear( );
    if ( music_stream ) {
        SDL_UnbindAudioStream( music_stream );
        SDL_DestroyAudioStream( music_stream );
        music_stream = nullptr;
    }
    if ( audio_device ) {
        SDL_CloseAudioDevice( audio_device );
        audio_device = 0;
    }
#endif
    for ( SfxPcm &pcm : sfx_cache ) {
        free( pcm.data );
    }
    sfx_cache.clear( );
    current_track.store( -1 );
    music_skip.store( false );
    last_music_set = -1;
    audio_enabled = false;
}

#endif
