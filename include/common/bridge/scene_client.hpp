#pragma once

#include "common/bridge/scene_format.hpp"

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace bridge2009 {

// Coordinate reference: RepGame world (0,0) is the Lumbridge home tile, RS (3222,3218).
constexpr int BRIDGE_REFERENCE_X = 3170;
constexpr int BRIDGE_REFERENCE_Y = 3166;
// The offline-zone lattice must stay aligned to the cache's 8-tile zones; it is
// deliberately independent of the coordinate reference so spawn can use an exact tile.
constexpr int ZONE_LATTICE_ANCHOR_X = 3168;
constexpr int ZONE_LATTICE_ANCHOR_Y = 3168;
constexpr int SCENE_HALF = 52;

int voxel_scale();
float vertical_scale();
int base_y();

// Top solid cell of the fallback floor (RT4_FLAT_Y, default RT4_BASE_Y):
// columns no fetched zone covers generate as flat sandstone down to the
// chunk bottom instead of procedural terrain — no holes or peaks past the
// streamed map's edge.
int flat_y();

bool scene_source_enabled();
const char *scene_source_address();

// REPGAME_2009SCAPE_LIVE=unix:/path — rt4-drive's --scene-live socket, serving
// the current area's R4SC record (locs carry the shown varp/multi-loc state and
// server loc changes). live_tick diffs each new record into the world.
bool live_source_enabled();
const char *live_source_address();

// The live scene worker: started lazily by live_tick, polls the record on a
// rev-gated request so unchanged polls stay tiny. live_scene_take drains the
// newest parsed scene once (game thread only).
void live_client_start();
std::shared_ptr<const Scene> live_scene_take();

// Zone indices are the 8-tile cache zone coordinates used by rt4-export-scene.
// The offline lattice is anchored at ZONE_LATTICE_ANCHOR_* and advances 104 tiles (13 zones).
int zone_index_for_tile_x( int tile_x );
int zone_index_for_tile_y( int tile_y );

// Returns nullptr when the server/socket is unavailable or has no cached map
// data for the zone. The shared connection and decoded-zone LRU are internally
// synchronized; terrain workers may call this concurrently.
std::shared_ptr<const Scene> load_zone( int zone_x, int zone_y );
std::shared_ptr<const Scene> zone_for_rs_tile( int tile_x, int tile_y );

// Non-blocking cache probe: true when the zone's fetch already resolved — out
// may be nullptr, meaning the zone is known to have no map data. Never touches
// the socket, so the game thread can call it freely.
bool peek_zone( int zone_x, int zone_y, std::shared_ptr<const Scene> &out );

// Queue zone fetches on a persistent background pool (3 threads, deduped).
// load_zone's per-zone mutexes keep this from duplicating terrain-worker
// fetches; a fetched non-null scene is passed to the ready hook (below) so the
// pool can also warm derived caches. No-op without REPGAME_2009SCAPE.
void prefetch_zones( const std::vector<std::pair<int, int>> &zones );

// Optional hook run on prefetch-pool threads with each fetched scene
// (voxelize.cpp registers its VoxelZone cache warmer). Set once at init.
void set_zone_ready_hook( void ( *hook )( const std::shared_ptr<const Scene> & ) );

// RepGame world cell <-> RS tile coordinate conversion using the fixed
// BRIDGE_REFERENCE_* frame. These are continuous inverse transforms; callers
// floor them when they need tile indices.
double rs_tile_x_from_world_x( double x );
double rs_tile_y_from_world_z( double z );
double world_x_from_rs_subtile( int scene_origin_x, double subtile_x );
double world_z_from_rs_subtile( int scene_origin_y, double subtile_y );

} // namespace bridge2009
