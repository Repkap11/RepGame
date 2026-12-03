#pragma once

// Simulation authority (docs/multiplayer.md "Simulation authority"): in
// singleplayer every loaded cell simulates locally; in multiplayer only
// the client holding a chunk's CHUNK_ROLE OWNER grant runs block-update
// side effects for it. A cell whose chunk has no local OWNER is frozen —
// like an MC chunk outside the ticking radius. Player intent (own edits,
// button/lever/door clicks, pressure plates, debug setblock) is exempt and
// always applies locally; see PlayerBlockPlacedEvent::intent and the
// drain-time sim_allowed gate in BlockUpdateQueue.cpp.

#include <cmath>
#include <stdint.h>
#include <glm/glm.hpp>

#include "common/chunk_dimensions.hpp"
#include "common/block_types.hpp"

struct RepGameState;

// Chunk the block position belongs to, floor-dividing like the loader.
inline glm::ivec3 chunk_pos_of( const glm::ivec3 &pos ) {
    return glm::ivec3( static_cast<int>( floor( static_cast<double>( pos.x ) / CHUNK_SIZE_X ) ),
                       static_cast<int>( floor( static_cast<double>( pos.y ) / CHUNK_SIZE_Y ) ),
                       static_cast<int>( floor( static_cast<double>( pos.z ) / CHUNK_SIZE_Z ) ) );
}

// True when this client simulates the chunk: always in singleplayer; in
// multiplayer only while a CHUNK_ROLE OWNER grant is held.
bool sim_owns_chunk( const RepGameState &state, const glm::ivec3 &chunk_pos );

// Same for one cell's containing chunk.
bool sim_owns_cell( const RepGameState &state, const glm::ivec3 &pos );

// Why this client may write the cell. Every simulation write states one.
enum class SimWrite : uint8_t {
    Owner,     // block-update side effect: written only if sim_owns_cell(pos), else skipped
    Intent,    // the local player's own action and its inseparable halves (door/bed/chest partner)
    BodySim,   // written by the client simulating an entity body (TNT blast, falling/piston landing)
    Structure, // multi-cell effect authorised once at its origin (tree/bamboo growth, piston push); all-or-nothing, never split at a chunk border
};
enum class WriteKind : uint8_t { Edit, Natural }; // World::set_loaded_block vs set_loaded_block_natural
// Writes the cell locally and relays it as BLOCK_UPDATE. Returns false (nothing written, nothing relayed)
// only for SimWrite::Owner on a cell this client does not simulate. No neighbour wakes — callers keep those.
bool sim_write_block( RepGameState &state, const glm::ivec3 &pos, const BlockState &bs, SimWrite authority, uint8_t net_flags, WriteKind kind = WriteKind::Edit );
