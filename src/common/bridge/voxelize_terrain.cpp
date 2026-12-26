#include "voxelize_internal.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace bridge2009 {

namespace {

// Sub-surface bands: dirt under grass-family tiles, sand under water, the
// surface block otherwise — repeats of the surface look better on hills than
// an early switch to stone. Below the stone band the fill is bedrock all the
// way down (written procedurally per chunk — see VoxelZone::ground).
constexpr int SOIL_DEPTH = 4;
constexpr int STONE_DEPTH = 4;
constexpr BlockID DEEP_BLOCK = STONE;

BlockID surface_block( int r, int g, int b, bool overlay = false ) {
    const int mx = std::max( { r, g, b } ), mn = std::min( { r, g, b } );
    const int sat = mx - mn;
    if ( b > r + 10 && b >= g - 2 ) return WATER;
    if ( overlay ) {
        if ( r > 250 && g > 250 && b > 250 ) return WATER;
        if ( sat < 24 ) return mx > 105 ? COBBLESTONE : DIRT;
        if ( g >= r * 0.85 && g > b ) return GRASS_PATH;
        return DIRT;
    }
    if ( mx > 205 && sat < 35 ) return SNOW;
    if ( r > 105 && g > 75 && r - b > 45 && r >= g * 0.98 ) return SAND;
    if ( sat < 24 ) return mx > 105 ? GRAVEL : STONE;
    if ( g >= r * 0.95 && g >= b * 1.15 ) return GRASS;
    return mx > 85 ? DIRT : MUD;
}

BlockID floor_block( int r, int g, int b ) {
    const int mx = std::max( { r, g, b } ), mn = std::min( { r, g, b } );
    const int sat = mx - mn;
    if ( b > r + 10 && b >= g - 2 ) return WATER;
    if ( sat < 24 ) return mx > 105 ? COBBLESTONE : STONE;
    if ( g >= r * 0.95 && g >= b * 1.15 ) return GRASS;
    return OAK_PLANKS;
}

bool subtile_uses_overlay( int raw_shape, int rotation, int su, int sv, int scale ) {
    // RT4 ShapedTile's VERTEX_INDICES and overlay triples from TRIANGLE_INDICES,
    // indexed by the cache shape (rendered shape minus one).
    static constexpr int vertices[][ 6 ] = {
        { 1, 3, 5, 7 }, { 1, 3, 5, 7 }, { 1, 3, 5, 7, 6 }, { 1, 3, 5, 7, 6 },
        { 1, 3, 5, 7, 6 }, { 1, 3, 5, 7, 6 }, { 1, 3, 5, 7, 2, 6 }, { 1, 3, 5, 7, 2, 8 },
        { 1, 3, 5, 7, 2, 8 }, { 1, 3, 5, 7, 11, 12 }, { 1, 3, 5, 7, 11, 12 }, { 1, 3, 5, 7, 13, 14 },
    };
    static constexpr int triangles[][ 3 ][ 3 ] = {
        {}, { { 0, 1, 3 } }, { { 0, 4, 3 } }, { { 1, 2, 4 } },
        { { 0, 1, 2 }, { 0, 2, 4 } }, { { 0, 1, 4 }, { 0, 4, 3 } },
        { { 0, 4, 5 }, { 0, 5, 3 } }, { { 0, 4, 5 } },
        { { 4, 1, 2 }, { 4, 2, 3 }, { 4, 3, 5 } },
        { { 0, 5, 3 }, { 5, 4, 3 }, { 4, 2, 3 } },
        { { 0, 1, 5 }, { 1, 4, 5 }, { 1, 2, 4 } }, { { 0, 5, 4 }, { 0, 1, 5 } },
    };
    if ( raw_shape <= 0 || raw_shape >= int( std::size( vertices ) ) ) return true;

    struct Point { int x, y; };
    static constexpr Point positions[] = {
        {}, { 0, 0 }, { 64, 0 }, { 128, 0 }, { 128, 64 }, { 128, 128 }, { 64, 128 }, { 0, 128 }, { 0, 64 },
        { 64, 32 }, { 96, 64 }, { 64, 96 }, { 32, 64 }, { 32, 32 }, { 96, 32 }, { 96, 96 }, { 32, 96 },
    };
    auto vertex = [&]( int i ) { return positions[ vertices[ raw_shape ][ i ] ]; };

    // Sample in the unrotated shape; the symmetric grid is preserved by quarter-turns.
    for ( int turn = 0; turn < rotation; turn++ ) {
        const int next_u = scale - 1 - sv;
        sv = su;
        su = next_u;
    }
    constexpr int samples = 4;
    const int64_t denominator = 2LL * samples * scale;
    int overlay_hits = 0;
    for ( int i = 0; i < samples; i++ ) {
        for ( int j = 0; j < samples; j++ ) {
            const int64_t x = ( 2LL * samples * su + 2 * i + 1 ) * 128;
            const int64_t y = ( 2LL * samples * sv + 2 * j + 1 ) * 128;
            auto side = [&]( Point a, Point b ) {
                return ( b.x - a.x ) * ( y - a.y * denominator ) - ( b.y - a.y ) * ( x - a.x * denominator );
            };
            for ( const auto &triangle : triangles[ raw_shape ] ) {
                if ( triangle[ 1 ] == triangle[ 2 ] ) break;
                const Point a = vertex( triangle[ 0 ] ), b = vertex( triangle[ 1 ] ), c = vertex( triangle[ 2 ] );
                if ( side( a, b ) >= 0 && side( b, c ) >= 0 && side( c, a ) >= 0 ) {
                    overlay_hits++;
                    break;
                }
            }
        }
    }
    return overlay_hits * 2 >= samples * samples;
}

BlockID overlay_block( const FloorType &overlay, bool floor_level ) {
    if ( overlay.color == -1 ) return AIR;
    if ( overlay.water || overlay.water_color != 1190717 ) return WATER;
    if ( overlay.color <= 0 ) return floor_level ? OAK_PLANKS : GRASS_PATH;
    const auto rgb = hsl16_to_rgb( overlay.color );
    return floor_level ? floor_block( rgb[ 0 ], rgb[ 1 ], rgb[ 2 ] ) : surface_block( rgb[ 0 ], rgb[ 1 ], rgb[ 2 ], true );
}

BlockID underlay_block( const Scene &scene, int underlay_index, bool floor_level ) {
    if ( underlay_index >= 0 && underlay_index < int( scene.underlay_types.size() ) ) {
        const auto rgb = rgb_parts( scene.underlay_types[ underlay_index ].color );
        return floor_level ? floor_block( rgb[ 0 ], rgb[ 1 ], rgb[ 2 ] ) : surface_block( rgb[ 0 ], rgb[ 1 ], rgb[ 2 ] );
    }
    return floor_level ? ( underlay_index < 0 ? AIR : OAK_PLANKS ) : DIRT;
}

// A level-0 tile that carries only an underlay (no valid overlay) contributes
// its underlay material to the boundary smoothing below.
bool underlay_only_material( const Scene &scene, int x, int y, BlockID &out ) {
    if ( x < 0 || x >= SCENE_SIZE || y < 0 || y >= SCENE_SIZE ) return false;
    const ScenePlane &plane = scene.planes[ 0 ];
    const int i = x * SCENE_SIZE + y;
    const int oi = int( plane.overlays[ i ] ) - 1;
    if ( oi >= 0 && oi < int( scene.overlay_types.size() ) ) return false;
    const int ui = int( plane.underlays[ i ] ) - 1;
    if ( ui < 0 || ui >= int( scene.underlay_types.size() ) ) return false;
    out = underlay_block( scene, ui, false );
    return true;
}

// RS gouraud-blends underlay colours across tile boundaries instead of
// shaping them like overlays, so unshaped 3-vs-1 underlay corners show up as
// blocky staircase steps in the voxels. Chamfer them: where the two edge
// neighbours meeting at a tile corner share one material that differs from
// this tile's (and the diagonal isn't this tile's material, which keeps
// checkerboards crisp), the voxels along a 45° chamfer take the neighbour
// material. Only level-0 underlay-only tiles participate — overlays stay
// crisp and only tiles with a real underlay offer a material to compare.
BlockID underlay_corner_chamfer( const Scene &scene, int tx, int ty, int su, int sv, int scale, BlockID self ) {
    int dx, ia;
    if ( 2 * su + 1 < scale ) {
        dx = -1;
        ia = su;
    } else if ( 2 * su + 1 > scale ) {
        dx = 1;
        ia = scale - 1 - su;
    } else {
        return self;
    }
    int dy, ib;
    if ( 2 * sv + 1 < scale ) {
        dy = -1;
        ib = sv;
    } else if ( 2 * sv + 1 > scale ) {
        dy = 1;
        ib = scale - 1 - sv;
    } else {
        return self;
    }
    // Corner quadrant only: voxels whose centre is within 3/4 of a half-tile
    // along the 45° chamfer. An isolated tile's own quadrant can lose voxels
    // but never vanish entirely.
    if ( 4 * ( ia + ib + 1 ) >= 3 * scale ) return self;
    BlockID m1, m2, md;
    if ( !underlay_only_material( scene, tx + dx, ty, m1 ) ) return self;
    if ( !underlay_only_material( scene, tx, ty + dy, m2 ) ) return self;
    if ( m1 != m2 || m1 == self ) return self;
    if ( !underlay_only_material( scene, tx + dx, ty + dy, md ) ) return self;
    if ( md == self ) return self;
    return m1;
}

// Shaped tiles along a path border carry the path's underlay in their
// underlay portion (e.g. DIRT beside STONE terrain), which reads as a stray
// chunk of the wrong material in the voxels. RS hides it by blending underlay
// colours over a wide window; approximate that by giving each underlay voxel
// the material of the nearest underlay-only neighbour tile — distance from
// the voxel centre to the neighbour tile's square, so an edge neighbour is
// measured to the shared edge and a diagonal to the shared corner.
BlockID nearest_underlay_material( const Scene &scene, int tx, int ty, int su, int sv, int scale, BlockID self ) {
    static constexpr int order[][ 2 ] = { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 }, { -1, -1 }, { 1, -1 }, { -1, 1 }, { 1, 1 } };
    const int64_t cu = 2 * su + 1, cv = 2 * sv + 1; // voxel centre in 1/(2*scale) tile units
    const int64_t span = 2 * scale;
    int64_t best = INT64_MAX;
    BlockID best_material = self;
    for ( const auto &o : order ) {
        BlockID m;
        if ( !underlay_only_material( scene, tx + o[ 0 ], ty + o[ 1 ], m ) ) continue;
        const int64_t lo_u = int64_t( o[ 0 ] ) * span, hi_u = lo_u + span;
        const int64_t lo_v = int64_t( o[ 1 ] ) * span, hi_v = lo_v + span;
        const int64_t du = std::max( { int64_t( 0 ), lo_u - cu, cu - hi_u } );
        const int64_t dv = std::max( { int64_t( 0 ), lo_v - cv, cv - hi_v } );
        const int64_t d2 = du * du + dv * dv;
        if ( d2 < best ) {
            best = d2;
            best_material = m;
        } else if ( d2 == best && m == self ) {
            // Own material is among the tied candidates: keep it.
            best_material = self;
        }
    }
    return best_material;
}

} // namespace

BlockID terrain_surface( const Scene &scene, int u, int v, int level, int scale ) {
    const ScenePlane &plane = scene.planes[ level ];
    const bool floor_level = level > 0;
    const int idx = ( u / scale ) * SCENE_SIZE + v / scale;
    const int overlay_index = int( plane.overlays[ idx ] ) - 1;
    if ( overlay_index >= 0 && overlay_index < int( scene.overlay_types.size() ) ) {
        if ( subtile_uses_overlay( plane.shapes[ idx ], plane.angles[ idx ] & 3, u % scale, v % scale, scale ) ) {
            return overlay_block( scene.overlay_types[ overlay_index ], floor_level );
        }
        const int underlay_index = int( plane.underlays[ idx ] ) - 1;
        const BlockID own = underlay_block( scene, underlay_index, floor_level );
        if ( level == 0 && underlay_index >= 0 && underlay_index < int( scene.underlay_types.size() ) ) {
            return nearest_underlay_material( scene, u / scale, v / scale, u % scale, v % scale, scale, own );
        }
        return own;
    }
    const int underlay_index = int( plane.underlays[ idx ] ) - 1;
    const BlockID self = underlay_block( scene, underlay_index, floor_level );
    if ( level == 0 && underlay_index >= 0 && underlay_index < int( scene.underlay_types.size() ) ) {
        return underlay_corner_chamfer( scene, u / scale, v / scale, u % scale, v % scale, scale, self );
    }
    return self;
}

namespace {

// The block just under a surface tile — grass buries into dirt, beaches and
// seabeds stay sandy, everything else repeats its own surface block.
BlockID soil_block( BlockID surface ) {
    switch ( surface ) {
    case WATER:
    case SAND:
        return SAND;
    case GRASS:
    case GRASS_PATH:
    case SNOW:
    case MUD:
        return DIRT;
    default:
        return surface;
    }
}

} // namespace

double corner_height( const ScenePlane &plane, int x, int y ) {
    return ( plane.height_at( x, y ) + plane.height_at( x + 1, y ) + plane.height_at( x, y + 1 ) + plane.height_at( x + 1, y + 1 ) ) / 4.0;
}

double subtile_height( const ScenePlane &plane, int u, int v, int scale ) {
    const double x = ( u + 0.5 ) / scale;
    const double y = ( v + 0.5 ) / scale;
    const int tx = std::min( int( x ), SCENE_SIZE - 1 );
    const int ty = std::min( int( y ), SCENE_SIZE - 1 );
    const double fx = std::min( x - tx, 1.0 );
    const double fy = std::min( y - ty, 1.0 );
    return plane.height_at( tx, ty ) * ( 1 - fx ) * ( 1 - fy ) + plane.height_at( tx + 1, ty ) * fx * ( 1 - fy ) +
           plane.height_at( tx, ty + 1 ) * ( 1 - fx ) * fy + plane.height_at( tx + 1, ty + 1 ) * fx * fy;
}

BlockID fill_block( const GroundColumn &col, int y ) {
    if ( y >= col.top - SOIL_DEPTH ) return col.soil;
    if ( y >= col.top - SOIL_DEPTH - STONE_DEPTH ) return DEEP_BLOCK;
    return BEDROCK;
}

void voxelize_terrain( const Scene &scene, EntryMap &entries, std::vector<GroundColumn> &ground, int scale ) {
    const double vscale = vertical_scale();
    const int base = base_y();
    const int W = SCENE_SIZE * scale;
    const int x0 = int( world_x_from_rs_subtile( scene.origin_x, 0 ) );
    const int z0 = int( world_z_from_rs_subtile( scene.origin_y, 0 ) );
    if ( ground.empty() ) ground.assign( W * W, GroundColumn{ 0, DIRT } );
    for ( int level = 0; level < SCENE_PLANES; level++ ) {
        const ScenePlane &plane = scene.planes[ level ];
        for ( int u = 0; u < W; u++ ) {
            for ( int v = 0; v < W; v++ ) {
                const BlockID surface = darken_block_for_atmosphere( terrain_surface( scene, u, v, level, scale ),
                    scene.atmosphere_ambient_at( u / scale, v / scale ) );
                if ( surface == AIR && level > 0 ) continue;
                const double units = ( -subtile_height( plane, u, v, scale ) / 128.0 ) * vscale;
                const int top_y = base + round_half_even( units );
                if ( surface != AIR ) put_entry( entries, x0 + u, top_y, z0 - v, surface, 0, false, 0 );
                if ( level != 0 ) continue;
                ground[ u * W + v ] = GroundColumn{ top_y, surface == AIR ? DIRT : soil_block( surface ) };
            }
        }
    }
}

void voxelize_terrain_entries( const Scene &scene, EntryMap &entries, int scale ) {
    std::vector<GroundColumn> ground;
    voxelize_terrain( scene, entries, ground, scale );
}

} // namespace bridge2009
