#pragma once

#include "common/bridge/scene_format.hpp"

#include <memory>
#include <string>

namespace bridge2009 {

constexpr int BAKE_ANCHOR_X = 2808;
constexpr int BAKE_ANCHOR_Y = 3224;
constexpr int SCENE_HALF = 52;

int voxel_scale();
float vertical_scale();
int base_y();

bool scene_source_enabled();
const char *scene_source_address();

// Zone indices are the 8-tile cache zone coordinates used by rt4-export-scene.
// The bake lattice is anchored at BAKE_ANCHOR_* and advances 104 tiles (13 zones).
int zone_index_for_tile_x( int tile_x );
int zone_index_for_tile_y( int tile_y );

// Returns nullptr when the server/socket is unavailable or has no cached map
// data for the zone. The shared connection and decoded-zone LRU are internally
// synchronized; terrain workers may call this concurrently.
std::shared_ptr<const Scene> load_zone( int zone_x, int zone_y );
std::shared_ptr<const Scene> zone_for_rs_tile( int tile_x, int tile_y );

// RepGame world cell <-> RS tile coordinate conversion using the offline bake's
// fixed BAKE_ANCHOR_* frame. These are continuous inverse transforms; callers
// floor them when they need tile indices.
double rs_tile_x_from_world_x( double x );
double rs_tile_y_from_world_z( double z );
double world_x_from_rs_subtile( int scene_origin_x, double subtile_x );
double world_z_from_rs_subtile( int scene_origin_y, double subtile_y );

} // namespace bridge2009
