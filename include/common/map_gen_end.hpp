#pragma once

// Shared End terrain generator, included by every map_gen backend right
// after map_gen_nether.hpp (same dialect contract: MG_QUAL,
// MAP_GEN_PERLIN2D/3D, wgsl_dialect.hpp). map_logic.hpp dispatches to
// mge_pick_block when the encoded block y lands in the end band.
// The map_gen backends define MG_QUAL + MAP_GEN_PERLIN2D/3D first, exactly
// as map_gen_fields.hpp requires. A standalone host include (clangd, tests,
// ad-hoc tools) instead falls back to the CPU dialect map_gen.cpp uses, so
// this header stays self-contained and mge_pick_block is callable from host
// code. A backend context missing the perlin macros is still an error.
#if defined( MG_QUAL ) || defined( REPGAME_WGSL_GEN )
#if !defined( MAP_GEN_PERLIN2D ) || !defined( MAP_GEN_PERLIN3D )
#error "map_gen_end.hpp requires MAP_GEN_PERLIN2D and MAP_GEN_PERLIN3D"
#endif
#else
#include "common/perlin_noise.hpp"
#define MG_QUAL static inline
#define MAP_GEN_PERLIN2D( x, z, f, d, s ) perlin_noise2d( x, z, f, d, s )
#define MAP_GEN_PERLIN3D( x, y, z, f, d, s ) perlin_noise3d( x, y, z, f, d, s )
#endif
//
// Layout (local y = encoded y - DIM_BY_MIN_E, [0, DIM_BLOCK_SPAN)):
//   the band is void — AIR everywhere except:
//   ly  ~1990..~2160, r<~110   central island: end stone dome, flat top at
//                              MGE_ISLAND_Y near x/z 0, bedrock fountain with
//                              an END_PORTAL pool, obsidian arrival pad,
//                              ten obsidian pillars on a r=43 ring
//   r > MGE_GAP_R              outer islands: noise-blob end-stone shelves
//                              drifting around MGE_ISLAND_Y-70..+40, outer
//                              surfaces grow branching chorus plants
//                              (mge_chorus)

#include "common/wgsl_dialect.hpp"
#include "common/map_gen_consts.hpp"
#include "common/dimension.hpp"
#if !defined( REPGAME_WGSL_GEN )
#include "common/map_gen.hpp"
#include "common/block_definitions.hpp"
#endif

// Band layout constants (MGE_ISLAND_Y/MGE_GAP_R/MGE_PAD_*) live in
// map_gen_consts.hpp so plain host code can see them too. Noise fields
// here use MAP_SEED + 80..92 — pick a fresh offset above 92 for new ones
// (nether seed maps end at 78, see map_gen_nether.hpp).

// Ten obsidian pillars stand on a r=43 ring around the fountain. Heights
// vary per pillar like vanilla's; roots sink into the island mass.
#define MGE_PILLAR_BASE ( MGE_ISLAND_Y - 8 )
#define MGE_PILLAR_R2 9
#define MGE_PILLAR( px, pz, top )                                        \
    if ( ( x - ( px ) ) * ( x - ( px ) ) + ( z - ( pz ) ) * ( z - ( pz ) ) <= MGE_PILLAR_R2 ) { \
        return top;                                                     \
    }
MG_FN2( int, mge_pillar_top, int, x, int, z ) {
    MGE_PILLAR( 43, 0, MGE_ISLAND_Y + 90 )
    MGE_PILLAR( 35, 25, MGE_ISLAND_Y + 76 )
    MGE_PILLAR( 13, 41, MGE_ISLAND_Y + 100 )
    MGE_PILLAR( -13, 41, MGE_ISLAND_Y + 85 )
    MGE_PILLAR( -35, 25, MGE_ISLAND_Y + 79 )
    MGE_PILLAR( -43, 0, MGE_ISLAND_Y + 103 )
    MGE_PILLAR( -35, -25, MGE_ISLAND_Y + 82 )
    MGE_PILLAR( -13, -41, MGE_ISLAND_Y + 97 )
    MGE_PILLAR( 13, -41, MGE_ISLAND_Y + 88 )
    MGE_PILLAR( 35, -25, MGE_ISLAND_Y + 94 )
    return -1;
}

// Outer-island surface height (band-local y of the topmost end stone row)
// for a column whose footprint field `isl` is above the 0.56 island
// threshold. Shared by the island mass and the chorus trunk's ground so
// both evaluate the identical expression.
MG_FN3( float, mge_outer_top, int, x, int, z, float, isl ) {
    return 1978.0f + ( isl - 0.56f ) * 320.0f + ( MAP_GEN_PERLIN2D( x, z, 0.02f, 2, MAP_SEED + 81 ) - 0.5f ) * 30.0f;
}

// Chorus plants, at most one per 7x7 cell. The trunk stands at a hashed
// spot in the cell's 2..3 interior, so a plant's footprint (trunk plus a
// 2-long branch on each side) stays inside cell-local 0..5 and neighbouring
// plants never touch. A clump mask sets how many cells grow one (groves
// ~3/4, open ground ~1/8). The trunk is 2..6 stalk cells capped by a
// flower; each of the 4 sides independently (1/2) grows a branch: a 2-cell
// horizontal arm out of a trunk stalk, 1..3 stalk cells rising from the
// arm's far end, then a flower — the riser sits one column clear of the
// trunk so the two never fuse side by side. All heights hang off the trunk
// column's ground so a branch over a dip still joins its trunk. Returns
// AIR outside the plant.
MG_FN3( BlockID, mge_chorus, int, x, int, ly, int, z ) {
    MG_LET( int, ccx, MG_I32( MG_FLOOR( MG_F32( x ) / 7.0f ) ) )
    MG_LET( int, ccz, MG_I32( MG_FLOOR( MG_F32( z ) / 7.0f ) ) )
    MG_LET( int, hp, noise2( ccx, ccz, MAP_SEED + 88 ) )
    MG_LET( int, tx, ccx * 7 + 2 + hp % 2 )
    MG_LET( int, tz, ccz * 7 + 2 + ( hp / 2 ) % 2 )
    MG_LET( int, dx, x - tx )
    MG_LET( int, dz, z - tz )
    MG_LET( int, k2, dx * dx + dz * dz )
    if ( ( dx != 0 && dz != 0 ) || k2 > 4 ) {
        return AIR;
    }
    MG_LET( float, clump, MAP_GEN_PERLIN2D( tx, tz, 0.008f, 2, MAP_SEED + 82 ) )
    MG_LET( int, odds, MG_TERN( clump > 0.60f, 192, 32 ) )
    if ( noise2( ccz, ccx, MAP_SEED + 89 ) >= odds ) {
        return AIR;
    }
    MG_LET( float, tisl, MAP_GEN_PERLIN2D( tx, tz, 0.0016f, 3, MAP_SEED + 80 ) )
    if ( tisl <= 0.56f ) {
        return AIR;
    }
    // g = first air row above the trunk column's end stone.
    MG_LET( int, g, MG_I32( MG_FLOOR( mge_outer_top( tx, tz, tisl ) ) ) + 1 )
    MG_LET( int, th, 2 + ( hp / 4 ) % 5 )
    if ( k2 == 0 ) {
        if ( ly >= g && ly < g + th ) {
            return CHORUS_PLANT;
        }
        return MG_TERN( ly == g + th, CHORUS_FLOWER, AIR );
    }
    // Side index: 0 = +x, 1 = -x, 2 = +z, 3 = -z.
    MG_LET( int, d, MG_TERN( dx > 0, 0, MG_TERN( dx < 0, 1, MG_TERN( dz > 0, 2, 3 ) ) ) )
    MG_LET( int, hb, noise2( ccx, ccz, MAP_SEED + 90 ) )
    if ( MG_SHR( hb, d ) % 2 == 0 ) {
        return AIR;
    }
    // Arm row: 1..4 above g, clamped to the trunk's top stalk.
    MG_LET( int, hs, noise2( ccz, ccx, MAP_SEED + 91 ) )
    MG_LET( int, s, 1 + MG_SHR( hs, d * 2 ) % 4 )
    MG_LET( int, arm, g + MG_TERN( s > th - 1, th - 1, s ) )
    if ( k2 == 1 ) {
        return MG_TERN( ly == arm, CHORUS_PLANT, AIR );
    }
    MG_LET( int, up, 1 + MG_SHR( noise2( tx, tz, MAP_SEED + 92 ), d * 2 ) % 3 )
    if ( ly >= arm && ly <= arm + up ) {
        return CHORUS_PLANT;
    }
    return MG_TERN( ly == arm + up + 1, CHORUS_FLOWER, AIR );
}

MG_FN3( BlockID, mge_pick_block, int, x, int, y, int, z ) {
    MG_LET( int, ly, y - DIM_BY_MIN_E )
    // Everything in the End lives in a few hundred blocks around the island
    // layer; the rest of the ~4k-tall band is void.
    if ( ly < 1800 || ly > 2250 ) {
        return AIR;
    }
    MG_LET( int, r2, x * x + z * z )
    MG_LET( int, cheb2, MG_I32( MG_MAX( x * x, z * z ) ) )

    // The exit fountain: a 5x5 bedrock ring at the surface row holds a 3x3
    // END_PORTAL pool; four bedrock posts mark the corners one row up.
    if ( ly == MGE_ISLAND_Y ) {
        if ( cheb2 == 4 ) {
            return BEDROCK;
        }
        if ( cheb2 <= 1 ) {
            return END_PORTAL;
        }
    }
    if ( ly == MGE_ISLAND_Y + 1 && x * x == 4 && z * z == 4 ) {
        return BEDROCK;
    }
    // Obsidian arrival pad beside the fountain — end travellers always land
    // here, next to the way home.
    if ( ly == MGE_PAD_Y && x >= MGE_PAD_X0 && x <= MGE_PAD_X1 && z >= MGE_PAD_Z0 && z <= MGE_PAD_Z1 ) {
        return OBSIDIAN;
    }
    // Obsidian pillars claim their columns before the island mass — roots
    // embedded in the dome read as obsidian where carving exposes them.
    MG_LET( int, ptop, mge_pillar_top( x, z ) )
    if ( ptop >= 0 && ly >= MGE_PILLAR_BASE && ly <= ptop ) {
        return OBSIDIAN;
    }

    // Central island: a fixed end-stone dome ~70-110 blocks wide. The rim
    // wanders on a 2D field; thickness tapers quadratically from ~60 under
    // the middle to ~12 at the rim, so the underside reads as a dome, not a
    // slab. The middle is flattened to MGE_ISLAND_Y so the fountain and pad
    // sit on a level floor.
    MG_LET( float, er, 90.0f + ( MAP_GEN_PERLIN2D( x, z, 0.03f, 2, MAP_SEED + 84 ) - 0.5f ) * 40.0f )
    if ( MG_F32( r2 ) < er * er ) {
        MG_VAR( float, ctop, MG_F32( MGE_ISLAND_Y ) + ( MAP_GEN_PERLIN2D( x, z, 0.06f, 2, MAP_SEED + 85 ) - 0.5f ) * 10.0f )
        if ( r2 < 225 ) {
            ctop = MG_F32( MGE_ISLAND_Y );
        }
        MG_LET( float, d2, MG_F32( r2 ) / ( er * er ) )
        MG_LET( float, cbot, ctop - 12.0f - ( 1.0f - d2 ) * 50.0f )
        if ( MG_F32( ly ) <= ctop && MG_F32( ly ) >= cbot ) {
            return END_STONE;
        }
        return AIR;
    }

    // Outer islands start past the void moat. A low-frequency footprint
    // field thresholded high gives discrete blobs a few hundred blocks
    // across; a second field roughs the surface and the thickness grows
    // toward each blob's centre so edges feather into the void.
    if ( r2 > MGE_GAP_R * MGE_GAP_R ) {
        MG_LET( float, isl, MAP_GEN_PERLIN2D( x, z, 0.0016f, 3, MAP_SEED + 80 ) )
        if ( isl > 0.56f ) {
            MG_LET( float, otop, mge_outer_top( x, z, isl ) )
            MG_LET( float, oth, 10.0f + ( isl - 0.56f ) * 50.0f )
            if ( MG_F32( ly ) <= otop && MG_F32( ly ) > otop - oth ) {
                return END_STONE;
            }
            // Chorus plants grow on outer island tops (mge_chorus); the
            // tallest plant ends well under 16 cells above its ground.
            if ( MG_F32( ly ) > otop && MG_F32( ly ) <= otop + 16.0f ) {
                return mge_chorus( x, ly, z );
            }
        }
    }
    return AIR;
}
