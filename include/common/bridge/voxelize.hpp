#pragma once

class Chunk;
struct RepGameState;

namespace bridge2009 {

// Fill one chunk (including its one-cell halo) from decoded 2009scape scenes.
// Returns false when the streaming source is disabled or any required zone is
// unavailable; the caller then uses normal mapgen for the chunk.
bool load_chunk_from_scenes( Chunk &chunk );

// Per-tick driver for the live scene channel (REPGAME_2009SCAPE_LIVE): drains
// the newest record the worker fetched and mirrors dynamic-loc diffs into the
// world — added/changed objects land as bulk cell writes (same persisted-edit
// semantics the MCP set_sparse path used), removed ones restore what the
// static zone voxelization generates there. No-op when the source is unset.
void live_tick( RepGameState &state );

} // namespace bridge2009
