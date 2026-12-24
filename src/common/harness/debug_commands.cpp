#include "common/harness/debug_commands.hpp"

#include <cstdlib>
#include <cstring>
#include <strings.h>

#include "common/RepGame.hpp"
#include "common/constants_sim.hpp" // UPS_RATE
#include "common/weather.hpp"
#include "common/armor.hpp"
#include "common/block_update_events/PlayerBlockPlacedEvent.hpp"
#include "common/block_update_events/schedule.hpp"
#include "common/block_update_events/TntExplodeEvent.hpp"
#include "common/item.hpp"
#include "common/hopper_sim.hpp"
#include "common/multiplayer.hpp"
#include "common/net_entities.hpp"
#include "common/constants_inventory.hpp"

// Same name lookup item_entities uses for REPGAME_ITEM_TEST: every defined
// block name plus the pure item names, case-insensitive.
ItemID dbgcmd::item_from_name( const char *name ) {
    for ( unsigned int id = 0; id < static_cast<unsigned int>( LAST_BLOCK_ID ); id++ ) {
        if ( !block_id_defined( id ) ) {
            continue;
        }
        const char *n = block_definition_get_name( static_cast<BlockID>( id ) );
        if ( n != nullptr && strcasecmp( n, name ) == 0 ) {
            return id;
        }
    }
    for ( ItemID id = ITEM_ID_BASE; id < ITEM_ID_END; id++ ) {
        const char *n = item_name( id );
        if ( n != nullptr && strcasecmp( n, name ) == 0 ) {
            return id;
        }
    }
    return LAST_BLOCK_ID;
}

BlockID dbgcmd::block_from_name( const char *name ) {
    char *end = nullptr;
    const long id = strtol( name, &end, 10 );
    if ( end != name && *end == '\0' && id >= 0 && id < static_cast<long>( LAST_BLOCK_ID ) &&
         block_id_defined( static_cast<unsigned int>( id ) ) ) {
        return static_cast<BlockID>( id );
    }
    return static_cast<BlockID>( item_from_name( name ) );
}

MobType dbgcmd::mob_from_name( const char *name ) {
    for ( int t = 0; t < MOB_TYPE_COUNT; t++ ) {
        if ( mob_types[ t ].name != nullptr && strcasecmp( mob_types[ t ].name, name ) == 0 ) {
            return static_cast<MobType>( t );
        }
    }
    return MOB_TYPE_COUNT;
}

bool dbgcmd::loader_idle( const ChunkLoader &loader ) {
    LoaderDebugStats s;
    loader.debug_loader_stats( &s );
    return s.chunks_loading == 0 && s.terrain_queued == 0 && s.terrain_results == 0 && s.light_jobs == 0 && s.light_pending == 0 &&
           s.light_dirty == 0 && s.light_bfs_active == 0 && s.light_seeds == 0 && s.light_stale_count == 0;
}

void dbgcmd::goto_( RepGameState &state, const glm::dvec3 &pos ) {
    RepGame::mp_test_goto( state, pos );
}

bool dbgcmd::drop( RepGameState &state, const char *item, int count, const glm::dvec3 &pos, const glm::dvec3 &vel, std::string *err ) {
    const ItemID id = item_from_name( item );
    if ( id == LAST_BLOCK_ID ) {
        *err = std::string( "unknown item " ) + item;
        return false;
    }
    state.world.items.spawn( id, count > 0 ? count : 1, pos, vel, 10 );
    return true;
}

bool dbgcmd::give( RepGameState &state, const char *item_name, int count, std::string *err ) {
    const ItemID id = item_from_name( item_name );
    if ( id == LAST_BLOCK_ID ) {
        *err = std::string( "unknown item " ) + item_name;
        return false;
    }
    state.hotbar.addItemWithQuantity( id, count > 0 ? count : 1 );
    state.ui.overlay.set_holding_item( state.hotbar.getSelectedItem( ) );
    return true;
}

bool dbgcmd::slot( RepGameState &state, int slot, std::string *err ) {
    if ( slot < 0 || slot >= HOTBAR_WIDTH ) {
        *err = "slot out of range";
        return false;
    }
    state.hotbar.setSelectedSlot( slot );
    state.ui.overlay.set_holding_item( state.hotbar.getSelectedItem( ) );
    return true;
}

// `armor <head|chest|legs|feet|0-3> <item|none>` — writes an equipment
// slot directly (scripts/mp-test set the local player's gear; "none" or
// "air" clears it). Only items that actually belong in the slot are kept.
bool dbgcmd::armor( RepGameState &state, const char *slot_name, const char *item_name, std::string *err ) {
    static const char *SLOT_NAMES[ ARMOR_SLOT_COUNT ] = { "head", "chest", "legs", "feet" };
    int slot = -1;
    char *end = nullptr;
    const long v = strtol( slot_name, &end, 10 );
    if ( end != slot_name && *end == '\0' && v >= 0 && v < ARMOR_SLOT_COUNT ) {
        slot = static_cast<int>( v );
    }
    for ( int i = 0; slot < 0 && i < ARMOR_SLOT_COUNT; i++ ) {
        if ( strcasecmp( slot_name, SLOT_NAMES[ i ] ) == 0 ) {
            slot = i;
        }
    }
    if ( slot < 0 ) {
        *err = std::string( "armor: bad slot " ) + slot_name;
        return false;
    }
    if ( strcasecmp( item_name, "none" ) == 0 || strcasecmp( item_name, "air" ) == 0 ) {
        state.armor[ slot ].item_id = LAST_BLOCK_ID;
        state.armor[ slot ].quantity = 0;
        return true;
    }
    const ItemID id = item_from_name( item_name );
    if ( id == LAST_BLOCK_ID ) {
        *err = std::string( "armor: unknown item " ) + item_name;
        return false;
    }
    if ( item_armor_slot( id ) != slot ) {
        *err = std::string( "armor: " ) + item_name + " doesn't go in the " + SLOT_NAMES[ slot ] + " slot";
        return false;
    }
    state.armor[ slot ].item_id = id;
    state.armor[ slot ].quantity = 1;
    return true;
}

bool dbgcmd::mob( RepGameState &state, const char *type, const glm::dvec3 &pos, std::string *err ) {
    const MobType t = mob_from_name( type );
    if ( t == MOB_TYPE_COUNT || !state.world.mobs.spawn( t, pos, 0.0f, 1, false ) ) {
        *err = std::string( "cannot spawn mob " ) + type;
        return false;
    }
    return true;
}

// Spawns a vehicle of `type` at pos (a minecart snaps onto a rail under
// it) with an optional horizontal launch velocity in blocks/tick.
bool dbgcmd::vehicle( RepGameState &state, const char *type_name, const glm::dvec3 &pos, const glm::dvec2 &vel_xz, const float yaw, std::string *err ) {
    VehicleType type;
    if ( !vehicle_type_from_name( type_name, &type ) ) {
        *err = std::string( "unknown vehicle type " ) + type_name;
        return false;
    }
    const uint32_t id = state.world.vehicles.spawn( type, pos, yaw );
    if ( id == 0 ) {
        *err = std::string( "cannot spawn " ) + type_name + " (cap, or pre-WELCOME in multiplayer)";
        return false;
    }
    Vehicles::Vehicle *v = state.world.vehicles.find( id );
    if ( v != nullptr ) {
        v->vel = glm::dvec3( vel_xz.x, 0.0, vel_xz.y );
    }
    return true;
}

// Spawns a minecart at pos (snapping onto a rail when it sits on one) with
// an optional horizontal launch velocity in blocks/tick.
bool dbgcmd::cart( RepGameState &state, const glm::dvec3 &pos, const glm::dvec2 &vel_xz, std::string *err ) {
    return vehicle( state, "minecart", pos, vel_xz, 0.0f, err );
}

// Player mount on the cart nearest the player within `max_dist` — same
// result as a right-click on it.
bool dbgcmd::ride( RepGameState &state, double max_dist, std::string *err ) {
    const glm::dvec3 feet = state.camera.pos - glm::dvec3( 0.0, state.camera.eye_height, 0.0 );
    double best = max_dist;
    uint32_t best_id = 0;
    for ( const Vehicles::Vehicle &c : state.world.vehicles.debug_vehicles( ) ) {
        const double d = glm::length( c.pos - feet );
        if ( d < best ) {
            best = d;
            best_id = c.id;
        }
    }
    if ( best_id == 0 || !repgame_vehicle_mount( state, best_id ) ) {
        *err = "ride: no cart within reach";
        return false;
    }
    return true;
}

bool dbgcmd::dismount( RepGameState &state, std::string *err ) {
    if ( state.camera.riding_vehicle == 0 ) {
        *err = "dismount: not riding";
        return false;
    }
    repgame_vehicle_dismount( state );
    return true;
}

// Player melee hit on the mob carrying `net_id` — same shape as the
// left-click path: mirrors get local feedback + ENTITY_ACTION, owned take
// real damage.
bool dbgcmd::hit( RepGameState &state, const unsigned long long net_id, std::string *err ) {
    MobManager &mobs = state.world.mobs;
    for ( size_t i = 0; i < mobs.count( ); i++ ) {
        if ( mobs.net_id_at( static_cast<int>( i ) ) != net_id ) {
            continue;
        }
        if ( mobs.net_mirror_at( static_cast<int>( i ) ) ) {
            mobs.mirror_hit_feedback( static_cast<int>( i ), state.camera.pos );
            NetEntityActionPayload act{};
            act.id = net_id;
            act.action = NET_ACTION_HIT;
            act.damage = state.game_mode == GameMode_Survival ? 4.0f : 1000.0f;
            act.ax = static_cast<float>( state.camera.pos.x );
            act.ay = static_cast<float>( state.camera.pos.y );
            act.az = static_cast<float>( state.camera.pos.z );
            act.attacker_survival = state.game_mode == GameMode_Survival ? 1 : 0;
            state.multiplayer.entities.send_entity_action( act );
        } else {
            const bool killed = mobs.hurt( static_cast<int>( i ), state.game_mode == GameMode_Survival ? 4.0f : 1000.0f, state.camera.pos, state.camera.pos );
            if ( killed && state.game_mode == GameMode_Survival ) {
                RepGame::spawn_mob_drops( state, mobs.def_at( static_cast<int>( i ) ), mobs.pos_at( static_cast<int>( i ) ) );
            }
        }
        return true;
    }
    *err = "hit: no mob with that net_id";
    return false;
}

// Player right-click feed on the mob nearest `pos` — same shape as the
// click path: owned mobs feed directly, mirrors get ENTITY_ACTION /
// NET_ACTION_FEED for the owner to validate. `item` names a breed food
// (empty picks the type's first).
bool dbgcmd::feed( RepGameState &state, const glm::dvec3 &pos, const char *item, std::string *err ) {
    MobManager &mobs = state.world.mobs;
    int best = -1;
    double best_d = 1e9;
    for ( size_t i = 0; i < mobs.count( ); i++ ) {
        const double d = glm::length( mobs.pos_at( static_cast<int>( i ) ) - pos );
        if ( d < best_d ) {
            best_d = d;
            best = static_cast<int>( i );
        }
    }
    if ( best < 0 ) {
        *err = "feed: no mobs";
        return false;
    }
    ItemID food = LAST_BLOCK_ID;
    if ( item != nullptr && item[ 0 ] != '\0' ) {
        food = item_from_name( item );
        if ( food == LAST_BLOCK_ID ) {
            *err = std::string( "feed: unknown item " ) + item;
            return false;
        }
    } else {
        const MobTypeDef &def = mobs.def_at( best );
        food = def.breed_items[ 0 ];
    }
    if ( food == LAST_BLOCK_ID || !mobs.feedable( best, food ) ) {
        *err = "feed: mob won't eat that";
        return false;
    }
    if ( mobs.net_mirror_at( best ) ) {
        NetEntityActionPayload act{};
        act.id = mobs.net_id_at( best );
        act.action = NET_ACTION_FEED;
        act.damage = 0.0f;
        act.ax = static_cast<float>( state.camera.pos.x );
        act.ay = static_cast<float>( state.camera.pos.y );
        act.az = static_cast<float>( state.camera.pos.z );
        act.attacker_survival = state.game_mode == GameMode_Survival ? 1 : 0;
        act.item = static_cast<uint32_t>( food );
        state.multiplayer.entities.send_entity_action( act );
    } else {
        mobs.feed( best, food );
    }
    return true;
}

// Player right-click shear on the shearable mob nearest `pos` — same shape
// as the click path: owned mobs shear directly (+ shear_drop spawn),
// mirrors get ENTITY_ACTION / NET_ACTION_SHEAR for the owner to validate.
bool dbgcmd::shear( RepGameState &state, const glm::dvec3 &pos, std::string *err ) {
    MobManager &mobs = state.world.mobs;
    int best = -1;
    double best_d = 1e9;
    for ( size_t i = 0; i < mobs.count( ); i++ ) {
        const double d = glm::length( mobs.pos_at( static_cast<int>( i ) ) - pos );
        if ( d < best_d ) {
            best_d = d;
            best = static_cast<int>( i );
        }
    }
    if ( best < 0 ) {
        *err = "shear: no mobs";
        return false;
    }
    if ( !mobs.shearable( best, SHEARS ) ) {
        *err = "shear: mob isn't shearable";
        return false;
    }
    if ( mobs.net_mirror_at( best ) ) {
        NetEntityActionPayload act{};
        act.id = mobs.net_id_at( best );
        act.action = NET_ACTION_SHEAR;
        act.damage = 0.0f;
        act.ax = static_cast<float>( state.camera.pos.x );
        act.ay = static_cast<float>( state.camera.pos.y );
        act.az = static_cast<float>( state.camera.pos.z );
        act.attacker_survival = state.game_mode == GameMode_Survival ? 1 : 0;
        act.item = static_cast<uint32_t>( SHEARS );
        state.multiplayer.entities.send_entity_action( act );
    } else if ( mobs.shear( best, SHEARS, state.camera.pos ) ) {
        RepGame::spawn_mob_shear_drop( state, mobs.def_at( best ), mobs.pos_at( best ) );
    }
    return true;
}

bool dbgcmd::fall( RepGameState &state, const char *item, const glm::ivec3 &pos, std::string *err ) {
    const ItemID id = item_from_name( item );
    if ( id == LAST_BLOCK_ID || !block_id_defined( id ) ) {
        *err = std::string( "unknown block " ) + item;
        return false;
    }
    const BlockState bs{ static_cast<BlockID>( id ), 0, 0, static_cast<BlockID>( id ), 0 };
    state.world.bodies.spawn_falling( pos, bs, glm::dvec3( 0.0 ) );
    return true;
}

bool dbgcmd::tnt( RepGameState &state, const glm::vec3 &center, std::string *err ) {
    // The normal launch path: body + TntExplodeEvent at tick + fuse.
    (void)err;
    tnt_launch( state, center, glm::vec3( 0.0f, 4.0f, 0.0f ), TNT_FUSE_TICKS, false );
    return true;
}

bool dbgcmd::shoot( RepGameState &state, const glm::dvec3 &from, const glm::dvec3 &dir, std::string *err ) {
    if ( glm::length( dir ) < 1e-6 ) {
        *err = "shoot: zero direction";
        return false;
    }
    const bool survival = state.game_mode == GameMode_Survival;
    state.world.arrows.spawn( from, glm::normalize( dir ) * ArrowEntities::ARROW_SPEED,
                              survival ? ArrowEntities::ARROW_DAMAGE : 1000.0f, survival ? 1 : 0 );
    return true;
}

bool dbgcmd::setblock( RepGameState &state, const glm::ivec3 &pos, const char *block_name, std::string *err, unsigned char rotation ) {
    const ItemID id = item_from_name( block_name );
    if ( id == LAST_BLOCK_ID ) {
        *err = std::string( "unknown block " ) + block_name;
        return false;
    }
    const BlockState bs{ static_cast<BlockID>( id ), rotation, 0, static_cast<BlockID>( id ), 0 };
    // setblock plays the player role: removing a container marks the loot
    // marker the mouse-break path sets, so the server's CONTAINER_CONTENTS
    // snapshot lands in the breaker's inventory. Only AIR writes qualify —
    // a non-AIR write over a container is rejected by performAction's
    // replaceable-cell rule and mustn't leave a stale marker.
    if ( bs.id == AIR && state.multiplayer.is_active( ) &&
         net_container_kind_of_block( state.world.get_loaded_block( pos ).id ) != nullptr ) {
        state.pending_container_loot.insert( pos );
    }
    // Scripted writes aren't breaks — no debris locally or on the wire.
    // Intent: setblock plays the player role and applies on foreign chunks
    // too (its consequences stay owner work).
    schedule_block_update<PlayerBlockPlacedEvent>( state, 0, pos, bs, false, BreakDrops::None, BreakDebris::None, true );
    return true;
}

bool dbgcmd::fill( RepGameState &state, const glm::ivec3 &a, const glm::ivec3 &b, const char *block_name, std::string *err ) {
    const ItemID id = item_from_name( block_name );
    if ( id == LAST_BLOCK_ID ) {
        *err = std::string( "unknown block " ) + block_name;
        return false;
    }
    const glm::ivec3 lo( std::min( a.x, b.x ), std::min( a.y, b.y ), std::min( a.z, b.z ) );
    const glm::ivec3 hi( std::max( a.x, b.x ), std::max( a.y, b.y ), std::max( a.z, b.z ) );
    const glm::ivec3 size = hi - lo + glm::ivec3( 1 );
    const long long cells = static_cast<long long>( size.x ) * size.y * size.z;
    if ( cells > 65536 ) {
        *err = "fill: volume exceeds 65536 cells";
        return false;
    }
    const BlockState bs{ static_cast<BlockID>( id ), 0, 0, static_cast<BlockID>( id ), 0 };
    for ( int x = lo.x; x <= hi.x; x++ ) {
        for ( int y = lo.y; y <= hi.y; y++ ) {
            for ( int z = lo.z; z <= hi.z; z++ ) {
                schedule_block_update<PlayerBlockPlacedEvent>( state, 0, glm::ivec3( x, y, z ), bs, false, BreakDrops::None, BreakDebris::None, true );
            }
        }
    }
    return true;
}

const NetContainerKindDef *dbgcmd::container_from_name( const char *name ) {
    for ( uint8_t k = 0; k < NET_CONTAINER_KIND_COUNT; k++ ) {
        const NetContainerKindDef *def = net_container_kind_def( k );
        if ( def != nullptr && strcasecmp( def->name, name ) == 0 ) {
            return def;
        }
    }
    return nullptr;
}

bool dbgcmd::copen( RepGameState &state, const NetContainerKindDef *def, const glm::ivec3 &pos, std::string *err ) {
    if ( def == nullptr ) {
        *err = "copen: unknown container kind";
        return false;
    }
    state.multiplayer.containers.open( def->kind, pos );
    return true;
}

bool dbgcmd::cclose( RepGameState &state, const NetContainerKindDef *def, const glm::ivec3 &pos, std::string *err ) {
    if ( def == nullptr ) {
        *err = "cclose: unknown container kind";
        return false;
    }
    state.multiplayer.containers.close( def->kind, pos );
    return true;
}

bool dbgcmd::cset( RepGameState &state, const NetContainerKindDef *def, const glm::ivec3 &pos, int slot, const char *item, int count,
                   std::string *err ) {
    if ( def == nullptr ) {
        *err = "cset: unknown container kind";
        return false;
    }
    if ( slot < 0 || slot >= def->slots ) {
        *err = "cset: slot out of range";
        return false;
    }
    const ItemID id = item_from_name( item );
    if ( id == LAST_BLOCK_ID && count != 0 ) {
        *err = std::string( "cset: unknown item " ) + item;
        return false;
    }
    const InventorySlot value{ id, count };
    // Like a GUI click: local write, and when the chunk isn't ours a CAS
    // op (expected = the slot's pre-write value) rides out for the holder.
    ContainerContents before;
    InventorySlot expected{ LAST_BLOCK_ID, 0 };
    if ( state.world.get_container_contents( def->kind, pos, before ) && slot < static_cast<int>( before.slots.size( ) ) ) {
        expected = before.slots[ slot ];
    }
    state.world.set_container_slot( def->kind, pos, slot, value );
    if ( state.multiplayer.is_active( ) && !container_authority( state, pos ) ) {
        state.multiplayer.containers.record_slot_write( def->kind, pos, static_cast<uint32_t>( slot ), expected, value );
    }
    return true;
}

bool dbgcmd::cprobe( RepGameState &state, const NetContainerKindDef *def, const glm::ivec3 &pos, ContainerContents *out,
                     bool *is_container, std::string *err ) {
    if ( def == nullptr ) {
        *err = "cprobe: unknown container kind";
        return false;
    }
    const BlockState bs = state.world.get_loaded_block( pos );
    if ( bs.id == LAST_BLOCK_ID ) {
        *err = "cprobe: chunk not loaded";
        return false;
    }
    *is_container = def->block_is( bs.id );
    out->slots.assign( def->slots, InventorySlot{ LAST_BLOCK_ID, 0 } );
    out->aux.assign( def->aux, 0 );
    state.world.get_container_contents( def->kind, pos, *out );
    return true;
}

bool dbgcmd::mode( RepGameState &state, const char *name, bool *force_survival, std::string *err ) {
    if ( strcasecmp( name, "survival" ) != 0 && strcasecmp( name, "creative" ) != 0 ) {
        *err = std::string( "mode: want survival|creative, got " ) + name;
        return false;
    }
    const bool survival = strcasecmp( name, "survival" ) == 0;
    if ( state.bridge_mode && !survival ) {
        *err = "mode: game mode is locked to survival in the 2009scape bridge";
        return false;
    }
    if ( force_survival != nullptr ) {
        *force_survival = survival;
    }
    state.game_mode = survival ? GameMode_Survival : GameMode_Creative;
    return true;
}

bool dbgcmd::peaceful( RepGameState &state, const char *name, std::string *err ) {
    if ( strcasecmp( name, "on" ) != 0 && strcasecmp( name, "off" ) != 0 ) {
        *err = std::string( "peaceful: want on|off, got " ) + name;
        return false;
    }
    state.peaceful = strcasecmp( name, "on" ) == 0;
    return true;
}

bool dbgcmd::fly( RepGameState &state, const char *name, std::string *err ) {
    if ( strcasecmp( name, "on" ) != 0 && strcasecmp( name, "off" ) != 0 ) {
        *err = std::string( "fly: want on|off, got " ) + name;
        return false;
    }
    state.input.player_flying = strcasecmp( name, "on" ) == 0;
    return true;
}

bool dbgcmd::camera( RepGameState &state, const char *name, std::string *err ) {
    if ( strcasecmp( name, "first" ) == 0 ) {
        state.input.camera_mode = CAMERA_FIRST;
    } else if ( strcasecmp( name, "back" ) == 0 ) {
        state.input.camera_mode = CAMERA_BACK;
    } else if ( strcasecmp( name, "front" ) == 0 ) {
        state.input.camera_mode = CAMERA_FRONT;
    } else {
        *err = std::string( "camera: want first|back|front, got " ) + name;
        return false;
    }
    return true;
}

bool dbgcmd::swing( RepGameState &state, const char *name, std::string *err ) {
    if ( strcasecmp( name, "on" ) != 0 && strcasecmp( name, "off" ) != 0 ) {
        *err = std::string( "swing: want on|off, got " ) + name;
        return false;
    }
    state.input.mouse.buttons.left = strcasecmp( name, "on" ) == 0 ? 1 : 0;
    return true;
}

void dbgcmd::set_time( RepGameState &state, const long ticks ) {
    state.world_time = ticks;
    state.multiplayer.send_world_time( state.world_time );
}

bool dbgcmd::set_weather( RepGameState &state, const char *kind_name, const char *seconds, std::string *err ) {
    const WeatherKind kind = weather_kind_from_name( kind_name );
    if ( kind == WEATHER_COUNT ) {
        if ( err != nullptr ) {
            *err = std::string( "weather: want " ) + weather_kinds_list( ) + ", got " + kind_name;
        }
        return false;
    }
    uint32_t ticks = 0;
    if ( seconds != nullptr ) {
        char *end = nullptr;
        const long s = strtol( seconds, &end, 10 );
        if ( end == seconds || *end != '\0' || s < 0 || s > static_cast<long>( UINT32_MAX / UPS_RATE ) ) {
            if ( err != nullptr ) {
                *err = std::string( "weather: bad seconds " ) + seconds;
            }
            return false;
        }
        ticks = static_cast<uint32_t>( s ) * UPS_RATE;
    }
    // Command-driven sets fade over WEATHER_COMMAND_FADE_TICKS; natural
    // rolls keep the profile's transition_ticks. In multiplayer the
    // server announces a command-driven change with an arrive_msg chat
    // broadcast, so the request itself stays silent.
    if ( kind == state.weather.kind ) {
        state.chat.push( CHAT_KIND_INFO, "", "",
                         std::string( "Weather is already " ) + weather_profile( kind )->name + ".", state.tick_number );
    }
    if ( state.multiplayer.is_active( ) ) {
        state.multiplayer.send_weather( static_cast<uint8_t>( kind ), ticks, WEATHER_COMMAND_FADE_TICKS );
    } else {
        const WeatherKind before = state.weather.kind;
        weather_set( state.weather, kind, ticks, WEATHER_COMMAND_FADE_TICKS );
        if ( state.weather.kind != before ) {
            state.chat.push( CHAT_KIND_INFO, "", "", weather_profile( kind )->arrive_msg, state.tick_number );
        }
    }
    return true;
}
