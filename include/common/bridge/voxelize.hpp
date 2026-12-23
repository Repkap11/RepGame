#pragma once

class Chunk;

namespace bridge2009 {

// Fill one chunk (including its one-cell halo) from decoded 2009scape scenes.
// Returns false when the streaming source is disabled or any required zone is
// unavailable; the caller then uses normal mapgen for the chunk.
bool load_chunk_from_scenes( Chunk &chunk );

} // namespace bridge2009
