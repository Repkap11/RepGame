// repgame_use_bucket — right-click use of the bucket items. Reads the
// per-tick raycast results in state.block_selection (written by
// RepGame::update_block_selection) and queues the world change as a
// PlayerBlockPlacedEvent like any other player edit, so neighbour updates
// (flow recede/spread, lava reactions) happen through the sim.

#include "common/RepGame.hpp"
#include "common/audio.hpp"
#include "common/dimension_profile.hpp"
#include "common/fluid.hpp"
#include "common/world.hpp"
#include "common/block_update_events/PlayerBlockPlacedEvent.hpp"
#include "common/block_update_events/schedule.hpp"
#include "common/constants_sim.hpp"

// Survival item swap: consume one of the held stack, then put `result` back
// preferring the selected hotbar slot (the just-emptied slot takes it,
// matching MC's in-hand swap), then the rest of the hotbar, then the
// survival inventory. Whatever still doesn't fit is thrown ahead of the
// player like a manual drop so it isn't lost.
static void bucket_swap_item( RepGameState &state, const ItemID result ) {
    state.hotbar.consumeSelected( 1 );
    const int leftover = state.hotbar.addItemWithQuantity( result, 1, true ) ? 0 : state.survival_inventory.addItem( result, 1 );
    if ( leftover > 0 ) {
        const glm::dvec3 look = glm::dvec3( state.camera.look );
        state.world.items.spawn( result, 1, state.camera.pos + look * 0.3, look * 0.045 + glm::dvec3( 0.0, 0.01, 0.0 ), 2 * UPS_RATE );
    }
    state.ui.overlay.set_holding_item( state.hotbar.getSelectedItem( ) );
}

static void bucket_finish( RepGameState &state, const BlockID fluid, const bool filling ) {
    state.input.click_delay_right = 30;
    audio_play_sfx( fluid == WATER ? ( filling ? "bucket_fill" : "bucket_empty" )
                                   : ( filling ? "bucket_fill_lava" : "bucket_empty_lava" ) );
}

bool repgame_use_bucket( RepGameState &state ) {
    const ItemID held = state.hotbar.getSelectedItem( );
    if ( !item_is_bucket( held ) ) {
        return false;
    }
    const BlockSelection &sel = state.block_selection;
    if ( sel.selectionInBounds ) {
        // Cauldrons are a block interaction before the ordinary fluid
        // raycast pour/scoop. One filled bucket converts an empty cauldron;
        // an empty bucket drains a filled one back out. Filled cauldrons
        // don't count as fluid cells themselves — their contents stay in
        // the vessel (including water in the nether) and never flow.
        const glm::ivec3 &pos = sel.pos_destroy;
        const BlockState target = state.world.get_loaded_block( pos );
        const Block *target_def = target.id < LAST_BLOCK_ID ? block_definition_get_definition( target.id ) : nullptr;
        if ( target_def != nullptr && target_def->is_cauldron ) {
            if ( held == BUCKET ) {
                const bool water = target.id == WATER_CAULDRON;
                const bool lava = target.id == LAVA_CAULDRON;
                if ( !water && !lava ) {
                    state.input.click_delay_right = 30;
                    return true;
                }
                repgame_convert_block( state, pos, CAULDRON );
                if ( state.game_mode == GameMode_Survival ) {
                    bucket_swap_item( state, lava ? LAVA_BUCKET : WATER_BUCKET );
                }
                bucket_finish( state, lava ? LAVA : WATER, true );
                return true;
            }
            const BlockID fluid = item_bucket_fluid( held );
            if ( target.id == CAULDRON ) {
                repgame_convert_block( state, pos, fluid == LAVA ? LAVA_CAULDRON : WATER_CAULDRON );
                if ( state.game_mode == GameMode_Survival ) {
                    bucket_swap_item( state, BUCKET );
                }
                bucket_finish( state, fluid, false );
            } else {
                // A filled cauldron rejects every bucket — including more of
                // the same fluid — without pouring accidentally beside it.
                state.input.click_delay_right = 30;
            }
            return true;
        }
    }
    if ( held == BUCKET ) {
        // Scoop: only a plain fluid source — flowing cells aren't a source,
        // and a waterlogged cell (fluid_in_cell reports WATER for it) can't
        // be drained at all.
        if ( !sel.fluidSelectionInBounds ) {
            return false;
        }
        const BlockState cell = state.world.get_loaded_block( sel.pos_fluid );
        const BlockID fluid = fluid_in_cell( cell );
        if ( fluid == LAST_BLOCK_ID || cell.waterlogged || fluid_level( cell ) != 0 ) {
            return false;
        }
        // Removing the source queues neighbour updates that recede the flow
        // naturally — no explicit drain needed.
        schedule_block_update<PlayerBlockPlacedEvent>( state, 0, sel.pos_fluid, BLOCK_STATE_AIR, false );
        if ( state.game_mode == GameMode_Survival ) {
            bucket_swap_item( state, fluid == LAVA ? LAVA_BUCKET : WATER_BUCKET );
        }
        bucket_finish( state, fluid, true );
        return true;
    }
    // Pour: aiming at the same fluid empties the bucket at the hit cell —
    // a flowing cell upgrades to a source, a source is a no-op (MC still
    // empties the bucket there). A hit on the *other* fluid pours into the
    // face-adjacent cell so the reaction happens next door, and a plain
    // block click pours at pos_create like a placed block.
    const BlockID fluid = item_bucket_fluid( held );
    glm::ivec3 target;
    if ( sel.fluidSelectionInBounds ) {
        const BlockState cell = state.world.get_loaded_block( sel.pos_fluid );
        if ( fluid_in_cell( cell ) == fluid ) {
            if ( fluid_level( cell ) == 0 ) {
                // Already a source: nothing to write, but the pour counts.
                if ( state.game_mode == GameMode_Survival ) {
                    bucket_swap_item( state, BUCKET );
                }
                bucket_finish( state, fluid, false );
                return true;
            }
            target = sel.pos_fluid;
        } else {
            target = sel.pos_fluid_create;
        }
    } else if ( sel.selectionInBounds ) {
        target = sel.pos_create;
    } else {
        return false;
    }
    // Water evaporates on pour in dimensions whose profile forbids it (the
    // nether) — the bucket still empties, MC-style.
    if ( fluid == WATER && !dimension_profile( dimension_of_pos( target ) )->water_allowed ) {
        if ( state.game_mode == GameMode_Survival ) {
            bucket_swap_item( state, BUCKET );
        }
        bucket_finish( state, fluid, false );
        return true;
    }
    const BlockState write = fluid_state( fluid, 0 );
    if ( !player_placement_valid( state.world, target, write ) ) {
        return false;
    }
    // Water written onto a waterloggable cell waterlogs it via
    // block_state_normalize in Chunk::set_block.
    schedule_block_update<PlayerBlockPlacedEvent>( state, 0, target, write, false );
    if ( state.game_mode == GameMode_Survival ) {
        bucket_swap_item( state, BUCKET );
    }
    bucket_finish( state, fluid, false );
    return true;
}
