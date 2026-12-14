#include "common/armor.hpp"

int armor_total_points( const InventorySlot armor[ ARMOR_SLOT_COUNT ] ) {
    int total = 0;
    for ( int slot = 0; slot < ARMOR_SLOT_COUNT; slot++ ) {
        const InventorySlot &s = armor[ slot ];
        if ( s.quantity > 0 && item_armor_slot( s.item_id ) == slot ) {
            total += item_armor_points( s.item_id );
        }
    }
    return total;
}

float armor_reduce_damage( const float hp, const int points ) {
    const int capped = points > 20 ? 20 : points;
    return hp * ( 1.0f - 0.04f * (float)capped );
}
