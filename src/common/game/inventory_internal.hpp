#pragma once

// Helpers shared by the inventory implementation split across
// src/common/game/inventory_*.cpp. Internal to those translation units —
// not part of the RepGame API.

#include <glm/glm.hpp>

#include "common/item.hpp"

struct RepGameState;

// Chest interaction helpers (inventory_containers.cpp), used by the
// inventory input dispatcher.
int chest_slot_at_point( RepGameState &state, int x, int y );
void chest_pickup_or_swap( RepGameState &state, int slot_index );
void chest_right_click( RepGameState &state, int slot_index );
void chest_slot_to_player( RepGameState &state, int slot_index );
void chest_move_to_player( RepGameState &state, int slot_index, bool half );
void survival_slot_to_chest( RepGameState &state, int slot_index, bool half );
void hotbar_slot_to_chest( RepGameState &state, int slot_index, bool half );

// Furnace interaction helpers (inventory_containers.cpp), used by the
// inventory input dispatcher.
int furnace_slot_clicked( RepGameState &state, int screen_x, int screen_y );
void furnace_pickup_or_swap( RepGameState &state, int slot_index );
void furnace_right_click( RepGameState &state, int slot_index );
void furnace_slot_to_player( RepGameState &state, int slot_index );
void furnace_move_to_player( RepGameState &state, int slot_index, bool half );
void survival_slot_to_furnace( RepGameState &state, int slot_index, bool half );
void hotbar_slot_to_furnace( RepGameState &state, int slot_index, bool half );

// Hopper interaction helpers (inventory_containers.cpp), used by the
// inventory input dispatcher.
int hopper_slot_at_point( RepGameState &state, int x, int y );
void hopper_pickup_or_swap( RepGameState &state, int slot_index );
void hopper_right_click( RepGameState &state, int slot_index );
void hopper_slot_to_player( RepGameState &state, int slot_index );
void hopper_move_to_player( RepGameState &state, int slot_index, bool half );
void survival_slot_to_hopper( RepGameState &state, int slot_index, bool half );
void hotbar_slot_to_hopper( RepGameState &state, int slot_index, bool half );

// Crafting-grid mutation helpers (inventory_crafting.cpp), used by the
// inventory input dispatcher.
void crafting_recompute( RepGameState &state );
void slot_pickup_or_swap( InventorySlot &slot, InventorySlot &held, bool &is_holding );
void slot_right_click( InventorySlot &slot, InventorySlot &held, bool &is_holding );
void crafting_slot_to_player( RepGameState &state, int slot_index );
void crafting_take_result( RepGameState &state );
void crafting_craft_all( RepGameState &state );
void survival_slot_to_crafting( RepGameState &state, int slot_index, bool half );
void hotbar_slot_to_crafting( RepGameState &state, int slot_index, bool half );
void crafting_drag_apply( RepGameState &state );
void crafting_drag_start( RepGameState &state, int craft_slot, bool right );

// Armor-cell interaction helpers (inventory_containers.cpp): the 1x4
// column on the 2x2 survival screen, bound to RepGameState::armor.
int armor_slot_at_point( RepGameState &state, int x, int y );
void armor_slot_pickup_or_swap( RepGameState &state, int armor_slot );
void armor_slot_to_player( RepGameState &state, int armor_slot );
bool armor_item_equip( RepGameState &state, InventorySlot &from );

// Item throwing (inventory_items.cpp), shared by crafting-grid cleanup and
// inventory input.
void throw_item( RepGameState &state, const ItemID item, const int count );
