#include "common/harness/script.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <strings.h>

#include "common/RepGame.hpp"
#include "common/block_definitions.hpp"
#include "common/chat.hpp"
#include "common/chunk_loader.hpp"
#include "common/game/game_state.hpp"
#include "common/game/game_internal.hpp"
#include "common/harness/debug_commands.hpp"
#include "common/harness/results.hpp"
#include "common/harness/run_policy.hpp"
#include "common/item.hpp"
#include "common/portal.hpp"
#include "common/sign.hpp"
#include "common/Logging.hpp"
#include "common/mobs.hpp"
#include "common/constants_sim.hpp"

// --- Script state -------------------------------------------------------------
// Lines keep their 1-based source number so asserts/errors cite the file.
static std::vector<std::string> g_lines;
static std::vector<int> g_lineno;
static size_t g_pc = 0;
static bool g_loaded = false;
static bool g_done = false;

// Blocking-command state for the current line.
static long g_wait_until = -1;
static long g_idle_started = -1;
static int g_idle_streak = 0;
static long g_idle_streak_req = 20;
static long g_idle_timeout = 6000;
static bool g_shot_requested = false;
static long g_shot_started = -1;
// A `screenshot` whose frame never draws fails after this many ticks
// instead of hanging the script (same budget as REPGAME_CAPTURE_TIMEOUT).
static constexpr long SHOT_TIMEOUT_TICKS = 30 * UPS_RATE;
// First malformed numeric arg on the current line; tick() fails the line.
static std::string g_bad_arg;

std::vector<std::string> script::tokenize( const std::string &line ) {
    std::vector<std::string> out;
    size_t i = 0;
    while ( i < line.size( ) ) {
        while ( i < line.size() && isspace( line[ i ] ) ) {
            i++;
        }
        size_t start = i;
        while ( i < line.size() && !isspace( line[ i ] ) ) {
            i++;
        }
        if ( i > start ) {
            out.push_back( line.substr( start, i - start ) );
        }
    }
    return out;
}

bool script::eval_cmp( const char *op, const double actual, const double expected ) {
    if ( strcmp( op, "==" ) == 0 ) {
        return actual == expected;
    }
    if ( strcmp( op, "!=" ) == 0 ) {
        return actual != expected;
    }
    if ( strcmp( op, "<" ) == 0 ) {
        return actual < expected;
    }
    if ( strcmp( op, "<=" ) == 0 ) {
        return actual <= expected;
    }
    if ( strcmp( op, ">" ) == 0 ) {
        return actual > expected;
    }
    if ( strcmp( op, ">=" ) == 0 ) {
        return actual >= expected;
    }
    return false;
}

bool script::parse_long( const std::string &tok, long *out ) {
    if ( tok.empty( ) || isspace( static_cast<unsigned char>( tok[ 0 ] ) ) ) {
        return false;
    }
    char *end = nullptr;
    errno = 0;
    const long v = strtol( tok.c_str( ), &end, 10 );
    if ( errno == ERANGE || end != tok.c_str( ) + tok.size( ) ) {
        return false;
    }
    *out = v;
    return true;
}

bool script::parse_double( const std::string &tok, double *out ) {
    if ( tok.empty( ) || isspace( static_cast<unsigned char>( tok[ 0 ] ) ) ) {
        return false;
    }
    char *end = nullptr;
    errno = 0;
    const double v = strtod( tok.c_str( ), &end );
    if ( errno == ERANGE || end != tok.c_str( ) + tok.size( ) || !std::isfinite( v ) ) {
        return false;
    }
    *out = v;
    return true;
}

static void load_script( const RepGameState &state, const char *path ) {
    g_loaded = true;
    std::ifstream f( path );
    if ( !f ) {
        pr_debug( "REPGAME_SCRIPT: cannot open %s", path );
        results::assert_( state, 0, "script", false, "readable file", path );
        g_done = true;
        return;
    }
    std::string raw;
    int lineno = 0;
    while ( std::getline( f, raw ) ) {
        lineno++;
        const size_t end = raw.find_first_of( "\r\n" );
        const size_t start = raw.find_first_not_of( " \t\v\f" );
        // # comments and #! header lines (the Python side reads those).
        if ( start == std::string::npos || start >= end || raw[ start ] == '#' ) {
            continue;
        }
        g_lines.push_back( raw.substr( start, end == std::string::npos ? std::string::npos : end - start ) );
        g_lineno.push_back( lineno );
    }
}

// Event + failed assert for unknown commands / bad args so scripts fail loud.
static void cmd_error( const RepGameState &state, const int line, const char *text ) {
    results::event( state.tick_number, "cmd_error", "\"line\":%d,\"text\":\"%s\"", line, results::json_escape( text ).c_str( ) );
    results::assert_( state, line, text, false, "valid command", text );
}

// Screenshot names become file names: keep them to [A-Za-z0-9_-].
static bool valid_shot_name( const std::string &name ) {
    return !name.empty( ) && std::all_of( name.begin( ), name.end( ), []( const char c ) {
        return isalnum( static_cast<unsigned char>( c ) ) || c == '_' || c == '-';
    } );
}

// Current line number for asserts/events.
static int cur_line( ) {
    return g_pc < g_lineno.size( ) ? g_lineno[ g_pc ] : -1;
}

// true = the current line is still blocked and resumes next tick.
static bool blocked_wait( const RepGameState &state, const long ticks ) {
    if ( g_wait_until < 0 ) {
        g_wait_until = state.tick_number + ticks;
    }
    return state.tick_number < g_wait_until;
}

static bool blocked_wait_idle( const RepGameState &state, const ChunkLoader &loader, const long streak_req, const long timeout ) {
    if ( g_idle_started < 0 ) {
        g_idle_started = state.tick_number;
        g_idle_streak = 0;
        g_idle_streak_req = streak_req > 0 ? streak_req : 20;
        g_idle_timeout = timeout > 0 ? timeout : 6000;
    }
    const bool idle = dbgcmd::loader_idle( loader );
    g_idle_streak = idle ? g_idle_streak + 1 : 0;
    if ( g_idle_streak >= g_idle_streak_req ) {
        return false;
    }
    if ( state.tick_number - g_idle_started >= g_idle_timeout ) {
        results::event( state.tick_number, "wait_timeout", "\"line\":%d", cur_line( ) );
        results::assert_( state, cur_line( ), "wait_idle", false, "idle within timeout", "still busy" );
        return false;
    }
    return true;
}

static void clear_block_state( ) {
    g_shot_requested = false;
    g_shot_started = -1;
    g_wait_until = -1;
    g_idle_started = -1;
    g_idle_streak = 0;
}

static void script_done( RepGameState &state ) {
    if ( g_done ) {
        return;
    }
    g_done = true;
    results::note_exit_reason( "script_done" );
    run_policy( ).script.pin_camera = false;
    if ( !run_policy( ).script.keep ) {
        state.input.exitGame = true;
    }
}

// Returns true when the line blocked (retry next tick), false when consumed.
static bool exec_line( RepGameState &state, ChunkLoader &loader, const std::vector<std::string> &argv ) {
    const char *cmd = argv[ 0 ].c_str( );
    const size_t argc = argv.size( );
    const int line = cur_line( );
    std::string err;

    // Numeric args must be whole numeric tokens; a malformed one records
    // g_bad_arg (the command sees 0) and tick() fails the line.
    auto bad_arg = [&]( int i ) {
        if ( g_bad_arg.empty( ) ) {
            g_bad_arg = std::string( cmd ) + ": arg " + std::to_string( i ) + " '" + argv[ i ] + "' is not a valid number";
        }
    };
    auto larg = [&]( int i ) {
        long v = 0;
        if ( !script::parse_long( argv[ i ], &v ) ) {
            bad_arg( i );
        }
        return v;
    };
    auto ivec_arg = [&]( int i ) {
        const long v = larg( i );
        if ( v < INT_MIN || v > INT_MAX ) {
            bad_arg( i );
            return 0;
        }
        return static_cast<int>( v );
    };
    auto farg = [&]( int i ) {
        double v = 0;
        if ( !script::parse_double( argv[ i ], &v ) ) {
            bad_arg( i );
        }
        return v;
    };

    if ( strcmp( cmd, "wait" ) == 0 && argc == 2 ) {
        return blocked_wait( state, larg( 1 ) );
    }
    if ( strcmp( cmd, "wait_idle" ) == 0 && argc <= 3 ) {
        const long streak = argc >= 2 ? larg( 1 ) : 20;
        const long timeout = argc >= 3 ? larg( 2 ) : 6000;
        return blocked_wait_idle( state, loader, streak, timeout );
    }
    if ( strcmp( cmd, "camera" ) == 0 && ( argc == 6 || argc == 2 ) ) {
        if ( argc == 2 && strcmp( argv[ 1 ].c_str( ), "release" ) == 0 ) {
            run_policy( ).script.pin_camera = false;
        } else if ( argc == 2 ) {
            // `camera first|back|front` — the third-person camera mode.
            std::string err;
            if ( !dbgcmd::camera( state, argv[ 1 ].c_str( ), &err ) ) {
                cmd_error( state, line, err.c_str( ) );
            }
        } else {
            ScriptState &sc = run_policy( ).script;
            sc.pin_camera = true;
            sc.cam_x = farg( 1 );
            sc.cam_y = farg( 2 );
            sc.cam_z = farg( 3 );
            sc.cam_yaw = static_cast<float>( farg( 4 ) );
            sc.cam_pitch = static_cast<float>( farg( 5 ) );
        }
        return false;
    }
    if ( strcmp( cmd, "release" ) == 0 && argc == 1 ) {
        run_policy( ).script.pin_camera = false;
        return false;
    }
    if ( strcmp( cmd, "screenshot" ) == 0 && argc == 2 ) {
        if ( !valid_shot_name( argv[ 1 ] ) ) {
            cmd_error( state, line, "screenshot: name must be [A-Za-z0-9_-]+" );
            return false;
        }
        if ( !g_shot_requested ) {
            g_shot_requested = true;
            g_shot_started = state.tick_number;
            run_policy( ).script.shot_name = argv[ 1 ];
            run_policy( ).script.shot_pending = true;
        }
        if ( run_policy( ).script.shot_pending && state.tick_number - g_shot_started >= SHOT_TIMEOUT_TICKS ) {
            run_policy( ).script.shot_pending = false;
            results::event( state.tick_number, "wait_timeout", "\"line\":%d,\"cmd\":\"screenshot\"", line );
            results::assert_( state, line, "screenshot", false, "frame drawn within timeout", "no frame drawn" );
            return false;
        }
        return run_policy( ).script.shot_pending; // cleared in draw_frame
    }
    if ( strcmp( cmd, "quality" ) == 0 && argc == 2 ) {
        const char *t = argv[ 1 ].c_str( );
        int q = -1;
        if ( strcasecmp( t, "low" ) == 0 || strcmp( t, "0" ) == 0 ) {
            q = LOW;
        } else if ( strcasecmp( t, "medium" ) == 0 || strcmp( t, "1" ) == 0 ) {
            q = MEDIUM;
        } else if ( strcasecmp( t, "high" ) == 0 || strcmp( t, "2" ) == 0 ) {
            q = HIGH;
        } else if ( strcasecmp( t, "x_high" ) == 0 || strcasecmp( t, "xhigh" ) == 0 || strcmp( t, "3" ) == 0 ) {
            q = X_HIGH;
        }
        if ( q < 0 ) {
            cmd_error( state, line, "quality: want low|medium|high|x_high" );
        } else {
            state.input.worldDrawQuality = static_cast<WorldDrawQuality>( q );
        }
        return false;
    }
    if ( strcmp( cmd, "flags" ) == 0 && argc == 2 ) {
        state.world.set_chunk_debug_flags( ivec_arg( 1 ) );
        return false;
    }
    if ( strcmp( cmd, "rd" ) == 0 && argc == 2 ) {
        state.input.render_distance = ivec_arg( 1 );
        return false;
    }
    if ( strcmp( cmd, "time" ) == 0 && argc == 2 ) {
        dbgcmd::set_time( state, larg( 1 ) );
        return false;
    }
    if ( strcmp( cmd, "weather" ) == 0 && ( argc == 2 || argc == 3 ) ) {
        if ( !dbgcmd::set_weather( state, argv[ 1 ].c_str( ), argc == 3 ? argv[ 2 ].c_str( ) : nullptr, &err ) ) {
            cmd_error( state, line, err.c_str( ) );
        }
        return false;
    }
    if ( strcmp( cmd, "mode" ) == 0 && argc == 2 ) {
        if ( !dbgcmd::mode( state, argv[ 1 ].c_str( ), nullptr, &err ) ) {
            cmd_error( state, line, err.c_str( ) );
        }
        return false;
    }
    if ( strcmp( cmd, "peaceful" ) == 0 && argc == 2 ) {
        if ( !dbgcmd::peaceful( state, argv[ 1 ].c_str( ), &err ) ) {
            cmd_error( state, line, err.c_str( ) );
        }
        return false;
    }
    if ( strcmp( cmd, "fly" ) == 0 && argc == 2 ) {
        if ( !dbgcmd::fly( state, argv[ 1 ].c_str( ), &err ) ) {
            cmd_error( state, line, err.c_str( ) );
        }
        return false;
    }
    if ( strcmp( cmd, "swing" ) == 0 && argc == 2 ) {
        if ( !dbgcmd::swing( state, argv[ 1 ].c_str( ), &err ) ) {
            cmd_error( state, line, err.c_str( ) );
        }
        return false;
    }
    if ( strcmp( cmd, "setblock" ) == 0 && ( argc == 5 || argc == 6 ) ) {
        const unsigned char rotation = argc == 6 ? static_cast<unsigned char>( ivec_arg( 5 ) ) : 0;
        if ( !dbgcmd::setblock( state, glm::ivec3( ivec_arg( 1 ), ivec_arg( 2 ), ivec_arg( 3 ) ), argv[ 4 ].c_str( ), &err, rotation ) ) {
            cmd_error( state, line, err.c_str( ) );
        }
        return false;
    }
    if ( strcmp( cmd, "fill" ) == 0 && argc == 8 ) {
        if ( !dbgcmd::fill( state, glm::ivec3( ivec_arg( 1 ), ivec_arg( 2 ), ivec_arg( 3 ) ),
                            glm::ivec3( ivec_arg( 4 ), ivec_arg( 5 ), ivec_arg( 6 ) ), argv[ 7 ].c_str( ), &err ) ) {
            cmd_error( state, line, err.c_str( ) );
        }
        return false;
    }
    // ignite x y z — light the obsidian frame containing the cell (the real
    // portal_ignite path: validates the ring and fills it with PORTAL).
    if ( strcmp( cmd, "ignite" ) == 0 && argc == 4 ) {
        if ( !portal_ignite( state, glm::ivec3( ivec_arg( 1 ), ivec_arg( 2 ), ivec_arg( 3 ) ) ) ) {
            cmd_error( state, line, "ignite: no complete obsidian frame here" );
        }
        return false;
    }
    // eye x y z — seat an eye of ender into the END_PORTAL_FRAME at the
    // cell and run the ring-completion check (the end_portal_insert_eye +
    // end_portal_complete_ring pair the right-click path drives).
    if ( strcmp( cmd, "eye" ) == 0 && argc == 4 ) {
        const glm::ivec3 pos( ivec_arg( 1 ), ivec_arg( 2 ), ivec_arg( 3 ) );
        if ( !end_portal_insert_eye( state, pos ) ) {
            cmd_error( state, line, "eye: no eyeless end portal frame here" );
        }
        end_portal_complete_ring( state, pos );
        return false;
    }
    if ( strcmp( cmd, "goto" ) == 0 && argc == 4 ) {
        dbgcmd::goto_( state, glm::dvec3( farg( 1 ), farg( 2 ), farg( 3 ) ) );
        return false;
    }
    if ( strcmp( cmd, "drop" ) == 0 && ( argc == 6 || argc == 9 ) ) {
        const glm::dvec3 pos( farg( 3 ), farg( 4 ), farg( 5 ) );
        const glm::dvec3 vel = argc == 9 ? glm::dvec3( farg( 6 ), farg( 7 ), farg( 8 ) ) : glm::dvec3( 0.0 );
        if ( !dbgcmd::drop( state, argv[ 1 ].c_str( ), ivec_arg( 2 ), pos, vel, &err ) ) {
            cmd_error( state, line, err.c_str( ) );
        }
        return false;
    }
    if ( strcmp( cmd, "give" ) == 0 && ( argc == 2 || argc == 3 ) ) {
        if ( !dbgcmd::give( state, argv[ 1 ].c_str( ), argc == 3 ? ivec_arg( 2 ) : 1, &err ) ) {
            cmd_error( state, line, err.c_str( ) );
        }
        return false;
    }
    if ( strcmp( cmd, "slot" ) == 0 && argc == 2 ) {
        if ( !dbgcmd::slot( state, ivec_arg( 1 ), &err ) ) {
            cmd_error( state, line, err.c_str( ) );
        }
        return false;
    }
    if ( strcmp( cmd, "mouse" ) == 0 && argc == 3 ) {
        // Window pixels, top-left origin — same space as
        // input.mouse.absPosition and the `touch` verb.
        state.input.mouse.absPosition.x = ivec_arg( 1 );
        state.input.mouse.absPosition.y = ivec_arg( 2 );
        return false;
    }
    if ( strcmp( cmd, "armor" ) == 0 && argc == 3 ) {
        if ( !dbgcmd::armor( state, argv[ 1 ].c_str( ), argv[ 2 ].c_str( ), &err ) ) {
            cmd_error( state, line, err.c_str( ) );
        }
        results::event( state.tick_number, "armor_result", "\"head\":%u,\"chest\":%u,\"legs\":%u,\"feet\":%u",
                        state.armor[ 0 ].item_id, state.armor[ 1 ].item_id, state.armor[ 2 ].item_id, state.armor[ 3 ].item_id );
        return false;
    }
    if ( strcmp( cmd, "mob" ) == 0 && argc == 5 ) {
        if ( !dbgcmd::mob( state, argv[ 1 ].c_str( ), glm::dvec3( farg( 2 ), farg( 3 ), farg( 4 ) ), &err ) ) {
            cmd_error( state, line, err.c_str( ) );
        }
        return false;
    }
    // cart x y z [vx vz] — spawn a minecart (snaps onto a rail under it);
    // vehicle <type> x y z [vx vz] — spawn any vehicle type by name.
    if ( strcmp( cmd, "cart" ) == 0 && ( argc == 4 || argc == 6 ) ) {
        const glm::dvec3 pos( farg( 1 ), farg( 2 ), farg( 3 ) );
        const glm::dvec2 vel = argc == 6 ? glm::dvec2( farg( 4 ), farg( 5 ) ) : glm::dvec2( 0.0 );
        if ( !dbgcmd::vehicle( state, "minecart", pos, vel, 0.0f, &err ) ) {
            cmd_error( state, line, err.c_str( ) );
        }
        return false;
    }
    if ( strcmp( cmd, "vehicle" ) == 0 && ( argc == 5 || argc == 7 || argc == 8 ) ) {
        const glm::dvec3 pos( farg( 2 ), farg( 3 ), farg( 4 ) );
        const glm::dvec2 vel = argc >= 7 ? glm::dvec2( farg( 5 ), farg( 6 ) ) : glm::dvec2( 0.0 );
        const float yaw = argc == 8 ? static_cast<float>( farg( 7 ) ) : 0.0f;
        if ( !dbgcmd::vehicle( state, argv[ 1 ].c_str( ), pos, vel, yaw, &err ) ) {
            cmd_error( state, line, err.c_str( ) );
        }
        return false;
    }
    // carts — emit a cart_state results event per live vehicle.
    if ( strcmp( cmd, "carts" ) == 0 && argc == 1 ) {
        for ( const Vehicles::Vehicle &c : state.world.vehicles.debug_vehicles( ) ) {
            results::event( state.tick_number, "cart_state",
                            "\"id\":%u,\"type\":\"%s\",\"pos\":[%.4f,%.4f,%.4f],\"vel\":[%.6f,%.6f,%.6f],\"on_rail\":%d,\"rider\":%d",
                            c.id, vehicle_type_def( c.type ).name, c.pos.x, c.pos.y, c.pos.z, c.vel.x, c.vel.y, c.vel.z, c.on_rail ? 1 : 0, c.rider ? 1 : 0 );
        }
        return false;
    }
    // fake_rider — spawn a remote-player avatar through the same
    // spawn_remote path MultiplayerAvatars uses and seat it in the
    // vehicle nearest the camera (same seat pose as a real remote
    // rider, any vehicle type). The seat flag sticks in single player —
    // nothing unseats it without MP.
    if ( strcmp( cmd, "fake_rider" ) == 0 && argc == 1 ) {
        const std::vector<Vehicles::Vehicle> vehicles = state.world.vehicles.debug_vehicles( );
        int best = -1;
        double best_dist = 1e9;
        for ( size_t i = 0; i < vehicles.size( ); i++ ) {
            const double d = glm::length( vehicles[ i ].pos - state.camera.pos );
            if ( d < best_dist ) {
                best_dist = d;
                best = static_cast<int>( i );
            }
        }
        if ( best < 0 ) {
            cmd_error( state, line, "fake_rider: no vehicle" );
            return false;
        }
        const uint32_t uid = state.world.mobs.spawn_remote( MOB_PLAYER );
        if ( uid == 0 ) {
            cmd_error( state, line, "fake_rider: spawn failed" );
            return false;
        }
        state.world.mobs.set_remote_seated( uid, Vehicles::seat_pos( vehicles[ best ] ), Vehicles::rider_yaw( vehicles[ best ] ) );
        results::event( state.tick_number, "fake_rider", "\"uid\":%u,\"cart_id\":%u", uid, vehicles[ best ].id );
        return false;
    }
    // ride — mount the nearest cart within 4 blocks of the player;
    // dismount — leave the seat; ride_state — emit a ride_state results
    // event with the riding cart id and camera position.
    if ( strcmp( cmd, "ride" ) == 0 && argc == 1 ) {
        if ( !dbgcmd::ride( state, 4.0, &err ) ) {
            cmd_error( state, line, err.c_str( ) );
        }
        return false;
    }
    if ( strcmp( cmd, "dismount" ) == 0 && argc == 1 ) {
        if ( !dbgcmd::dismount( state, &err ) ) {
            cmd_error( state, line, err.c_str( ) );
        }
        return false;
    }
    // move sizeH angleH — pin the movement input like held WASD keys
    // (0 0 releases); paddles ridden boats from scripts.
    if ( strcmp( cmd, "move" ) == 0 && argc == 3 ) {
        state.input.movement.sizeH = farg( 1 );
        state.input.movement.angleH = farg( 2 );
        state.camera.move_pin_set = 1;
        state.camera.move_pin_sizeH = farg( 1 );
        state.camera.move_pin_angleH = farg( 2 );
        return false;
    }
    if ( strcmp( cmd, "ride_state" ) == 0 && argc == 1 ) {
        results::event( state.tick_number, "ride_state",
                        "\"riding_vehicle\":%u,\"pos\":[%.4f,%.4f,%.4f]",
                        state.camera.riding_vehicle, state.camera.pos.x, state.camera.pos.y, state.camera.pos.z );
        return false;
    }
    if ( strcmp( cmd, "feed" ) == 0 && ( argc == 4 || argc == 5 ) ) {
        if ( !dbgcmd::feed( state, glm::dvec3( farg( 1 ), farg( 2 ), farg( 3 ) ), argc == 5 ? argv[ 4 ].c_str( ) : nullptr, &err ) ) {
            cmd_error( state, line, err.c_str( ) );
        }
        return false;
    }
    if ( strcmp( cmd, "shear" ) == 0 && argc == 4 ) {
        if ( !dbgcmd::shear( state, glm::dvec3( farg( 1 ), farg( 2 ), farg( 3 ) ), &err ) ) {
            cmd_error( state, line, err.c_str( ) );
        }
        return false;
    }
    if ( strcmp( cmd, "fall" ) == 0 && argc == 5 ) {
        if ( !dbgcmd::fall( state, argv[ 1 ].c_str( ), glm::ivec3( ivec_arg( 2 ), ivec_arg( 3 ), ivec_arg( 4 ) ), &err ) ) {
            cmd_error( state, line, err.c_str( ) );
        }
        return false;
    }
    if ( strcmp( cmd, "tnt" ) == 0 && argc == 4 ) {
        dbgcmd::tnt( state, glm::vec3( farg( 1 ), farg( 2 ), farg( 3 ) ), &err );
        return false;
    }
    if ( strcmp( cmd, "shoot" ) == 0 && argc == 7 ) {
        if ( !dbgcmd::shoot( state, glm::dvec3( farg( 1 ), farg( 2 ), farg( 3 ) ), glm::dvec3( farg( 4 ), farg( 5 ), farg( 6 ) ), &err ) ) {
            cmd_error( state, line, err.c_str( ) );
        }
        return false;
    }
    if ( ( strcmp( cmd, "probe" ) == 0 || strcmp( cmd, "probe_light" ) == 0 ) && argc == 4 ) {
        results::probe( state, loader, glm::ivec3( ivec_arg( 1 ), ivec_arg( 2 ), ivec_arg( 3 ) ) );
        return false;
    }
    if ( strcmp( cmd, "damage" ) == 0 && argc == 2 ) {
        const bool applied = RepGame::player_damage( state, static_cast<float>( farg( 1 ) ) );
        results::event( state.tick_number, "damage_result", "\"applied\":%d,\"health\":%.3f,\"dead\":%d",
                        applied ? 1 : 0, state.vitals.health, state.vitals.dead ? 1 : 0 );
        return false;
    }
    if ( strcmp( cmd, "eat" ) == 0 && argc == 1 ) {
        const bool applied = repgame_eat_food( state );
        results::event( state.tick_number, "eat_result", "\"applied\":%d,\"health\":%.3f", applied ? 1 : 0, state.vitals.health );
        return false;
    }
    if ( strcmp( cmd, "respawn" ) == 0 && argc == 1 ) {
        repgame_respawn( state );
        results::event( state.tick_number, "respawn_result", "\"health\":%.3f", state.vitals.health );
        return false;
    }
    if ( strcmp( cmd, "sleep" ) == 0 && argc == 4 ) {
        const glm::ivec3 pos( ivec_arg( 1 ), ivec_arg( 2 ), ivec_arg( 3 ) );
        const bool slept = repgame_try_sleep( state, pos );
        results::event( state.tick_number, "sleep_result", "\"slept\":%d,\"time\":%lld", slept ? 1 : 0, static_cast<long long>( state.world_time ) );
        return false;
    }
    if ( strcmp( cmd, "inventory" ) == 0 && argc == 2 ) {
        state.input.inventory_open = ivec_arg( 1 ) != 0;
        return false;
    }
    if ( strcmp( cmd, "debug" ) == 0 && argc == 2 ) {
        state.input.debug_mode = ivec_arg( 1 ) != 0;
        return false;
    }
    if ( strcmp( cmd, "imgui" ) == 0 && argc == 2 ) {
        state.ui.imgui.shown = ivec_arg( 1 ) != 0;
        return false;
    }
    // menu <0|1> [main|video|audio|game|debug] — the pause-menu open flag
    // plus, optionally, its sub-page (input.menu_page).
    if ( strcmp( cmd, "menu" ) == 0 && ( argc == 2 || argc == 3 ) ) {
        state.input.menu_open = ivec_arg( 1 ) != 0;
        if ( argc == 3 ) {
            const char *page = argv[ 2 ].c_str( );
            if ( strcmp( page, "main" ) == 0 ) {
                state.input.menu_page = PauseMenu::PAGE_MAIN;
            } else if ( strcmp( page, "video" ) == 0 ) {
                state.input.menu_page = PauseMenu::PAGE_VIDEO;
            } else if ( strcmp( page, "audio" ) == 0 ) {
                state.input.menu_page = PauseMenu::PAGE_AUDIO;
            } else if ( strcmp( page, "game" ) == 0 ) {
                state.input.menu_page = PauseMenu::PAGE_GAME;
            } else if ( strcmp( page, "debug" ) == 0 ) {
                state.input.menu_page = PauseMenu::PAGE_DEBUG;
            } else {
                cmd_error( state, line, "menu: want main|video|audio|game|debug" );
            }
        }
        return false;
    }
    if ( strcmp( cmd, "search" ) == 0 && argc == 2 ) {
        state.input.search_focused = ivec_arg( 1 ) != 0;
        return false;
    }
    // resize <w> <h> — run the full screen-size chain (layout pass +
    // slab adoption + projections) at an arbitrary size, for layout
    // verification at sizes the real window doesn't offer. The platform
    // framebuffer keeps its physical size, so `uistate` and the layout
    // rects are faithful but `screenshot` output is only valid at sizes
    // up to the real framebuffer.
    if ( strcmp( cmd, "resize" ) == 0 && argc == 3 ) {
        repgame_set_screen_size( state, ivec_arg( 1 ), ivec_arg( 2 ) );
        return false;
    }
    // touchui 0|1 — the touch-controls master switch (same flag the
    // pause menu's "Touch Controls" button toggles). The chat column
    // moves for touch layouts — relayout like a resize.
    if ( strcmp( cmd, "touchui" ) == 0 && argc == 2 ) {
        state.input.touch_ui = ivec_arg( 1 ) != 0;
        state.ui.layout.compute( ui_layout_input( state ) );
        return false;
    }
    // touch down|move|up|cancel <id> <x> <y> — one touch event in window
    // pixels through the same repgame_touch_event path platforms call.
    if ( strcmp( cmd, "touch" ) == 0 && argc == 5 ) {
        const char *ph = argv[ 1 ].c_str( );
        TouchPhase phase;
        if ( strcmp( ph, "down" ) == 0 ) {
            phase = TOUCH_DOWN;
        } else if ( strcmp( ph, "move" ) == 0 ) {
            phase = TOUCH_MOVE;
        } else if ( strcmp( ph, "up" ) == 0 ) {
            phase = TOUCH_UP;
        } else if ( strcmp( ph, "cancel" ) == 0 ) {
            phase = TOUCH_CANCEL;
        } else {
            cmd_error( state, line, "touch: want down|move|up|cancel" );
            return false;
        }
        repgame_touch_event( state, phase, larg( 2 ), static_cast<float>( farg( 3 ) ), static_cast<float>( farg( 4 ) ) );
        return false;
    }
    // assert_pos x y z tol — the camera is within tol of the point.
    if ( strcmp( cmd, "assert_pos" ) == 0 && argc == 5 ) {
        const glm::dvec3 want( farg( 1 ), farg( 2 ), farg( 3 ) );
        const double tol = farg( 4 );
        const glm::dvec3 &got = state.camera.pos;
        char want_buf[ 96 ], actual[ 96 ];
        snprintf( want_buf, sizeof( want_buf ), "%s %s %s +- %s", argv[ 1 ].c_str( ), argv[ 2 ].c_str( ), argv[ 3 ].c_str( ), argv[ 4 ].c_str( ) );
        snprintf( actual, sizeof( actual ), "%.3f,%.3f,%.3f", got.x, got.y, got.z );
        results::assert_( state, line, argv[ 0 ].c_str( ), glm::distance( want, got ) <= tol, want_buf, actual );
        return false;
    }
    // assert_ui_open inventory|menu 0|1 — the flag reads as expected
    // after a tap-driven open/close.
    if ( strcmp( cmd, "assert_ui_open" ) == 0 && argc == 3 ) {
        const char *which = argv[ 1 ].c_str( );
        const bool want = ivec_arg( 2 ) != 0;
        bool got;
        if ( strcmp( which, "inventory" ) == 0 ) {
            got = state.input.inventory_open;
        } else if ( strcmp( which, "menu" ) == 0 ) {
            got = state.input.menu_open;
        } else {
            cmd_error( state, line, "assert_ui_open: want inventory|menu" );
            return false;
        }
        results::assert_( state, line, argv[ 0 ].c_str( ), got == want, argv[ 2 ].c_str( ), got ? "1" : "0" );
        return false;
    }
    // chatopen [/] / chatclose — the chat box's real open/close paths;
    // `type` and `signkey` inject characters and keys while it's open.
    if ( strcmp( cmd, "chatopen" ) == 0 && ( argc == 1 || ( argc == 2 && strcmp( argv[ 1 ].c_str( ), "/" ) == 0 ) ) ) {
        repgame_open_chat( state, argc == 2 ? "/" : "" );
        return false;
    }
    if ( strcmp( cmd, "chatclose" ) == 0 && argc == 1 ) {
        repgame_close_chat( state );
        return false;
    }
    // assert_chat substr... — a chat log line contains the joined text
    // (compares against the formatted display line).
    if ( strcmp( cmd, "assert_chat" ) == 0 && argc >= 2 ) {
        std::string want;
        for ( size_t i = 1; i < argc; i++ ) {
            want += i == 1 ? "" : " ";
            want += argv[ i ];
        }
        std::string found;
        for ( const ChatMessage &m : state.chat.entries( ) ) {
            const std::string line_text = chat_format( m );
            if ( line_text.find( want ) != std::string::npos ) {
                found = line_text;
                break;
            }
        }
        results::assert_( state, line, argv[ 0 ].c_str( ), !found.empty( ), want.c_str( ), found.c_str( ) );
        return false;
    }
    // container chest|furnace|hopper|table x y z — opens that container UI
    // as a right-click on the block would (single-player offline path);
    // container none closes any open container screen.
    if ( strcmp( cmd, "container" ) == 0 && argc == 2 && strcmp( argv[ 1 ].c_str( ), "none" ) == 0 ) {
        RepGame::close_chest( state );
        RepGame::close_furnace( state );
        RepGame::close_hopper( state );
        if ( state.ui.crafting.table_open ) {
            state.ui.crafting.table_open = false;
            repgame_apply_ui_layout( state );
        }
        state.input.inventory_open = false;
        return false;
    }
    if ( strcmp( cmd, "container" ) == 0 && argc == 5 ) {
        const glm::ivec3 pos( ivec_arg( 2 ), ivec_arg( 3 ), ivec_arg( 4 ) );
        const char *kind = argv[ 1 ].c_str( );
        if ( strcmp( kind, "chest" ) == 0 ) {
            RepGame::open_chest( state, pos );
        } else if ( strcmp( kind, "furnace" ) == 0 ) {
            RepGame::open_furnace( state, pos );
        } else if ( strcmp( kind, "hopper" ) == 0 ) {
            RepGame::open_hopper( state, pos );
        } else if ( strcmp( kind, "table" ) == 0 ) {
            state.ui.crafting.table_open = true;
            state.ui.crafting.table_pos = pos;
            state.input.inventory_open = true;
            repgame_apply_ui_layout( state );
        } else {
            cmd_error( state, line, "container: want chest|furnace|hopper|table|none" );
        }
        return false;
    }
    // uistate — dump the layout rects + each container panel's applied
    // items-slab position (centered y-up coords), for layout debugging.
    if ( strcmp( cmd, "uistate" ) == 0 && argc == 1 ) {
        const UiLayoutRects &r = state.ui.layout.rects( );
        const auto slab = []( const InventoryRenderer &p ) {
            char b[ 96 ];
            snprintf( b, sizeof( b ), "[%d,%d..%d,%d]", p.getItemsLeft( ), p.getItemsBottom( ), p.getItemsRight( ), p.getItemsTop( ) );
            return std::string( b );
        };
        const auto urect = []( const UiRect &u ) {
            char b[ 96 ];
            snprintf( b, sizeof( b ), "[%.1f,%.1f %.1fx%.1f]", u.left, u.bottom, u.width, u.height );
            return std::string( b );
        };
        results::event( state.tick_number, "uistate",
                        "\"overflow\":%u,"
                        "\"open\":{\"chest\":%d,\"furnace\":%d,\"hopper\":%d,\"table\":%d},"
                        "\"chest\":{\"rect\":\"%s\",\"slab\":\"%s\",\"paired\":%d,\"rect2\":\"%s\",\"slab2\":\"%s\"},"
                        "\"furnace\":{\"in\":\"%s\",\"fuel\":\"%s\",\"out\":\"%s\",\"in_slab\":\"%s\",\"fuel_slab\":\"%s\",\"out_slab\":\"%s\"},"
                        "\"hopper\":{\"rect\":\"%s\",\"slab\":\"%s\"},"
                        "\"craft3\":{\"grid\":\"%s\",\"grid_slab\":\"%s\"},"
                        "\"armor\":{\"rect\":\"%s\",\"slab\":\"%s\",\"doll\":\"%s\",\"bar\":\"%s\"},"
                        "\"surv\":{\"rect\":\"%s\",\"slab\":\"%s\"},"
                        "\"hotbar\":\"%s\",\"item_label\":\"%s\",\"item_label_low\":\"%s\","
                        "\"creative\":{\"panel\":\"%s\",\"items\":\"%s\",\"slab\":\"%s\"},"
                        "\"chat\":{\"log\":\"%s\",\"input\":\"%s\",\"lines\":%d},"
                        "\"menu_page\":%d,"
                        "\"ai_status\":\"%s\","
                        "\"touch\":{\"joy\":\"%s\",\"jump\":\"%s\",\"sneak\":\"%s\",\"menu\":\"%s\",\"chat\":\"%s\",\"brk\":\"%s\",\"pick\":\"%s\",\"place\":\"%s\",\"inv\":\"%s\",\"close\":\"%s\",\"prev\":\"%s\",\"next\":\"%s\"}",
                        r.overflow,
                        state.ui.chest.open ? 1 : 0, state.ui.furnace.open ? 1 : 0, state.ui.hopper.open ? 1 : 0, state.ui.crafting.table_open ? 1 : 0,
                        urect( r.chest_items ).c_str( ), slab( state.ui.chest.inventory_renderer ).c_str( ),
                        state.ui.chest.paired ? 1 : 0, urect( r.chest_items2 ).c_str( ), slab( state.ui.chest.inventory_renderer2 ).c_str( ),
                        urect( r.furnace_input ).c_str( ), urect( r.furnace_fuel ).c_str( ), urect( r.furnace_output ).c_str( ),
                        slab( state.ui.furnace.input ).c_str( ), slab( state.ui.furnace.fuel ).c_str( ), slab( state.ui.furnace.output ).c_str( ),
                        urect( r.hopper_items ).c_str( ), slab( state.ui.hopper.inventory_renderer ).c_str( ),
                        urect( r.crafting_grid3 ).c_str( ), slab( state.ui.crafting.grid3 ).c_str( ),
                        urect( r.armor_items ).c_str( ), slab( state.ui.armor.inventory_renderer ).c_str( ),
                        urect( r.armor_doll ).c_str( ), urect( r.armor_bar ).c_str( ),
                        urect( r.survival_items ).c_str( ), slab( state.survival_inventory.inventory_renderer ).c_str( ),
                        urect( r.hotbar ).c_str( ), urect( r.item_label ).c_str( ), urect( r.item_label_low ).c_str( ),
                        urect( r.creative_panel ).c_str( ), urect( r.creative_items ).c_str( ), slab( state.ui.creative.inventory_renderer ).c_str( ),
                        urect( r.chat_log ).c_str( ), urect( r.chat_input ).c_str( ), r.chat_lines,
                        state.input.menu_page,
                        urect( r.ai_status ).c_str( ),
                        urect( r.touch_joystick ).c_str( ), urect( r.touch_jump ).c_str( ), urect( r.touch_sneak ).c_str( ), urect( r.touch_menu ).c_str( ), urect( r.touch_chat ).c_str( ),
                        urect( r.touch_break ).c_str( ), urect( r.touch_pick ).c_str( ), urect( r.touch_place ).c_str( ), urect( r.touch_inventory ).c_str( ),
                        urect( r.touch_inv_close ).c_str( ), urect( r.touch_page_prev ).c_str( ), urect( r.touch_page_next ).c_str( ) );
        return false;
    }
    if ( strcmp( cmd, "assert_health" ) == 0 && argc == 3 ) {
        const double expected = farg( 2 );
        char actual[ 32 ];
        snprintf( actual, sizeof( actual ), "%.3f", state.vitals.health );
        results::assert_( state, line, argv[ 0 ].c_str( ), script::eval_cmp( argv[ 1 ].c_str( ), state.vitals.health, expected ), argv[ 2 ].c_str( ), actual );
        return false;
    }
    if ( strcmp( cmd, "assert_dead" ) == 0 && argc == 3 ) {
        const double expected = farg( 2 );
        results::assert_( state, line, argv[ 0 ].c_str( ), script::eval_cmp( argv[ 1 ].c_str( ), state.vitals.dead ? 1.0 : 0.0, expected ), argv[ 2 ].c_str( ), state.vitals.dead ? "1" : "0" );
        return false;
    }
    if ( strcmp( cmd, "assert_block" ) == 0 && argc == 5 ) {
        const glm::ivec3 pos( ivec_arg( 1 ), ivec_arg( 2 ), ivec_arg( 3 ) );
        const BlockState bs = state.world.get_loaded_block( pos );
        char actual[ 64 ];
        bool ok;
        if ( bs.id == LAST_BLOCK_ID ) {
            strcpy( actual, "unloaded" );
            ok = false;
        } else {
            const char *n = block_definition_get_name( bs.id );
            snprintf( actual, sizeof( actual ), "%s", n != nullptr ? n : "?" );
            const BlockID want = dbgcmd::block_from_name( argv[ 4 ].c_str( ) );
            ok = want != LAST_BLOCK_ID && bs.id == want;
            if ( want == LAST_BLOCK_ID ) {
                ok = n != nullptr && strcasecmp( n, argv[ 4 ].c_str( ) ) == 0;
            }
        }
        results::assert_( state, line, argv[ 0 ].c_str( ), ok, argv[ 4 ].c_str( ), actual );
        return false;
    }
    if ( strcmp( cmd, "assert_light" ) == 0 && argc == 7 ) {
        const glm::ivec3 pos( ivec_arg( 1 ), ivec_arg( 2 ), ivec_arg( 3 ) );
        const char *chan = argv[ 4 ].c_str( );
        const int channel = strcasecmp( chan, "sky" ) == 0 ? LIGHT_CHANNEL_SKY
                          : strcasecmp( chan, "block" ) == 0 ? LIGHT_CHANNEL_BLOCK
                                                             : -1;
        if ( channel < 0 ) {
            cmd_error( state, line, "assert_light: want sky|block" );
            return false;
        }
        const double expected = farg( 6 );
        const int level = loader.light_probe( pos, channel );
        char actual[ 32 ];
        const BlockState bs = state.world.get_loaded_block( pos );
        if ( bs.id == LAST_BLOCK_ID ) {
            strcpy( actual, "unloaded" );
        } else {
            snprintf( actual, sizeof( actual ), "%d", level );
        }
        char want[ 48 ];
        snprintf( want, sizeof( want ), "%s %s", argv[ 5 ].c_str( ), argv[ 6 ].c_str( ) );
        const bool ok = bs.id != LAST_BLOCK_ID && script::eval_cmp( argv[ 5 ].c_str( ), level, expected );
        results::assert_( state, line, argv[ 0 ].c_str( ), ok, want, actual );
        return false;
    }
    // setsign x y z line1|line2|... — write a sign's stored text directly,
    // bypassing the editor. Args after z join with spaces so a line can
    // contain them; '|' splits lines (max SIGN_LINES).
    if ( strcmp( cmd, "setsign" ) == 0 && argc >= 4 ) {
        const glm::ivec3 pos( ivec_arg( 1 ), ivec_arg( 2 ), ivec_arg( 3 ) );
        std::string joined;
        for ( size_t i = 4; i < argc; i++ ) {
            joined += i == 4 ? "" : " ";
            joined += argv[ i ];
        }
        SignText text;
        size_t start = 0;
        for ( int li = 0; li < SIGN_LINES && start <= joined.size( ); li++ ) {
            const size_t bar = joined.find( '|', start );
            text.lines[ li ] = joined.substr( start, bar == std::string::npos ? std::string::npos : bar - start );
            if ( bar == std::string::npos ) {
                break;
            }
            start = bar + 1;
        }
        if ( !state.world.set_sign_text( pos, text ) ) {
            cmd_error( state, line, "setsign: not a sign or chunk unloaded" );
        }
        return false;
    }
    // assert_sign x y z [line1|line2|...] — the stored text matches; a
    // missing text arg expects no record at all.
    if ( strcmp( cmd, "assert_sign" ) == 0 && argc >= 4 ) {
        const glm::ivec3 pos( ivec_arg( 1 ), ivec_arg( 2 ), ivec_arg( 3 ) );
        std::string joined;
        for ( size_t i = 4; i < argc; i++ ) {
            joined += i == 4 ? "" : " ";
            joined += argv[ i ];
        }
        SignText want;
        size_t start = 0;
        for ( int li = 0; li < SIGN_LINES && start <= joined.size( ); li++ ) {
            const size_t bar = joined.find( '|', start );
            want.lines[ li ] = joined.substr( start, bar == std::string::npos ? std::string::npos : bar - start );
            if ( bar == std::string::npos ) {
                break;
            }
            start = bar + 1;
        }
        const SignText *got = state.world.get_sign_text( pos );
        const bool ok = want.empty( ) ? ( got == nullptr || got->empty( ) )
                                     : ( got != nullptr && got->lines == want.lines );
        char actual[ 128 ];
        if ( got == nullptr ) {
            snprintf( actual, sizeof( actual ), "no record" );
        } else {
            std::string a;
            for ( int li = 0; li < SIGN_LINES; li++ ) {
                a += li ? "|" : "";
                a += got->lines[ li ];
            }
            snprintf( actual, sizeof( actual ), "%s", a.c_str( ) );
        }
        results::assert_( state, line, argv[ 0 ].c_str( ), ok, joined.c_str( ), actual );
        return false;
    }
    // signopen x y z / signclose — the editor's real open and commit paths.
    if ( strcmp( cmd, "signopen" ) == 0 && argc == 4 ) {
        repgame_open_sign_editor( state, glm::ivec3( ivec_arg( 1 ), ivec_arg( 2 ), ivec_arg( 3 ) ) );
        return false;
    }
    if ( strcmp( cmd, "signclose" ) == 0 && argc == 1 ) {
        repgame_close_sign_editor( state, true );
        return false;
    }
    // type text... — queue printable chars on the editor's active line
    // like SDL text input events (joins args with spaces).
    if ( strcmp( cmd, "type" ) == 0 && argc >= 2 ) {
        for ( size_t i = 1; i < argc; i++ ) {
            if ( i > 1 && state.input.text_chars_len < ( int )sizeof( state.input.text_chars ) ) {
                state.input.text_chars[ state.input.text_chars_len++ ] = ' ';
            }
            for ( const char *p = argv[ i ].c_str( ); *p && state.input.text_chars_len < ( int )sizeof( state.input.text_chars ); p++ ) {
                state.input.text_chars[ state.input.text_chars_len++ ] = *p;
            }
        }
        return false;
    }
    // signkey enter|backspace|up|down|left|right|home|end|delete|tab|escape — one editor key press.
    if ( strcmp( cmd, "signkey" ) == 0 && argc == 2 ) {
        const char *k = argv[ 1 ].c_str( );
        if ( strcmp( k, "enter" ) == 0 ) {
            state.input.text_enters++;
        } else if ( strcmp( k, "backspace" ) == 0 ) {
            state.input.text_backspaces++;
        } else if ( strcmp( k, "up" ) == 0 ) {
            state.input.text_ups++;
        } else if ( strcmp( k, "down" ) == 0 ) {
            state.input.text_downs++;
        } else if ( strcmp( k, "left" ) == 0 ) {
            state.input.text_lefts++;
        } else if ( strcmp( k, "right" ) == 0 ) {
            state.input.text_rights++;
        } else if ( strcmp( k, "home" ) == 0 ) {
            state.input.text_homes++;
        } else if ( strcmp( k, "end" ) == 0 ) {
            state.input.text_ends++;
        } else if ( strcmp( k, "delete" ) == 0 ) {
            state.input.text_deletes++;
        } else if ( strcmp( k, "tab" ) == 0 ) {
            state.input.text_tabs++;
        } else if ( strcmp( k, "escape" ) == 0 ) {
            state.input.text_escape = true;
        } else {
            cmd_error( state, line, "signkey: want enter|backspace|up|down|left|right|home|end|delete|tab|escape" );
        }
        return false;
    }
    // cset kind x y z slot item count — optimistic container write (works
    // offline: containers.set_slot no-ops without a connection).
    if ( strcmp( cmd, "cset" ) == 0 && argc == 8 ) {
        if ( !dbgcmd::cset( state, dbgcmd::container_from_name( argv[ 1 ].c_str( ) ),
                            glm::ivec3( ivec_arg( 2 ), ivec_arg( 3 ), ivec_arg( 4 ) ), ivec_arg( 5 ), argv[ 6 ].c_str( ),
                            ivec_arg( 7 ), &err ) ) {
            cmd_error( state, line, err.c_str( ) );
        }
        return false;
    }
    // assert_cslot kind x y z slot item [count] — the world-owned contents
    // at the slot matches (count defaults to 1).
    if ( strcmp( cmd, "assert_cslot" ) == 0 && ( argc == 7 || argc == 8 ) ) {
        const NetContainerKindDef *def = dbgcmd::container_from_name( argv[ 1 ].c_str( ) );
        const glm::ivec3 pos( ivec_arg( 2 ), ivec_arg( 3 ), ivec_arg( 4 ) );
        ContainerContents cc;
        bool is_container = false;
        char actual[ 96 ];
        bool ok = false;
        if ( def == nullptr || !dbgcmd::cprobe( state, def, pos, &cc, &is_container, &err ) ) {
            snprintf( actual, sizeof( actual ), "%s", def == nullptr ? "unknown kind" : err.c_str( ) );
        } else if ( !is_container ) {
            snprintf( actual, sizeof( actual ), "not a %s", def->name );
        } else {
            const int slot = ivec_arg( 5 );
            const ItemID want_item = slot >= 0 && slot < def->slots ? dbgcmd::item_from_name( argv[ 6 ].c_str( ) ) : static_cast<ItemID>( LAST_BLOCK_ID );
            const int want_count = argc == 8 ? ivec_arg( 7 ) : 1;
            if ( slot < 0 || slot >= def->slots || want_item == LAST_BLOCK_ID ) {
                snprintf( actual, sizeof( actual ), "bad slot or item" );
            } else {
                const InventorySlot &got = cc.slots[ slot ];
                const char *n = item_name( got.item_id );
                snprintf( actual, sizeof( actual ), "%s x%d", n != nullptr ? n : "?", got.quantity );
                ok = got.item_id == want_item && got.quantity == want_count;
            }
        }
        char want[ 96 ];
        snprintf( want, sizeof( want ), "%s x%d@%d", argv[ 6 ].c_str( ), argc == 8 ? ivec_arg( 7 ) : 1, ivec_arg( 5 ) );
        results::assert_( state, line, argv[ 0 ].c_str( ), ok, want, actual );
        return false;
    }
    if ( strcmp( cmd, "assert_mob_count" ) == 0 && ( argc == 3 || argc == 4 ) ) {
        const double expected = farg( 2 );
        const char *type = argc == 4 ? argv[ 3 ].c_str( ) : nullptr;
        const MobType want = type != nullptr ? dbgcmd::mob_from_name( type ) : MOB_TYPE_COUNT;
        if ( type != nullptr && want == MOB_TYPE_COUNT ) {
            cmd_error( state, line, "assert_mob_count: unknown mob type" );
            return false;
        }
        const auto &mobs = state.world.mobs.debug_mobs( );
        const int count = static_cast<int>( std::count_if( mobs.begin( ), mobs.end( ),
                                                           [want]( const auto &m ) { return want == MOB_TYPE_COUNT || m.type == want; } ) );
        char want_str[ 48 ], actual[ 32 ];
        snprintf( want_str, sizeof( want_str ), "%s %s", argv[ 1 ].c_str( ), argv[ 2 ].c_str( ) );
        snprintf( actual, sizeof( actual ), "%d", count );
        results::assert_( state, line, argv[ 0 ].c_str( ), script::eval_cmp( argv[ 1 ].c_str( ), count, expected ), want_str, actual );
        return false;
    }
    if ( strcmp( cmd, "echo" ) == 0 ) {
        std::string text;
        for ( size_t i = 1; i < argc; i++ ) {
            text += i == 1 ? "" : " ";
            text += argv[ i ];
        }
        results::event( state.tick_number, "echo", "\"text\":\"%s\"", results::json_escape( text.c_str( ) ).c_str( ) );
        return false;
    }
    if ( strcmp( cmd, "dump" ) == 0 ) {
        LoaderDebugStats s;
        loader.debug_loader_stats( &s );
        char dbg[ 1024 ];
        loader.light_dbg_stats( dbg, sizeof( dbg ) );
        results::metric( state, s, dbg );
        return false;
    }
    if ( strcmp( cmd, "quit" ) == 0 ) {
        script_done( state );
        return false;
    }
    char bad[ 160 ];
    snprintf( bad, sizeof( bad ), "%s", cmd );
    cmd_error( state, line, bad );
    return false;
}

void script::tick( RepGameState &state, ChunkLoader &loader ) {
    const ScriptState &sc = run_policy( ).script;
    if ( !sc.enabled || g_done ) {
        return;
    }
    if ( !g_loaded ) {
        load_script( state, sc.path );
    }
    while ( g_pc < g_lines.size( ) ) {
        const std::vector<std::string> argv = script::tokenize( g_lines[ g_pc ] );
        if ( !argv.empty( ) ) {
            const bool blocked = exec_line( state, loader, argv );
            if ( !g_bad_arg.empty( ) ) {
                // Malformed number: fail the line rather than block on (or
                // quietly continue with) the 0 the command saw.
                cmd_error( state, cur_line( ), g_bad_arg.c_str( ) );
                g_bad_arg.clear( );
            } else if ( blocked ) {
                return; // blocked — retry this line next tick
            }
        }
        clear_block_state( );
        g_pc++;
    }
    script_done( state );
}
