#include "common/mp_test.hpp"
#include "common/harness/debug_commands.hpp"
#include "common/utils/env_config.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <map>

#include "common/RepGame.hpp"
#include "common/armor.hpp"
#include "common/chunk.hpp"
#include "common/item.hpp"
#include "common/vehicles.hpp"
#include "common/mobs.hpp"
#include "common/multiplayer.hpp"
#include "common/net_entities.hpp"
#include "common/constants_inventory.hpp"

// ---------------------------------------------------------------------------
// File/env plumbing — all state lives in these globals; nothing runs unless
// REPGAME_MP_DUMP is set (init() opens the files lazily so an early call is
// harmless before the paths exist).
// ---------------------------------------------------------------------------

static FILE *g_dump = nullptr;
static FILE *g_ctl = nullptr;
static long g_ctl_off = 0;
static int g_dump_every = 5;
static bool g_ready_sent = false;
static bool g_inited = false;
// `mode survival` pins survival + walking player state every tick so the
// REPGAME_FLY camera pin (which re-asserts no_clip/flying each tick) can't
// undo it — the flags are read in draw_frame after tick().
static bool g_force_survival = false;

bool mp_test::active( ) {
    return g_inited && g_dump != nullptr;
}

static void jput( const char *fmt, ... ) {
    va_list ap;
    va_start( ap, fmt );
    vfprintf( g_dump, fmt, ap );
    va_end( ap );
}

static void jflush( ) {
    fputc( '\n', g_dump );
    fflush( g_dump );
}

// 64-bit net ids serialize as decimal strings (JSON numbers lose precision).
static void jnet_id( const NetEntityId id ) {
    jput( "\"%llu\"", static_cast<unsigned long long>( id ) );
}

void mp_test::event( RepGameState *state, const char *name, const char *fmt, ... ) {
    if ( !g_inited ) {
        // entities.tick runs before mp_test::tick — events emitted that early
        // (e.g. the first VIEW) must not be lost to lazy init.
        init( );
    }
    if ( g_dump == nullptr ) {
        return;
    }
    jput( "{\"type\":\"event\",\"tick\":%ld,\"name\":\"%s\"", state != nullptr ? state->tick_number : 0L, name );
    if ( fmt != nullptr && fmt[ 0 ] != '\0' ) {
        jput( ",\"detail\":{" );
        va_list ap;
        va_start( ap, fmt );
        vfprintf( g_dump, fmt, ap );
        va_end( ap );
        jput( "}" );
    }
    jput( "}" );
    jflush( );
}

// JSON string escaping for event details that carry free text (chat lines
// can contain " and \). Escapes the two required chars; control bytes are
// already impossible (chat_sanitize_text strips them at both ends).
static std::string jescape( const std::string &s ) {
    std::string out;
    out.reserve( s.size( ) );
    for ( const char c : s ) {
        if ( c == '"' || c == '\\' ) {
            out += '\\';
        }
        out += c;
    }
    return out;
}

void mp_test::chat_received( RepGameState *state, const NetChatPayload &p ) {
    event( state, "chat_received", "\"kind\":%u,\"from\":\"%s\",\"target\":\"%s\",\"text\":\"%s\"",
           p.kind, jescape( p.from ).c_str( ), jescape( p.target ).c_str( ), jescape( p.text ).c_str( ) );
}

// The name lookups and world-action commands live in
// common/harness/debug_commands.cpp so the REPGAME_SCRIPT runner can reuse
// them — mp_test keeps its own parsing and REPGAME_MP_DUMP event stream.

// --- State dump ------------------------------------------------------------

void mp_test::dump_state( RepGameState &state, const char *tag ) {
    if ( g_dump == nullptr ) {
        return;
    }
    NetEntities &net = state.multiplayer.entities;
    jput( "{\"type\":\"state\",\"tick\":%ld,\"session\":\"%u\",\"connected\":%d,\"world_time\":%ld,\"weather\":\"%s\"",
          state.tick_number, net.session( ), net.connected( ) ? 1 : 0, state.world_time,
          weather_profile( state.weather.kind )->name );
    if ( tag != nullptr ) {
        jput( ",\"tag\":\"%s\"", tag );
    }
    jput( ",\"pos\":[%.4f,%.4f,%.4f]", state.camera.pos.x, state.camera.pos.y, state.camera.pos.z );
    jput( ",\"health\":%.3f,\"dead\":%d,\"air_ticks\":%d", state.vitals.health, state.vitals.dead ? 1 : 0, state.vitals.air_ticks );
    // The requested display name (server-deduped spelling lives in
    // player_names[self_player_id]) plus the whole name table.
    jput( ",\"name\":\"%s\"", jescape( state.player_name ).c_str( ) );
    {
        const Vehicles::Vehicle *ridden =
            state.camera.riding_vehicle != 0 ? state.world.vehicles.find( state.camera.riding_vehicle ) : nullptr;
        jput( ",\"riding_vehicle\":" );
        jnet_id( ridden != nullptr ? ridden->net.id : 0 );
    }
    jput( ",\"players\":[" );
    {
        bool first_name = true;
        for ( const auto &pair : state.multiplayer.player_names ) {
            jput( "%s\"%s\"", first_name ? "" : ",", jescape( pair.second ).c_str( ) );
            first_name = false;
        }
    }
    jput( "]" );

    // Equipped armor per slot (head, chest, legs, feet) — "" when empty.
    jput( ",\"armor\":[" );
    for ( int i = 0; i < ARMOR_SLOT_COUNT; i++ ) {
        const char *n = state.armor[ i ].quantity > 0 ? item_name( state.armor[ i ].item_id ) : nullptr;
        jput( "%s\"%s\"", i == 0 ? "" : ",", n != nullptr ? n : "" );
    }
    jput( "]" );

    // Inventory totals (hotbar + survival) keyed by item name.
    std::map<ItemID, int> inv;
    InventorySlot bar[ HOTBAR_WIDTH * HOTBAR_HEIGHT ];
    state.hotbar.saveInventory( bar );
    for ( const InventorySlot &s : bar ) {
        if ( s.item_id != LAST_BLOCK_ID && s.quantity > 0 ) {
            inv[ s.item_id ] += s.quantity;
        }
    }
    const InventorySlot *slots = state.survival_inventory.getSlots( );
    for ( int i = 0; i < SURVIVAL_INVENTORY_WIDTH * SURVIVAL_INVENTORY_HEIGHT; i++ ) {
        if ( slots[ i ].item_id != LAST_BLOCK_ID && slots[ i ].quantity > 0 ) {
            inv[ slots[ i ].item_id ] += slots[ i ].quantity;
        }
    }
    jput( ",\"inventory\":{" );
    bool first = true;
    for ( const auto &pair : inv ) {
        const char *n = item_name( pair.first );
        jput( "%s\"%s\":%d", first ? "" : ",", n != nullptr ? n : "?", pair.second );
        first = false;
    }
    jput( "}" );

    jput( ",\"items\":[" );
    first = true;
    for ( const ItemEntities::ItemEntity &it : state.world.items.debug_items( ) ) {
        float yaw, bob;
        ItemEntities::render_pose( it, 0.0f, &yaw, &bob );
        jput( "%s{\"net_id\":", first ? "" : "," );
        jnet_id( it.net.id );
        jput( ",\"remote\":%d,\"pickup_pending\":%d,\"item\":%d,\"item_name\":\"%s\",\"count\":%d,"
              "\"pos\":[%.4f,%.4f,%.4f],\"vel\":[%.4f,%.4f,%.4f],\"age\":%d,\"grounded\":%d,\"in_water\":%d,"
              "\"spin_seed\":%.5f,\"yaw\":%.4f,\"bob\":%.4f}",
              it.net.mirror ? 1 : 0, it.pickup_pending ? 1 : 0, static_cast<int>( it.item ),
              item_name( it.item ) != nullptr ? item_name( it.item ) : "?", it.count,
              it.pos.x, it.pos.y, it.pos.z, it.vel.x, it.vel.y, it.vel.z,
              it.age_ticks, it.grounded, it.in_water, it.spin_seed, yaw, bob );
        first = false;
    }
    jput( "]" );

    jput( ",\"mobs\":[" );
    first = true;
    for ( const auto &m : state.world.mobs.debug_mobs( ) ) {
        jput( "%s{\"net_id\":", first ? "" : "," );
        jnet_id( m.net.id );
        jput( ",\"remote\":%d,\"uid\":%u,\"type\":%d,\"type_name\":\"%s\",\"variant\":%d,"
              "\"pos\":[%.4f,%.4f,%.4f],\"vel\":[%.4f,%.4f,%.4f],\"yaw\":%.3f,\"health\":%.3f,"
              "\"ai_state\":%d,\"hurt_ticks\":%d,\"death_ticks\":%d,\"fuse_ticks\":%d,"
              "\"walk_dist\":%.4f,\"leg_amp\":%.4f,\"head_yaw\":%.3f,\"head_pitch\":%.3f,"
              "\"sneak\":%.3f,\"despawnable\":%d,\"targeting\":%d,\"sheared\":%d,\"net_flags\":%u,"
              "\"held_item\":%d,\"seated\":%d,\"swinging\":%d,\"swing_phase\":%.3f,\"riding_vehicle\":",
              m.net.mirror ? 1 : 0, m.uid, static_cast<int>( m.type ), mob_types[ m.type ].name, m.variant,
              m.pos.x, m.pos.y, m.pos.z, m.vel.x, m.vel.y, m.vel.z, m.yaw, m.health,
              m.ai_state, m.hurt_ticks, m.death_ticks, m.fuse_ticks,
              m.walk_dist, m.leg_amp, m.head_yaw, m.head_pitch,
              m.sneak, m.despawnable, m.targeting, m.sheared, m.net_flags,
              static_cast<int>( m.held_item ), m.seated, m.swing.held ? 1 : 0, m.swing.phase );
        jnet_id( state.world.avatar_riding_vehicle_of_uid( m.uid ) );
        // Remote avatars: the streamed armor pieces (item names per slot,
        // "" = empty) — what update_render draws on the avatar.
        if ( m.uid != 0 ) {
            jput( ",\"armor\":[" );
            for ( int i = 0; i < ARMOR_SLOT_COUNT; i++ ) {
                const char *n = item_id_valid( m.armor_items[ i ] ) ? item_name( m.armor_items[ i ] ) : nullptr;
                jput( "%s\"%s\"", i == 0 ? "" : ",", n != nullptr ? n : "" );
            }
            jput( "]" );
        }
        jput( "}" );
        first = false;
    }
    jput( "]" );

    jput( ",\"bodies\":[" );
    first = true;
    for ( const BlockBodies::Body &b : state.world.bodies.debug_bodies( ) ) {
        const long fuse_left = b.kind == BlockBodies::BODY_PRIMED_TNT
                                   ? b.fuse_ticks - ( state.tick_number - b.fuse_start_tick )
                                   : 0;
        jput( "%s{\"net_id\":", first ? "" : "," );
        jnet_id( b.net.id );
        jput( ",\"remote\":%d,\"kind\":%d,\"block\":%d,"
              "\"pos\":[%.4f,%.4f,%.4f],\"vel\":[%.4f,%.4f,%.4f],\"grounded\":%d,\"fuse_left\":%ld}",
              b.net.mirror ? 1 : 0, static_cast<int>( b.kind ), static_cast<int>( b.state.id ),
              b.min.x, b.min.y, b.min.z, b.vel.x, b.vel.y, b.vel.z, b.grounded, fuse_left );
        first = false;
    }
    jput( "]" );

    jput( ",\"vehicles\":[" );
    first = true;
    for ( const Vehicles::Vehicle &c : state.world.vehicles.debug_vehicles( ) ) {
        jput( "%s{\"net_id\":", first ? "" : "," );
        jnet_id( c.net.id );
        jput( ",\"type\":\"%s\",\"remote\":%d,\"on_rail\":%d,\"hurt_ticks\":%d,\"yaw\":%.3f,\"rider\":%u,"
              "\"pos\":[%.4f,%.4f,%.4f],\"vel\":[%.4f,%.4f,%.4f]}",
              vehicle_type_def( c.type ).name,
              c.net.mirror ? 1 : 0, c.on_rail ? 1 : 0, c.hurt_ticks, static_cast<double>( c.yaw ), c.rider_session,
              c.pos.x, c.pos.y, c.pos.z, c.vel.x, c.vel.y, c.vel.z );
        first = false;
    }
    jput( "]" );

    jput( ",\"arrows\":[" );
    first = true;
    for ( const ArrowEntities::Arrow &a : state.world.arrows.debug_arrows( ) ) {
        jput( "%s{\"net_id\":", first ? "" : "," );
        jnet_id( a.net.id );
        jput( ",\"remote\":%d,\"stuck\":%d,"
              "\"stuck_cell\":[%d,%d,%d],"
              "\"pos\":[%.4f,%.4f,%.4f],\"vel\":[%.4f,%.4f,%.4f],\"age\":%d}",
              a.net.mirror ? 1 : 0, a.stuck, a.stuck_cell.x, a.stuck_cell.y, a.stuck_cell.z,
              a.pos.x, a.pos.y, a.pos.z, a.vel.x, a.vel.y, a.vel.z, a.age_ticks );
        first = false;
    }
    jput( "]" );

    int owners, viewers;
    net.role_counts( &owners, &viewers );
    jput( ",\"roles\":{\"owner\":%d,\"viewer\":%d}", owners, viewers );
    // Simulation-authority tallies: events the drains ran vs dropped for
    // non-owned target cells (both queues, cumulative), plus queued total.
    jput( ",\"sim\":{\"run\":%ld,\"dropped\":%ld,\"queued\":%u}", state.sim_events_run, state.sim_events_dropped,
          static_cast<unsigned>( state.blockUpdateQueue.event_count( ) + state.redstoneQueue.event_count( ) ) );
    // Near-player spawner outcome tally — which gate eats the attempts.
    {
        const MobSpawnDiag &sd = state.world.mobs.spawner_diag( );
        jput( ",\"spawner\":{\"attempts\":%ld,\"no_floor\":%ld,\"no_headroom\":%ld,\"not_live\":%ld,"
              "\"not_owned\":%ld,\"light_unsettled\":%ld,\"too_bright\":%ld,\"bad_floor\":%ld,\"spawned\":%ld}",
              sd.attempts, sd.no_floor, sd.no_headroom, sd.not_live, sd.not_owned, sd.light_unsettled, sd.too_bright, sd.bad_floor, sd.spawned );
    }
    jput( "}" );
    jflush( );
}

// --- Command execution -----------------------------------------------------

static void cmd_error( RepGameState &state, const char *line ) {
    mp_test::event( &state, "cmd_error", "\"line\":\"%.120s\"", line );
}

static void run_cmd( RepGameState &state, char *line ) {
    // `chat <rest>` goes to the chat box's real submit path with the raw
    // remainder (spaces preserved) — it can't ride the tokenizing below.
    if ( strncmp( line, "chat", 4 ) == 0 && ( line[ 4 ] == '\0' || line[ 4 ] == ' ' || line[ 4 ] == '\t' ) ) {
        const char *rest = line + 4;
        while ( *rest == ' ' || *rest == '\t' ) {
            rest++;
        }
        chat_submit( state, rest );
        return;
    }
    // Tokenize on whitespace.
    char *argv[ 16 ];
    int argc = 0;
    for ( char *tok = strtok( line, " \t" ); tok != nullptr && argc < 16; tok = strtok( nullptr, " \t" ) ) {
        argv[ argc++ ] = tok;
    }
    if ( argc == 0 ) {
        return;
    }
    const char *cmd = argv[ 0 ];
    std::string err;

    if ( strcmp( cmd, "goto" ) == 0 && argc == 4 ) {
        dbgcmd::goto_( state, glm::dvec3( atof( argv[ 1 ] ), atof( argv[ 2 ] ), atof( argv[ 3 ] ) ) );
        return;
    }
    if ( strcmp( cmd, "drop" ) == 0 && ( argc == 6 || argc == 9 ) ) {
        const glm::dvec3 pos( atof( argv[ 3 ] ), atof( argv[ 4 ] ), atof( argv[ 5 ] ) );
        const glm::dvec3 vel = argc == 9 ? glm::dvec3( atof( argv[ 6 ] ), atof( argv[ 7 ] ), atof( argv[ 8 ] ) )
                                        : glm::dvec3( 0.0 );
        if ( !dbgcmd::drop( state, argv[ 1 ], atoi( argv[ 2 ] ), pos, vel, &err ) ) {
            cmd_error( state, line );
        }
        return;
    }
    if ( strcmp( cmd, "mob" ) == 0 && argc == 5 ) {
        if ( !dbgcmd::mob( state, argv[ 1 ], glm::dvec3( atof( argv[ 2 ] ), atof( argv[ 3 ] ), atof( argv[ 4 ] ) ), &err ) ) {
            cmd_error( state, line );
        }
        return;
    }
    // cart x y z [vx vz] — spawn a minecart through the normal spawn path
    // (the debug `cart` command), with an optional horizontal velocity.
    // `vehicle <type> x y z [vx vz]` spawns any vehicle type by name.
    if ( strcmp( cmd, "cart" ) == 0 && ( argc == 4 || argc == 6 ) ) {
        const glm::dvec3 pos( atof( argv[ 1 ] ), atof( argv[ 2 ] ), atof( argv[ 3 ] ) );
        const glm::dvec2 vel = argc == 6 ? glm::dvec2( atof( argv[ 4 ] ), atof( argv[ 5 ] ) ) : glm::dvec2( 0.0 );
        if ( !dbgcmd::vehicle( state, "minecart", pos, vel, 0.0f, &err ) ) {
            cmd_error( state, line );
        }
        return;
    }
    if ( strcmp( cmd, "vehicle" ) == 0 && ( argc == 5 || argc == 7 ) ) {
        const glm::dvec3 pos( atof( argv[ 2 ] ), atof( argv[ 3 ] ), atof( argv[ 4 ] ) );
        const glm::dvec2 vel = argc == 7 ? glm::dvec2( atof( argv[ 5 ] ), atof( argv[ 6 ] ) ) : glm::dvec2( 0.0 );
        if ( !dbgcmd::vehicle( state, argv[ 1 ], pos, vel, 0.0f, &err ) ) {
            cmd_error( state, line );
        }
        return;
    }
    // carthit — one left-click on the cart nearest the camera: mirrors get
    // ENTITY_ACTION, owned vehicles take the local hit (same rules as the
    // player's real click path, including the client's game mode).
    if ( strcmp( cmd, "carthit" ) == 0 && argc == 1 ) {
        int best = -1;
        double best_dist = 1e9;
        const auto &vehicles = state.world.vehicles.debug_vehicles( );
        for ( size_t i = 0; i < vehicles.size( ); i++ ) {
            const double d = glm::length( vehicles[ i ].pos + glm::dvec3( 0.0, vehicle_type_def( vehicles[ i ].type ).height * 0.5, 0.0 ) - state.camera.pos );
            if ( d < best_dist ) {
                best_dist = d;
                best = static_cast<int>( i );
            }
        }
        if ( best < 0 ) {
            mp_test::event( &state, "cmd_error", "\"line\":\"carthit: no cart\"" );
            return;
        }
        const int result = state.world.vehicles.hit_interact( state, best, state.game_mode == GameMode_Survival, state.camera.pos );
        mp_test::event( &state, "carthit", "\"result\":%d,\"dist\":%g", result, best_dist );
        return;
    }
    // ride — mount the cart nearest the camera through the real click path:
    // multiplayer sends ENTITY_ACTION MOUNT and the pending request completes
    // on the server's COUNT state (watch for the vehicle_mounted event);
    // refused/occupied vehicles swallow the request. Single player mounts now.
    if ( strcmp( cmd, "ride" ) == 0 && argc == 1 ) {
        int best = -1;
        double best_dist = 1e9;
        const auto &vehicles = state.world.vehicles.debug_vehicles( );
        for ( size_t i = 0; i < vehicles.size( ); i++ ) {
            const double d = glm::length( vehicles[ i ].pos + glm::dvec3( 0.0, vehicle_type_def( vehicles[ i ].type ).height * 0.5, 0.0 ) - state.camera.pos );
            if ( d < best_dist ) {
                best_dist = d;
                best = static_cast<int>( i );
            }
        }
        if ( best < 0 ) {
            mp_test::event( &state, "cmd_error", "\"line\":\"ride: no cart\"" );
            return;
        }
        const bool ok = state.world.vehicles.multiplayer_mode( )
                            ? state.world.vehicles.request_mount( state, best )
                            : repgame_vehicle_mount( state, state.world.vehicles.id_at( best ) );
        mp_test::event( &state, "ride", "\"sent\":%d,\"dist\":%g", ok ? 1 : 0, best_dist );
        return;
    }
    // dismount — step off the ridden cart: the camera moves immediately and
    // multiplayer streams the parked state + ENTITY_ACTION DISMOUNT.
    if ( strcmp( cmd, "dismount" ) == 0 && argc == 1 ) {
        if ( state.camera.riding_vehicle == 0 ) {
            mp_test::event( &state, "cmd_error", "\"line\":\"dismount: not riding\"" );
            return;
        }
        repgame_vehicle_dismount( state );
        mp_test::event( &state, "dismount", "" );
        return;
    }
    // move sizeH angleH — pin the movement input like held WASD keys
    // (0 0 releases); paddles ridden boats from scenarios.
    if ( strcmp( cmd, "move" ) == 0 && argc == 3 ) {
        state.input.movement.sizeH = static_cast<float>( atof( argv[ 1 ] ) );
        state.input.movement.angleH = static_cast<float>( atof( argv[ 2 ] ) );
        // Latch through the fly/camera pin — it re-zeros movement each tick.
        state.camera.move_pin_set = 1;
        state.camera.move_pin_sizeH = state.input.movement.sizeH;
        state.camera.move_pin_angleH = state.input.movement.angleH;
        return;
    }
    if ( strcmp( cmd, "hit" ) == 0 && argc == 2 ) {
        if ( !dbgcmd::hit( state, strtoull( argv[ 1 ], nullptr, 10 ), &err ) ) {
            mp_test::event( &state, "cmd_error", "\"line\":\"hit: no mob with that net_id\"" );
        }
        return;
    }
    if ( strcmp( cmd, "feed" ) == 0 && ( argc == 4 || argc == 5 ) ) {
        if ( !dbgcmd::feed( state, glm::dvec3( atof( argv[ 1 ] ), atof( argv[ 2 ] ), atof( argv[ 3 ] ) ),
                          argc == 5 ? argv[ 4 ] : nullptr, &err ) ) {
            cmd_error( state, line );
        }
        return;
    }
    if ( strcmp( cmd, "shear" ) == 0 && argc == 4 ) {
        if ( !dbgcmd::shear( state, glm::dvec3( atof( argv[ 1 ] ), atof( argv[ 2 ] ), atof( argv[ 3 ] ) ), &err ) ) {
            cmd_error( state, line );
        }
        return;
    }
    if ( strcmp( cmd, "fall" ) == 0 && argc == 5 ) {
        if ( !dbgcmd::fall( state, argv[ 1 ], glm::ivec3( atoi( argv[ 2 ] ), atoi( argv[ 3 ] ), atoi( argv[ 4 ] ) ),
                          &err ) ) {
            cmd_error( state, line );
        }
        return;
    }
    if ( strcmp( cmd, "tnt" ) == 0 && argc == 4 ) {
        dbgcmd::tnt( state, glm::vec3( atof( argv[ 1 ] ), atof( argv[ 2 ] ), atof( argv[ 3 ] ) ), &err );
        return;
    }
    if ( strcmp( cmd, "shoot" ) == 0 && argc == 7 ) {
        if ( !dbgcmd::shoot( state, glm::dvec3( atof( argv[ 1 ] ), atof( argv[ 2 ] ), atof( argv[ 3 ] ) ),
                           glm::dvec3( atof( argv[ 4 ] ), atof( argv[ 5 ] ), atof( argv[ 6 ] ) ), &err ) ) {
            cmd_error( state, line );
        }
        return;
    }
    if ( strcmp( cmd, "setblock" ) == 0 && ( argc == 5 || argc == 6 ) ) {
        if ( !dbgcmd::setblock( state, glm::ivec3( atoi( argv[ 1 ] ), atoi( argv[ 2 ] ), atoi( argv[ 3 ] ) ), argv[ 4 ], &err,
                                argc == 6 ? static_cast<unsigned char>( atoi( argv[ 5 ] ) ) : 0 ) ) {
            cmd_error( state, line );
        }
        return;
    }
    if ( strcmp( cmd, "fill" ) == 0 && argc == 8 ) {
        if ( !dbgcmd::fill( state, glm::ivec3( atoi( argv[ 1 ] ), atoi( argv[ 2 ] ), atoi( argv[ 3 ] ) ),
                           glm::ivec3( atoi( argv[ 4 ] ), atoi( argv[ 5 ] ), atoi( argv[ 6 ] ) ), argv[ 7 ], &err ) ) {
            cmd_error( state, line );
        }
        return;
    }
    if ( strcmp( cmd, "press" ) == 0 && argc == 4 ) {
        // The real right-click button path (press write + queued release).
        repgame_press_button( state, glm::ivec3( atoi( argv[ 1 ] ), atoi( argv[ 2 ] ), atoi( argv[ 3 ] ) ) );
        mp_test::event( &state, "press", "\"pos\":[%d,%d,%d]", atoi( argv[ 1 ] ), atoi( argv[ 2 ] ), atoi( argv[ 3 ] ) );
        return;
    }
    if ( strcmp( cmd, "probe" ) == 0 && argc == 4 ) {
        const glm::ivec3 pos( atoi( argv[ 1 ] ), atoi( argv[ 2 ] ), atoi( argv[ 3 ] ) );
        const BlockState bs = state.world.get_loaded_block( pos );
        const char *n = bs.id == LAST_BLOCK_ID ? "unloaded" : block_definition_get_name( bs.id );
        mp_test::event( &state, "probe", "\"pos\":[%d,%d,%d],\"block\":%d,\"name\":\"%s\",\"rotation\":%d,\"power\":%d",
                        pos.x, pos.y, pos.z, static_cast<int>( bs.id ), n != nullptr ? n : "?", bs.rotation,
                        bs.current_redstone_power );
        return;
    }
    // boxprobe x0 y0 z0 x1 y1 z1 — one "boxprobe" event listing every
    // non-AIR cell in the box (unloaded cells report as "unloaded") — a
    // cheap bulk scan for a region too big to probe cell-by-cell.
    if ( strcmp( cmd, "boxprobe" ) == 0 && argc == 7 ) {
        const glm::ivec3 a( atoi( argv[ 1 ] ), atoi( argv[ 2 ] ), atoi( argv[ 3 ] ) );
        const glm::ivec3 b( atoi( argv[ 4 ] ), atoi( argv[ 5 ] ), atoi( argv[ 6 ] ) );
        const glm::ivec3 mn = glm::min( a, b );
        const glm::ivec3 mx = glm::max( a, b );
        const glm::ivec3 sz = mx - mn + glm::ivec3( 1 );
        if ( sz.x * sz.y * sz.z > 200000 ) {
            cmd_error( state, line );
            return;
        }
        std::string cells;
        int unloaded = 0;
        for ( int y = mn.y; y <= mx.y; y++ ) {
            for ( int z = mn.z; z <= mx.z; z++ ) {
                for ( int x = mn.x; x <= mx.x; x++ ) {
                    const BlockState bs = state.world.get_loaded_block( glm::ivec3( x, y, z ) );
                    if ( bs.id == AIR ) {
                        continue;
                    }
                    char one[ 160 ];
                    if ( bs.id == LAST_BLOCK_ID ) {
                        unloaded++;
                        snprintf( one, sizeof( one ), "%s{\"pos\":[%d,%d,%d],\"name\":\"unloaded\"}",
                                  cells.empty( ) ? "" : ",", x, y, z );
                    } else {
                        const char *n = block_definition_get_name( bs.id );
                        snprintf( one, sizeof( one ), "%s{\"pos\":[%d,%d,%d],\"id\":%d,\"name\":\"%s\",\"rot\":%d,\"power\":%d,\"disp\":%d}",
                                  cells.empty( ) ? "" : ",", x, y, z, static_cast<int>( bs.id ), n != nullptr ? n : "?",
                                  bs.rotation, bs.current_redstone_power, static_cast<int>( bs.display_id ) );
                    }
                    cells += one;
                }
            }
        }
        mp_test::event( &state, "boxprobe",
                        "\"box\":[%d,%d,%d,%d,%d,%d],\"unloaded\":%d,\"cells\":[%s]",
                        mn.x, mn.y, mn.z, mx.x, mx.y, mx.z, unloaded, cells.c_str( ) );
        return;
    }
    if ( strcmp( cmd, "role" ) == 0 && argc == 4 ) {
        const glm::ivec3 chunk( atoi( argv[ 1 ] ), atoi( argv[ 2 ] ), atoi( argv[ 3 ] ) );
        mp_test::event( &state, "role", "\"chunk\":[%d,%d,%d],\"role\":%d",
                        chunk.x, chunk.y, chunk.z, state.multiplayer.entities.role_of( chunk ) );
        return;
    }
    // copen/cclose/cset/cprobe: container-sync drivers + world-state probe.
    if ( strcmp( cmd, "copen" ) == 0 && argc == 5 ) {
        if ( !dbgcmd::copen( state, dbgcmd::container_from_name( argv[ 1 ] ),
                             glm::ivec3( atoi( argv[ 2 ] ), atoi( argv[ 3 ] ), atoi( argv[ 4 ] ) ), &err ) ) {
            cmd_error( state, line );
        }
        return;
    }
    if ( strcmp( cmd, "cclose" ) == 0 && argc == 5 ) {
        if ( !dbgcmd::cclose( state, dbgcmd::container_from_name( argv[ 1 ] ),
                              glm::ivec3( atoi( argv[ 2 ] ), atoi( argv[ 3 ] ), atoi( argv[ 4 ] ) ), &err ) ) {
            cmd_error( state, line );
        }
        return;
    }
    if ( strcmp( cmd, "cset" ) == 0 && argc == 8 ) {
        if ( !dbgcmd::cset( state, dbgcmd::container_from_name( argv[ 1 ] ),
                            glm::ivec3( atoi( argv[ 2 ] ), atoi( argv[ 3 ] ), atoi( argv[ 4 ] ) ), atoi( argv[ 5 ] ), argv[ 6 ],
                            atoi( argv[ 7 ] ), &err ) ) {
            cmd_error( state, line );
        }
        return;
    }
    if ( strcmp( cmd, "cprobe" ) == 0 && argc == 5 ) {
        const glm::ivec3 pos( atoi( argv[ 2 ] ), atoi( argv[ 3 ] ), atoi( argv[ 4 ] ) );
        const NetContainerKindDef *def = dbgcmd::container_from_name( argv[ 1 ] );
        ContainerContents cc;
        bool is_container = false;
        if ( !dbgcmd::cprobe( state, def, pos, &cc, &is_container, &err ) ) {
            cmd_error( state, line );
            return;
        }
        // {"kind":..,"pos":[..],"is":0/1,"rev":n,"slots":[{"name","count"}],"aux":[..]}
        std::string slots;
        for ( size_t i = 0; i < cc.slots.size( ); i++ ) {
            if ( cc.slots[ i ].item_id == LAST_BLOCK_ID || cc.slots[ i ].quantity <= 0 ) {
                continue;
            }
            const char *n = item_name( cc.slots[ i ].item_id );
            char one[ 128 ];
            snprintf( one, sizeof( one ), "%s{\"slot\":%zu,\"name\":\"%s\",\"count\":%d}", slots.empty( ) ? "" : ",", i,
                      n != nullptr ? n : "?", cc.slots[ i ].quantity );
            slots += one;
        }
        std::string aux;
        for ( size_t i = 0; i < cc.aux.size( ); i++ ) {
            char one[ 24 ];
            snprintf( one, sizeof( one ), "%s%d", aux.empty( ) ? "" : ",", cc.aux[ i ] );
            aux += one;
        }
        mp_test::event( &state, "cprobe",
                        "\"kind\":\"%s\",\"pos\":[%d,%d,%d],\"is\":%d,\"rev\":%u,\"slots\":[%s],\"aux\":[%s]", def->name, pos.x,
                        pos.y, pos.z, is_container ? 1 : 0, state.multiplayer.containers.last_revision( def->kind, pos ),
                        slots.c_str( ), aux.c_str( ) );
        return;
    }
    // signedit x y z [line1|line2|...] — open the editor on the sign,
    // inject the joined lines, and commit through the real close path so
    // the commit sends SIGN_TEXT like an Enter-to-save would.
    if ( strcmp( cmd, "signedit" ) == 0 && argc >= 4 ) {
        const glm::ivec3 pos( atoi( argv[ 1 ] ), atoi( argv[ 2 ] ), atoi( argv[ 3 ] ) );
        std::string joined;
        for ( int i = 4; i < argc; i++ ) {
            joined += i == 4 ? "" : " ";
            joined += argv[ i ];
        }
        repgame_open_sign_editor( state, pos );
        SignEditUi &edit = state.ui.sign_edit;
        size_t start = 0;
        for ( int li = 0; li < SIGN_LINES && start <= joined.size( ); li++ ) {
            const size_t bar = joined.find( '|', start );
            edit.text.lines[ li ] = joined.substr( start, bar == std::string::npos ? std::string::npos : bar - start );
            if ( bar == std::string::npos ) {
                break;
            }
            start = bar + 1;
        }
        repgame_close_sign_editor( state, true );
        return;
    }
    // signprobe x y z — dump the client's stored text for that sign.
    if ( strcmp( cmd, "signprobe" ) == 0 && argc == 4 ) {
        const glm::ivec3 pos( atoi( argv[ 1 ] ), atoi( argv[ 2 ] ), atoi( argv[ 3 ] ) );
        const SignText *text = state.world.get_sign_text( pos );
        std::string lines;
        if ( text != nullptr ) {
            for ( int li = 0; li < SIGN_LINES; li++ ) {
                lines += li ? "|" : "";
                lines += text->lines[ li ];
            }
        }
        mp_test::event( &state, "signprobe", "\"pos\":[%d,%d,%d],\"has\":%d,\"lines\":\"%s\"", pos.x, pos.y, pos.z,
                        text != nullptr ? 1 : 0, lines.c_str( ) );
        return;
    }
    if ( strcmp( cmd, "give" ) == 0 && ( argc == 2 || argc == 3 ) ) {
        if ( !dbgcmd::give( state, argv[ 1 ], argc == 3 ? atoi( argv[ 2 ] ) : 1, &err ) ) {
            cmd_error( state, line );
        }
        return;
    }
    if ( strcmp( cmd, "armor" ) == 0 && argc == 3 ) {
        if ( !dbgcmd::armor( state, argv[ 1 ], argv[ 2 ], &err ) ) {
            cmd_error( state, line );
        }
        mp_test::event( &state, "armor_result", "\"head\":%u,\"chest\":%u,\"legs\":%u,\"feet\":%u",
                        state.armor[ 0 ].item_id, state.armor[ 1 ].item_id, state.armor[ 2 ].item_id, state.armor[ 3 ].item_id );
        return;
    }
    if ( strcmp( cmd, "damage" ) == 0 && argc == 2 ) {
        const bool applied = RepGame::player_damage( state, static_cast<float>( atof( argv[ 1 ] ) ) );
        mp_test::event( &state, "damage_result", "\"applied\":%d,\"health\":%.3f,\"dead\":%d",
                        applied ? 1 : 0, state.vitals.health, state.vitals.dead ? 1 : 0 );
        return;
    }
    if ( strcmp( cmd, "eat" ) == 0 && argc == 1 ) {
        const bool applied = repgame_eat_food( state );
        mp_test::event( &state, "eat_result", "\"applied\":%d,\"health\":%.3f", applied ? 1 : 0, state.vitals.health );
        return;
    }
    if ( strcmp( cmd, "respawn" ) == 0 && argc == 1 ) {
        repgame_respawn( state );
        mp_test::event( &state, "respawn_result", "\"health\":%.3f", state.vitals.health );
        return;
    }
    if ( strcmp( cmd, "sleep" ) == 0 && argc == 4 ) {
        const glm::ivec3 pos( atoi( argv[ 1 ] ), atoi( argv[ 2 ] ), atoi( argv[ 3 ] ) );
        const bool slept = repgame_try_sleep( state, pos );
        mp_test::event( &state, "sleep_result", "\"slept\":%d,\"time\":%lld", slept ? 1 : 0, static_cast<long long>( state.world_time ) );
        return;
    }
    if ( strcmp( cmd, "mode" ) == 0 && argc == 2 ) {
        g_force_survival = strcasecmp( argv[ 1 ], "survival" ) == 0;
        state.game_mode = g_force_survival ? GameMode_Survival : GameMode_Creative;
        return;
    }
    if ( strcmp( cmd, "peaceful" ) == 0 && argc == 2 ) {
        if ( !dbgcmd::peaceful( state, argv[ 1 ], &err ) ) {
            cmd_error( state, line );
        }
        return;
    }
    // swing on|off — pin/release the held left button: the arm swing latches
    // onto NET_PLAYER_FLAG_SWINGING and the peer's avatar chops along.
    if ( strcmp( cmd, "swing" ) == 0 && argc == 2 ) {
        if ( !dbgcmd::swing( state, argv[ 1 ], &err ) ) {
            cmd_error( state, line );
        }
        return;
    }
    if ( strcmp( cmd, "time" ) == 0 && argc == 2 ) {
        dbgcmd::set_time( state, atol( argv[ 1 ] ) );
        return;
    }
    if ( strcmp( cmd, "weather" ) == 0 && ( argc == 2 || argc == 3 ) ) {
        if ( !dbgcmd::set_weather( state, argv[ 1 ], argc == 3 ? argv[ 2 ] : nullptr, &err ) ) {
            cmd_error( state, line );
        }
        return;
    }
    if ( strcmp( cmd, "dump" ) == 0 ) {
        mp_test::dump_state( state, argc >= 2 ? argv[ 1 ] : nullptr );
        return;
    }
    if ( strcmp( cmd, "quit" ) == 0 ) {
        mp_test::event( &state, "quit" );
        state.input.exitGame = true;
        return;
    }
    cmd_error( state, line );
}

// --- Per-tick driver --------------------------------------------------------

void mp_test::init( ) {
    if ( g_inited ) {
        return;
    }
    g_inited = true;
    const char *dump_path = env_get( "REPGAME_MP_DUMP" );
    if ( dump_path == nullptr || dump_path[ 0 ] == '\0' ) {
        return;
    }
    g_dump = fopen( dump_path, "a" );
    const int n = env_int( "REPGAME_MP_DUMP_EVERY", 0 );
    if ( n > 0 ) {
        g_dump_every = n;
    }
}

void mp_test::tick( RepGameState &state ) {
    if ( !g_inited ) {
        init( );
    }
    if ( g_dump == nullptr ) {
        return;
    }

    // Drain newly appended complete lines from the ctl file (opened lazily —
    // the driver may create it after the client starts).
    if ( g_ctl == nullptr ) {
        if ( const char *ctl_path = env_get( "REPGAME_MP_CTL" ) ) {
            g_ctl = fopen( ctl_path, "r" );
        }
    }
    if ( g_ctl != nullptr ) {
        fseek( g_ctl, g_ctl_off, SEEK_SET );
        clearerr( g_ctl );
        char buf[ 512 ];
        long off = g_ctl_off;
        while ( fgets( buf, sizeof( buf ), g_ctl ) != nullptr ) {
            const size_t len = strlen( buf );
            if ( len > 0 && buf[ len - 1 ] != '\n' && !feof( g_ctl ) ) {
                break; // line longer than the buffer — leave it for next tick
            }
            if ( len > 0 && buf[ len - 1 ] != '\n' ) {
                break; // partial line still being written — retry next tick
            }
            off += static_cast<long>( len );
            buf[ strcspn( buf, "\r\n" ) ] = '\0';
            if ( buf[ 0 ] != '\0' ) {
                run_cmd( state, buf );
            }
        }
        g_ctl_off = off;
    }

    if ( g_force_survival ) {
        state.game_mode = GameMode_Survival;
        state.input.no_clip = false;
        state.input.player_flying = false;
    }

    // `ready`: connected + WELCOME + the camera's chunk is live + at least
    // one CHUNK_ROLE grant was applied.
    if ( !g_ready_sent ) {
        const NetEntities &net = state.multiplayer.entities;
        const glm::ivec3 cam_block( glm::floor( state.camera.pos ) );
        if ( net.connected( ) && net.role_count( ) > 0 && state.world.get_loaded_block( cam_block ).id != LAST_BLOCK_ID ) {
            g_ready_sent = true;
            event( &state, "ready", "\"session\":\"%u\"", net.session( ) );
        }
    }

    if ( state.tick_number % g_dump_every == 0 ) {
        dump_state( state );
    }
}
