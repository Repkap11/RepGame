#pragma once

// Container transfer rules shared by the client hopper simulation and the
// server-side request handling. Every function works on the generic
// ContainerContents blob plus its NetContainerKind, so there is no World
// or GL dependency — this links into both the client and the server.

#include <vector>

#include "common/block_definitions.hpp" // InventorySlot
#include "common/item.hpp"              // ItemID
#include "common/container.hpp"         // NetContainerKind, ContainerContents

// Where an insert arrives from — a hopper above pushes InsertFrom::BELOW? No:
// `from` is the direction the item comes FROM, so a hopper feeding downward
// into the container inserts InsertFrom::ABOVE.
enum class InsertFrom : uint8_t {
    ABOVE, // item arrives through the container's top face
    SIDE,  // item arrives through a horizontal face
    BELOW, // item arrives through the bottom face
    ANY,   // a player or pickup insert — face rules don't apply
};

// Tries to merge `count` of `item` into the container under the kind's
// insert rules for `from`; returns how many were accepted. Rules:
//   CHEST / HOPPER: first slot in order that is empty or can merge the item.
//   FURNACE ABOVE: input slot. SIDE: fuel slot, fuel items only.
//   FURNACE BELOW: rejected.
int container_insert( NetContainerKind kind, ContainerContents &contents, ItemID item, int count, InsertFrom from );

// Takes one item out of the container under the kind's extract rules —
// CHEST/HOPPER give the first non-empty slot, FURNACE gives its output
// slot only. Returns false when nothing can leave.
bool container_extract_one( NetContainerKind kind, ContainerContents &contents, InventorySlot &out );

// One slot of an all-or-nothing compare-and-swap: the apply only commits
// when every `slot` still holds `expected`.
struct SlotCas {
    uint32_t slot;
    InventorySlot expected;
    InventorySlot value;
};

// All-or-nothing multi-slot compare-and-swap. On success every slot is set
// to its `value` (cleaned with container_clean_slot) and true is returned;
// on any mismatch nothing is written.
bool container_cas( ContainerContents &contents, const std::vector<SlotCas> &ops );
