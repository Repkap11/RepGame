#pragma once

#include "common/bridge/voxelize_entries.hpp"

#include <string>
#include <vector>

class Chunk;
struct RepGameState;

namespace bridge2009 {

struct Scene;
struct SceneLoc;
struct GeometryModel;

// Internal voxelization seams, exposed for focused bridge
// regression tests. Not stable content-authoring APIs.
std::string classify_voxel_loc( const SceneLoc &loc );
void voxelize_loc_entries( const Scene &scene, const SceneLoc &loc, EntryMap &entries );
void voxelize_scene_entries( const Scene &scene, EntryMap &static_entries, EntryMap &dyn_entries );
void roof_stair_edges( EntryMap &entries );
// Turns candidate full-block column tops into bottom stairs facing the lower
// neighbour when both sides fit a one-block step (Falador-style walk ramps).
void walk_ramp_stairs( EntryMap &entries, const std::vector<PosKey> &candidates );
void voxelize_terrain_entries( const Scene &scene, EntryMap &entries, int scale );
int ground_decor_block_id( const SceneLoc &loc, const GeometryModel *model, bool walk_surface = false );
// Block row for a terrain height in blocks: monotone half-up rounding so
// adjacent samples can never land two rows apart (voxelize_internal.hpp).
int terrain_row( double units );
int pack_mesh_style( int color, int texture, int alpha );
int tree_mesh_leaf_weight( int style );

// Allocate the bridge's session-scoped external block templates. Call after
// block_definitions_initilize_definitions and before terrain workers start;
// voxelization only looks up the already-registered ids.
void register_dynamic_content();

// Fill one chunk (including its one-cell halo) from decoded 2009scape scenes.
// Returns false when the streaming source is disabled or any required zone is
// unavailable; the caller then uses normal mapgen for the chunk.
bool load_chunk_from_scenes( Chunk &chunk );

// Per-tick driver for the live scene channel (REPGAME_2009SCAPE_LIVE): drains
// the newest record the worker fetched and mirrors live deviations from the
// cache's baked dynamic-loc state into the world — added/changed objects land
// as bulk cell writes, removed ones restore what the static zone voxelization
// generates there. No-op when the source is unset.
void live_tick( RepGameState &state );

} // namespace bridge2009
