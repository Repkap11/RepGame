#pragma once

// Equipped armor: one InventorySlot per body slot in RepGameState::armor,
// in ArmorSlot order (head, chest, legs, feet). Which item goes where and
// how much it protects comes from the generated ItemGenDef fields
// (tools/blocks_import.py derives them from the item name).

#include "common/item.hpp" // ItemID, ITEM_DEFINITIONS; InventorySlot via block_types.hpp

enum ArmorSlot { ARMOR_HEAD = 0, ARMOR_CHEST, ARMOR_LEGS, ARMOR_FEET, ARMOR_SLOT_COUNT };
enum ArmorMaterial { ARMOR_MAT_NONE = 0, ARMOR_MAT_GOLD, ARMOR_MAT_IRON, ARMOR_MAT_DIAMOND, ARMOR_MAT_CHAINMAIL, ARMOR_MAT_NETHERITE };

// The slot an armor item equips into (-1 = not armor), its protection
// points and its material tier — ItemGenDef stores the slot as
// ArmorSlot+1 so 0 marks non-armor.
static inline int item_armor_slot( ItemID id ) {
    return ( !item_is_block( id ) && item_id_defined( id ) ) ? //
               ITEM_DEFINITIONS[ id - ITEM_ID_BASE ].armor_slot - 1
                                                             : -1;
}

static inline int item_armor_points( ItemID id ) {
    return ( !item_is_block( id ) && item_id_defined( id ) ) ? //
               ITEM_DEFINITIONS[ id - ITEM_ID_BASE ].armor_points
                                                             : 0;
}

static inline ArmorMaterial item_armor_material( ItemID id ) {
    return ( !item_is_block( id ) && item_id_defined( id ) ) ? //
               (ArmorMaterial)ITEM_DEFINITIONS[ id - ITEM_ID_BASE ].armor_material
                                                             : ARMOR_MAT_NONE;
}

// Total protection from equipped armor — only pieces in their matching
// slot count.
int armor_total_points( const InventorySlot armor[ ARMOR_SLOT_COUNT ] );

// MC-style model: every armor point absorbs 4% of the hit, capped at 20
// points (80%). Returns the damage that still lands.
float armor_reduce_damage( float hp, int points );
