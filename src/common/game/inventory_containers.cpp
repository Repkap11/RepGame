// RepGame member functions: chest/furnace container UI state and slot interactions.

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
#include "common/hopper_sim.hpp"
#include "common/smelting.hpp"
#include "common/ui_layout.hpp"
#include "common/game/game_internal.hpp"
#include "inventory_internal.hpp"

// Drops every non-empty container slot as an item entity at the
// container's position — the same scatter as block drops, so contents
// spill on the ground for anyone to grab. Used for break looting and the
// multiplayer CONTAINER_CONTENTS loot snapshot.
void repgame_loot_container( RepGameState &state, const glm::ivec3 &pos, const InventorySlot *slots, int count ) {
    const glm::dvec3 drop_pos = glm::dvec3( pos ) + glm::dvec3( 0.5 );
    for ( int i = 0; i < count; i++ ) {
        const InventorySlot &slot = slots[ i ];
        if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
            continue;
        }
        state.world.items.spawn( slot.item_id, slot.quantity, drop_pos, repgame_item_drop_hop( ), 10 );
    }
}

void RepGame::open_chest( RepGameState &state, const glm::ivec3 &pos ) {
    if ( state.ui.furnace.open ) {
        RepGame::close_furnace( state );
    }
    if ( state.ui.hopper.open ) {
        RepGame::close_hopper( state );
    }
    // A clicked half of a consistent pair opens the pair: `pos` is
    // normalized to the LEFT half (which fills the panel's top three rows)
    // and `pos2`/`paired` carry the RIGHT half's position.
    glm::ivec3 left_pos( 0 ), right_pos( 0 );
    const bool paired = state.world.get_chest_pair( pos, left_pos, right_pos );
    const glm::ivec3 primary = paired ? left_pos : pos;
    if ( state.ui.chest.open && ( state.ui.chest.pos != primary || state.ui.chest.paired != paired ) ) {
        // Unsubscribes from the previous chest in multiplayer.
        RepGame::close_chest( state );
    }
    state.ui.chest.open = true;
    state.ui.chest.paired = paired;
    state.ui.chest.pos = primary;
    state.ui.chest.pos2 = right_pos;
    state.input.inventory_open = true;
    audio_play_sfx( "chest" );
    // An open cancels a pending loot snapshot for the same position.
    state.pending_container_loot.erase( pos );
    if ( paired ) {
        state.pending_container_loot.erase( left_pos );
        state.pending_container_loot.erase( right_pos );
    }
    const int halves = paired ? 2 : 1;
    for ( int half = 0; half < halves; half++ ) {
        const glm::ivec3 &half_pos = half == 0 ? state.ui.chest.pos : state.ui.chest.pos2;
        if ( state.multiplayer.is_active( ) ) {
            state.multiplayer.containers.open( NetContainerKind::CHEST, half_pos );
        }
        // Ensure a local entry exists (empty until CONTAINER_CONTENTS
        // arrives in multiplayer; the chest file contents in singleplayer)
        // and repaint.
        const ChestContents *contents = state.world.get_or_create_chest_contents( half_pos );
        if ( contents != nullptr ) {
            InventoryRenderer &renderer = half == 0 ? state.ui.chest.inventory_renderer : state.ui.chest.inventory_renderer2;
            for ( int i = 0; i < CHEST_SLOTS; i++ ) {
                renderer.changeSlotItem( i, contents->slots[ i ] );
                state.ui.chest.drawn[ half * CHEST_SLOTS + i ] = contents->slots[ i ];
            }
        }
    }
    // Paired state decides which slab each renderer occupies — re-adopt.
    repgame_apply_ui_layout( state );
}

void RepGame::close_chest( RepGameState &state ) {
    if ( !state.ui.chest.open ) {
        return;
    }
    state.ui.chest.open = false;
    audio_play_sfx( "chest_close" );
    if ( state.multiplayer.is_active( ) ) {
        state.multiplayer.containers.close( NetContainerKind::CHEST, state.ui.chest.pos );
        if ( state.ui.chest.paired ) {
            state.multiplayer.containers.close( NetContainerKind::CHEST, state.ui.chest.pos2 );
        }
    }
    state.ui.chest.paired = false;
    repgame_apply_ui_layout( state );
}

// Repaints chest slot icons whose world contents changed since the last
// push — inbound CONTAINER_* writes only update World state, so the open
// panel pulls the diff here each tick (same model as the furnace below).
void repgame_chest_sync_icons( RepGameState &state ) {
    if ( !state.ui.chest.open ) {
        return;
    }
    const int halves = state.ui.chest.paired ? 2 : 1;
    for ( int half = 0; half < halves; half++ ) {
        const glm::ivec3 &half_pos = half == 0 ? state.ui.chest.pos : state.ui.chest.pos2;
        const ChestContents *contents = state.world.get_chest_contents( half_pos );
        if ( contents == nullptr ) {
            continue;
        }
        InventoryRenderer &renderer = half == 0 ? state.ui.chest.inventory_renderer : state.ui.chest.inventory_renderer2;
        for ( int i = 0; i < CHEST_SLOTS; i++ ) {
            const InventorySlot &slot = contents->slots[ i ];
            const int combined = half * CHEST_SLOTS + i;
            if ( slot.item_id != state.ui.chest.drawn[ combined ].item_id || slot.quantity != state.ui.chest.drawn[ combined ].quantity ) {
                renderer.changeSlotItem( i, slot );
                state.ui.chest.drawn[ combined ] = slot;
            }
        }
    }
}

// --- Chest slot interaction helpers -----------------------------------------
// These mirror SurvivalInventory::pickupOrSwapSlot / rightClickSlot but run on
// ChestContents; every mutation funnels through chest_sync_slot so the chunk
// gets dirtied, the icon repaints, and the server hears about it.

// Maps a combined panel index (0..26 = primary/left half, 27..53 = right
// half while paired) to the owning half's position, local slot index and
// renderer. A single chest only ever produces indices 0..26.
static void chest_slot_parts( RepGameState &state, int slot_index, glm::ivec3 &pos, int &local_index, InventoryRenderer *&renderer ) {
    if ( state.ui.chest.paired && slot_index >= CHEST_SLOTS ) {
        pos = state.ui.chest.pos2;
        local_index = slot_index - CHEST_SLOTS;
        renderer = &state.ui.chest.inventory_renderer2;
    } else {
        pos = state.ui.chest.pos;
        local_index = slot_index;
        renderer = &state.ui.chest.inventory_renderer;
    }
}

// Combined panel index of the chest cell under the cursor, or -1. The
// right half's renderer occupies the lower slab while paired.
int chest_slot_at_point( RepGameState &state, int x, int y ) {
    int slot = state.ui.chest.inventory_renderer.whichSlotClicked( x, y );
    if ( slot >= 0 ) {
        return slot;
    }
    if ( state.ui.chest.paired ) {
        slot = state.ui.chest.inventory_renderer2.whichSlotClicked( x, y );
        if ( slot >= 0 ) {
            return CHEST_SLOTS + slot;
        }
    }
    return -1;
}

static void chest_sync_slot( RepGameState &state, int slot_index, const InventorySlot &slot ) {
    glm::ivec3 pos;
    int local_index;
    InventoryRenderer *renderer;
    chest_slot_parts( state, slot_index, pos, local_index, renderer );
    // Visitor edit (no lease on this chunk): the write is optimistic; the
    // CAS op carries the pre-write value for both verification and the
    // rejection rollback's delta.
    const ChestContents *before = state.world.get_chest_contents( pos );
    const InventorySlot expected = before != nullptr ? before->slots[ local_index ] : InventorySlot{ LAST_BLOCK_ID, 0 };
    state.world.set_chest_slot( pos, local_index, slot );
    renderer->changeSlotItem( local_index, slot );
    state.ui.chest.drawn[ slot_index ] = slot;
    if ( state.multiplayer.is_active( ) && !container_authority( state, pos ) ) {
        state.multiplayer.containers.record_slot_write( NetContainerKind::CHEST, pos, static_cast<uint32_t>( local_index ), expected, slot );
    }
}

void chest_pickup_or_swap( RepGameState &state, int slot_index ) {
    glm::ivec3 pos;
    int local_index;
    InventoryRenderer *renderer;
    chest_slot_parts( state, slot_index, pos, local_index, renderer );
    ChestContents *contents = state.world.get_or_create_chest_contents( pos );
    if ( contents == nullptr ) {
        return;
    }
    InventorySlot slot = contents->slots[ local_index ];
    InventorySlot &held = state.ui.held_slot;
    if ( !state.ui.holding_slot ) {
        if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
            return;
        }
        held = slot;
        slot.item_id = LAST_BLOCK_ID;
        slot.quantity = 0;
        state.ui.holding_slot = true;
    } else if ( slot.item_id == held.item_id && slot.quantity > 0 && slot.quantity < item_max_stack( held.item_id ) ) {
        const int space = item_max_stack( held.item_id ) - slot.quantity;
        const int to_move = held.quantity < space ? held.quantity : space;
        slot.quantity += to_move;
        held.quantity -= to_move;
        if ( held.quantity <= 0 ) {
            held.item_id = LAST_BLOCK_ID;
            state.ui.holding_slot = false;
        }
    } else {
        const InventorySlot tmp = slot;
        slot = held;
        held = tmp;
        if ( held.item_id == LAST_BLOCK_ID || held.quantity <= 0 ) {
            state.ui.holding_slot = false;
        }
    }
    chest_sync_slot( state, slot_index, slot );
}

void chest_right_click( RepGameState &state, int slot_index ) {
    glm::ivec3 pos;
    int local_index;
    InventoryRenderer *renderer;
    chest_slot_parts( state, slot_index, pos, local_index, renderer );
    ChestContents *contents = state.world.get_or_create_chest_contents( pos );
    if ( contents == nullptr ) {
        return;
    }
    InventorySlot slot = contents->slots[ local_index ];
    InventorySlot &held = state.ui.held_slot;
    if ( !state.ui.holding_slot ) {
        // Pick up half the stack, rounded up.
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
        state.ui.holding_slot = true;
    } else {
        // Place one held item into an empty or matching non-full slot.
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
            state.ui.holding_slot = false;
        }
    }
    chest_sync_slot( state, slot_index, slot );
}

// Merge a stack into the chest (shift-click from a player inventory). Returns
// the leftover count that didn't fit. A paired chest tops up both halves'
// stacks before filling empty cells; each pass scans the left half first in
// top-left-first reading order (renderer slot 0 is the bottom-left cell).
static int chest_add( RepGameState &state, ItemID item_id, int quantity ) {
    int remaining = quantity;
    const int halves = state.ui.chest.paired ? 2 : 1;
    for ( int fill_pass = 0; fill_pass < 2 && remaining > 0; fill_pass++ ) {
        for ( int half = 0; half < halves && remaining > 0; half++ ) {
            ChestContents *contents = state.world.get_or_create_chest_contents( half == 0 ? state.ui.chest.pos : state.ui.chest.pos2 );
            if ( contents == nullptr ) {
                continue;
            }
            for ( int j = 0; j < CHEST_SLOTS && remaining > 0; j++ ) {
                const int i = ( CHEST_INVENTORY_HEIGHT - 1 - j / CHEST_INVENTORY_WIDTH ) * CHEST_INVENTORY_WIDTH + j % CHEST_INVENTORY_WIDTH;
                InventorySlot &slot = contents->slots[ i ];
                if ( fill_pass == 0 ) {
                    if ( slot.item_id == item_id && slot.quantity > 0 && slot.quantity < item_max_stack( item_id ) ) {
                        const int space = item_max_stack( item_id ) - slot.quantity;
                        const int to_add = remaining < space ? remaining : space;
                        slot.quantity += to_add;
                        remaining -= to_add;
                        chest_sync_slot( state, half * CHEST_SLOTS + i, slot );
                    }
                } else if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
                    const int to_add = remaining < item_max_stack( item_id ) ? remaining : item_max_stack( item_id );
                    slot.item_id = item_id;
                    slot.quantity = to_add;
                    remaining -= to_add;
                    chest_sync_slot( state, half * CHEST_SLOTS + i, slot );
                }
            }
        }
    }
    return remaining;
}

// Shift-click on a chest slot: move the whole stack to the player inventory.
void chest_slot_to_player( RepGameState &state, int slot_index ) {
    glm::ivec3 pos;
    int local_index;
    InventoryRenderer *renderer;
    chest_slot_parts( state, slot_index, pos, local_index, renderer );
    ChestContents *contents = state.world.get_or_create_chest_contents( pos );
    if ( contents == nullptr ) {
        return;
    }
    InventorySlot slot = contents->slots[ local_index ];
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
    chest_sync_slot( state, slot_index, slot );
}

// Shift-click variants of the above: `half` moves half the stack (rounded up)
// instead of the whole stack.
void chest_move_to_player( RepGameState &state, int slot_index, bool half ) {
    if ( !half ) {
        chest_slot_to_player( state, slot_index );
        return;
    }
    glm::ivec3 pos;
    int local_index;
    InventoryRenderer *renderer;
    chest_slot_parts( state, slot_index, pos, local_index, renderer );
    ChestContents *contents = state.world.get_or_create_chest_contents( pos );
    if ( contents == nullptr ) {
        return;
    }
    InventorySlot slot = contents->slots[ local_index ];
    if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
        return;
    }
    const int want = ( slot.quantity + 1 ) / 2;
    int moved = want - state.survival_inventory.addItem( slot.item_id, want );
    // addItem returns the leftover; moved = want - leftover.
    if ( moved <= 0 ) {
        return;
    }
    slot.quantity -= moved;
    if ( slot.quantity <= 0 ) {
        slot.item_id = LAST_BLOCK_ID;
        slot.quantity = 0;
    }
    chest_sync_slot( state, slot_index, slot );
}

// Shift-click on a survival-inventory slot while a chest is open: move the
// stack (or half, for right-shift-click) into the chest.
void survival_slot_to_chest( RepGameState &state, int slot_index, bool half ) {
    InventorySlot &slot = state.survival_inventory.getSlotsMut( )[ slot_index ];
    if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
        return;
    }
    const int want = half ? ( slot.quantity + 1 ) / 2 : slot.quantity;
    const int moved = want - chest_add( state, slot.item_id, want );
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

void hotbar_slot_to_chest( RepGameState &state, int slot_index, bool half ) {
    InventorySlot slot = state.hotbar.getSlotContents( slot_index );
    if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
        return;
    }
    const int want = half ? ( slot.quantity + 1 ) / 2 : slot.quantity;
    const int moved = want - chest_add( state, slot.item_id, want );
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

// --- Furnace helpers -------------------------------------------------------
// Same interaction model as the chest helpers above: every mutation funnels
// through furnace_sync_slot so the chunk gets dirtied, the icon repaints,
// and the server hears about it. Slot indices: 0=input, 1=fuel, 2=output.

static InventoryRenderer &furnace_slot_renderer( RepGameState &state, int slot ) {
    switch ( slot ) {
        case FURNACE_SLOT_INPUT: return state.ui.furnace.input;
        case FURNACE_SLOT_FUEL: return state.ui.furnace.fuel;
        default: return state.ui.furnace.output;
    }
}

static void furnace_sync_slot( RepGameState &state, int slot_index, const InventorySlot &slot ) {
    const glm::ivec3 pos = state.ui.furnace.pos;
    const FurnaceContents *before = state.world.get_furnace_contents( pos );
    const InventorySlot expected = before != nullptr ? before->slots[ slot_index ] : InventorySlot{ LAST_BLOCK_ID, 0 };
    state.world.set_furnace_slot( pos, slot_index, slot );
    furnace_slot_renderer( state, slot_index ).changeSlotItem( 0, slot );
    state.ui.furnace.drawn[ slot_index ] = slot;
    if ( state.multiplayer.is_active( ) && !container_authority( state, pos ) ) {
        state.multiplayer.containers.record_slot_write( NetContainerKind::FURNACE, pos, static_cast<uint32_t>( slot_index ), expected, slot );
    }
}

void furnace_pickup_or_swap( RepGameState &state, int slot_index ) {
    // The output slot only gives items back — nothing may be inserted.
    if ( slot_index == FURNACE_SLOT_OUTPUT && state.ui.holding_slot ) {
        return;
    }
    FurnaceContents *contents = state.world.get_or_create_furnace_contents( state.ui.furnace.pos );
    if ( contents == nullptr ) {
        return;
    }
    InventorySlot slot = contents->slots[ slot_index ];
    InventorySlot &held = state.ui.held_slot;
    if ( !state.ui.holding_slot ) {
        if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
            return;
        }
        held = slot;
        slot.item_id = LAST_BLOCK_ID;
        slot.quantity = 0;
        state.ui.holding_slot = true;
    } else if ( slot.item_id == held.item_id && slot.quantity > 0 && slot.quantity < item_max_stack( held.item_id ) ) {
        const int space = item_max_stack( held.item_id ) - slot.quantity;
        const int to_move = held.quantity < space ? held.quantity : space;
        slot.quantity += to_move;
        held.quantity -= to_move;
        if ( held.quantity <= 0 ) {
            held.item_id = LAST_BLOCK_ID;
            state.ui.holding_slot = false;
        }
    } else {
        const InventorySlot tmp = slot;
        slot = held;
        held = tmp;
        if ( held.item_id == LAST_BLOCK_ID || held.quantity <= 0 ) {
            state.ui.holding_slot = false;
        }
    }
    furnace_sync_slot( state, slot_index, slot );
}

void furnace_right_click( RepGameState &state, int slot_index ) {
    if ( slot_index == FURNACE_SLOT_OUTPUT && state.ui.holding_slot ) {
        return;
    }
    FurnaceContents *contents = state.world.get_or_create_furnace_contents( state.ui.furnace.pos );
    if ( contents == nullptr ) {
        return;
    }
    InventorySlot slot = contents->slots[ slot_index ];
    InventorySlot &held = state.ui.held_slot;
    if ( !state.ui.holding_slot ) {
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
        state.ui.holding_slot = true;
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
            state.ui.holding_slot = false;
        }
    }
    furnace_sync_slot( state, slot_index, slot );
}

// Merge a stack into one furnace slot (shift-click from a player inventory).
// Returns the leftover count that didn't fit.
static int furnace_add_to_slot( RepGameState &state, int slot_index, ItemID item_id, int quantity ) {
    FurnaceContents *contents = state.world.get_or_create_furnace_contents( state.ui.furnace.pos );
    if ( contents == nullptr || slot_index == FURNACE_SLOT_OUTPUT ) {
        return quantity;
    }
    int remaining = quantity;
    InventorySlot &slot = contents->slots[ slot_index ];
    if ( slot.item_id == item_id && slot.quantity > 0 && slot.quantity < item_max_stack( item_id ) ) {
        const int space = item_max_stack( item_id ) - slot.quantity;
        const int to_add = remaining < space ? remaining : space;
        slot.quantity += to_add;
        remaining -= to_add;
    }
    if ( remaining > 0 && ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) ) {
        const int to_add = remaining < item_max_stack( item_id ) ? remaining : item_max_stack( item_id );
        slot.item_id = item_id;
        slot.quantity = to_add;
        remaining -= to_add;
    }
    if ( remaining != quantity ) {
        furnace_sync_slot( state, slot_index, slot );
    }
    return remaining;
}

// Shift-click routing: anything that burns goes to the fuel slot — items
// that are both fuel and smeltable (logs → charcoal) default to fuel —
// everything else lands in the input slot (the furnace accepts junk there
// harmlessly). The output slot never receives items.
static int furnace_add( RepGameState &state, ItemID item_id, int quantity ) {
    const int target = furnace_fuel_ticks( item_id ) > 0 ? FURNACE_SLOT_FUEL : FURNACE_SLOT_INPUT;
    int remaining = furnace_add_to_slot( state, target, item_id, quantity );
    if ( remaining > 0 && target != FURNACE_SLOT_INPUT ) {
        // Preferred slot full: fall back to the input slot.
        remaining = furnace_add_to_slot( state, FURNACE_SLOT_INPUT, item_id, remaining );
    }
    return remaining;
}

// Shift-click on a furnace slot: move the stack to the player (survival,
// then hotbar); any leftover stays in the furnace.
void furnace_slot_to_player( RepGameState &state, int slot_index ) {
    FurnaceContents *contents = state.world.get_or_create_furnace_contents( state.ui.furnace.pos );
    if ( contents == nullptr ) {
        return;
    }
    InventorySlot slot = contents->slots[ slot_index ];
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
    furnace_sync_slot( state, slot_index, slot );
}

void furnace_move_to_player( RepGameState &state, int slot_index, bool half ) {
    if ( !half ) {
        furnace_slot_to_player( state, slot_index );
        return;
    }
    FurnaceContents *contents = state.world.get_or_create_furnace_contents( state.ui.furnace.pos );
    if ( contents == nullptr ) {
        return;
    }
    InventorySlot slot = contents->slots[ slot_index ];
    if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
        return;
    }
    const int want = ( slot.quantity + 1 ) / 2;
    int moved = want - state.survival_inventory.addItem( slot.item_id, want );
    if ( moved <= 0 ) {
        return;
    }
    slot.quantity -= moved;
    if ( slot.quantity <= 0 ) {
        slot.item_id = LAST_BLOCK_ID;
        slot.quantity = 0;
    }
    furnace_sync_slot( state, slot_index, slot );
}

// Shift-click on a survival-inventory slot while a furnace is open.
void survival_slot_to_furnace( RepGameState &state, int slot_index, bool half ) {
    InventorySlot &slot = state.survival_inventory.getSlotsMut( )[ slot_index ];
    if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
        return;
    }
    const int want = half ? ( slot.quantity + 1 ) / 2 : slot.quantity;
    const int moved = want - furnace_add( state, slot.item_id, want );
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

void hotbar_slot_to_furnace( RepGameState &state, int slot_index, bool half ) {
    InventorySlot slot = state.hotbar.getSlotContents( slot_index );
    if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
        return;
    }
    const int want = half ? ( slot.quantity + 1 ) / 2 : slot.quantity;
    const int moved = want - furnace_add( state, slot.item_id, want );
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

// Which furnace slot (0..2) a screen point hits, or -1.
int furnace_slot_clicked( RepGameState &state, int screen_x, int screen_y ) {
    const int mx = screen_x;
    const int my = screen_y;
    if ( state.ui.furnace.input.whichSlotClicked( mx, my ) >= 0 ) {
        return FURNACE_SLOT_INPUT;
    }
    if ( state.ui.furnace.fuel.whichSlotClicked( mx, my ) >= 0 ) {
        return FURNACE_SLOT_FUEL;
    }
    if ( state.ui.furnace.output.whichSlotClicked( mx, my ) >= 0 ) {
        return FURNACE_SLOT_OUTPUT;
    }
    return -1;
}

void RepGame::open_furnace( RepGameState &state, const glm::ivec3 &pos ) {
    if ( state.ui.chest.open ) {
        // One container UI at a time (the panels would overlap).
        RepGame::close_chest( state );
    }
    if ( state.ui.hopper.open ) {
        RepGame::close_hopper( state );
    }
    if ( state.ui.furnace.open && state.ui.furnace.pos != pos ) {
        RepGame::close_furnace( state );
    }
    state.ui.furnace.open = true;
    state.ui.furnace.pos = pos;
    state.input.inventory_open = true;
    audio_play_sfx( "chest" );
    state.pending_container_loot.erase( pos );
    if ( state.multiplayer.is_active( ) ) {
        state.multiplayer.containers.open( NetContainerKind::FURNACE, pos );
    }
    // Ensure a local entry exists (empty until CONTAINER_CONTENTS arrives in
    // multiplayer; the furnace file contents in singleplayer) and repaint.
    const FurnaceContents *contents = state.world.get_or_create_furnace_contents( pos );
    for ( int i = 0; i < FURNACE_INVENTORY_SLOTS; i++ ) {
        const InventorySlot slot = contents != nullptr ? contents->slots[ i ] : InventorySlot{ LAST_BLOCK_ID, 0 };
        furnace_slot_renderer( state, i ).changeSlotItem( 0, slot );
        state.ui.furnace.drawn[ i ] = slot;
    }
}

// Repaints furnace slot icons whose world contents changed since the last
// push — furnace_tick mutates the chunk contents directly (fuel consumed,
// smelts completing), bypassing the click handlers that normally repaint.
void repgame_furnace_sync_icons( RepGameState &state ) {
    if ( !state.ui.furnace.open ) {
        return;
    }
    const FurnaceContents *contents = state.world.get_furnace_contents( state.ui.furnace.pos );
    if ( contents == nullptr ) {
        return;
    }
    for ( int i = 0; i < FURNACE_INVENTORY_SLOTS; i++ ) {
        const InventorySlot &slot = contents->slots[ i ];
        if ( slot.item_id != state.ui.furnace.drawn[ i ].item_id || slot.quantity != state.ui.furnace.drawn[ i ].quantity ) {
            furnace_slot_renderer( state, i ).changeSlotItem( 0, slot );
            state.ui.furnace.drawn[ i ] = slot;
        }
    }
}

void RepGame::close_furnace( RepGameState &state ) {
    if ( !state.ui.furnace.open ) {
        return;
    }
    state.ui.furnace.open = false;
    audio_play_sfx( "chest_close" );
    if ( state.multiplayer.is_active( ) ) {
        state.multiplayer.containers.close( NetContainerKind::FURNACE, state.ui.furnace.pos );
    }
}


// ---- Armor cells (the 1x4 column on the 2x2 survival screen) ----
// state.armor[i] is the equipped piece in ArmorSlot order; the renderer's
// slot 0 is the bottom cell, so the column runs feet-up.

static int armor_renderer_slot( int armor_slot ) {
    return ARMOR_SLOT_COUNT - 1 - armor_slot;
}

// Repaints the one armor cell after a mutation.
static void armor_sync_slot( RepGameState &state, int armor_slot ) {
    const InventorySlot &slot = state.armor[ armor_slot ];
    state.ui.armor.inventory_renderer.changeSlotItem( armor_renderer_slot( armor_slot ), slot );
    state.ui.armor.drawn[ armor_renderer_slot( armor_slot ) ] = slot;
}

// Repaints armor cells whose equipped piece changed since the last push —
// equip paths outside the click handlers (right-click use, dbgcmd,
// player.dat load) mutate state.armor directly.
void repgame_armor_sync_icons( RepGameState &state ) {
    for ( int i = 0; i < ARMOR_SLOT_COUNT; i++ ) {
        const InventorySlot &slot = state.armor[ ARMOR_SLOT_COUNT - 1 - i ];
        if ( slot.item_id != state.ui.armor.drawn[ i ].item_id || slot.quantity != state.ui.armor.drawn[ i ].quantity ) {
            state.ui.armor.inventory_renderer.changeSlotItem( i, slot );
            state.ui.armor.drawn[ i ] = slot;
        }
    }
}

// The armor cell under the cursor, in ArmorSlot order, or -1. The column
// only exists on the 2x2 screen (no crafting table open).
int armor_slot_at_point( RepGameState &state, int x, int y ) {
    if ( repgame_crafting_dim( state ) != 2 ) {
        return -1;
    }
    const int i = state.ui.armor.inventory_renderer.whichSlotClicked( x, y );
    return i >= 0 ? armor_renderer_slot( i ) : -1;
}

// Click on an armor cell: an empty cursor picks the equipped piece up; a
// held piece belonging to this slot swaps with the equipped one (the
// displaced piece rides the cursor). Held items for other slots — and
// non-armor — don't move, matching MC.
void armor_slot_pickup_or_swap( RepGameState &state, int slot ) {
    InventorySlot &equipped = state.armor[ slot ];
    if ( state.ui.holding_slot ) {
        if ( item_armor_slot( state.ui.held_slot.item_id ) != slot ) {
            return;
        }
        const InventorySlot replaced = equipped;
        equipped.item_id = state.ui.held_slot.item_id;
        equipped.quantity = 1;
        if ( replaced.item_id == LAST_BLOCK_ID || replaced.quantity <= 0 ) {
            state.ui.held_slot.item_id = LAST_BLOCK_ID;
            state.ui.held_slot.quantity = 0;
            state.ui.holding_slot = false;
        } else {
            state.ui.held_slot = replaced;
        }
    } else {
        if ( equipped.item_id == LAST_BLOCK_ID || equipped.quantity <= 0 ) {
            return;
        }
        state.ui.held_slot = equipped;
        equipped.item_id = LAST_BLOCK_ID;
        equipped.quantity = 0;
        state.ui.holding_slot = true;
    }
    armor_sync_slot( state, slot );
}

// Shift-click on an armor cell moves the piece back into the player
// inventory (survival grid first, then the hotbar).
void armor_slot_to_player( RepGameState &state, int slot ) {
    InventorySlot &equipped = state.armor[ slot ];
    if ( equipped.item_id == LAST_BLOCK_ID || equipped.quantity <= 0 ) {
        return;
    }
    int leftover = state.survival_inventory.addItem( equipped.item_id, equipped.quantity );
    if ( leftover > 0 ) {
        const int hotbar_space = state.hotbar.spaceFor( equipped.item_id );
        const int to_hotbar = leftover < hotbar_space ? leftover : hotbar_space;
        if ( to_hotbar > 0 ) {
            state.hotbar.addItemWithQuantity( equipped.item_id, to_hotbar, false );
            leftover -= to_hotbar;
        }
    }
    if ( leftover <= 0 ) {
        equipped.item_id = LAST_BLOCK_ID;
        equipped.quantity = 0;
    } else {
        equipped.quantity = leftover;
    }
    armor_sync_slot( state, slot );
}

// Shift-click on an armor piece in the player inventory equips it into
// its slot when empty. Returns true whenever the item is armor — the
// click is consumed even when the slot is occupied (the piece stays put,
// matching MC). The caller repaints `from`'s own slot afterwards.
bool armor_item_equip( RepGameState &state, InventorySlot &from ) {
    const int slot = item_armor_slot( from.item_id );
    if ( slot < 0 || from.quantity <= 0 ) {
        return false;
    }
    InventorySlot &equipped = state.armor[ slot ];
    if ( equipped.item_id != LAST_BLOCK_ID && equipped.quantity > 0 ) {
        return true;
    }
    equipped.item_id = from.item_id;
    equipped.quantity = 1;
    if ( --from.quantity <= 0 ) {
        from.item_id = LAST_BLOCK_ID;
        from.quantity = 0;
    }
    armor_sync_slot( state, slot );
    return true;
}

// --- Hopper helpers ----------------------------------------------------------
// Same interaction model as the chest helpers: every mutation funnels
// through hopper_sync_slot so the chunk gets dirtied, the icon repaints,
// and the server hears about it. One 5x1 renderer, no halves.

static void hopper_sync_slot( RepGameState &state, int slot_index, const InventorySlot &slot ) {
    const glm::ivec3 pos = state.ui.hopper.pos;
    const HopperContents *before = state.world.get_hopper_contents( pos );
    const InventorySlot expected = before != nullptr ? before->slots[ slot_index ] : InventorySlot{ LAST_BLOCK_ID, 0 };
    state.world.set_hopper_slot( pos, slot_index, slot );
    state.ui.hopper.inventory_renderer.changeSlotItem( slot_index, slot );
    state.ui.hopper.drawn[ slot_index ] = slot;
    if ( state.multiplayer.is_active( ) && !container_authority( state, pos ) ) {
        state.multiplayer.containers.record_slot_write( NetContainerKind::HOPPER, pos, static_cast<uint32_t>( slot_index ), expected, slot );
    }
}

// Panel index of the hopper cell under the cursor, or -1.
int hopper_slot_at_point( RepGameState &state, int x, int y ) {
    return state.ui.hopper.inventory_renderer.whichSlotClicked( x, y );
}

void hopper_pickup_or_swap( RepGameState &state, int slot_index ) {
    HopperContents *contents = state.world.get_or_create_hopper_contents( state.ui.hopper.pos );
    if ( contents == nullptr ) {
        return;
    }
    InventorySlot slot = contents->slots[ slot_index ];
    InventorySlot &held = state.ui.held_slot;
    if ( !state.ui.holding_slot ) {
        if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
            return;
        }
        held = slot;
        slot.item_id = LAST_BLOCK_ID;
        slot.quantity = 0;
        state.ui.holding_slot = true;
    } else if ( slot.item_id == held.item_id && slot.quantity > 0 && slot.quantity < item_max_stack( held.item_id ) ) {
        const int space = item_max_stack( held.item_id ) - slot.quantity;
        const int to_move = held.quantity < space ? held.quantity : space;
        slot.quantity += to_move;
        held.quantity -= to_move;
        if ( held.quantity <= 0 ) {
            held.item_id = LAST_BLOCK_ID;
            state.ui.holding_slot = false;
        }
    } else {
        const InventorySlot tmp = slot;
        slot = held;
        held = tmp;
        if ( held.item_id == LAST_BLOCK_ID || held.quantity <= 0 ) {
            state.ui.holding_slot = false;
        }
    }
    hopper_sync_slot( state, slot_index, slot );
}

void hopper_right_click( RepGameState &state, int slot_index ) {
    HopperContents *contents = state.world.get_or_create_hopper_contents( state.ui.hopper.pos );
    if ( contents == nullptr ) {
        return;
    }
    InventorySlot slot = contents->slots[ slot_index ];
    InventorySlot &held = state.ui.held_slot;
    if ( !state.ui.holding_slot ) {
        // Pick up half the stack, rounded up.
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
        state.ui.holding_slot = true;
    } else {
        // Place one held item into an empty or matching non-full slot.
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
            state.ui.holding_slot = false;
        }
    }
    hopper_sync_slot( state, slot_index, slot );
}

// Merge a stack into the hopper (shift-click from a player inventory):
// top up matching stacks first, then fill empty cells left-to-right.
// Returns the leftover count that didn't fit.
static int hopper_add( RepGameState &state, ItemID item_id, int quantity ) {
    HopperContents *contents = state.world.get_or_create_hopper_contents( state.ui.hopper.pos );
    if ( contents == nullptr ) {
        return quantity;
    }
    int remaining = quantity;
    for ( int fill_pass = 0; fill_pass < 2 && remaining > 0; fill_pass++ ) {
        for ( int i = 0; i < HOPPER_SLOTS && remaining > 0; i++ ) {
            InventorySlot &slot = contents->slots[ i ];
            if ( fill_pass == 0 ) {
                if ( slot.item_id == item_id && slot.quantity > 0 && slot.quantity < item_max_stack( item_id ) ) {
                    const int space = item_max_stack( item_id ) - slot.quantity;
                    const int to_add = remaining < space ? remaining : space;
                    slot.quantity += to_add;
                    remaining -= to_add;
                    hopper_sync_slot( state, i, slot );
                }
            } else if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
                const int to_add = remaining < item_max_stack( item_id ) ? remaining : item_max_stack( item_id );
                slot.item_id = item_id;
                slot.quantity = to_add;
                remaining -= to_add;
                hopper_sync_slot( state, i, slot );
            }
        }
    }
    return remaining;
}

// Shift-click on a hopper slot: move the stack to the player inventory.
void hopper_slot_to_player( RepGameState &state, int slot_index ) {
    HopperContents *contents = state.world.get_or_create_hopper_contents( state.ui.hopper.pos );
    if ( contents == nullptr ) {
        return;
    }
    InventorySlot slot = contents->slots[ slot_index ];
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
    hopper_sync_slot( state, slot_index, slot );
}

void hopper_move_to_player( RepGameState &state, int slot_index, bool half ) {
    if ( !half ) {
        hopper_slot_to_player( state, slot_index );
        return;
    }
    HopperContents *contents = state.world.get_or_create_hopper_contents( state.ui.hopper.pos );
    if ( contents == nullptr ) {
        return;
    }
    InventorySlot slot = contents->slots[ slot_index ];
    if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
        return;
    }
    const int want = ( slot.quantity + 1 ) / 2;
    int moved = want - state.survival_inventory.addItem( slot.item_id, want );
    if ( moved <= 0 ) {
        return;
    }
    slot.quantity -= moved;
    if ( slot.quantity <= 0 ) {
        slot.item_id = LAST_BLOCK_ID;
        slot.quantity = 0;
    }
    hopper_sync_slot( state, slot_index, slot );
}

// Shift-click on a survival-inventory slot while a hopper is open.
void survival_slot_to_hopper( RepGameState &state, int slot_index, bool half ) {
    InventorySlot &slot = state.survival_inventory.getSlotsMut( )[ slot_index ];
    if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
        return;
    }
    const int want = half ? ( slot.quantity + 1 ) / 2 : slot.quantity;
    const int moved = want - hopper_add( state, slot.item_id, want );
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

void hotbar_slot_to_hopper( RepGameState &state, int slot_index, bool half ) {
    InventorySlot slot = state.hotbar.getSlotContents( slot_index );
    if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
        return;
    }
    const int want = half ? ( slot.quantity + 1 ) / 2 : slot.quantity;
    const int moved = want - hopper_add( state, slot.item_id, want );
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

void RepGame::open_hopper( RepGameState &state, const glm::ivec3 &pos ) {
    if ( state.ui.chest.open ) {
        // One container UI at a time (the panels would overlap).
        RepGame::close_chest( state );
    }
    if ( state.ui.furnace.open ) {
        RepGame::close_furnace( state );
    }
    if ( state.ui.hopper.open && state.ui.hopper.pos != pos ) {
        RepGame::close_hopper( state );
    }
    state.ui.hopper.open = true;
    state.ui.hopper.pos = pos;
    state.input.inventory_open = true;
    audio_play_sfx( "chest" );
    state.pending_container_loot.erase( pos );
    if ( state.multiplayer.is_active( ) ) {
        state.multiplayer.containers.open( NetContainerKind::HOPPER, pos );
    }
    // Ensure a local entry exists (empty until CONTAINER_CONTENTS arrives in
    // multiplayer; the hopper file contents in singleplayer) and repaint.
    const HopperContents *contents = state.world.get_or_create_hopper_contents( pos );
    for ( int i = 0; i < HOPPER_SLOTS; i++ ) {
        const InventorySlot slot = contents != nullptr ? contents->slots[ i ] : InventorySlot{ LAST_BLOCK_ID, 0 };
        state.ui.hopper.inventory_renderer.changeSlotItem( i, slot );
        state.ui.hopper.drawn[ i ] = slot;
    }
}

// Repaints hopper slot icons whose world contents changed since the last
// push — the hopper sim mutates chunk contents each transfer, bypassing the
// click handlers that normally repaint.
void repgame_hopper_sync_icons( RepGameState &state ) {
    if ( !state.ui.hopper.open ) {
        return;
    }
    const HopperContents *contents = state.world.get_hopper_contents( state.ui.hopper.pos );
    if ( contents == nullptr ) {
        return;
    }
    for ( int i = 0; i < HOPPER_SLOTS; i++ ) {
        const InventorySlot &slot = contents->slots[ i ];
        if ( slot.item_id != state.ui.hopper.drawn[ i ].item_id || slot.quantity != state.ui.hopper.drawn[ i ].quantity ) {
            state.ui.hopper.inventory_renderer.changeSlotItem( i, slot );
            state.ui.hopper.drawn[ i ] = slot;
        }
    }
}

void RepGame::close_hopper( RepGameState &state ) {
    if ( !state.ui.hopper.open ) {
        return;
    }
    state.ui.hopper.open = false;
    audio_play_sfx( "chest_close" );
    if ( state.multiplayer.is_active( ) ) {
        state.multiplayer.containers.close( NetContainerKind::HOPPER, state.ui.hopper.pos );
    }
}
