// Slash commands for the chat box - the dispatcher plus every handler.
// World actions reuse the dbgcmd:: implementations shared with the
// mp-test and script drivers; social commands ride the CHAT wire message.
// Command output lands in the chat log as client-only INFO/ERROR lines —
// nothing here touches the wire directly except send_chat/send_player_name.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <vector>

#include "common/RepGame.hpp"
#include "common/chat.hpp"
#include "common/constants_player.hpp" // SLEEP_WAKE_OFFSET
#include "common/constants_sim.hpp" // UPS_RATE
#include "common/constants_world.hpp"
#include "common/weather.hpp"
#include "common/item.hpp"
#include "common/map_gen.hpp"
#include "common/harness/debug_commands.hpp"
#include "common/mcp/mcp.hpp"
#include "common/world.hpp"

static void chat_info( RepGameState &state, const std::string &text ) {
    state.chat.push( CHAT_KIND_INFO, "", "", text, state.tick_number );
}

static void chat_err( RepGameState &state, const std::string &text ) {
    state.chat.push( CHAT_KIND_ERROR, "", "", text, state.tick_number );
}

using ChatCmdFn = void ( * )( RepGameState &state, const std::vector<std::string> &args );

struct ChatCmd {
    const char *name;
    const char *aliases; // comma-separated, may be empty
    const char *usage;   // includes the leading '/'
    const char *help;
    ChatCmdFn fn;
};

// Defined at the bottom, after every handler; cmd_help iterates it too.
extern const ChatCmd CHAT_COMMANDS_TABLE[ 25 ];

// One coordinate token: a plain number, '~' (the player's component), or
// '~N'/'~-N' (player-relative offset). `base` is the feet-relative origin
// for the axis.
static bool chat_parse_coord( const std::string &tok, const double base, double &out ) {
    if ( tok == "~" ) {
        out = base;
        return true;
    }
    if ( tok[ 0 ] == '~' ) {
        char *end = nullptr;
        const double off = strtod( tok.c_str( ) + 1, &end );
        if ( end == tok.c_str( ) + 1 || *end != '\0' ) {
            return false;
        }
        out = base + off;
        return true;
    }
    char *end = nullptr;
    const double v = strtod( tok.c_str( ), &end );
    if ( end == tok.c_str( ) || *end != '\0' ) {
        return false;
    }
    out = v;
    return true;
}

// The player's feet position (camera.pos is the eye).
static glm::dvec3 chat_feet( const RepGameState &state ) {
    return glm::dvec3( state.camera.pos.x, state.camera.pos.y - state.camera.eye_height, state.camera.pos.z );
}

// Teleport so the feet land on `feet_target`, zeroing motion state so the
// player doesn't keep a velocity across the jump.
static void chat_teleport( RepGameState &state, const glm::dvec3 &feet_target ) {
    const glm::dvec3 eye( feet_target.x, feet_target.y + state.camera.eye_height, feet_target.z );
    dbgcmd::goto_( state, eye );
    state.camera.y_speed = 0.0;
    state.camera.horizontal_vel = glm::dvec2( 0.0 );
    state.vitals.fall_dist = 0.0;
}

// Joined remainder of args (chat text after the name/command args).
static std::string chat_tail( const std::vector<std::string> &args, const size_t first ) {
    std::string text;
    for ( size_t i = first; i < args.size( ); i++ ) {
        text += i == first ? "" : " ";
        text += args[ i ];
    }
    return text;
}

// Three position args starting at `i` -> block coords, '~'-relative to
// the feet position. Y is player-facing: commands take the display frame
// (every dimension reads overworld-like y) and the result folds back into
// the player's current band, so a coordinate can never cross dimensions.
static bool chat_parse_pos3( RepGameState &state, const std::vector<std::string> &args, const size_t i, glm::dvec3 &out ) {
    const glm::dvec3 feet = chat_feet( state );
    const DimensionId dim = dimension_of_pos( feet );
    const bool ok = chat_parse_coord( args[ i ], feet.x, out.x ) &&
                    chat_parse_coord( args[ i + 1 ], dim_display_block_y( feet.y ), out.y ) &&
                    chat_parse_coord( args[ i + 2 ], feet.z, out.z );
    if ( ok ) {
        out.y = dim_encode_block_y( dim, out.y );
    }
    return ok;
}

// ---- handlers -----------------------------------------------------------

static void cmd_help( RepGameState &state, const std::vector<std::string> &args ) {
    if ( args.size( ) >= 2 ) {
        for ( const ChatCmd &c : CHAT_COMMANDS_TABLE ) {
            bool match = strcasecmp( args[ 1 ].c_str( ), c.name ) == 0;
            if ( !match ) {
                for ( const char *p = c.aliases; *p && !match; ) {
                    const char *comma = strchr( p, ',' );
                    const size_t len = comma ? static_cast<size_t>( comma - p ) : strlen( p );
                    match = strlen( args[ 1 ].c_str( ) ) == len && strncasecmp( args[ 1 ].c_str( ), p, len ) == 0;
                    p += len + ( comma ? 1 : 0 );
                }
            }
            if ( match ) {
                chat_info( state, std::string( c.usage ) + " - " + c.help );
                return;
            }
        }
        chat_err( state, "No such command /" + args[ 1 ] );
        return;
    }
    std::string names = "Commands:";
    for ( const ChatCmd &c : CHAT_COMMANDS_TABLE ) {
        names += " /";
        names += c.name;
        if ( c.aliases[ 0 ] != '\0' ) {
            names += "(/";
            for ( const char *p = c.aliases; *p; p++ ) {
                names += *p == ',' ? ",/" : std::string( 1, *p );
            }
            names += ")";
        }
    }
    chat_info( state, names );
    chat_info( state, "/help <command> for usage." );
}

static void cmd_clear( RepGameState &state, const std::vector<std::string> &args ) {
    if ( args.size( ) != 1 ) {
        chat_err( state, "Usage: /clear" );
        return;
    }
    state.chat.clear( );
}

static void cmd_pos( RepGameState &state, const std::vector<std::string> &args ) {
    if ( args.size( ) != 1 ) {
        chat_err( state, "Usage: /pos" );
        return;
    }
    const glm::dvec3 feet = chat_feet( state );
    const glm::ivec3 block( static_cast<int>( floor( feet.x ) ), static_cast<int>( floor( feet.y ) ),
                            static_cast<int>( floor( feet.z ) ) );
    const glm::ivec3 chunk = glm::floor( glm::vec3( block ) / CHUNK_SIZE_F );
    const DimensionId dim = dimension_of_block_y( block.y );
    // angle_H: 0 faces -z (north); name the nearest compass direction.
    const float yaw = fmodf( fmodf( state.camera.angle_H, 360.0f ) + 360.0f, 360.0f );
    static const char *dirs[ 8 ] = { "north", "north-east", "east", "south-east", "south", "south-west", "west", "north-west" };
    const char *facing = dirs[ static_cast<int>( floorf( ( yaw + 22.5f ) / 45.0f ) ) % 8 ];
    char buf[ 192 ];
    // Y reports in the display frame (overworld-like) — the band encoding
    // stays invisible in chat output.
    snprintf( buf, sizeof( buf ), "pos %.1f %.1f %.1f - %s y%d, block %d %d %d, chunk %d %d %d, facing %s (yaw %.0f)",
              feet.x, dim_display_block_y( feet.y ), feet.z, dim_name( dim ), dim_display_block_y( block.y ), block.x,
              dim_display_block_y( block.y ), block.z, chunk.x, dim_display_chunk_y( chunk.y ), chunk.z, facing, yaw );
    chat_info( state, buf );
}

static void cmd_tp( RepGameState &state, const std::vector<std::string> &args ) {
    if ( args.size( ) == 2 ) {
        int32_t player_id = -1;
        if ( !state.multiplayer.is_active( ) || !state.multiplayer.find_player( args[ 1 ], player_id ) ) {
            chat_err( state, "No player named " + args[ 1 ] );
            return;
        }
        glm::dvec3 feet;
        if ( !state.world.avatar_position_of( player_id, feet ) ) {
            chat_err( state, "No position for " + args[ 1 ] + " yet" );
            return;
        }
        chat_teleport( state, feet );
        return;
    }
    if ( args.size( ) != 4 ) {
        chat_err( state, "Usage: /tp <x> <y> <z> or /tp <player>" );
        return;
    }
    glm::dvec3 feet;
    if ( !chat_parse_pos3( state, args, 1, feet ) ) {
        chat_err( state, "Usage: /tp <x> <y> <z> or /tp <player>" );
        return;
    }
    chat_teleport( state, feet );
}


// /nether + /overworld: portal-style travel (scaled anchor, adoption) via
// portal_travel_no_build — identical to stepping through a portal except no
// destination frame is ever written.
static void cmd_dim_travel( RepGameState &state, const std::vector<std::string> &args, const DimensionId dim, const char *usage ) {
    if ( args.size( ) != 1 ) {
        chat_err( state, std::string( "Usage: " ) + usage );
        return;
    }
    if ( dimension_of_pos( state.camera.pos ) == dim ) {
        chat_err( state, std::string( "Already in the " ) + dim_name( dim ) );
        return;
    }
    if ( !portal_travel_no_build( state, dim ) ) {
        chat_err( state, std::string( "Cannot travel to the " ) + dim_name( dim ) );
        return;
    }
    chat_info( state, std::string( "Travelling to the " ) + dim_name( dim ) + " (portal-style, no portal built)" );
}

static void cmd_nether( RepGameState &state, const std::vector<std::string> &args ) {
    cmd_dim_travel( state, args, DIM_NETHER, "/nether" );
}

static void cmd_overworld( RepGameState &state, const std::vector<std::string> &args ) {
    // Leaving the End never maps x/z: like its fountain, /overworld from the
    // End returns to the respawn point.
    if ( args.size( ) == 1 && portal_return_from_end( state ) ) {
        chat_info( state, "Returned from the end to your respawn point" );
        return;
    }
    cmd_dim_travel( state, args, DIM_OVERWORLD, "/overworld" );
}

// /end: always the End's fixed arrival pad beside the exit fountain, like
// stepping into any end portal.
static void cmd_end( RepGameState &state, const std::vector<std::string> &args ) {
    if ( args.size( ) != 1 ) {
        chat_err( state, "Usage: /end" );
        return;
    }
    if ( !portal_travel_end( state ) ) {
        chat_err( state, std::string( "Already in the " ) + dim_name( DIM_END ) );
        return;
    }
    chat_info( state, std::string( "Travelling to the " ) + dim_name( DIM_END ) );
}

// /repheim: portal-less travel to the repheim band (new-terrain overworld),
// same landing mechanics as /dimension repheim — travel by portal is TBD.
static void cmd_repheim( RepGameState &state, const std::vector<std::string> &args ) {
    if ( args.size( ) != 1 ) {
        chat_err( state, "Usage: /repheim" );
        return;
    }
    if ( dimension_of_pos( state.camera.pos ) == DIM_REPHEIM ) {
        chat_err( state, std::string( "Already in " ) + dim_name( DIM_REPHEIM ) );
        return;
    }
    if ( !portal_travel_to_dimension( state, DIM_REPHEIM ) ) {
        chat_err( state, std::string( "No landing spot found in " ) + dim_name( DIM_REPHEIM ) );
        return;
    }
    chat_info( state, std::string( "Travelled to " ) + dim_name( DIM_REPHEIM ) );
}

// /spawn: the (0,0) world column, resolved like a fresh spawn — hover until
// the column loads, then stand on its topmost colliding block. The bed
// respawn point is bypassed (spawn_world_pending) but kept.
static void cmd_spawn( RepGameState &state, const std::vector<std::string> &args ) {
    if ( args.size( ) != 1 ) {
        chat_err( state, "Usage: /spawn" );
        return;
    }
    state.camera.pos = glm::dvec3( 0.5, ceil( MapGen::maxTerrainHeight( DIM_OVERWORLD ) ) + 2.0, 0.5 );
    state.camera.y_speed = 0.0;
    state.camera.horizontal_vel = glm::dvec2( 0.0 );
    state.vitals.fall_dist = 0.0;
    state.camera.snapshot_prev( );
    state.spawn_pending = true;
    state.spawn_world_pending = true;
    chat_info( state, "Teleported to the world spawn" );
}

// /kill + /respawn: die and return to the respawn point in one step — the
// death-screen Respawn path (full vitals, bed or world-spawn column,
// inventory kept).
static void cmd_kill( RepGameState &state, const std::vector<std::string> &args ) {
    if ( args.size( ) != 1 ) {
        chat_err( state, "Usage: /kill" );
        return;
    }
    if ( state.bridge_mode ) {
        chat_err( state, "Kill is disabled in the 2009scape bridge" );
        return;
    }
    repgame_respawn( state );
    chat_info( state, "Killed - returned to the respawn point" );
}

static void cmd_give( RepGameState &state, const std::vector<std::string> &args ) {
    if ( args.size( ) != 2 && args.size( ) != 3 ) {
        chat_err( state, "Usage: /give <item> [count]" );
        return;
    }
    char *end = nullptr;
    const long count = args.size( ) == 3 ? strtol( args[ 2 ].c_str( ), &end, 10 ) : 1;
    if ( args.size( ) == 3 && ( end == args[ 2 ].c_str( ) || *end != '\0' || count <= 0 ) ) {
        chat_err( state, "Usage: /give <item> [count]" );
        return;
    }
    std::string err;
    if ( !dbgcmd::give( state, args[ 1 ].c_str( ), static_cast<int>( count ), &err ) ) {
        chat_err( state, err );
        return;
    }
    chat_info( state, "Gave " + std::to_string( count ) + " " + args[ 1 ] );
}

static void cmd_gamemode( RepGameState &state, const std::vector<std::string> &args ) {
    if ( args.size( ) != 2 ) {
        chat_err( state, "Usage: /gamemode <survival|creative>" );
        return;
    }
    const char *a = args[ 1 ].c_str( );
    const char *mode = ( strcasecmp( a, "s" ) == 0 || strcasecmp( a, "survival" ) == 0 || strcmp( a, "0" ) == 0 )
                           ? "survival"
                           : ( strcasecmp( a, "c" ) == 0 || strcasecmp( a, "creative" ) == 0 || strcmp( a, "1" ) == 0 )
                                 ? "creative"
                                 : nullptr;
    if ( mode == nullptr ) {
        chat_err( state, "Usage: /gamemode <survival|creative>" );
        return;
    }
    std::string err;
    if ( !dbgcmd::mode( state, mode, nullptr, &err ) ) {
        chat_err( state, err );
        return;
    }
    chat_info( state, std::string( "Game mode: " ) + mode );
}

static void cmd_time( RepGameState &state, const std::vector<std::string> &args ) {
    if ( args.size( ) == 1 || args == std::vector<std::string>{ "time", "query" } ) {
        char buf[ 64 ];
        snprintf( buf, sizeof( buf ), "The time is %ld", state.world_time );
        chat_info( state, buf );
        return;
    }
    static const char *usage = "Usage: /time set <ticks|day|noon|night|midnight> | /time add <ticks|day>";
    if ( args.size( ) != 3 || ( args[ 1 ] != "set" && args[ 1 ] != "add" ) ) {
        chat_err( state, usage );
        return;
    }
    const bool add = args[ 1 ] == "add";
    long value = 0;
    const std::string &v = args[ 2 ];
    // Named set times keep the current day index: day = the bed wake time
    // (SLEEP_WAKE_OFFSET past dawn), noon = D/4, night/midnight = 3D/4
    // (D = DAY_LENGTH_TICKS). "add day" advances one full day.
    long named = -1;
    if ( v == "day" ) {
        named = add ? DAY_LENGTH_TICKS : SLEEP_WAKE_OFFSET;
    } else if ( !add && v == "noon" ) {
        named = DAY_LENGTH_TICKS / 4;
    } else if ( !add && ( v == "night" || v == "midnight" ) ) {
        named = 3 * DAY_LENGTH_TICKS / 4;
    }
    if ( named >= 0 ) {
        value = add ? state.world_time + named : ( state.world_time / DAY_LENGTH_TICKS ) * DAY_LENGTH_TICKS + named;
    } else {
        char *end = nullptr;
        const long ticks = strtol( v.c_str( ), &end, 10 );
        if ( end == v.c_str( ) || *end != '\0' ) {
            chat_err( state, usage );
            return;
        }
        value = add ? state.world_time + ticks : ticks;
    }
    dbgcmd::set_time( state, value );
    char buf[ 64 ];
    snprintf( buf, sizeof( buf ), "Set the time to %ld", state.world_time );
    chat_info( state, buf );
}

// "/weather <clear|...> [seconds]" for the command table — built from the
// profile table so a new kind needs no string edits.
static const char *weather_usage_string( ) {
    static const std::string usage = std::string( "/weather <" ) + weather_kinds_list( ) + "> [seconds]";
    return usage.c_str( );
}

static void cmd_weather( RepGameState &state, const std::vector<std::string> &args ) {
    if ( args.size( ) == 1 || args == std::vector<std::string>{ "weather", "query" } ) {
        const char *name = weather_profile( state.weather.kind )->name;
        const uint32_t seconds_left = state.weather.remaining / UPS_RATE;
        char buf[ 96 ];
        char cap_name[ 16 ];
        snprintf( cap_name, sizeof( cap_name ), "%c%s", toupper( name[ 0 ] ), name + 1 );
        if ( seconds_left >= 60 ) {
            snprintf( buf, sizeof( buf ), "Weather: %s, about %u minutes left", cap_name, ( seconds_left + 30 ) / 60 );
        } else {
            snprintf( buf, sizeof( buf ), "Weather: %s, less than a minute left", cap_name );
        }
        chat_info( state, buf );
        return;
    }
    if ( args.size( ) != 2 && args.size( ) != 3 ) {
        chat_err( state, std::string( "Usage: /weather " ) + weather_kinds_list( ) );
        return;
    }
    std::string err;
    if ( !dbgcmd::set_weather( state, args[ 1 ].c_str( ), args.size( ) == 3 ? args[ 2 ].c_str( ) : nullptr, &err ) ) {
        chat_err( state, err );
        return;
    }
    // Feedback comes from dbgcmd::set_weather itself: singleplayer chats
    // the kind's arrive_msg (and "Weather is already <name>." on a no-op), and
    // in multiplayer the server broadcasts the same line to every client.
}

static void cmd_fly( RepGameState &state, const std::vector<std::string> &args ) {
    if ( args.size( ) == 1 ) {
        state.input.player_flying = !state.input.player_flying;
    } else if ( args.size( ) == 2 ) {
        std::string err;
        if ( !dbgcmd::fly( state, args[ 1 ].c_str( ), &err ) ) {
            chat_err( state, err );
            return;
        }
    } else {
        chat_err( state, "Usage: /fly [on|off]" );
        return;
    }
    chat_info( state, state.input.player_flying ? "Flying on" : "Flying off" );
}

static void cmd_peaceful( RepGameState &state, const std::vector<std::string> &args ) {
    if ( args.size( ) != 2 ) {
        chat_err( state, "Usage: /peaceful <on|off>" );
        return;
    }
    std::string err;
    if ( !dbgcmd::peaceful( state, args[ 1 ].c_str( ), &err ) ) {
        chat_err( state, err );
        return;
    }
    chat_info( state, state.peaceful ? "Peaceful on" : "Peaceful off" );
}

static void cmd_setblock( RepGameState &state, const std::vector<std::string> &args ) {
    if ( args.size( ) != 5 ) {
        chat_err( state, "Usage: /setblock <x> <y> <z> <block>" );
        return;
    }
    glm::dvec3 pos;
    if ( !chat_parse_pos3( state, args, 1, pos ) ) {
        chat_err( state, "Usage: /setblock <x> <y> <z> <block>" );
        return;
    }
    std::string err;
    if ( !dbgcmd::setblock( state, glm::ivec3( static_cast<int>( floor( pos.x ) ), static_cast<int>( floor( pos.y ) ),
                                             static_cast<int>( floor( pos.z ) ) ),
                            args[ 4 ].c_str( ), &err ) ) {
        chat_err( state, err );
    }
}

static void cmd_fill( RepGameState &state, const std::vector<std::string> &args ) {
    if ( args.size( ) != 8 ) {
        chat_err( state, "Usage: /fill <x1> <y1> <z1> <x2> <y2> <z2> <block>" );
        return;
    }
    glm::dvec3 a, b;
    if ( !chat_parse_pos3( state, args, 1, a ) || !chat_parse_pos3( state, args, 4, b ) ) {
        chat_err( state, "Usage: /fill <x1> <y1> <z1> <x2> <y2> <z2> <block>" );
        return;
    }
    std::string err;
    if ( !dbgcmd::fill( state, glm::ivec3( static_cast<int>( floor( a.x ) ), static_cast<int>( floor( a.y ) ),
                                         static_cast<int>( floor( a.z ) ) ),
                        glm::ivec3( static_cast<int>( floor( b.x ) ), static_cast<int>( floor( b.y ) ),
                                    static_cast<int>( floor( b.z ) ) ),
                        args[ 7 ].c_str( ), &err ) ) {
        chat_err( state, err );
    }
}

static void cmd_summon( RepGameState &state, const std::vector<std::string> &args ) {
    if ( args.size( ) != 2 && args.size( ) != 5 ) {
        chat_err( state, "Usage: /summon <mob> [x y z]" );
        return;
    }
    glm::dvec3 pos;
    if ( args.size( ) == 5 ) {
        if ( !chat_parse_pos3( state, args, 2, pos ) ) {
            chat_err( state, "Usage: /summon <mob> [x y z]" );
            return;
        }
    } else {
        // Three blocks ahead along the camera look, at feet level.
        pos = chat_feet( state ) + glm::dvec3( state.camera.look ) * 3.0;
    }
    std::string err;
    if ( !dbgcmd::mob( state, args[ 1 ].c_str( ), pos, &err ) ) {
        chat_err( state, err );
    }
}

static void cmd_name( RepGameState &state, const std::vector<std::string> &args ) {
    if ( args.size( ) != 2 ) {
        chat_err( state, "Usage: /name <new name>" );
        return;
    }
    if ( !chat_valid_name( args[ 1 ] ) ) {
        chat_err( state, "Invalid name - 1-16 chars of [A-Za-z0-9_]" );
        return;
    }
    // Persist the requested name (player.dat saves state.player_name on
    // exit); the server may dedupe it to a different effective spelling.
    state.player_name = args[ 1 ];
    if ( state.multiplayer.is_active( ) ) {
        state.multiplayer.send_player_name( state.player_name );
        chat_info( state, "Requested the name " + state.player_name );
    } else {
        chat_info( state, "Name set to " + state.player_name );
    }
}

static void cmd_list( RepGameState &state, const std::vector<std::string> &args ) {
    if ( args.size( ) != 1 ) {
        chat_err( state, "Usage: /list" );
        return;
    }
    if ( !state.multiplayer.is_active( ) ) {
        chat_info( state, "Players online (1): " + state.player_name );
        return;
    }
    std::string names;
    int count = 0;
    const std::string *self = state.multiplayer.name_of( state.multiplayer.self_player_id );
    names += self != nullptr ? *self : state.player_name;
    count++;
    for ( const auto &pair : state.multiplayer.player_names ) {
        if ( pair.first == state.multiplayer.self_player_id ) {
            continue;
        }
        names += ", " + pair.second;
        count++;
    }
    chat_info( state, "Players online (" + std::to_string( count ) + "): " + names );
}

static void cmd_msg( RepGameState &state, const std::vector<std::string> &args ) {
    if ( args.size( ) < 3 ) {
        chat_err( state, "Usage: /msg <player> <message...>" );
        return;
    }
    if ( !state.multiplayer.is_active( ) ) {
        chat_err( state, "Not connected to a server" );
        return;
    }
    const std::string text = chat_tail( args, 2 );
    if ( text.empty( ) ) {
        chat_err( state, "Usage: /msg <player> <message...>" );
        return;
    }
    // The server resolves the target (case-insensitive, plus its
    // canonical spelling in the echo) and reports "No player named X".
    state.multiplayer.send_chat( CHAT_KIND_WHISPER, args[ 1 ], text );
}

// /ai [prompt|stop|undo] — hand a build request to the attached agent
// (docs/mcp.md). The prompt is a local echo only; the agent picks it up
// through next_request.
static void cmd_ai( RepGameState &state, const std::vector<std::string> &args ) {
    if ( args.size( ) == 1 ) {
        chat_info( state, mcp::status_text( state ) );
        if ( !state.mcp.request_queue.empty( ) ) {
            chat_info( state, std::to_string( state.mcp.request_queue.size( ) ) + " request(s) queued" );
        }
        return;
    }
    if ( args.size( ) == 2 && strcasecmp( args[ 1 ].c_str( ), "stop" ) == 0 ) {
        mcp::stop_request( state );
        chat_info( state, "AI: request cancelled — the agent's edits are refused until it calls next_request" );
        return;
    }
    if ( args.size( ) == 2 && strcasecmp( args[ 1 ].c_str( ), "undo" ) == 0 ) {
        mcp::undo_latest( state );
        return;
    }
    const std::string prompt = chat_tail( args, 1 );
    if ( prompt.empty( ) ) {
        chat_err( state, "Usage: /ai <prompt>|stop|undo" );
        return;
    }
    std::string err;
    if ( !mcp::queue_prompt( state, prompt, &err ) ) {
        chat_err( state, "AI: " + err );
        return;
    }
    chat_info( state, "You -> AI: " + prompt );
}

// /mcp [on|off|config] — the opt-in agent socket (docs/mcp.md). On
// non-REPGAME_MCP builds mcp::start fails with the Linux-only message.
static void cmd_mcp( RepGameState &state, const std::vector<std::string> &args ) {
    if ( args.size( ) == 1 ) {
        chat_info( state, mcp::status_text( state ) );
        return;
    }
    if ( args.size( ) != 2 ) {
        chat_err( state, "Usage: /mcp [on|off|config]" );
        return;
    }
    if ( strcasecmp( args[ 1 ].c_str( ), "on" ) == 0 ) {
        std::string err;
        if ( !mcp::start( state, &err ) ) {
            chat_err( state, "MCP: " + err );
            return;
        }
        state.mcp.enabled = true;
        chat_info( state, "MCP on " + state.mcp.socket_path + " (saved — /mcp off stops it)" );
    } else if ( strcasecmp( args[ 1 ].c_str( ), "off" ) == 0 ) {
        mcp::stop( state );
        state.mcp.enabled = false;
        chat_info( state, "MCP off" );
    } else if ( strcasecmp( args[ 1 ].c_str( ), "config" ) == 0 ) {
        // The snippet can exceed CHAT_TEXT_MAX — split on the env tail.
        const std::string text = mcp::config_snippet( state );
        for ( size_t i = 0; i < text.size( ); i += CHAT_TEXT_MAX - 8 ) {
            chat_info( state, text.substr( i, CHAT_TEXT_MAX - 8 ) );
        }
    } else {
        chat_err( state, "Usage: /mcp [on|off|config]" );
    }
}

static void cmd_me( RepGameState &state, const std::vector<std::string> &args ) {
    const std::string text = chat_tail( args, 1 );
    if ( text.empty( ) ) {
        chat_err( state, "Usage: /me <action...>" );
        return;
    }
    if ( state.multiplayer.is_active( ) ) {
        state.multiplayer.send_chat( CHAT_KIND_EMOTE, "", text );
    } else {
        state.chat.push( CHAT_KIND_EMOTE, state.player_name, "", text, state.tick_number );
    }
}

const ChatCmd CHAT_COMMANDS_TABLE[ 25 ] = {
    { "help", "", "/help [command]", "List commands, or one command's usage.", cmd_help },
    { "clear", "", "/clear", "Clear the chat log.", cmd_clear },
    { "pos", "", "/pos", "Where you are: feet position, block, chunk, facing.", cmd_pos },
    { "tp", "teleport", "/tp <x> <y> <z> | /tp <player>", "Teleport to feet coords or a player ('~' = current).", cmd_tp },
    { "repheim", "", "/repheim", "Travel to repheim (the new-terrain overworld band).", cmd_repheim },
    { "nether", "", "/nether", "Travel to the nether as if through a portal (x/z /8) - no portal built.", cmd_nether },
    { "overworld", "", "/overworld", "Travel to the overworld as if through a portal (x/z *8 from the nether, respawn point from the end) - no portal built.", cmd_overworld },
    { "end", "", "/end", "Travel to the end's fixed arrival pad (leave via its fountain or /overworld to return to your respawn point).", cmd_end },
    { "spawn", "", "/spawn", "Teleport to the world spawn column (0,0 topmost ground).", cmd_spawn },
    { "kill", "respawn", "/kill", "Die and return to your respawn point (bed or world spawn).", cmd_kill },
    { "give", "", "/give <item> [count]", "Add items to the hotbar like a pickup.", cmd_give },
    { "gamemode", "gm", "/gamemode <survival|creative>", "Switch game mode (s/c/0/1 also work).", cmd_gamemode },
    { "time", "", "/time <set <ticks|day|noon|night|midnight>|add <ticks|day>>", "Set or add to the world clock.", cmd_time },
    { "weather", "", weather_usage_string( ), "Set or query the weather.", cmd_weather },
    { "fly", "", "/fly [on|off]", "Toggle flight.", cmd_fly },
    { "peaceful", "", "/peaceful <on|off>", "Toggle hostile-mob immunity + regen.", cmd_peaceful },
    { "setblock", "", "/setblock <x> <y> <z> <block>", "Place one block ('~' = current pos).", cmd_setblock },
    { "fill", "", "/fill <x1> <y1> <z1> <x2> <y2> <z2> <block>", "Fill an inclusive box (<= 65536 cells).", cmd_fill },
    { "summon", "", "/summon <mob> [x y z]", "Spawn a mob (default: 3 blocks ahead).", cmd_summon },
    { "name", "", "/name <new name>", "Set your display name (persisted).", cmd_name },
    { "list", "", "/list", "Who is online.", cmd_list },
    { "msg", "w,tell", "/msg <player> <message...>", "Whisper to one player.", cmd_msg },
    { "me", "", "/me <action...>", "Emote: * <name> <action>.", cmd_me },
    { "mcp", "", "/mcp [on|off|config]", "The agent socket: status, toggle, or a client config snippet.", cmd_mcp },
    { "ai", "", "/ai <prompt>|stop|undo", "Hand a build request to the attached MCP agent.", cmd_ai },
};

const std::vector<std::string> &chat_command_names( ) {
    static const std::vector<std::string> names = [ ] {
        std::vector<std::string> out;
        for ( const ChatCmd &c : CHAT_COMMANDS_TABLE ) {
            out.emplace_back( c.name );
            for ( const char *p = c.aliases; *p; ) {
                const char *comma = strchr( p, ',' );
                const size_t len = comma ? static_cast<size_t>( comma - p ) : strlen( p );
                out.emplace_back( p, len );
                p += len + ( comma ? 1 : 0 );
            }
        }
        std::sort( out.begin( ), out.end( ) );
        out.erase( std::unique( out.begin( ), out.end( ) ), out.end( ) );
        return out;
    }( );
    return names;
}

void chat_run_command( RepGameState &state, const std::string &cmdline ) {
    std::vector<std::string> args;
    size_t i = 0;
    while ( i < cmdline.size( ) ) {
        while ( i < cmdline.size( ) && cmdline[ i ] == ' ' ) {
            i++;
        }
        const size_t start = i;
        while ( i < cmdline.size( ) && cmdline[ i ] != ' ' ) {
            i++;
        }
        if ( i > start ) {
            args.push_back( cmdline.substr( start, i - start ) );
        }
    }
    if ( args.empty( ) ) {
        return;
    }
    for ( const ChatCmd &c : CHAT_COMMANDS_TABLE ) {
        if ( strcasecmp( args[ 0 ].c_str( ), c.name ) == 0 ) {
            c.fn( state, args );
            return;
        }
        for ( const char *p = c.aliases; *p; ) {
            const char *comma = strchr( p, ',' );
            const size_t len = comma ? static_cast<size_t>( comma - p ) : strlen( p );
            const bool match = args[ 0 ].size( ) == len && strncasecmp( args[ 0 ].c_str( ), p, len ) == 0;
            if ( match ) {
                c.fn( state, args );
                return;
            }
            p += len + ( comma ? 1 : 0 );
        }
    }
    chat_err( state, "Unknown command /" + args[ 0 ] + " - try /help" );
}
