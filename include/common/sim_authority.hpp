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
#include <glm/glm.hpp>

#include "common/chunk_dimensions.hpp"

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
