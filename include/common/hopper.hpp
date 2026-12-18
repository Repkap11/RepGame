#pragma once

// Hopper containers: a placed hopper block owns a fixed 5-slot inventory,
// stored per-chunk on the client and (as a generic container blob) on the
// server. This header is intentionally low-level (no renderer/GL types) so
// it can be shared by the client, the server, and the wire protocol.

#include <glm/glm.hpp>
#include <map>

#include "common/block_definitions.hpp"
#include "common/chest.hpp" // Compare_I_Vec3

#define HOPPER_SLOTS 5

// One hopper's contents plus its client-local transfer state. cooldown_gt
// (game ticks until the next push/pull), pending_in (room reserved for
// in-flight pulls), and fail_backoff_gt (MP op-failure backoff, doubles to
// a 32-game-tick cap) are never serialized or synced.
struct HopperContents {
    InventorySlot slots[ HOPPER_SLOTS ];
    int cooldown_gt;
    int pending_in;
    int fail_backoff_gt;

    HopperContents( ) {
        clear( );
    }

    void clear( ) {
        for ( int i = 0; i < HOPPER_SLOTS; i++ ) {
            slots[ i ].item_id = LAST_BLOCK_ID;
            slots[ i ].quantity = 0;
        }
        cooldown_gt = 0;
        pending_in = 0;
        fail_backoff_gt = 0;
    }
};

// Hoppers are identified by block id, not a Block-definition flag, so the
// server (which never initializes the GL-backed block_definitions table)
// can answer the same question.
static inline bool block_is_hopper( BlockID id ) {
    return id == HOPPER;
}

// Hopper contents keyed by world block position (file + server form). The
// client-side Chunk instead keys by in-chunk block index.
typedef std::map<glm::ivec3, HopperContents, Compare_I_Vec3> HopperContentsMap;
