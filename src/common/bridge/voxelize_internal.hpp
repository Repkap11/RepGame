#pragma once

// Declarations shared across the bridge voxelization translation units
// (voxelize*.cpp), split out of voxelize.cpp. Not a stable API — the public
// regression seams live in voxelize.hpp / voxelize_entries.hpp.

#include "common/Logging.hpp"
#include "common/block.hpp"
#include "common/bridge/scene_client.hpp"
#include "common/bridge/voxelize.hpp"

#include <array>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace bridge2009 {

enum class AtmosphereTier { Neutral, Moderate, Dark };

struct MeshCellPoint {
    int x = 0, y = 0, z = 0, style = 0;
};

struct MeshCellOffsets {
    bool valid = false;
    std::vector<MeshCellPoint> cells;
};

struct MeshOffsetKey {
    int geometry = 0, rx = 0, ry = 0, rz = 0;
    bool operator==( const MeshOffsetKey &o ) const { return geometry == o.geometry && rx == o.rx && ry == o.ry && rz == o.rz; }
};

struct MeshOffsetHash {
    size_t operator()( const MeshOffsetKey &k ) const {
        return size_t( uint32_t( k.geometry ) * 0x9e3779b1u ) ^ ( size_t( uint32_t( k.rx ) ) << 20 ) ^ ( size_t( uint32_t( k.ry ) ) << 10 ) ^ uint32_t( k.rz );
    }
};

using MeshOffsetCache = std::unordered_map<MeshOffsetKey, MeshCellOffsets, MeshOffsetHash>;

// One level-0 terrain column: the surface y and the block the "soil" band
// just under it repeats. load_chunk_from_scenes turns these into solid fill
// (soil band, thin stone band, then bedrock) down to the bottom of whatever
// chunk is being written, so no void ever exists under the terrain shell.
struct GroundColumn {
    int32_t top;
    BlockID soil;
};

BlockState make_state( BlockID id, int rotation = 0, bool waterlogged = false );
void put_entry( EntryMap &entries, int x, int y, int z, BlockID id, int rotation = 0, bool waterlogged = false, int priority = -1 );
std::string lower( std::string s );
bool contains( const std::string &s, const std::string &needle );
bool contains_any( const std::string &s, std::initializer_list<const char *> needles );
bool has_token( const std::string &s, const std::string &needle );
bool has_any_token( const std::string &s, std::initializer_list<const char *> needles );
std::vector<std::string> lower_options( const SceneLoc &loc );
bool option_in( const std::vector<std::string> &ops, std::initializer_list<const char *> values );
bool dynamic_loc( const SceneLoc &loc );
int round_half_even( double value );
// Block row for a terrain height in blocks. Monotone half-up rounding: two
// samples at most one block apart never land two rows apart, which
// half-even rounding breaks on the cache's common .5 heights (2.5 -> 2,
// 3.5 -> 4) and turns smooth one-block-per-column ramps into 2-high steps.
// Every terrain-contact lookup must use it so locs stay seated on the terrain.
int terrain_row( double units );
std::array<int, 3> rgb_parts( int rgb );
int texture_modulated_color( int color, int tex_color );
std::array<int, 3> hsl16_to_rgb( int hsl );
AtmosphereTier atmosphere_tier( float ambient );
BlockID darken_block_for_atmosphere( BlockID block, float ambient );
BlockID terrain_surface( const Scene &scene, int u, int v, int level, int scale );
double corner_height( const ScenePlane &plane, int x, int y );
double subtile_height( const ScenePlane &plane, int u, int v, int scale );
BlockID material_by_color( int color, int tex_color, BlockID wood, BlockID stone, BlockID sand, BlockID pale );
bool fieldstone_texture( int tex );
BlockID wall_block( const std::string &name, int color, int tex, int tex_color );
BlockID plant_block( const std::string &name );
bool greenish( int color );
BlockID small_stones_block();
BlockID register_scatter_block( const char *key, const char *name, unsigned char custom_shape, TextureID texture = TEX_GRAVEL );
BlockID small_pebbles_block();
BlockID stone_shards_block();
BlockID debris_scatter_block();
BlockID leaf_litter_block();
BlockID wood_debris_block();
BlockID slab_variant( BlockID block );
BlockID full_variant( BlockID slab );
// Walkable deck detection for upper-level flat decor over a culled floor
// (the Lumbridge bridge): walk_deck_slab returns the loc's colliding slab
// material (AIR when the loc is not such a deck), and walk_deck_entries
// emits the deck as a half-block heightfield of its own plane's heights so
// slopes stay walk-smooth.
BlockID walk_deck_slab( const Scene &scene, const SceneLoc &loc );
void walk_deck_entries( const Scene &scene, const SceneLoc &loc, BlockID slab, EntryMap &entries );
bool stone_button_loc( const SceneLoc &loc );
bool doorway_trim_loc( const SceneLoc &loc );
BlockID ground_decor_block_impl( const SceneLoc &loc, const GeometryModel *model, bool walk_surface );
std::array<double, 3> loc_tile_dims( const SceneLoc &loc );
std::string classify_voxel_loc_impl( const SceneLoc &loc );
std::pair<BlockID, BlockID> tree_blocks( const std::string &name );
BlockID ore_block( const SceneLoc &loc );
BlockID decor_block( const SceneLoc &loc );
BlockID stair_variant( BlockID block );
BlockID roof_fill_block( BlockID block );
std::array<int, 4> bbox_scene_tiles( const SceneLoc &loc, int scale );
void loc_entries( const Scene &scene, const SceneLoc &loc, EntryMap &entries );
uint64_t fnv1a_update( uint64_t h, const void *data, size_t size );
int floor_div_pos( int value, int divisor );
void replace_with_mesh_voxels( const Scene &scene, const SceneLoc &loc, const std::string &kind, EntryMap &heuristic, MeshOffsetCache &offset_cache );
BlockID fill_block( const GroundColumn &col, int y );
void voxelize_terrain( const Scene &scene, EntryMap &entries, std::vector<GroundColumn> &ground, int scale );

} // namespace bridge2009
