// Crafting-grid state, recipe matching, click mutations, and drag distribution.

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
#include "inventory_internal.hpp"

// --- Crafting helpers -----------------------------------------------------
// The crafting grid is 2x2 in the survival inventory and 3x3 while a
// crafting table is open (either mode). Slots live in renderer order (slot
// 0 is the BOTTOM-left cell) and get flipped to top-first for the matcher.

int repgame_crafting_dim( const RepGameState &state ) {
    return state.ui.crafting.table_open ? 3 : 2;
}

bool repgame_crafting_grid_visible( const RepGameState &state ) {
    return state.input.inventory_open && !state.ui.chest.open && !state.ui.furnace.open && !state.ui.hopper.open && ( state.ui.crafting.table_open || state.game_mode == GameMode_Survival );
}

InventoryRenderer &repgame_crafting_grid( RepGameState &state ) {
    return state.ui.crafting.table_open ? state.ui.crafting.grid3 : state.ui.crafting.grid2;
}

// Repaint the output slot from the freshly re-matched recipe. Called after
// every grid mutation.
void crafting_recompute( RepGameState &state ) {
    const int dim = repgame_crafting_dim( state );
    ItemID top[ 9 ] = { };
    for ( int r = 0; r < dim; r++ ) {
        for ( int c = 0; c < dim; c++ ) {
            top[ r * dim + c ] = state.ui.crafting.slots[ ( dim - 1 - r ) * dim + c ].item_id;
        }
    }
    state.ui.crafting.recipe = crafting_find_recipe( top, dim );
    if ( state.ui.crafting.recipe >= 0 ) {
        state.ui.crafting.output_slot.item_id = CRAFT_RECIPES[ state.ui.crafting.recipe ].result;
        state.ui.crafting.output_slot.quantity = CRAFT_RECIPES[ state.ui.crafting.recipe ].count;
    } else {
        state.ui.crafting.output_slot.item_id = LAST_BLOCK_ID;
        state.ui.crafting.output_slot.quantity = 0;
    }
    state.ui.crafting.output.changeSlotItem( 0, state.ui.crafting.output_slot );
}

// Generic slot click semantics for the crafting grid (the chest variants
// also sync to the chunk/server; grid slots are local state).
void slot_pickup_or_swap( InventorySlot &slot, InventorySlot &held, bool &is_holding ) {
    if ( !is_holding ) {
        if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
            return;
        }
        held = slot;
        slot.item_id = LAST_BLOCK_ID;
        slot.quantity = 0;
        is_holding = true;
    } else if ( slot.item_id == held.item_id && slot.quantity > 0 && slot.quantity < item_max_stack( held.item_id ) ) {
        const int space = item_max_stack( held.item_id ) - slot.quantity;
        const int to_move = held.quantity < space ? held.quantity : space;
        slot.quantity += to_move;
        held.quantity -= to_move;
        if ( held.quantity <= 0 ) {
            held.item_id = LAST_BLOCK_ID;
            is_holding = false;
        }
    } else {
        const InventorySlot tmp = slot;
        slot = held;
        held = tmp;
        if ( held.item_id == LAST_BLOCK_ID || held.quantity <= 0 ) {
            is_holding = false;
        }
    }
}

void slot_right_click( InventorySlot &slot, InventorySlot &held, bool &is_holding ) {
    if ( !is_holding ) {
        if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
            return;
        }
        const int take = ( slot.quantity + 1 ) / 2;
        held.item_id = slot.item_id;
        held.quantity = take;
        slot.quantity -= take;
        if ( slot.quantity <= 0 ) {
            slot.item_id = LAST_BLOCK_ID;
            slot.quantity = 0;
        }
        is_holding = true;
    } else {
        if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
            slot.item_id = held.item_id;
            slot.quantity = 1;
            held.quantity--;
        } else if ( slot.item_id == held.item_id && slot.quantity < item_max_stack( held.item_id ) ) {
            slot.quantity++;
            held.quantity--;
        } else {
            return;
        }
        if ( held.quantity <= 0 ) {
            held.item_id = LAST_BLOCK_ID;
            is_holding = false;
        }
    }
}

// Shift-click on a grid slot: move the stack to the player (survival, then
// hotbar); any leftover stays in the grid.
void crafting_slot_to_player( RepGameState &state, int slot_index ) {
    InventorySlot &slot = state.ui.crafting.slots[ slot_index ];
    if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
        return;
    }
    int leftover = state.survival_inventory.addItem( slot.item_id, slot.quantity );
    if ( leftover > 0 ) {
        const int hotbar_space = state.hotbar.spaceFor( slot.item_id );
        const int to_hotbar = leftover < hotbar_space ? leftover : hotbar_space;
        if ( to_hotbar > 0 ) {
            state.hotbar.addItemWithQuantity( slot.item_id, to_hotbar, false );
            leftover -= to_hotbar;
        }
    }
    if ( leftover <= 0 ) {
        slot.item_id = LAST_BLOCK_ID;
        slot.quantity = 0;
    } else {
        slot.quantity = leftover;
    }
    repgame_crafting_grid( state ).changeSlotItem( slot_index, slot );
    state.ui.overlay.set_holding_item( state.hotbar.getSelectedItem( ) );
    crafting_recompute( state );
}

// Consume one item from every non-empty cell of the active grid.
static void crafting_consume_grid( RepGameState &state ) {
    const int dim = repgame_crafting_dim( state );
    for ( int i = 0; i < dim * dim; i++ ) {
        InventorySlot &slot = state.ui.crafting.slots[ i ];
        if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
            continue;
        }
        slot.quantity--;
        if ( slot.quantity <= 0 ) {
            slot.item_id = LAST_BLOCK_ID;
            slot.quantity = 0;
        }
        repgame_crafting_grid( state ).changeSlotItem( i, slot );
    }
}

// Take the result onto the cursor: allowed when the hand is empty, or holds
// the same item with room for the whole result.
void crafting_take_result( RepGameState &state ) {
    if ( state.ui.crafting.recipe < 0 ) {
        return;
    }
    const CraftRecipe &r = CRAFT_RECIPES[ state.ui.crafting.recipe ];
    InventorySlot &held = state.ui.held_slot;
    if ( state.ui.holding_slot && ( held.item_id != r.result || held.quantity + r.count > item_max_stack( r.result ) ) ) {
        return;
    }
    crafting_consume_grid( state );
    if ( state.ui.holding_slot ) {
        held.quantity += r.count;
    } else {
        held.item_id = r.result;
        held.quantity = r.count;
        state.ui.holding_slot = true;
    }
    audio_play_sfx( "pop" );
    crafting_recompute( state );
}

// Shift-click on the output: craft repeatedly while the recipe matches and
// the result fits in survival + hotbar space (survival first).
void crafting_craft_all( RepGameState &state ) {
    bool crafted = false;
    for ( int iter = 0; iter < 64; iter++ ) {
        if ( state.ui.crafting.recipe < 0 ) {
            break;
        }
        const CraftRecipe &r = CRAFT_RECIPES[ state.ui.crafting.recipe ];
        const int space = state.survival_inventory.spaceFor( r.result ) + state.hotbar.spaceFor( r.result );
        if ( space < r.count ) {
            break;
        }
        crafting_consume_grid( state );
        const int leftover = state.survival_inventory.addItem( r.result, r.count );
        if ( leftover > 0 ) {
            state.hotbar.addItemWithQuantity( r.result, leftover, false );
        }
        crafted = true;
        // Re-match after consuming so the loop stops once the grid runs out.
        crafting_recompute( state );
    }
    if ( crafted ) {
        audio_play_sfx( "pop" );
        state.ui.overlay.set_holding_item( state.hotbar.getSelectedItem( ) );
    }
    crafting_recompute( state );
}

// Add `quantity` of `item` to the open 3x3 table grid: merge into matching
// stacks first, then fill empty cells, both in top-left-first reading order
// (renderer slot 0 is bottom-left). Returns the leftover.
static int crafting_grid_add( RepGameState &state, ItemID item, int quantity ) {
    if ( !state.ui.crafting.table_open ) {
        return quantity;
    }
    const int max_stack = item_max_stack( item );
    bool moved = false;
    for ( int r = 0; r < 3 && quantity > 0; r++ ) {
        for ( int c = 0; c < 3 && quantity > 0; c++ ) {
            const int i = ( 2 - r ) * 3 + c;
            InventorySlot &slot = state.ui.crafting.slots[ i ];
            if ( slot.item_id == item && slot.quantity < max_stack ) {
                const int add = std::min( max_stack - slot.quantity, quantity );
                slot.quantity += add;
                quantity -= add;
                state.ui.crafting.grid3.changeSlotItem( i, slot );
                moved = true;
            }
        }
    }
    for ( int r = 0; r < 3 && quantity > 0; r++ ) {
        for ( int c = 0; c < 3 && quantity > 0; c++ ) {
            const int i = ( 2 - r ) * 3 + c;
            InventorySlot &slot = state.ui.crafting.slots[ i ];
            if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
                const int add = std::min( max_stack, quantity );
                slot.item_id = item;
                slot.quantity = add;
                quantity -= add;
                state.ui.crafting.grid3.changeSlotItem( i, slot );
                moved = true;
            }
        }
    }
    if ( moved ) {
        crafting_recompute( state );
    }
    return quantity;
}

// Shift-click on a survival-inventory slot while a crafting table is open:
// move the stack (or half, for right-shift-click) into the 3x3 grid.
void survival_slot_to_crafting( RepGameState &state, int slot_index, bool half ) {
    InventorySlot &slot = state.survival_inventory.getSlotsMut( )[ slot_index ];
    if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
        return;
    }
    const int want = half ? ( slot.quantity + 1 ) / 2 : slot.quantity;
    const int moved = want - crafting_grid_add( state, slot.item_id, want );
    if ( moved <= 0 ) {
        return;
    }
    slot.quantity -= moved;
    if ( slot.quantity <= 0 ) {
        slot.item_id = LAST_BLOCK_ID;
        slot.quantity = 0;
    }
    state.survival_inventory.inventory_renderer.changeSlotItem( slot_index, slot );
}

void hotbar_slot_to_crafting( RepGameState &state, int slot_index, bool half ) {
    InventorySlot slot = state.hotbar.getSlotContents( slot_index );
    if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
        return;
    }
    const int want = half ? ( slot.quantity + 1 ) / 2 : slot.quantity;
    const int moved = want - crafting_grid_add( state, slot.item_id, want );
    if ( moved <= 0 ) {
        return;
    }
    slot.quantity -= moved;
    if ( slot.quantity <= 0 ) {
        slot.item_id = LAST_BLOCK_ID;
        slot.quantity = 0;
    }
    state.hotbar.setSlotContents( slot_index, slot );
    state.ui.overlay.set_holding_item( state.hotbar.getSelectedItem( ) );
}

// Drag crafting: while a mouse button is held over grid slots, the held
// stack is re-distributed over the accumulated targets from the drag-start
// snapshot, so the grid shows a live preview until the button is released.
void crafting_drag_apply( RepGameState &state ) {
    for ( int i = 0; i < 9; i++ ) {
        state.ui.crafting.slots[ i ] = state.ui.crafting.drag.snapshot_slots[ i ];
    }
    state.ui.held_slot = state.ui.crafting.drag.snapshot_held;
    crafting_drag_distribute( state.ui.crafting.slots, state.ui.crafting.drag.targets, state.ui.crafting.drag.count, state.ui.held_slot, state.ui.crafting.drag.right );
    state.ui.holding_slot = state.ui.held_slot.item_id != LAST_BLOCK_ID && state.ui.held_slot.quantity > 0;
    InventoryRenderer &grid = repgame_crafting_grid( state );
    const int dim = repgame_crafting_dim( state );
    for ( int i = 0; i < dim * dim; i++ ) {
        grid.changeSlotItem( i, state.ui.crafting.slots[ i ] );
    }
    crafting_recompute( state );
}

void crafting_drag_start( RepGameState &state, int craft_slot, bool right ) {
    state.ui.crafting.drag.active = true;
    state.ui.crafting.drag.right = right;
    for ( int i = 0; i < 9; i++ ) {
        state.ui.crafting.drag.snapshot_slots[ i ] = state.ui.crafting.slots[ i ];
    }
    state.ui.crafting.drag.snapshot_held = state.ui.held_slot;
    state.ui.crafting.drag.targets[ 0 ] = craft_slot;
    state.ui.crafting.drag.count = 1;
    crafting_drag_apply( state );
}


// Returns the grid contents to the player: survival, then hotbar, then
// thrown as an item entity when there's no room. Idempotent — the every-tick
// inventory-closed branch calls it — and resets table_open.
void repgame_crafting_return_grid( RepGameState &state ) {
    // Any in-progress drag ends; the already-applied state is final.
    state.ui.crafting.drag.active = false;
    const bool was_open = state.ui.crafting.table_open;
    state.ui.crafting.table_open = false;
    bool any = false;
    for ( int i = 0; i < 9; i++ ) {
        any = any || ( state.ui.crafting.slots[ i ].item_id != LAST_BLOCK_ID && state.ui.crafting.slots[ i ].quantity > 0 );
    }
    if ( !was_open && !any ) {
        return;
    }
    for ( int i = 0; i < 9; i++ ) {
        InventorySlot &slot = state.ui.crafting.slots[ i ];
        if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
            continue;
        }
        int leftover = state.survival_inventory.addItem( slot.item_id, slot.quantity );
        if ( leftover > 0 ) {
            const int hotbar_space = state.hotbar.spaceFor( slot.item_id );
            const int to_hotbar = leftover < hotbar_space ? leftover : hotbar_space;
            if ( to_hotbar > 0 ) {
                state.hotbar.addItemWithQuantity( slot.item_id, to_hotbar, false );
                leftover -= to_hotbar;
            }
        }
        if ( leftover > 0 ) {
            throw_item( state, slot.item_id, leftover );
        }
        slot.item_id = LAST_BLOCK_ID;
        slot.quantity = 0;
        if ( i < 4 ) {
            state.ui.crafting.grid2.changeSlotItem( i, slot );
        }
        state.ui.crafting.grid3.changeSlotItem( i, slot );
    }
    if ( was_open ) {
        // The output panel moves back to the 2x2 group.
        repgame_apply_ui_layout( state );
    }
    crafting_recompute( state );
    state.ui.overlay.set_holding_item( state.hotbar.getSelectedItem( ) );
}

