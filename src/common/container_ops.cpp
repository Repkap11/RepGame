// Container transfer rules — see container_ops.hpp. Deliberately
// World-free: the client hopper sim and the server request path share it.

#include "common/container_ops.hpp"

#include "common/item.hpp"      // item_max_stack
#include "common/smelting.hpp"  // furnace_fuel_ticks, FURNACE_SLOT_*

// Merges as much of `count` into one slot as fits; returns the leftover.
static int slot_merge( InventorySlot &slot, ItemID item, int count ) {
    if ( count <= 0 ) {
        return 0;
    }
    const int max = item_max_stack( item );
    if ( slot.item_id == item && slot.quantity > 0 && slot.quantity < max ) {
        const int to_add = count < max - slot.quantity ? count : max - slot.quantity;
        slot.quantity += to_add;
        return count - to_add;
    }
    if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
        const int to_add = count < max ? count : max;
        slot.item_id = item;
        slot.quantity = to_add;
        return count - to_add;
    }
    return count;
}

// Chest/hopper rule — one pass in slot order: the first slot that is
// empty OR can merge the item takes it (MC's hopper insert).
static int container_insert_first_fit( ContainerContents &contents, ItemID item, int count ) {
    int remaining = count;
    for ( InventorySlot &slot : contents.slots ) {
        const bool empty = slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0;
        if ( !empty && slot.item_id != item ) {
            continue;
        }
        remaining = slot_merge( slot, item, remaining );
        if ( remaining <= 0 ) {
            break;
        }
    }
    return count - remaining;
}

int container_insert( NetContainerKind kind, ContainerContents &contents, ItemID item, int count, InsertFrom from ) {
    if ( item == LAST_BLOCK_ID || item == AIR || count <= 0 ) {
        return 0;
    }
    switch ( kind ) {
        case NetContainerKind::CHEST:
        case NetContainerKind::HOPPER:
            return container_insert_first_fit( contents, item, count );
        case NetContainerKind::FURNACE: {
            if ( contents.slots.size() < FURNACE_INVENTORY_SLOTS ) {
                return 0;
            }
            // ABOVE feeds the smelt input; a side face only takes fuel
            // items into the fuel slot; below is rejected outright.
            int target;
            if ( from == InsertFrom::ABOVE || from == InsertFrom::ANY ) {
                target = FURNACE_SLOT_INPUT;
            } else if ( from == InsertFrom::SIDE ) {
                if ( furnace_fuel_ticks( item ) <= 0 ) {
                    return 0;
                }
                target = FURNACE_SLOT_FUEL;
            } else {
                return 0;
            }
            const int leftover = slot_merge( contents.slots[ target ], item, count );
            return count - leftover;
        }
    }
    return 0;
}

bool container_extract_one( NetContainerKind kind, ContainerContents &contents, InventorySlot &out ) {
    switch ( kind ) {
        case NetContainerKind::CHEST:
        case NetContainerKind::HOPPER:
            // First non-empty slot in order.
            for ( InventorySlot &slot : contents.slots ) {
                if ( slot.item_id != LAST_BLOCK_ID && slot.quantity > 0 ) {
                    out = slot;
                    if ( --slot.quantity <= 0 ) {
                        slot.item_id = LAST_BLOCK_ID;
                        slot.quantity = 0;
                    }
                    out.quantity = 1;
                    return true;
                }
            }
            return false;
        case NetContainerKind::FURNACE:
            // Only the output slot gives items back.
            if ( contents.slots.size() >= FURNACE_INVENTORY_SLOTS ) {
                InventorySlot &slot = contents.slots[ FURNACE_SLOT_OUTPUT ];
                if ( slot.item_id != LAST_BLOCK_ID && slot.quantity > 0 ) {
                    out = slot;
                    if ( --slot.quantity <= 0 ) {
                        slot.item_id = LAST_BLOCK_ID;
                        slot.quantity = 0;
                    }
                    out.quantity = 1;
                    return true;
                }
            }
            return false;
    }
    return false;
}

bool container_cas( ContainerContents &contents, const std::vector<SlotCas> &ops ) {
    for ( const SlotCas &op : ops ) {
        if ( op.slot >= contents.slots.size() ) {
            return false;
        }
        const InventorySlot &slot = contents.slots[ op.slot ];
        const InventorySlot expected = container_clean_slot( op.expected );
        if ( slot.item_id != expected.item_id || slot.quantity != expected.quantity ) {
            return false;
        }
    }
    for ( const SlotCas &op : ops ) {
        contents.slots[ op.slot ] = container_clean_slot( op.value );
    }
    return true;
}
