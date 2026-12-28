#include "voxelize_internal.hpp"

#include <algorithm>
#include <unordered_set>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glm/gtc/constants.hpp>

namespace bridge2009 {

namespace {

// An eave often overhangs a recessed upper wall or parapet, leaving an open
// band between the wall top and the roof's underside through which you can
// see sky — the source data only fills it with scattered decor pieces.
// Complete the band: under each column's lowest roof cell, fill down to the
// column's own structure with the roof's solid material — a fascia that
// reads as a jettied upper wall. Capped at a few cells so canopies on posts
// and free-floating overhangs stay open.
void eave_soffit_fill( EntryMap &entries, const EntryMap &roof_entries, const EntryMap &dyn_entries ) {
    std::unordered_map<int64_t, std::vector<int>> columns;
    for ( const auto &pair : entries )
        columns[ ( int64_t( uint32_t( pair.first.x ) ) << 32 ) | uint32_t( pair.first.z ) ].push_back( pair.first.y );
    std::unordered_map<int64_t, std::pair<int, BlockID>> roof_lo;
    for ( const auto &pair : roof_entries ) {
        const int64_t ck = ( int64_t( uint32_t( pair.first.x ) ) << 32 ) | uint32_t( pair.first.z );
        auto it = roof_lo.find( ck );
        if ( it == roof_lo.end() || pair.first.y < it->second.first ) roof_lo[ ck ] = { pair.first.y, pair.second.state.id };
    }
    for ( const auto &col : roof_lo ) {
        const int lo_y = col.second.first;
        int below = INT32_MIN;
        const auto cit = columns.find( col.first );
        if ( cit != columns.end() )
            for ( const int y : cit->second )
                if ( y < lo_y ) below = std::max( below, y );
        if ( below == INT32_MIN ) continue;
        const int gap = lo_y - below - 1;
        if ( gap < 1 || gap > 5 ) continue;
        const int x = int( int32_t( uint32_t( col.first >> 32 ) ) );
        const int z = int( int32_t( uint32_t( col.first ) ) );
        const BlockID fill = roof_fill_block( col.second.second );
        for ( int y = below + 1; y < lo_y; y++ )
            if ( dyn_entries.find( PosKey{ x, y, z } ) == dyn_entries.end() ) put_entry( entries, x, y, z, fill );
    }
}

int rs_object_yaw( const SceneLoc &loc, int base_yaw = 1 ) {
    return ( base_yaw - loc.rotation ) & 3;
}

int entry_rotation( const SceneLoc &loc, BlockID block ) {
    if ( block == FENCE_GATE || block == WOODEN_DOOR || block == WOODEN_DOOR_UPPER || block == STANDING_SIGN ) return rs_object_yaw( loc );
    if ( block == OAK_STAIRS || block == STONE_STAIRS || block == SANDSTONE_STAIRS || block == BIRCH_STAIRS ||
            block == SPRUCE_STAIRS || block == DARK_OAK_STAIRS || block == COBBLED_DEEPSLATE_STAIRS || block == DEEPSLATE_BRICK_STAIRS ) return rs_object_yaw( loc, 2 );
    if ( block == LADDER || block == CHEST || block == FURNACE || block == LIT_FURNACE ) return rs_object_yaw( loc );
    return 0;
}

} // namespace

std::array<int, 4> bbox_scene_tiles( const SceneLoc &loc, int scale ) {
    const int min_x = int( floor( loc.min_bounds[ 0 ] / 128.0 * scale ) );
    const int max_x = int( floor( loc.max_bounds[ 0 ] / 128.0 * scale ) );
    const int min_y = int( floor( ( -loc.max_bounds[ 2 ] ) / 128.0 * scale ) );
    const int max_y = int( floor( ( -loc.min_bounds[ 2 ] ) / 128.0 * scale ) );
    return { min_x, min_y, max_x, max_y };
}

namespace {

std::array<int, 4> upright_door_footprint( const SceneLoc &loc, int scale, std::array<int, 4> bbox ) {
    auto &[ sx0, sy0, sx1, sy1 ] = bbox;
    const double span_x = double( loc.max_bounds[ 0 ] ) - loc.min_bounds[ 0 ];
    const double span_z = double( loc.max_bounds[ 2 ] ) - loc.min_bounds[ 2 ];
    if ( span_x == span_z && ( sx0 == sx1 || sy0 == sy1 ) ) return bbox;
    if ( span_z > span_x || ( span_z == span_x && ( rs_object_yaw( loc ) & 1 ) != 0 ) ) {
        const double mid_x = ( double( loc.min_bounds[ 0 ] ) + loc.max_bounds[ 0 ] ) * 0.5;
        sx0 = sx1 = std::clamp( int( floor( mid_x / 128.0 * scale ) ), sx0, sx1 );
    } else {
        const double mid_y = -( double( loc.min_bounds[ 2 ] ) + loc.max_bounds[ 2 ] ) * 0.5;
        sy0 = sy1 = std::clamp( int( floor( mid_y / 128.0 * scale ) ), sy0, sy1 );
    }
    return bbox;
}

bool zero_height_centrepiece( const SceneLoc &loc ) {
    if ( contains( lower( loc.name ), "waterlily" ) ) return false;
    // Ground-plane decals are terrain detail, but flat sheets on upper floors
    // are real geometry (notably roof caps) and must survive voxelization.
    if ( loc.level > 0 ) return false;
    return ( loc.shape == 10 || loc.shape == 11 ) && loc.max_bounds[ 1 ] - loc.min_bounds[ 1 ] <= 8;
}

std::vector<std::array<int, 3>> voxel_branch_cells( int x0, int z0, int y0, int x1, int z1, int y1, bool x_first ) {
    const int mid_x = x0 + round_half_even( ( x1 - x0 ) * 0.55 );
    const int mid_z = z0 + round_half_even( ( z1 - z0 ) * 0.55 );
    const int mid_y = y0 + int( ceil( ( y1 - y0 ) * 0.45 ) );
    std::vector<std::array<int, 3>> path{ { x0, z0, y0 } };
    auto add = [&path]( int x, int z, int y ) {
        if ( path.back() != std::array<int, 3>{ x, z, y } ) path.push_back( { x, z, y } );
    };
    auto horizontal = [&]( int target_x, int target_z, int y, bool x_then_z ) {
        int x = path.back()[ 0 ], z = path.back()[ 1 ];
        for ( int axis_pass = 0; axis_pass < 2; axis_pass++ ) {
            const bool do_x = ( axis_pass == 0 ) == x_then_z;
            if ( do_x ) {
                while ( x != target_x ) {
                    x += target_x > x ? 1 : -1;
                    add( x, z, y );
                }
            } else {
                while ( z != target_z ) {
                    z += target_z > z ? 1 : -1;
                    add( x, z, y );
                }
            }
        }
    };
    auto vertical = [&]( int target_y ) {
        int x = path.back()[ 0 ], z = path.back()[ 1 ], y = path.back()[ 2 ];
        while ( y != target_y ) {
            y += target_y > y ? 1 : -1;
            add( x, z, y );
        }
    };
    horizontal( mid_x, mid_z, y0, x_first );
    vertical( mid_y );
    horizontal( x1, z1, mid_y, !x_first );
    vertical( y1 );
    return path;
}

struct LocVoxelizer {
    const Scene &scene;
    const SceneLoc &loc;
    const ScenePlane *heights_plane;
    std::string kind;
    int scale;
    double vscale;
    int base;
    int ground_y;
    double ground_units;
    bool elevated;
    int elevated_bottom_y;
    EntryMap &entries;

    int repx( int lx ) const { return int( round( world_x_from_rs_subtile( scene.origin_x, lx ) ) ); }
    int repz( int ly ) const { return int( round( world_z_from_rs_subtile( scene.origin_y, ly ) ) ); }

    int contact_y( int lx, int ly ) const {
        if ( heights_plane == nullptr ) return ground_y;
        const int tx = std::clamp( lx / scale, 0, SCENE_SIZE - 1 );
        const int ty = std::clamp( ly / scale, 0, SCENE_SIZE - 1 );
        const double units = ( -corner_height( *heights_plane, tx, ty ) / 128.0 ) * vscale;
        return base + terrain_row( units );
    }

    int terrain_contact_y( int lx, int ly ) const {
        if ( heights_plane == nullptr ) return ground_y;
        const int u = std::clamp( lx, 0, SCENE_SIZE * scale - 1 );
        const int v = std::clamp( ly, 0, SCENE_SIZE * scale - 1 );
        const double units = ( -subtile_height( *heights_plane, u, v, scale ) / 128.0 ) * vscale;
        return base + terrain_row( units );
    }

    int floor_above_y( int lx, int ly ) const {
        if ( loc.level + 1 >= SCENE_PLANES ) return INT32_MIN;
        const ScenePlane &upper = scene.planes[ loc.level + 1 ];
        const int u = std::clamp( lx, 0, SCENE_SIZE * scale - 1 );
        const int v = std::clamp( ly, 0, SCENE_SIZE * scale - 1 );
        if ( terrain_surface( scene, u, v, loc.level + 1, scale ) == AIR ) return INT32_MIN;
        const double units = ( -subtile_height( upper, u, v, scale ) / 128.0 ) * vscale;
        return base + terrain_row( units );
    }

    bool spans_planes() const { return kind == "stairs" || kind == "roof"; }

    int bottom_y( int lx, int ly ) const {
        return elevated ? elevated_bottom_y : contact_y( lx, ly ) + 1;
    }

    void cell( int lx, int ly, int yoff, BlockID block, int rotation_override = -1, bool waterlogged = false, int fixed_contact_y = INT32_MIN ) {
        const int x = repx( lx );
        const int z = repz( ly );
        const int bottom = !elevated && fixed_contact_y != INT32_MIN ? fixed_contact_y + 1 : bottom_y( lx, ly );
        const int y = bottom + yoff;
        const int ceiling = floor_above_y( lx, ly );
        if ( ceiling != INT32_MIN && y >= ceiling && !spans_planes() ) return;
        int rotation = rotation_override >= 0 ? rotation_override : entry_rotation( loc, block );
        put_entry( entries, x, y, z, block, rotation, waterlogged );
    }
};

} // namespace

BlockID walk_deck_slab( const Scene &scene, const SceneLoc &loc ) {
    if ( loc.level <= 0 || classify_voxel_loc_impl( loc ) != "ground_decor" ) return AIR;
    const int scale = voxel_scale();
    const int level = std::clamp( int( loc.level ), 0, SCENE_PLANES - 1 );
    const auto bbox = bbox_scene_tiles( loc, scale );
    const int cx = round_half_even( ( bbox[ 0 ] + bbox[ 2 ] + 1 ) / 2.0 );
    const int cy = round_half_even( ( bbox[ 1 ] + bbox[ 3 ] + 1 ) / 2.0 );
    const int tx = std::clamp( int( loc.tile_x ), 0, SCENE_SIZE - 1 );
    const int ty = std::clamp( int( loc.tile_y ), 0, SCENE_SIZE - 1 );
    const int tile_u = std::clamp( cx, tx * scale, ( tx + 1 ) * scale - 1 );
    const int tile_v = std::clamp( cy, ty * scale, ( ty + 1 ) * scale - 1 );
    if ( terrain_surface( scene, tile_u, tile_v, level, scale ) != AIR ) return AIR;
    const GeometryModel *model = loc.geometry >= 0 && loc.geometry < static_cast<int>( scene.geometry_models.size() ) ? &scene.geometry_models[ loc.geometry ] : nullptr;
    const BlockID material = darken_block_for_atmosphere( ground_decor_block_impl( loc, model, true ), scene.atmosphere_ambient_at( tx, ty ) );
    // The deck material comes back as a slab for flat locs and as its full
    // block for thicker sloped pieces (the 0.25-tile "flat" cutoff); either
    // half of a slab pair works for the heightfield. Materials outside the
    // slab table (trapdoor, plants, carpets) keep their regular path.
    BlockID slab = material;
    if ( full_variant( slab ) == slab ) slab = slab_variant( slab );
    return full_variant( slab ) != slab ? slab : AIR;
}

void walk_deck_entries( const Scene &scene, const SceneLoc &loc, BlockID slab, EntryMap &entries ) {
    const int scale = voxel_scale();
    const double vscale = vertical_scale();
    const int base = base_y();
    const int level = std::clamp( int( loc.level ), 0, SCENE_PLANES - 1 );
    const ScenePlane &plane = scene.planes[ level ];
    // Unlike bbox_scene_tiles' inclusive floor() max, only subtiles the bounds
    // overlap with positive length are covered — a bound ending exactly on a
    // tile edge must not spill a deck cell (or a clip column) into the
    // neighbouring tile's floor.
    int lx0 = int( floor( loc.min_bounds[ 0 ] * scale / 128.0 ) );
    int lx1 = int( ceil( loc.max_bounds[ 0 ] * scale / 128.0 ) ) - 1;
    int ly0 = int( floor( -loc.max_bounds[ 2 ] * scale / 128.0 ) );
    int ly1 = int( ceil( -loc.min_bounds[ 2 ] * scale / 128.0 ) ) - 1;
    if ( lx1 < lx0 ) lx1 = lx0;
    if ( ly1 < ly0 ) ly1 = ly0;
    const BlockID full = full_variant( slab );
    for ( int lx = lx0; lx <= lx1; lx++ ) {
        for ( int ly = ly0; ly <= ly1; ly++ ) {
            const int u = std::clamp( lx, 0, SCENE_SIZE * scale - 1 );
            const int v = std::clamp( ly, 0, SCENE_SIZE * scale - 1 );
            const double units = ( -subtile_height( plane, u, v, scale ) / 128.0 ) * vscale;
            const int halves = int( floor( 2.0 * units + 0.5 ) );
            const int x = int( round( world_x_from_rs_subtile( scene.origin_x, lx ) ) );
            const int z = int( round( world_z_from_rs_subtile( scene.origin_y, ly ) ) );
            if ( ( halves & 1 ) == 0 ) put_entry( entries, x, base + halves / 2, z, full );
            else put_entry( entries, x, base + ( halves + 1 ) / 2, z, slab, 0 );
        }
    }
}

void loc_entries( const Scene &scene, const SceneLoc &loc, EntryMap &entries ) {
    const std::string kind = classify_voxel_loc_impl( loc );
    if ( zero_height_centrepiece( loc ) || doorway_trim_loc( loc ) ) return;
    const int scale = voxel_scale();
    const double vscale = vertical_scale();
    const int base = base_y();
    const auto bbox = bbox_scene_tiles( loc, scale );
    const int sx0 = bbox[ 0 ], sy0 = bbox[ 1 ], sx1 = bbox[ 2 ], sy1 = bbox[ 3 ];
    const int width = std::max( 1, sx1 - sx0 + 1 );
    const int depth = std::max( 1, sy1 - sy0 + 1 );
    const double height_units = std::max( 1.0, ( loc.max_bounds[ 1 ] - loc.min_bounds[ 1 ] ) / 128.0 * vscale );
    int height = std::max( 1, std::min( 8 * scale, int( ceil( height_units ) ) ) );
    const int level = std::clamp( int( loc.level ), 0, SCENE_PLANES - 1 );
    const ScenePlane &plane = scene.planes[ level ];
    const int tx = std::clamp( int( loc.tile_x ), 0, SCENE_SIZE - 1 );
    const int ty = std::clamp( int( loc.tile_y ), 0, SCENE_SIZE - 1 );
    const float ambient = scene.atmosphere_ambient_at( tx, ty );
    auto shade = [ambient]( BlockID block ) { return darken_block_for_atmosphere( block, ambient ); };
    const double ground_units = ( -corner_height( plane, tx, ty ) / 128.0 ) * vscale;
    const int ground_y = base + terrain_row( ground_units );
    const double model_units = ( loc.min_bounds[ 1 ] / 128.0 ) * vscale;
    const bool elevated = model_units - ground_units > 0.65;
    const int elevated_bottom_y = base + round_half_even( model_units ) + 1;
    LocVoxelizer lv{ scene, loc, &plane, kind, scale, vscale, base, ground_y, ground_units, elevated, elevated_bottom_y, entries };

    const int cx = round_half_even( ( sx0 + sx1 + 1 ) / 2.0 );
    const int cy = round_half_even( ( sy0 + sy1 + 1 ) / 2.0 );
    const int tile_u = std::clamp( cx, tx * scale, ( tx + 1 ) * scale - 1 );
    const int tile_v = std::clamp( cy, ty * scale, ( ty + 1 ) * scale - 1 );
    bool leafless_dead = false;
    int tree_max_y = INT32_MAX;
    int trunk = 0;

    if ( kind == "tree" ) {
        const auto blocks = tree_blocks( loc.name );
        const BlockID trunk_block = shade( blocks.first );
        const BlockID leaf_block = blocks.second;
        const std::string n = lower( loc.name );
        leafless_dead = leaf_block == AIR && ( contains( n, "dead" ) || contains( n, "burnt" ) );
        const int tree_contact_y = leafless_dead ? lv.terrain_contact_y( cx, cy ) : lv.contact_y( cx, cy );
        auto tree_cell = [&]( int lx, int ly, int yoff, BlockID block ) {
            lv.cell( lx, ly, yoff, block, -1, false, leafless_dead ? tree_contact_y : INT32_MIN );
        };
        if ( leafless_dead ) {
            const int short_tree_height = 3 * scale;
            if ( height > short_tree_height ) height = short_tree_height + int( ceil( ( height - short_tree_height ) * 0.5 ) );
            tree_max_y = tree_contact_y + height;
            const auto dims = loc_tile_dims( loc );
            const double spread_tiles = std::max( dims[ 0 ], dims[ 2 ] );
            const double trunk_ratio = spread_tiles >= 1.5 ? 0.55 : 0.62;
            trunk = std::max( 2, std::min( height - 1, int( ceil( height * trunk_ratio ) ) ) );
        } else {
            trunk = std::max( 2, std::min( 6 * scale, height - 1 ) );
        }
        const int trunk_w = scale < 3 ? 1 : 2;
        std::unordered_set<int64_t> written;
        for ( int txo = 0; txo < trunk_w; txo++ ) {
            for ( int tzo = 0; tzo < trunk_w; tzo++ ) {
                for ( int yo = 0; yo < trunk; yo++ ) {
                    const int lx = cx - trunk_w / 2 + txo, ly = cy - trunk_w / 2 + tzo;
                    written.insert( ( int64_t( lx + 1024 ) << 32 ) | ( int64_t( ly + 1024 ) << 16 ) | ( yo + 1024 ) );
                    tree_cell( lx, ly, yo, trunk_block );
                }
            }
        }
        if ( leafless_dead ) {
            const auto dims = loc_tile_dims( loc );
            const double spread_tiles = std::max( dims[ 0 ], dims[ 2 ] );
            const int branch_base = std::max( 1, trunk - 1 );
            const int branch_top = std::max( branch_base, height - 1 );
            const double spread_cells = spread_tiles * scale;
            const int branch_count = spread_tiles >= 2.5 ? 5 : spread_tiles >= 1.5 ? 4 : spread_cells < 2.5 ? 1 : 2;
            constexpr int angles[] = { 20, 152, 244, 91, 305 };
            constexpr double lengths[] = { 0.9, 0.68, 0.8, 0.55, 0.75 };
            constexpr double top_fracs[] = { 1.0, 0.76, 0.9, 0.66, 0.84 };
            const int model_seed = loc.id;
            const int angle_offset = ( ( model_seed * 37 ) % 23 ) - 11;
            for ( int branch = 0; branch < branch_count; branch++ ) {
                const double angle = ( angles[ branch ] + loc.rotation * 90 + angle_offset ) * glm::pi<double>( ) / 180.0;
                const double cos_a = cos( angle ), sin_a = sin( angle );
                const int edge_lx = cos_a > 0.15 ? sx1 : cos_a < -0.15 ? sx0 : cx;
                const int edge_ly = sin_a > 0.15 ? sy1 : sin_a < -0.15 ? sy0 : cy;
                int end_lx = int( floor( cx + ( edge_lx - cx ) * lengths[ branch ] + 0.5 ) );
                int end_ly = int( floor( cy + ( edge_ly - cy ) * lengths[ branch ] + 0.5 ) );
                if ( end_lx == cx && end_ly == cy ) {
                    if ( fabs( cos_a ) >= fabs( sin_a ) ) {
                        const int step = cos_a >= 0 ? 1 : -1;
                        end_lx = cx + step;
                        if ( !( sx0 <= end_lx && end_lx <= sx1 ) && sx0 <= cx - step && cx - step <= sx1 ) end_lx = cx - step;
                    } else {
                        const int step = sin_a >= 0 ? 1 : -1;
                        end_ly = cy + step;
                        if ( !( sy0 <= end_ly && end_ly <= sy1 ) && sy0 <= cy - step && cy - step <= sy1 ) end_ly = cy - step;
                    }
                }
                const int end_y = branch_base + int( ceil( ( branch_top - branch_base ) * top_fracs[ branch ] ) );
                for ( const auto &p : voxel_branch_cells( cx, cy, branch_base, end_lx, end_ly, end_y, branch % 2 == 0 ) ) {
                    const int64_t key = ( int64_t( p[ 0 ] + 1024 ) << 32 ) | ( int64_t( p[ 1 ] + 1024 ) << 16 ) | ( p[ 2 ] + 1024 );
                    if ( written.insert( key ).second ) tree_cell( p[ 0 ], p[ 1 ], p[ 2 ], trunk_block );
                }
            }
        } else if ( leaf_block != AIR ) {
            const int leaf_y = std::max( 1, trunk - 1 );
            for ( int dx = -scale; dx <= scale; dx++ ) {
                for ( int dy = -scale; dy <= scale; dy++ ) {
                    for ( int yo = leaf_y; yo < leaf_y + scale + 1; yo++ ) {
                        if ( abs( dx ) + abs( dy ) <= 2 * scale ) tree_cell( cx + dx, cy + dy, yo, leaf_block );
                    }
                }
            }
        }
    } else if ( kind == "rock" ) {
        const BlockID block = shade( ore_block( loc ) );
        for ( int lx = sx0; lx <= std::min( sx1, sx0 + scale ); lx++ )
            for ( int ly = sy0; ly <= std::min( sy1, sy0 + scale ); ly++ )
                for ( int yo = 0; yo < std::min( 2 * scale, height ); yo++ ) lv.cell( lx, ly, yo, block );
    } else if ( kind == "wall" ) {
        BlockID material = wall_block( loc.name, loc.color, loc.tex, loc.tex_color );
        // Rough fieldstone below building-wall height (240) is a free-standing
        // dry-stone wall: stacked wall blocks rather than solid masonry.
        if ( fieldstone_texture( loc.tex ) && loc.max_bounds[ 1 ] - loc.min_bounds[ 1 ] < 200 ) {
            if ( material == DEEPSLATE_BRICKS ) material = DEEPSLATE_BRICK_WALL;
            else if ( material == COBBLED_DEEPSLATE ) material = COBBLED_DEEPSLATE_WALL;
            else if ( material == STONE_BRICKS || material == COBBLESTONE ) material = COBBLESTONE_WALL;
        }
        int wall_h = material == OAK_FENCE || material == IRON_BARS ? 1 : std::min( 2 * scale, height );
        material = shade( material );
        const int model_h = loc.max_bounds[ 1 ] - loc.min_bounds[ 1 ];
        const bool sparse = loc.fill >= 0 && loc.fill < 70;
        if ( ( sparse || ( model_h > 0 && model_h < 120 ) ) && material != OAK_LEAVES_PERSISTENT && material != FENCE_GATE ) {
            if ( material == OAK_PLANKS ) material = OAK_FENCE;
            else if ( material == BIRCH_PLANKS ) material = BIRCH_FENCE;
            else if ( material == SPRUCE_PLANKS ) material = SPRUCE_FENCE;
            else if ( material == DARK_OAK_PLANKS ) material = DARK_OAK_FENCE;
            else if ( material == STONE_BRICKS || material == COBBLESTONE ) material = COBBLESTONE_WALL;
            else if ( material == COBBLED_DEEPSLATE ) material = COBBLED_DEEPSLATE_WALL;
            else if ( material == DEEPSLATE_BRICKS ) material = DEEPSLATE_BRICK_WALL;
            else if ( material == MOSSY_COBBLESTONE ) material = MOSSY_COBBLESTONE_WALL;
            else if ( material == SANDSTONE ) material = SANDSTONE_WALL;
            wall_h = 1;
        }
        const auto [ wx0, wy0, wx1, wy1 ] = material == FENCE_GATE ? upright_door_footprint( loc, scale, bbox ) : bbox;
        for ( int lx = wx0; lx <= wx1; lx++ )
            for ( int ly = wy0; ly <= wy1; ly++ )
                for ( int yo = 0; yo < wall_h; yo++ ) lv.cell( lx, ly, yo, material );
    } else if ( kind == "roof" ) {
        const int cap_x = std::min( width, 8 * scale );
        const int cap_y = std::min( depth, 8 * scale );
        const BlockID material = slab_variant( shade( material_by_color( loc.color, loc.tex_color, OAK_PLANKS, STONE_BRICKS, SANDSTONE, BIRCH_PLANKS ) ) );
        for ( int lx = sx0; lx < sx0 + cap_x; lx++ )
            for ( int ly = sy0; ly < sy0 + cap_y; ly++ ) lv.cell( lx, ly, 0, material, 0 );
    } else if ( kind == "door" ) {
        const std::string n = lower( loc.name );
        const BlockID uniform_block = contains( n, "trapdoor" ) ? TRAPDOOR : contains( n, "gate" ) ? FENCE_GATE : AIR;
        const int gate_h = std::min( 2 * scale, height );
        const int door_h = std::max( 2, gate_h );
        const auto [ dx0, dy0, dx1, dy1 ] = uniform_block == TRAPDOOR ? bbox : upright_door_footprint( loc, scale, bbox );
        for ( int lx = dx0; lx <= dx1; lx++ ) {
            for ( int ly = dy0; ly <= dy1; ly++ ) {
                if ( uniform_block != AIR ) {
                    const int layers = uniform_block == TRAPDOOR ? 1 : gate_h;
                    for ( int yo = 0; yo < layers; yo++ ) lv.cell( lx, ly, yo, uniform_block );
                    continue;
                }
                const int ceiling = lv.floor_above_y( lx, ly );
                const int column_h = ceiling == INT32_MIN ? door_h : std::min( door_h, ceiling - lv.bottom_y( lx, ly ) );
                for ( int yo = 0; yo + 1 < column_h; yo += 2 ) {
                    lv.cell( lx, ly, yo, WOODEN_DOOR );
                    lv.cell( lx, ly, yo + 1, WOODEN_DOOR_UPPER );
                }
                if ( column_h > 0 && column_h % 2 == 1 ) lv.cell( lx, ly, column_h - 1, shade( OAK_PLANKS ) );
            }
        }
    } else if ( kind == "chest" ) {
        lv.cell( cx, cy, 0, CHEST );
    } else if ( kind == "water_feature" ) {
        const std::string n = lower( loc.name );
        if ( contains( n, "sink" ) || contains( n, "waterpump" ) || contains( n, "water pump" ) ) {
            lv.cell( cx, cy, 0, WATER_CAULDRON );
        } else if ( contains( n, "waterfall" ) ) {
            for ( int lx = sx0; lx <= sx1; lx++ )
                for ( int ly = sy0; ly <= sy1; ly++ )
                    for ( int yo = 0; yo < std::min( 4 * scale, height ); yo++ ) lv.cell( lx, ly, yo, WATER, 1 );
        } else if ( width >= 2 * scale && depth >= 2 * scale ) {
            const BlockID rim = shade( contains( n, "well" ) ? COBBLESTONE_WALL : STONE_BRICK_WALL );
            const bool natural_pool = contains_any( n, { "pool", "pond", "whirlpool", "moat" } );
            for ( int lx = sx0; lx <= sx1; lx++ ) {
                for ( int ly = sy0; ly <= sy1; ly++ ) {
                    const bool edge = lx == sx0 || lx == sx1 || ly == sy0 || ly == sy1;
                    lv.cell( lx, ly, 0, natural_pool || !edge ? WATER : rim );
                }
            }
            if ( contains( n, "fountain" ) && height > scale ) {
                for ( int yo = 1; yo < std::min( 2 * scale, height ); yo++ ) lv.cell( cx, cy, yo, WATER, 1 );
            }
        } else {
            for ( int lx = sx0; lx <= sx1; lx++ )
                for ( int ly = sy0; ly <= sy1; ly++ ) lv.cell( lx, ly, 0, WATER );
        }
    } else if ( kind == "lava" ) {
        for ( int lx = sx0; lx <= sx1; lx++ )
            for ( int ly = sy0; ly <= sy1; ly++ ) lv.cell( lx, ly, 0, LAVA );
    } else if ( kind == "light" ) {
        const std::string n = lower( loc.name );
        const bool tall = height > scale;
        int support_y = 0;
        if ( tall && !contains_any( n, { "candle", "chandelier", "mysterious glow" } ) ) {
            lv.cell( cx, cy, 0, shade( OAK_LOG ) );
            support_y = 1;
        }
        if ( contains( n, "candle" ) ) lv.cell( cx, cy, support_y, CANDLE );
        else if ( contains( n, "torch" ) ) lv.cell( cx, cy, support_y, TORCH );
        else if ( contains( n, "mysterious glow" ) || n == "light" || contains( n, "landing light" ) ) lv.cell( cx, cy, support_y, GLOWSTONE );
        else lv.cell( cx, cy, support_y, LANTERN );
    } else if ( kind == "anvil" ) {
        lv.cell( cx, cy, 0, ANVIL );
    } else if ( kind == "bookcase" ) {
        for ( int yo = 0; yo < std::min( 2 * scale, height ); yo++ ) lv.cell( cx, cy, yo, BOOKSHELF );
    } else if ( kind == "storage" ) {
        const std::string n = lower( loc.name );
        BlockID block = BARREL;
        if ( contains_any( n, { "safe", "trunk", "locker" } ) ) block = CHEST;
        else if ( contains_any( n, { "crate", "box", "pack" } ) ) block = OAK_PLANKS;
        lv.cell( cx, cy, 0, shade( block ) );
    } else if ( kind == "pillar" ) {
        const std::string n = lower( loc.name );
        BlockID material;
        if ( contains_any( n, { "post", "beam", "support", "mast", "pole" } ) ) material = OAK_LOG;
        else if ( contains_any( n, { "pillar", "column", "obelisk" } ) ) material = QUARTZ_PILLAR;
        else material = material_by_color( loc.color, loc.tex_color, OAK_LOG, STONE_BRICKS, SANDSTONE, QUARTZ_PILLAR );
        material = shade( material );
        for ( int yo = 0; yo < std::min( 4 * scale, height ); yo++ ) lv.cell( cx, cy, yo, material );
    } else if ( kind == "net" ) {
        lv.cell( cx, cy, 0, WHITE_WOOL );
    } else if ( kind == "armour" || kind == "metalwork" ) {
        lv.cell( cx, cy, 0, IRON_BLOCK );
    } else if ( kind == "animal" ) {
        lv.cell( cx, cy, 0, WHITE_WOOL );
    } else if ( kind == "hole" ) {
        lv.cell( cx, cy, 0, BLACK_WOOL );
    } else if ( kind == "post" ) {
        const auto ops = lower_options( loc );
        if ( contains( lower( loc.name ), "signpost" ) || option_in( ops, { "read" } ) ) {
            lv.cell( cx, cy, 0, STANDING_SIGN );
        } else {
            const int pole = std::min( 2, height );
            for ( int yo = 0; yo < pole; yo++ ) lv.cell( cx, cy, yo, shade( OAK_LOG ) );
            if ( contains_any( lower( loc.name ), { "standard", "banner", "flag", "entrance", "windsock", "weather vane", "advertisement" } ) ) lv.cell( cx, cy, pole, WHITE_WOOL );
        }
    } else if ( kind == "plant" ) {
        const std::string n = lower( loc.name );
        const bool aquatic = terrain_surface( scene, tile_u, tile_v, level, scale ) == WATER;
        if ( ( contains( n, "bullrush" ) || contains( n, "reed" ) ) && aquatic ) {
            lv.cell( cx, cy, -1, TALL_SEAGRASS, -1, true );
            lv.cell( cx, cy, 0, TALL_SEAGRASS_UPPER );
        } else {
            lv.cell( cx, cy, 0, plant_block( loc.name ) );
        }
    } else if ( kind == "crop" ) {
        const std::string n = lower( loc.name );
        BlockID block;
        if ( contains( n, "pumpkin" ) ) block = PUMPKIN;
        else if ( contains_any( n, { "hay", "straw", "scarecrow" } ) ) block = HAY_BLOCK;
        else if ( contains( n, "compost" ) ) block = DIRT;
        else if ( contains( n, "potato" ) ) block = POTATOES;
        else if ( contains( n, "carrot" ) ) block = CARROT_4;
        else if ( contains_any( n, { "cabbage", "onion", "lettuce" } ) ) block = BEETROOTS;
        else block = BlockID( WHEAT_3 + ( ( cx * 31 + cy * 17 ) % 5 ) );
        for ( int lx = sx0; lx <= sx1; lx++ )
            for ( int ly = sy0; ly <= sy1; ly++ ) {
                lv.cell( lx, ly, -1, FARMLAND );
                lv.cell( lx, ly, 0, block );
            }
    } else if ( kind == "ground_decor" ) {
        const BlockID deck_slab = walk_deck_slab( scene, loc );
        if ( deck_slab != AIR ) {
            walk_deck_entries( scene, loc, deck_slab, entries );
            return;
        }
        const GeometryModel *model = loc.geometry >= 0 && loc.geometry < static_cast<int>( scene.geometry_models.size() ) ? &scene.geometry_models[ loc.geometry ] : nullptr;
        const bool walk_surface = loc.level > 0 && terrain_surface( scene, tile_u, tile_v, level, scale ) == AIR;
        const BlockID ground_block = shade( ground_decor_block_impl( loc, model, walk_surface ) );
        const Block *ground_def = block_definition_get_definition( ground_block );
        const int button_rotation = ( ( cx * 31 + cy * 17 ) & 1 ) ? BUTTON_ROT_FLOOR_X : BUTTON_ROT_FLOOR;
        lv.cell( cx, cy, 0, ground_block, ground_def != nullptr && ground_def->is_button ? button_rotation : -1 );
    } else if ( kind == "decor" ) {
        const BlockID material = shade( decor_block( loc ) );
        for ( int lx = sx0; lx <= sx1; lx++ )
            for ( int ly = sy0; ly <= sy1; ly++ )
                for ( int yo = 0; yo < std::min( 2 * scale, height ); yo++ ) lv.cell( lx, ly, yo, material );
    } else if ( kind == "treasure" ) {
        lv.cell( cx, cy, 0, GOLD_BLOCK );
    } else if ( kind == "furniture" ) {
        const std::string n = lower( loc.name );
        int slab_rotation = 0;
        const double height_tiles = ( loc.max_bounds[ 1 ] - loc.min_bounds[ 1 ] ) / 128.0;
        const bool low = height_tiles <= 1.05;
        const bool anonymous = n == "null" || n.empty();
        const BlockID full_material = anonymous ? material_by_color( loc.color, loc.tex_color, OAK_PLANKS, STONE_BRICKS, SANDSTONE, BIRCH_PLANKS ) : OAK_PLANKS;
        BlockID block;
        if ( low && ( contains( n, "table" ) || contains( n, "counter" ) || contains( n, "desk" ) ) ) {
            block = OAK_SLAB;
            slab_rotation = 4;
        } else if ( contains( n, "bed" ) ) block = low ? RED_WOOL_SLAB : RED_WOOL;
        else if ( contains( n, "throne" ) ) block = GOLD_BLOCK;
        else if ( anonymous ) block = low ? slab_variant( full_material ) : full_material;
        else if ( low ) block = OAK_SLAB;
        else block = full_material;
        const BlockID shaded_block = shade( block );
        for ( int lx = sx0; lx <= sx1; lx++ ) {
            for ( int ly = sy0; ly <= sy1; ly++ ) {
                if ( low || block == OAK_SLAB || block == RED_WOOL_SLAB || block == slab_variant( full_material ) ) lv.cell( lx, ly, 0, shaded_block, slab_rotation );
                else for ( int yo = 0; yo < std::min( 2 * scale, height ); yo++ ) lv.cell( lx, ly, yo, shaded_block );
            }
        }
    } else if ( kind == "fire" ) {
        const std::string n = lower( loc.name );
        if ( contains( n, "remains" ) || contains( n, "embers" ) ) lv.cell( cx, cy, 0, BLACK_CARPET );
        else if ( contains( n, "cauldron" ) ) {
            lv.cell( cx, cy, 0, CAMPFIRE );
            lv.cell( cx, cy, 1, CAULDRON );
        } else if ( contains_any( n, { "furnace", "range", "stove", "oven", "cooker", "firebox", "forging" } ) ) lv.cell( cx, cy, 0, LIT_FURNACE );
        else lv.cell( cx, cy, 0, CAMPFIRE );
    } else if ( kind == "altar" ) {
        const int top = std::min( 2 * scale, height );
        for ( int yo = 0; yo < top; yo++ ) lv.cell( cx, cy, yo, shade( STONE_BRICKS ) );
        lv.cell( cx, cy, top, CANDLE );
    } else if ( kind == "bones" ) {
        for ( int lx = sx0; lx <= sx1; lx++ )
            for ( int ly = sy0; ly <= sy1; ly++ ) lv.cell( lx, ly, 0, BONE_BLOCK );
    } else if ( kind == "stairs" ) {
        const std::string n = lower( loc.name );
        BlockID block;
        if ( contains( n, "ladder" ) ) block = LADDER;
        else if ( contains( n, "staircase" ) ) block = OAK_STAIRS;
        else block = material_by_color( loc.color, loc.tex_color, OAK_STAIRS, STONE_STAIRS, SANDSTONE_STAIRS, BIRCH_STAIRS );
        block = shade( block );
        const int yaw = rs_object_yaw( loc, 2 );
        const int dx = yaw == 1 ? 1 : yaw == 3 ? -1 : 0;
        const int dy = yaw == 0 ? 1 : yaw == 2 ? -1 : 0;
        const int axis_len = dx != 0 ? width : depth;
        if ( block != LADDER && axis_len >= 2 * scale && height > scale ) {
            const int axis0 = dx > 0 ? sx0 : dx < 0 ? sx1 : dy > 0 ? sy0 : sy1;
            const int cross0 = dx != 0 ? sy0 : sx0;
            const int cross1 = dx != 0 ? sy1 : sx1;
            const int run = std::min( { axis_len, height, 4 * scale } );
            for ( int step = 0; step < run; step++ ) {
                const int axis = axis0 + step * ( dx != 0 ? dx : dy );
                for ( int cross = cross0; cross <= cross1; cross++ ) {
                    const int lx = dx != 0 ? axis : cross;
                    const int ly = dx != 0 ? cross : axis;
                    lv.cell( lx, ly, step, block );
                }
            }
        } else {
            for ( int step = 0; step < std::min( 4 * scale, height ); step++ ) lv.cell( cx, cy, step, block );
        }
    } else {
        const int cap_x = std::min( width, 3 * scale );
        const int cap_y = std::min( depth, 3 * scale );
        for ( int lx = cx - cap_x / 2; lx < cx - cap_x / 2 + cap_x; lx++ )
            for ( int ly = cy - cap_y / 2; ly < cy - cap_y / 2 + cap_y; ly++ )
                for ( int yo = 0; yo < std::min( 3 * scale, height ); yo++ ) lv.cell( lx, ly, yo, MAGENTA_WOOL );
    }
    (void)tree_max_y;
}

// Reshape the raw bottom-slab roof sheet into the standard Minecraft roof
// look: each column's top cell facing a higher neighbour column becomes a
// bottom-half stair whose full-height step sits against the rise, so rows
// of them form a continuous half-step slope ascending toward the ridge;
// ridges, flat eaves and flat interior cells stay bottom slabs; and any
// roof cell buried under another roof cell in its own column becomes the
// roof's solid material, sealing the half-gap in stacked columns. Stair
// corner shapes (hip outer/inner corners) still derive live from the
// neighbouring stairs.
void roof_stair_edges( EntryMap &entries ) {
    std::unordered_map<int64_t, std::vector<int>> columns;
    columns.reserve( entries.size() );
    for ( const auto &pair : entries ) {
        columns[ ( int64_t( uint32_t( pair.first.x ) ) << 32 ) | uint32_t( pair.first.z ) ].push_back( pair.first.y );
    }
    // Direction index order matches the stair rotation bits: 0=-z, 1=+x, 2=+z, 3=-x.
    const int dxs[] = { 0, 1, 0, -1 };
    const int dzs[] = { -1, 0, 1, 0 };
    for ( auto &pair : entries ) {
        const Block *def = block_definition_get_definition( pair.second.state.id );
        if ( def == nullptr || !def->is_slab ) continue;
        const BlockID stair = stair_variant( pair.second.state.id );
        if ( stair == pair.second.state.id || !block_definition_get_definition( stair )->is_stairs ) continue;
        const PosKey &p = pair.first;
        const auto self = columns.find( ( int64_t( uint32_t( p.x ) ) << 32 ) | uint32_t( p.z ) );
        bool buried = false;
        for ( const int ny : self->second ) buried = buried || ny > p.y;
        if ( buried ) {
            // Lower cell in a stacked column: fill solid so no half-gap or
            // slab profile shows between the tiers.
            pair.second.state = make_state( roof_fill_block( pair.second.state.id ) );
            continue;
        }
        int uphill = -1, uphill_rise = 0;
        for ( int d = 0; d < 4; d++ ) {
            const int64_t key = ( int64_t( uint32_t( p.x + dxs[ d ] ) ) << 32 ) | uint32_t( p.z + dzs[ d ] );
            const auto column = columns.find( key );
            if ( column == columns.end() ) continue;
            int max_ny = -( 1 << 30 );
            for ( const int ny : column->second ) max_ny = std::max( max_ny, ny );
            if ( max_ny - p.y > uphill_rise ) {
                uphill_rise = max_ny - p.y;
                uphill = d;
            }
        }
        if ( uphill >= 0 ) {
            // Bottom stair ascending the slope: its tall step seals the
            // under-slab band of the higher neighbour.
            pair.second.state = make_state( stair, uphill );
        } else {
            pair.second.state = make_state( pair.second.state.id, 0 );
        }
    }
}

void walk_ramp_stairs( EntryMap &entries, const std::vector<PosKey> &candidates ) {
    auto colliding_def = [ & ]( int x, int y, int z ) -> const Block * {
        const auto it = entries.find( PosKey{ x, y, z } );
        if ( it == entries.end() ) return nullptr;
        const Block *def = block_definition_get_definition( it->second.state.id );
        return def != nullptr && def->collides_with_player ? def : nullptr;
    };
    auto full_cube = []( const Block *def ) {
        return def != nullptr && !def->non_full_size && def->custom_shape == BLOCK_CUSTOM_SHAPE_NONE && !def->is_slab && !def->is_stairs;
    };
    // Direction index order matches the stair rotation bits: 0=-z, 1=+x, 2=+z, 3=-x.
    const int dxs[] = { 0, 1, 0, -1 };
    const int dzs[] = { -1, 0, 1, 0 };
    std::vector<std::pair<PosKey, BlockState>> changes;
    for ( const PosKey &p : candidates ) {
        const auto it = entries.find( p );
        if ( it == entries.end() || !full_cube( colliding_def( p.x, p.y, p.z ) ) ) continue;
        const BlockID stair = stair_variant( it->second.state.id );
        const Block *stair_def = stair == it->second.state.id ? nullptr : block_definition_get_definition( stair );
        if ( stair_def == nullptr || !stair_def->is_stairs ) continue;
        // Only a column top can become a stair.
        if ( colliding_def( p.x, p.y + 1, p.z ) != nullptr ) continue;
        int dir = -1;
        for ( int d = 0; d < 4; d++ ) {
            const int lx = p.x + dxs[ d ], lz = p.z + dzs[ d ];
            // The lower side's column top must be exactly the full block one
            // row down — a taller neighbour (slab above, stacked cells) is
            // uphill, not a step.
            if ( colliding_def( lx, p.y, lz ) != nullptr || colliding_def( lx, p.y + 1, lz ) != nullptr ||
                    !full_cube( colliding_def( lx, p.y - 1, lz ) ) ) continue;
            const int ux = p.x - dxs[ d ], uz = p.z - dzs[ d ];
            if ( colliding_def( ux, p.y, uz ) == nullptr && colliding_def( ux, p.y + 1, uz ) == nullptr ) continue;
            dir = d;
            break;
        }
        if ( dir >= 0 ) changes.emplace_back( p, make_state( stair, ( dir + 2 ) & 3 ) );
    }
    // Apply after every candidate was tested against the original cells.
    for ( const auto &change : changes ) {
        Entry &e = entries[ change.first ];
        e.state = change.second;
        e.priority = entry_priority( change.second.id );
    }
}

void voxelize_scene_entries( const Scene &scene, EntryMap &static_entries, EntryMap &dyn_entries ) {
    EntryMap roof_entries;
    std::vector<EntryMap> static_door_maps, dyn_door_maps;
    std::vector<std::pair<Entry, bool>> deferred_ground_stones;
    MeshOffsetCache offset_cache;
    std::vector<PosKey> ramp_candidates;
    // A lower plane's loc must not poke through a bridge deck whose floor is
    // culled: record each deck column's level and lowest deck cell so
    // lower-level loc cells at or above the deck can be clipped below.
    std::unordered_map<int64_t, std::pair<int, int>> deck_columns;
    for ( const SceneLoc &loc : scene.locs ) {
        if ( loc.level <= 0 ) continue;
        const BlockID slab = walk_deck_slab( scene, loc );
        if ( slab == AIR ) continue;
        EntryMap deck_map;
        walk_deck_entries( scene, loc, slab, deck_map );
        for ( const auto &pair : deck_map ) {
            const int64_t key = ( int64_t( uint32_t( pair.first.x ) ) << 32 ) | uint32_t( pair.first.z );
            const auto it = deck_columns.find( key );
            if ( it == deck_columns.end() || loc.level > it->second.first ||
                    ( loc.level == it->second.first && pair.first.y < it->second.second ) )
                deck_columns[ key ] = { int( loc.level ), pair.first.y };
        }
    }
    for ( const SceneLoc &loc : scene.locs ) {
        EntryMap loc_map;
        loc_entries( scene, loc, loc_map );
        const std::string kind = classify_voxel_loc_impl( loc );
        replace_with_mesh_voxels( scene, loc, kind, loc_map, offset_cache );
        thin_short_grass( loc_map );
        for ( auto it = loc_map.begin(); it != loc_map.end(); ) {
            const int64_t key = ( int64_t( uint32_t( it->first.x ) ) << 32 ) | uint32_t( it->first.z );
            const auto deck = deck_columns.find( key );
            if ( deck != deck_columns.end() && loc.level < deck->second.first && it->first.y >= deck->second.second ) it = loc_map.erase( it );
            else ++it;
        }
        const bool dyn = dynamic_loc( loc );
        // Full-cube cells of walk-deck locs and level-0 ground-decor surface
        // skins are stair candidates: a 1-block rise on a built ramp becomes a
        // stair where both sides fit a step.
        if ( !dyn && kind == "ground_decor" && ( loc.level <= 0 || walk_deck_slab( scene, loc ) != AIR ) ) {
            for ( const auto &pair : loc_map ) {
                const Block *def = block_definition_get_definition( pair.second.state.id );
                if ( def != nullptr && def->collides_with_player && !def->non_full_size && def->custom_shape == BLOCK_CUSTOM_SHAPE_NONE &&
                        !def->is_slab && !def->is_stairs )
                    ramp_candidates.push_back( pair.first );
            }
        }
        // Dynamic roof locs get no union pass below — the static zone is only
        // their restore target — so they take the per-loc edge pass the live
        // overlay also produces.
        if ( kind == "roof" && dyn ) roof_stair_edges( loc_map );
        EntryMap &target = dyn ? dyn_entries : static_entries;
        if ( kind == "door" ) {
            ( dyn ? dyn_door_maps : static_door_maps ).push_back( std::move( loc_map ) );
        } else {
            const bool ground_stones = stone_button_loc( loc );
            for ( const auto &pair : loc_map ) {
                const Block *pair_def = block_definition_get_definition( pair.second.state.id );
                if ( ground_stones && pair_def != nullptr && pair_def->is_button ) {
                    deferred_ground_stones.emplace_back( pair.second, dyn );
                } else {
                    merge_entry( target, pair.second );
                }
            }
            if ( kind == "roof" && !dyn ) {
                for ( const auto &pair : loc_map ) merge_entry( roof_entries, pair.second );
            }
        }
    }
    // Roof tiers of one building are separate locs: re-run the edge pass on
    // their union so steps between locs get sealed too. Static roofs get only
    // this pass: an RS roof piece is one tile, so per-loc every side where a
    // neighbouring loc continues the roof reads as open and the stair would
    // face an arbitrary seam direction; the union sees the real eaves.
    if ( !roof_entries.empty() ) {
        roof_stair_edges( roof_entries );
        for ( const auto &pair : roof_entries ) merge_entry( static_entries, pair.second );
        eave_soffit_fill( static_entries, roof_entries, dyn_entries );
    }
    for ( const EntryMap &doors : static_door_maps ) {
        for ( const auto &pair : doors ) merge_entry( static_entries, pair.second );
    }
    for ( const EntryMap &doors : dyn_door_maps ) {
        for ( const auto &pair : doors ) merge_entry( dyn_entries, pair.second );
    }

    // Ground stones often share a tile with a column or wall in the cache.
    // Collision-bearing locs legitimately win that exact cell, but the whole
    // decoration should not vanish: nudge its floor button to a neighboring
    // cell in the same small tile area when the preferred center is occupied.
    const auto blocks_decoration = [ & ]( const PosKey &pos ) {
        const auto blocked_in = [ & ]( const EntryMap &entries ) {
            const auto it = entries.find( pos );
            if ( it == entries.end() || it->second.priority < 2 ) return false;
            const Block *def = block_definition_get_definition( it->second.state.id );
            return def != nullptr && def->collides_with_player;
        };
        return blocked_in( static_entries ) || blocked_in( dyn_entries );
    };
    for ( const auto &deferred : deferred_ground_stones ) {
        Entry entry = deferred.first;
        const PosKey original{ entry.x, entry.y, entry.z };
        bool place = !blocks_decoration( original );
        if ( !place ) {
            constexpr int offsets[][ 2 ] = { { 0, -1 }, { 1, -1 }, { 1, 0 }, { 1, 1 }, { 0, 1 }, { -1, 1 }, { -1, 0 }, { -1, -1 } };
            for ( const auto &offset : offsets ) {
                const PosKey candidate{ original.x + offset[ 0 ], original.y, original.z + offset[ 1 ] };
                if ( blocks_decoration( candidate ) ) continue;
                entry.x = candidate.x;
                entry.z = candidate.z;
                place = true;
                break;
            }
        }
        if ( place ) merge_entry( deferred.second ? dyn_entries : static_entries, entry );
    }
    // Terrain columns are in static_entries by now on the zone path, so the
    // ramp tests see the ground beside each approach cell.
    walk_ramp_stairs( static_entries, ramp_candidates );
}

void voxelize_loc_entries( const Scene &scene, const SceneLoc &loc, EntryMap &entries ) {
    loc_entries( scene, loc, entries );
    const std::string kind = classify_voxel_loc_impl( loc );
    MeshOffsetCache offset_cache;
    replace_with_mesh_voxels( scene, loc, kind, entries, offset_cache );
    if ( kind == "roof" ) roof_stair_edges( entries );
}

} // namespace bridge2009
