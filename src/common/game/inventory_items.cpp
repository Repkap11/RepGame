// Player item helpers: hotbar insertion, item throwing, drops, pickup capacity, and target resolution.

#include <math.h>
#include <stdlib.h>

#include "common/RepGame.hpp"
#include "common/audio.hpp"
#include "common/block_definitions.hpp"
#include "common/renderer/texture.hpp"
#include "common/world.hpp"
#include "common/utils/collision.hpp"
#include "common/multiplayer.hpp"
#include "common/mp_test.hpp"
#include "common/harness/debug_commands.hpp"
#include "common/light.hpp"
#include "common/furnace.hpp"
#include "common/smelting.hpp"
#include "common/ui_layout.hpp"
#include "common/game/game_internal.hpp"
#include "common/constants_sim.hpp"
#include "common/constants_player.hpp"
#include "inventory_internal.hpp"

void RepGame::add_to_hotbar( const bool alsoSelect, const ItemID itemId ) {
    if ( globalGameState.hotbar.getSelectedItem( ) == itemId ) {
        // We don't support having the same item in the hotbar or inventory more than once, until there are qtys.
        return;
    }
    if ( globalGameState.hotbar.addItem( alsoSelect, itemId ) ) {
        // The item we added might have gone into our selected slot.
        const ItemID selectedBlock = globalGameState.hotbar.getSelectedItem( );
        globalGameState.ui.overlay.set_holding_item( selectedBlock );
    }
}

// Throws `count` of `item` out of the player as an item entity: spawned just
// ahead of the eye, tossed along the look direction with a little lift, and
// un-pickable briefly (2 seconds) so it leaves the pickup radius.

void throw_item( RepGameState &state, const ItemID item, const int count ) {
    const glm::dvec3 look = glm::dvec3( state.camera.look );
    // The player's own velocity carries into the toss (a falling player
    // throws items down faster).
    const glm::dvec3 player_vel( state.camera.horizontal_vel.x, state.camera.y_speed, state.camera.horizontal_vel.y );
    state.world.items.spawn( item, count, state.camera.pos + look * 0.3, look * 0.045 + glm::dvec3( 0.0, 0.01, 0.0 ) + player_vel, 2 * UPS_RATE );
}
// Non-mutating twin of give_item_to_player: how many of `item` the hotbar +
// survival inventory could accept right now. Used as `room` in multiplayer
// PICKUP_REQUESTs.
int RepGame::inventory_space_for_item( RepGameState &state, ItemID item ) {
    return state.hotbar.spaceFor( item ) + state.survival_inventory.spaceFor( item );
}

void RepGame::spawn_mob_drops( RepGameState &state, const MobTypeDef &def, const glm::dvec3 &pos ) {
    const glm::dvec3 drop_pos = pos + glm::dvec3( 0.0, 0.3, 0.0 );
    for ( int i = 0; i < 2; i++ ) {
        const MobDrop &drop = def.drops[ i ];
        if ( drop.item == LAST_BLOCK_ID ) {
            continue;
        }
        const int count = drop.min + rand( ) % ( drop.max - drop.min + 1 );
        if ( count > 0 ) {
            state.world.items.spawn( drop.item, count, drop_pos, repgame_item_drop_hop( ), 10 );
        }
    }
}

// Shearing spawns MobTypeDef::shear_drop where the mob stood — same hop as
// the death drops. Called by the owner (shear() already validated).
void RepGame::spawn_mob_shear_drop( RepGameState &state, const MobTypeDef &def, const glm::dvec3 &pos ) {
    const MobDrop &drop = def.shear_drop;
    if ( drop.item == LAST_BLOCK_ID ) {
        return;
    }
    const int count = drop.min + rand( ) % ( drop.max - drop.min + 1 );
    if ( count > 0 ) {
        state.world.items.spawn( drop.item, count, pos + glm::dvec3( 0.0, 0.3, 0.0 ), repgame_item_drop_hop( ), 10 );
    }
}

int RepGame::give_item_to_player( RepGameState &state, ItemID item, int quantity ) {
    const int bar_space = state.hotbar.spaceFor( item );
    const int to_bar = quantity < bar_space ? quantity : bar_space;
    if ( to_bar > 0 && !state.hotbar.addItemWithQuantity( item, to_bar ) ) {
        // addItemWithQuantity also rejects uncollectable items (e.g.
        // transparent blocks): nothing fit at all.
        return quantity;
    }
    return state.survival_inventory.addItem( item, quantity - to_bar );
}

void RepGame::resolve_target_mob( RepGameState &state, const glm::dvec3 &ray_origin ) {
    double mob_dist = 0.0;
    state.block_selection.target_mob = state.world.mobs.resolve_target( ray_origin, state.block_selection.ray_dir, REACH_DISTANCE,
                                                                      state.block_selection.block_hit_dist, &mob_dist );
    state.block_selection.target_mob_dist = mob_dist;
    // Carts compete on the same ray: the nearer of mob and cart wins (a
    // mob inside a cart's hitbox still wins — riding mounts later).
    double vehicle_dist = 0.0;
    state.block_selection.target_vehicle = state.world.vehicles.resolve_target( ray_origin, state.block_selection.ray_dir, REACH_DISTANCE,
                                                                        state.block_selection.block_hit_dist, &vehicle_dist );
    // The cart being ridden is never a target — its hitbox fills the view.
    if ( state.block_selection.target_vehicle >= 0 && state.camera.riding_vehicle != 0 &&
         state.world.vehicles.id_at( state.block_selection.target_vehicle ) == state.camera.riding_vehicle ) {
        state.block_selection.target_vehicle = -1;
    }
    state.block_selection.target_vehicle_dist = vehicle_dist;
    if ( state.block_selection.target_vehicle >= 0 &&
         ( state.block_selection.target_mob < 0 || vehicle_dist < mob_dist ) ) {
        state.block_selection.target_mob = -1;
    } else {
        state.block_selection.target_vehicle = -1;
    }
    double item_dist = 0.0;
    state.block_selection.target_item = state.world.items.raycast_remote( ray_origin, state.block_selection.ray_dir, fmin( REACH_DISTANCE, state.block_selection.block_hit_dist ), &item_dist );
    state.block_selection.target_item_dist = item_dist;
    if ( state.block_selection.target_item >= 0 ) {
        double entity_dist = REACH_DISTANCE;
        if ( state.block_selection.target_mob >= 0 ) {
            entity_dist = mob_dist;
        }
        if ( state.block_selection.target_vehicle >= 0 ) {
            entity_dist = fmin( entity_dist, vehicle_dist );
        }
        if ( item_dist < entity_dist ) {
            state.block_selection.target_mob = -1;
            state.block_selection.target_vehicle = -1;
        } else {
            state.block_selection.target_item = -1;
        }
    }
    if ( state.block_selection.target_mob >= 0 || state.block_selection.target_vehicle >= 0 || state.block_selection.target_item >= 0 ) {
        state.block_selection.selectionInBounds = 0;
        state.block_selection.floatSelectionInBounds = 0;
        state.block_selection.fluidSelectionInBounds = 0;
    }
}
