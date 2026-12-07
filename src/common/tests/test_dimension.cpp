// Dimension band encoding (dimension.hpp), nether + end generator
// invariants, and the portal frame detection/travel helpers. The band
// layout lives in dimension.hpp's header comment.
#include <vector>

#include "test_util.hpp"
#include "common/dimension.hpp"
#include "common/dimension_profile.hpp"
#include "common/fluid.hpp"
#include "common/map_gen_nether.hpp"
#include "common/map_gen_end.hpp"
#include "common/portal.hpp"
#include "common/constants_world.hpp"
#include "common/constants_player.hpp"

int test_dimension( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    int failures = 0;
    auto check_bool = [ & ]( const char *name, bool cond ) {
        pr_test( "  %-55s %s", name, cond ? "PASS" : "FAIL" );
        if ( !cond ) {
            failures++;
        }
    };

    // Marks a torus slot live at chunk_pos. cells == nullptr reads as
    // uniform air; alloc_cells=1 gives it a writable cell array.
    auto make_chunk_live = [ & ]( World &world, const glm::ivec3 &cp, int alloc_cells ) {
        ChunkLoader &cl = world.chunkLoader;
        Chunk &chunk = cl.chunkArray[ chunk_slot_from_pos( cp ) ];
        chunk.chunk_pos = cp;
        chunk.chunk_mod = cp;
        chunk.load_state = CHUNK_LIVE;
        if ( alloc_cells && chunk.cells == nullptr ) {
            chunk.cells = chunk_alloc_cells( );
        }
    };
    // Marks CHUNK_LIVE every chunk overlapping the pending-travel search
    // box (dst_center +- portal_search_radius on x/z, the dim band's full y
    // span) inside the active window — portal_destination_ready's whole
    // requirement. `skip` leaves one chunk non-live; returns the count.
    auto live_search_box = [ & ]( World &world, const glm::ivec3 &dst_center, DimensionId dim, const glm::ivec3 *skip ) {
        ChunkLoader &cl = world.chunkLoader;
        const int y_min = dim == DIM_NETHER ? DIM_BY_MIN_N : DIM_BY_MIN_O;
        const int y_max = dim == DIM_NETHER ? DIM_BY_MAX_N : DIM_BY_MAX_O;
        const glm::ivec3 cs( CHUNK_SIZE_X, CHUNK_SIZE_Y, CHUNK_SIZE_Z );
        const int sr = portal_search_radius( dim );
        const glm::ivec3 cmin = glm::floor( glm::vec3( dst_center.x - sr, y_min, dst_center.z - sr ) / glm::vec3( cs ) );
        const glm::ivec3 cmax = glm::floor( glm::vec3( dst_center.x + sr, y_max, dst_center.z + sr ) / glm::vec3( cs ) );
        int n = 0;
        for ( int cy = cmin.y; cy <= cmax.y; cy++ ) {
            for ( int cx = cmin.x; cx <= cmax.x; cx++ ) {
                for ( int cz = cmin.z; cz <= cmax.z; cz++ ) {
                    const glm::ivec3 cp( cx, cy, cz );
                    if ( !cl.in_active_window( cp ) || ( skip != nullptr && *skip == cp ) ) {
                        continue;
                    }
                    make_chunk_live( world, cp, 0 );
                    n++;
                }
            }
        }
        return n;
    };
    // A pending travel aimed at `dim`, held at hold_feet with the search
    // centred on dst_center — the state portal_travel leaves behind.
    auto stage_pending = [ & ]( RepGameState &gs, DimensionId dim, const glm::dvec3 &hold_feet, const glm::ivec3 &dst_center ) {
        PortalState &p = gs.portal;
        p.must_exit = 1;
        p.pending_build = 1;
        p.pending_axis = 0;
        p.pending_w = 2;
        p.pending_h = 3;
        p.pending_dim = dim;
        p.hold_feet = hold_feet;
        p.dst_center = dst_center;
        p.pending_start_tick = gs.tick_number;
        p.pending_diff_snap = 0;
        p.pending_wait_logged = 0;
    };
    auto feet_of = [ & ]( const RepGameState &gs ) {
        return glm::dvec3( gs.camera.pos.x, gs.camera.pos.y - gs.camera.eye_height, gs.camera.pos.z );
    };

    // ---- Band edges: chunk y ----
    check_bool( "cy 0 is overworld", dimension_of_chunk( 0 ) == DIM_OVERWORLD );
    check_bool( "cy -32 is overworld", dimension_of_chunk( -32 ) == DIM_OVERWORLD );
    check_bool( "cy 31 is overworld", dimension_of_chunk( 31 ) == DIM_OVERWORLD );
    check_bool( "cy -33 is nether", dimension_of_chunk( -33 ) == DIM_NETHER );
    check_bool( "cy -96 is nether", dimension_of_chunk( -96 ) == DIM_NETHER );
    check_bool( "cy 32 is end", dimension_of_chunk( 32 ) == DIM_END );
    check_bool( "cy 95 is end", dimension_of_chunk( 95 ) == DIM_END );
    check_bool( "cy 96 is repheim", dimension_of_chunk( 96 ) == DIM_REPHEIM );
    check_bool( "cy 127 is repheim", dimension_of_chunk( 127 ) == DIM_REPHEIM );
    check_bool( "cy -97 is repheim (wrap)", dimension_of_chunk( -97 ) == DIM_REPHEIM );
    check_bool( "cy -128 is repheim (wrap)", dimension_of_chunk( -128 ) == DIM_REPHEIM );

    // ---- Band edges: block y ----
    check_bool( "by -1984 is overworld", dimension_of_block_y( DIM_BY_MIN_O ) == DIM_OVERWORLD );
    check_bool( "by 1983 is overworld", dimension_of_block_y( DIM_BY_MAX_O ) == DIM_OVERWORLD );
    check_bool( "by -1985 is nether", dimension_of_block_y( DIM_BY_MAX_N ) == DIM_NETHER );
    check_bool( "by -5952 is nether", dimension_of_block_y( DIM_BY_MIN_N ) == DIM_NETHER );
    check_bool( "by 1984 is end", dimension_of_block_y( DIM_BY_MIN_E ) == DIM_END );
    check_bool( "by 5951 is end", dimension_of_block_y( DIM_BY_MAX_E ) == DIM_END );
    check_bool( "by 5952 is repheim", dimension_of_block_y( DIM_BY_MIN_3_HI ) == DIM_REPHEIM );
    check_bool( "end/overworld bands touch", DIM_BY_MAX_O + 1 == DIM_BY_MIN_E );
    check_bool( "by -1984/-1985 bands touch", DIM_BY_MAX_N + 1 == DIM_BY_MIN_O );

    // ---- local/world round-trips at the edges ----
    bool rt_ok = true;
    for ( int dim = 0; dim < DIM_COUNT; dim++ ) {
        for ( const int ly : { 0, 1, DIM_BLOCK_SPAN / 2, DIM_BLOCK_SPAN - 1 } ) {
            const int by = dim_world_block_y( static_cast<DimensionId>( dim ), ly );
            if ( dimension_of_block_y( by ) != dim || dim_local_block_y( by ) != ly ) {
                rt_ok = false;
            }
        }
        for ( const int lcy : { 0, 1, DIM_CHUNK_SPAN - 1 } ) {
            const int cy = dim_world_chunk_y( static_cast<DimensionId>( dim ), lcy );
            if ( dimension_of_chunk( cy ) != dim || dim_local_chunk_y( cy ) != lcy ) {
                rt_ok = false;
            }
        }
    }
    check_bool( "local<->world y round-trips all bands", rt_ok );
    check_bool( "nether local 0 is the band floor", dim_world_block_y( DIM_NETHER, 0 ) == DIM_BY_MIN_N );
    check_bool( "overworld local of y=0 is half span", dim_local_block_y( 0 ) == 1984 );

    // ---- display frame: every band reads overworld-like coordinates ----
    bool disp_ok = true;
    for ( int dim = 0; dim < DIM_COUNT; dim++ ) {
        for ( const int ly : { 0, 1, DIM_BLOCK_SPAN / 2, DIM_BLOCK_SPAN - 1 } ) {
            const int by = dim_world_block_y( static_cast<DimensionId>( dim ), ly );
            if ( dim_display_block_y( by ) != ly - 1984 ||
                 static_cast<int>( dim_encode_block_y( static_cast<DimensionId>( dim ), ly - 1984 ) ) != by ) {
                disp_ok = false;
            }
        }
    }
    check_bool( "display<->encoded y round-trips all bands", disp_ok );
    check_bool( "display y of overworld is identity", dim_display_block_y( -100 ) == -100 && dim_display_block_y( 64 ) == 64 );
    check_bool( "nether band floor displays -1984", dim_display_block_y( DIM_BY_MIN_N ) == -1984 );
    check_bool( "repheim display y is the rep frame",
                dim_display_block_y( DIM_BY_MIN_3_HI ) == -1984 && dim_display_block_y( DIM_BY_MIN_3_LO ) == 0 );
    check_bool( "display chunk y of overworld is identity", dim_display_chunk_y( -10 ) == -10 && dim_display_chunk_y( 31 ) == 31 );
    check_bool( "encode folds out-of-band display y",
                static_cast<int>( dim_encode_block_y( DIM_OVERWORLD, -3000 ) ) == 968 &&
                    static_cast<int>( dim_encode_block_y( DIM_OVERWORLD, 2000 ) ) == -1968 );
    check_bool( "encode keeps the fraction", fabs( dim_encode_block_y( DIM_NETHER, 64.5 ) - -3903.5 ) < 0.0001 );

    // ---- Natural-mob ids stay unique + invertible across bands ----
    {
        const glm::ivec3 over_chunk( 100, -1, -77 ), nether_chunk( 100, -90, -77 );
        const NetEntityId a = net_natural_mob_id( over_chunk, 5 );
        const NetEntityId b = net_natural_mob_id( nether_chunk, 5 );
        check_bool( "same x/z different band -> different ids", a != b );
        check_bool( "overworld home inverts", net_natural_mob_home( a ) == over_chunk );
        check_bool( "nether home inverts (negative cy)", net_natural_mob_home( b ) == nether_chunk );
        check_bool( "ids are natural", net_is_natural_mob_id( a ) && net_is_natural_mob_id( b ) );
    }

    // ---- Dimension profiles ----
    check_bool( "overworld has sky", dimension_has_sky( DIM_OVERWORLD ) );
    check_bool( "nether has no sky", !dimension_has_sky( DIM_NETHER ) );
    check_bool( "nether forbids water", !dimension_profile( DIM_NETHER )->water_allowed );
    check_bool( "nether beds explode", dimension_profile( DIM_NETHER )->beds_explode );
    check_bool( "nether has an inherent ambient floor", dimension_profile( DIM_NETHER )->min_ambient > 0.0f );
    check_bool( "overworld ambient is user-only", dimension_profile( DIM_OVERWORLD )->min_ambient == 0.0f );
    check_bool( "end has no sky", !dimension_has_sky( DIM_END ) );
    check_bool( "end allows water", dimension_profile( DIM_END )->water_allowed );
    check_bool( "end beds explode", dimension_profile( DIM_END )->beds_explode );
    check_bool( "end has an ambient floor", dimension_profile( DIM_END )->min_ambient > 0.0f );
    check_bool( "end spawns naturally", dimension_profile( DIM_END )->natural_spawns );
    check_bool( "dim names", strcmp( dim_name( DIM_END ), "end" ) == 0 && dim_from_name( "end" ) == DIM_END && dim_from_name( "2" ) == DIM_END );

    // ---- Nether generator (MapGen::gen_block_id dispatches on the band) ----
    {
        int netherrack = 0, lava = 0, air = 0, glowstone = 0, quartz = 0, magma = 0, forbidden = 0;
        int floor_gaps = 0, ceiling_gaps = 0;
        for ( int x = -128; x < 128; x += 2 ) {
            for ( int z = -128; z < 128; z += 2 ) {
                for ( int y = DIM_BY_MIN_N; y <= DIM_BY_MAX_N; y += 7 ) {
                    const BlockID b = MapGen::gen_block_id( x, y, z );
                    switch ( b ) {
                        case NETHERRACK:
                        case SOUL_SAND:
                        case SOUL_SOIL:
                        case BASALT:
                        case BLACKSTONE:
                        case CRIMSON_NYLIUM:
                        case WARPED_NYLIUM:
                            netherrack++;
                            break;
                        case LAVA:
                            lava++;
                            break;
                        case AIR:
                            air++;
                            break;
                        case GLOWSTONE:
                            glowstone++;
                            break;
                        case QUARTZ_ORE:
                        case NETHER_GOLD_ORE:
                        case ANCIENT_DEBRIS:
                            quartz++;
                            break;
                        case MAGMA:
                            magma++;
                            break;
                        case BEDROCK:
                            break;
                        default:
                            forbidden++; // overworld-only blocks must never leak in
                            break;
                    }
                }
                // Band floor (ly 0..1) and ceiling (top 2 rows) are always
                // bedrock by construction.
                for ( int ly = 0; ly <= 1; ly++ ) {
                    floor_gaps += MapGen::gen_block_id( x, DIM_BY_MIN_N + ly, z ) != BEDROCK;
                }
                for ( int ly = DIM_BLOCK_SPAN - 2; ly < DIM_BLOCK_SPAN; ly++ ) {
                    ceiling_gaps += MapGen::gen_block_id( x, DIM_BY_MIN_N + ly, z ) != BEDROCK;
                }
            }
        }
        check_bool( "nether floor is bedrock", floor_gaps == 0 );
        check_bool( "nether ceiling is bedrock", ceiling_gaps == 0 );
        check_bool( "netherrack family generates", netherrack > 1000 );
        check_bool( "nether caverns are open", air > 1000 );
        check_bool( "nether lava sea exists", lava > 100 );
        check_bool( "nether ores generate", quartz > 10 );
        check_bool( "nether magma generates", magma > 10 );
        check_bool( "no overworld blocks in nether", forbidden == 0 );
        // glowstone is a nice-to-have, not guaranteed by density.
        (void)glowstone;
    }

    // ---- Bounded roof: past MGN_ROOF_THICK over the highest possible
    // roof_base (+jitter) the band is solid bedrock filler — no caves. ----
    {
        int filler_gaps = 0;
        // roof_base max is MGN_ROOF_MID+~25; cap = that + MGN_ROOF_THICK +
        // 4 jitter ≈ 302. Sample above it with margin.
        for ( int x = -96; x < 96; x += 3 ) {
            for ( int z = -96; z < 96; z += 3 ) {
                for ( int ly = static_cast<int>( MGN_ROOF_MID + MGN_ROOF_THICK + 40 ); ly < DIM_BLOCK_SPAN - 1; ly += 61 ) {
                    filler_gaps += MapGen::gen_block_id( x, DIM_BY_MIN_N + ly, z ) != BEDROCK;
                }
            }
        }
        check_bool( "nether roof is capped by solid bedrock", filler_gaps == 0 );
    }

    // ---- Roof skin: carving stops short of the cap, so no AIR cell may sit
    // directly under BEDROCK in the roof region (bare-bedrock patches). ----
    {
        int exposed = 0;
        for ( int x = -96; x < 96; x += 3 ) {
            for ( int z = -96; z < 96; z += 3 ) {
                for ( int ly = static_cast<int>( MGN_ROOF_MID - 26 ); ly < static_cast<int>( MGN_ROOF_MID + MGN_ROOF_THICK + 34 ); ly++ ) {
                    const int y = DIM_BY_MIN_N + ly;
                    exposed += MapGen::gen_block_id( x, y, z ) == AIR && MapGen::gen_block_id( x, y + 1, z ) == BEDROCK;
                }
            }
        }
        check_bool( "bedrock cap is never exposed to air", exposed == 0 );
    }

    // ---- Pillars: deformed floor/roof masses fuse across the cavern gap.
    // Cave worms pocket the column, so assert majority-solid over the raw
    // gap span rather than fully airtight. ----
    {
        int pillar_cols = 0;
        for ( int x = -192; x < 192; x += 2 ) {
            for ( int z = -192; z < 192; z += 2 ) {
                const float fh = mgn_floor_height( x, z );
                const float rb = mgn_roof_base( x, z );
                int total = 0, open = 0;
                for ( float ly = fh + 8.0f; ly < rb - 8.0f; ly += 5.0f ) {
                    total++;
                    open += MapGen::gen_block_id( x, DIM_BY_MIN_N + static_cast<int>( ly ), z ) == AIR;
                }
                pillar_cols += total > 0 && open * 2 < total;
            }
        }
        check_bool( "nether pillars connect floor to roof", pillar_cols > 100 );
    }

    // ---- Ledges: mid-cavern cells solid with air directly above and below
    // are floating shelf rock, distinct from fused pillar mass. ----
    {
        int ledge_cols = 0;
        for ( int x = -192; x < 192; x += 2 ) {
            for ( int z = -192; z < 192; z += 2 ) {
                const float fh = mgn_floor_height( x, z );
                const float rb = mgn_roof_base( x, z );
                for ( float ly = fh + 12.0f; ly < rb - 12.0f; ly += 3.0f ) {
                    const int y = DIM_BY_MIN_N + static_cast<int>( ly );
                    if ( MapGen::gen_block_id( x, y, z ) != AIR &&
                         MapGen::gen_block_id( x, y - 4, z ) == AIR &&
                         MapGen::gen_block_id( x, y + 4, z ) == AIR ) {
                        ledge_cols++;
                        break;
                    }
                }
            }
        }
        check_bool( "nether has floating mid-cavern ledges", ledge_cols > 400 );
    }

    // ---- End generator (MapGen::gen_block_id dispatches on the band) ----
    // The band is void except the island layer: the central dome at x/z 0
    // (fountain + pillars + pad), outer islands past the moat.
    {
        int end_stone = 0, air = 0, obsidian = 0, forbidden = 0;
        for ( int x = -128; x < 128; x += 2 ) {
            for ( int z = -128; z < 128; z += 2 ) {
                for ( int y = DIM_BY_MIN_E; y <= DIM_BY_MAX_E; y += 11 ) {
                    const BlockID b = MapGen::gen_block_id( x, y, z );
                    switch ( b ) {
                        case END_STONE:
                            end_stone++;
                            break;
                        case AIR:
                            air++;
                            break;
                        case OBSIDIAN:
                        case BEDROCK:
                        case END_PORTAL:
                            obsidian++;
                            break;
                        default:
                            forbidden++;
                            break;
                    }
                }
            }
        }
        check_bool( "end island is end stone", end_stone > 500 );
        check_bool( "end is mostly void", air > end_stone * 3 );
        check_bool( "end pillars/pad exist", obsidian > 5 );
        check_bool( "no overworld blocks in end", forbidden == 0 );
    }

    // ---- The exit fountain at the island centre: 3x3 END_PORTAL pool in
    // a bedrock ring at MGE_ISLAND_Y, obsidian pad beside it. ----
    {
        const int fy = DIM_BY_MIN_E + MGE_ISLAND_Y;
        check_bool( "fountain pool is end portal", MapGen::gen_block_id( 0, fy, 0 ) == END_PORTAL &&
                                                   MapGen::gen_block_id( -1, fy, 1 ) == END_PORTAL &&
                                                   MapGen::gen_block_id( 1, fy, -1 ) == END_PORTAL );
        check_bool( "fountain ring is bedrock", MapGen::gen_block_id( 2, fy, 0 ) == BEDROCK &&
                                                MapGen::gen_block_id( 0, fy, 2 ) == BEDROCK &&
                                                MapGen::gen_block_id( -2, fy, -2 ) == BEDROCK );
        check_bool( "fountain corner posts", MapGen::gen_block_id( 2, fy + 1, 2 ) == BEDROCK &&
                                             MapGen::gen_block_id( -2, fy + 1, -2 ) == BEDROCK );
        check_bool( "arrival pad is obsidian", MapGen::gen_block_id( MGE_PAD_X0, fy, 0 ) == OBSIDIAN &&
                                               MapGen::gen_block_id( MGE_PAD_X1, fy, MGE_PAD_Z1 ) == OBSIDIAN );
        check_bool( "island floor under pad", MapGen::gen_block_id( MGE_PAD_X0, fy - 1, 0 ) == END_STONE );
        // The pillar ring: the (43,0) column is obsidian up through its
        // top; cells just above it are air.
        check_bool( "pillar column is obsidian", MapGen::gen_block_id( 43, fy + 40, 0 ) == OBSIDIAN &&
                                                 MapGen::gen_block_id( 43, fy + 90, 0 ) == OBSIDIAN &&
                                                 MapGen::gen_block_id( 43, fy + 91, 0 ) == AIR );
        check_bool( "no pillar off the ring", MapGen::gen_block_id( 43, fy + 40, 20 ) != OBSIDIAN );
    }

    // ---- The moat: between the island rim and the outer islands the band
    // is pure void. ----
    {
        int moat_solids = 0;
        for ( int x = -600; x <= 600; x += 3 ) {
            for ( int z = -600; z <= 600; z += 3 ) {
                const int r2 = x * x + z * z;
                if ( r2 < 130 * 130 || r2 > MGE_GAP_R * MGE_GAP_R ) {
                    continue;
                }
                for ( int ly = 1850; ly <= 2200; ly += 7 ) {
                    moat_solids += MapGen::gen_block_id( x, DIM_BY_MIN_E + ly, z ) != AIR;
                }
            }
        }
        check_bool( "the moat is void", moat_solids == 0 );
    }

    // ---- Outer islands exist past the moat, with chorus on their tops. ----
    {
        int outer_stone = 0, chorus = 0;
        for ( int x = -4000; x < 4000; x += 5 ) {
            for ( int z = -4000; z < 4000; z += 5 ) {
                if ( x * x + z * z <= MGE_GAP_R * MGE_GAP_R ) {
                    continue;
                }
                for ( int ly = 1900; ly <= 2150; ly += 3 ) {
                    const BlockID b = MapGen::gen_block_id( x, DIM_BY_MIN_E + ly, z );
                    outer_stone += b == END_STONE;
                    chorus += b == CHORUS_PLANT || b == CHORUS_FLOWER;
                }
            }
        }
        check_bool( "outer islands generate", outer_stone > 200 );
        check_bool( "chorus grows on outer islands", chorus > 20 );
    }

    // ---- Chorus plants keep their 7x7 cell footprint: column 6 (floor-mod
    // 7 of x or z) never holds chorus; branches exist (a stalk with a
    // horizontal stalk neighbour); flowers always cap a stalk. ----
    {
        auto block_at = []( int x, int ly, int z ) {
            return MapGen::gen_block_id( x, DIM_BY_MIN_E + ly, z );
        };
        int stalks = 0, branched = 0, flowers = 0, bad_cell6 = 0, bad_flower = 0;
        for ( int x = -4000; x < 4000 && stalks < 200; x += 3 ) {
            for ( int z = -4000; z < 4000 && stalks < 200; z += 3 ) {
                if ( x * x + z * z <= MGE_GAP_R * MGE_GAP_R ) {
                    continue;
                }
                const int lx = ( ( x % 7 ) + 7 ) % 7, lz = ( ( z % 7 ) + 7 ) % 7;
                for ( int ly = 1950; ly <= 2120; ly += 2 ) {
                    const BlockID b = block_at( x, ly, z );
                    if ( b != CHORUS_PLANT && b != CHORUS_FLOWER ) {
                        continue;
                    }
                    // First chorus cell in the column — walk the whole plant
                    // (<= 16 tall) checking every cell it grows.
                    stalks += b == CHORUS_PLANT;
                    for ( int ay = ly; ay <= ly + 16; ay++ ) {
                        const BlockID c = block_at( x, ay, z );
                        if ( c != CHORUS_PLANT && c != CHORUS_FLOWER ) {
                            continue;
                        }
                        bad_cell6 += lx == 6 || lz == 6;
                        if ( c == CHORUS_PLANT ) {
                            branched += block_at( x + 1, ay, z ) == CHORUS_PLANT || block_at( x - 1, ay, z ) == CHORUS_PLANT ||
                                        block_at( x, ay, z + 1 ) == CHORUS_PLANT || block_at( x, ay, z - 1 ) == CHORUS_PLANT;
                        } else {
                            flowers++;
                            bad_flower += block_at( x, ay - 1, z ) != CHORUS_PLANT;
                        }
                    }
                    break;
                }
            }
        }
        check_bool( "chorus stalks found for spacing check", stalks > 20 );
        check_bool( "chorus keeps inside its 7x7 cell", bad_cell6 == 0 );
        check_bool( "chorus plants grow branches", branched > 0 );
        check_bool( "chorus flowers cap a stalk", flowers > 0 && bad_flower == 0 );
    }

    // ---- End portal ring on a hand-built frame + the fountain pool's
    // survive rule. ----
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 0, 0, 0 );
        test_setup_world( gs.world );
        World &world = gs.world;
        // 5x5 END_PORTAL_FRAME ring flat at y=40, interior (41..43 x 41..43
        // on x/z at y=40). Corners left as air — they're ignored.
        for ( int dx = -1; dx <= 3; dx++ ) {
            for ( int dz = -1; dz <= 3; dz++ ) {
                const bool corner = ( dx == -1 || dx == 3 ) && ( dz == -1 || dz == 3 );
                const bool interior = dx >= 0 && dx <= 2 && dz >= 0 && dz <= 2;
                if ( !corner && !interior ) {
                    world.set_loaded_block( glm::ivec3( 40 + dx, 40, 40 + dz ), { END_PORTAL_FRAME, 0, 0, END_PORTAL_FRAME, 0 } );
                }
            }
        }
        glm::ivec3 lo;
        check_bool( "end ring detected", end_portal_find_frame( world, glm::ivec3( 41, 40, 41 ), lo ) );
        check_bool( "end ring interior origin", lo == glm::ivec3( 40, 40, 40 ) );
        check_bool( "no end ring at plain air", !end_portal_find_frame( world, glm::ivec3( 60, 40, 60 ), lo ) );
        check_bool( "end ignite fills interior", end_portal_ignite( gs, glm::ivec3( 41, 40, 41 ) ) );
        bool all_pool = true;
        for ( int dx = 0; dx <= 2; dx++ ) {
            for ( int dz = 0; dz <= 2; dz++ ) {
                const glm::ivec3 cell( 40 + dx, 40, 40 + dz );
                const BlockState st = world.get_loaded_block( cell );
                all_pool = all_pool && st.id == END_PORTAL && end_portal_cell_survives( world, cell, st );
            }
        }
        check_bool( "all 9 pool cells survive (edges included)", all_pool );
        const BlockState pool = world.get_loaded_block( glm::ivec3( 41, 40, 41 ) );
        world.set_loaded_block( glm::ivec3( 39, 40, 41 ), BLOCK_STATE_AIR );
        check_bool( "broken ring kills pool cell", !end_portal_cell_survives( world, glm::ivec3( 41, 40, 41 ), pool ) );
    }

    // ---- Eyes of ender: insertion seats the eye display state, and the
    // ring ignites only once all twelve frames hold one. ----
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 0, 0, 0 );
        test_setup_world( gs.world );
        World &world = gs.world;
        // Same flat 5x5 ring at y=40, interior x/z in 41..43.
        std::vector<glm::ivec3> ring;
        for ( int dx = -1; dx <= 3; dx++ ) {
            for ( int dz = -1; dz <= 3; dz++ ) {
                const bool corner = ( dx == -1 || dx == 3 ) && ( dz == -1 || dz == 3 );
                const bool interior = dx >= 0 && dx <= 2 && dz >= 0 && dz <= 2;
                if ( !corner && !interior ) {
                    ring.push_back( glm::ivec3( 41 + dx, 40, 41 + dz ) );
                    world.set_loaded_block( ring.back( ), { END_PORTAL_FRAME, 0, 0, END_PORTAL_FRAME, 0 } );
                }
            }
        }
        check_bool( "ring has 12 frames", ring.size( ) == 12 );
        check_bool( "no eye in plain air", !end_portal_insert_eye( gs, glm::ivec3( 41, 40, 41 ) ) );
        check_bool( "incomplete ring never ignites", !end_portal_complete_ring( gs, ring[ 0 ] ) );
        bool ignited = false;
        for ( size_t i = 0; i < ring.size( ); i++ ) {
            check_bool( "eye seats in frame", end_portal_insert_eye( gs, ring[ i ] ) );
            check_bool( "eye display state written", world.get_loaded_block( ring[ i ] ).display_id == END_PORTAL_FRAME_EYE );
            check_bool( "frame id unchanged by eye", world.get_loaded_block( ring[ i ] ).id == END_PORTAL_FRAME );
            check_bool( "re-insertion refused", !end_portal_insert_eye( gs, ring[ i ] ) );
            ignited = end_portal_complete_ring( gs, ring[ i ] );
            if ( i + 1 < ring.size( ) ) {
                check_bool( "ring incomplete before the last eye", !ignited );
            }
        }
        check_bool( "last eye ignites the ring", ignited );
        bool all_pool = true;
        for ( int dx = 0; dx <= 2; dx++ ) {
            for ( int dz = 0; dz <= 2; dz++ ) {
                all_pool = all_pool && world.get_loaded_block( glm::ivec3( 41 + dx, 40, 41 + dz ) ).id == END_PORTAL;
            }
        }
        check_bool( "eye ignition fills the interior", all_pool );
    }

    // ---- /dimension end travels; repheim travels too. ----
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 8.5, 80.0, 8.5 );
        gs.camera.eye_height = PLAYER_EYE_HEIGHT;
        check_bool( "repheim travel lands", portal_travel_to_dimension( gs, DIM_REPHEIM ) );
        check_bool( "player is in the repheim band", dimension_of_pos( gs.camera.pos ) == DIM_REPHEIM );
        check_bool( "end travel lands", portal_travel_to_dimension( gs, DIM_END ) );
        check_bool( "player is in the end band", dimension_of_pos( gs.camera.pos ) == DIM_END );
        const int feet_y = static_cast<int>( floor( gs.camera.pos.y - gs.camera.eye_height ) );
        check_bool( "feet inside the end island layer", feet_y > DIM_BY_MIN_E + MGE_SCAN_BOT - 10 &&
                                                          feet_y < DIM_BY_MIN_E + MGE_SCAN_TOP + 60 );
        check_bool( "end->overworld travels", portal_travel_to_dimension( gs, DIM_OVERWORLD ) );
        check_bool( "back in the overworld", dimension_of_pos( gs.camera.pos ) == DIM_OVERWORLD );
    }

    // ---- /end + the fountain return: fixed pad in, respawn point out ----
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.eye_height = PLAYER_EYE_HEIGHT;
        const glm::dvec3 pad( ( MGE_PAD_X0 + MGE_PAD_X1 + 1 ) / 2.0, DIM_BY_MIN_E + MGE_PAD_Y + 1.0,
                              ( MGE_PAD_Z0 + MGE_PAD_Z1 + 1 ) / 2.0 );
        glm::dvec3 arrive[ 2 ];
        const glm::dvec3 starts[ 2 ] = { glm::dvec3( 8.5, 80.0, 8.5 ), glm::dvec3( -3000.5, 120.0, 4567.5 ) };
        for ( int i = 0; i < 2; i++ ) {
            gs.camera.pos = starts[ i ];
            check_bool( "/end travels", portal_travel_end( gs ) );
            arrive[ i ] = gs.camera.pos - glm::dvec3( 0.0, gs.camera.eye_height, 0.0 );
            check_bool( "/end lands in the end band", dimension_of_pos( gs.camera.pos ) == DIM_END );
            check_bool( "/end lands on the pad", glm::length( arrive[ i ] - pad ) < 1e-6 );
            check_bool( "/end refused inside the end", !portal_travel_end( gs ) );
        }
        check_bool( "/end destination is fixed", glm::length( arrive[ 0 ] - arrive[ 1 ] ) < 1e-6 );

        // No bed: the world-spawn column, pending the ground snap.
        gs.camera.pos = pad + glm::dvec3( 30.0, gs.camera.eye_height, -20.0 );
        gs.spawn_point_set = false;
        gs.spawn_pending = false;
        check_bool( "end return travels", portal_return_from_end( gs ) );
        check_bool( "end return -> world spawn column", gs.camera.pos.x == 0.5 && gs.camera.pos.z == 0.5 &&
                                                            dimension_of_pos( gs.camera.pos ) == DIM_OVERWORLD && gs.spawn_pending );
        check_bool( "end return refused outside the end", !portal_return_from_end( gs ) );

        // With a bed: aims at the bed column, vitals untouched.
        gs.camera.pos = pad + glm::dvec3( 0.0, gs.camera.eye_height, 0.0 );
        gs.spawn_point_set = true;
        gs.spawn_point = glm::ivec3( 123, 70, -456 );
        gs.spawn_pending = false;
        gs.vitals.health = 5;
        check_bool( "end return (bed) travels", portal_return_from_end( gs ) );
        check_bool( "end return -> bed column", gs.camera.pos.x == 123.5 && gs.camera.pos.z == -455.5 &&
                                                    dimension_of_pos( gs.camera.pos ) == DIM_OVERWORLD && gs.spawn_pending );
        check_bool( "end return keeps vitals", gs.vitals.health == 5 );
    }

    // ---- /repheim lands on a below-sea floor: rep frame [-90,-1] encodes
    // in the band's wrapped HI half [7846,7935] — a scan expressed as one
    // contiguous encoded range can't reach it. ----
    {
        // Find a generated ocean column (water at rep -1) whose whole
        // +-48-column neighbourhood is ocean too (portal_find_spot's
        // widest spiral is 2x its 24 scan radius), so wherever the site
        // search lands it must be below rep sea level.
        int ox = 0, oz = 0;
        bool found_ocean = false;
        for ( int x = -1536; x <= 1536 && !found_ocean; x += 16 ) {
            for ( int z = -1536; z <= 1536 && !found_ocean; z += 16 ) {
                if ( MapGen::gen_block_id( x, repheim_encoded_block_y( -1 ), z ) != WATER ) {
                    continue;
                }
                bool all_ocean = true;
                for ( int dx = -48; dx <= 48 && all_ocean; dx += 4 ) {
                    for ( int dz = -48; dz <= 48 && all_ocean; dz += 4 ) {
                        all_ocean = MapGen::gen_block_id( x + dx, repheim_encoded_block_y( -1 ), z + dz ) == WATER;
                    }
                }
                if ( all_ocean ) {
                    ox = x;
                    oz = z;
                    found_ocean = true;
                }
            }
        }
        check_bool( "found a wide repheim ocean column", found_ocean );
        if ( found_ocean ) {
            RepGameState &gs = *new RepGameState( );
            gs.tick_number = 0;
            gs.camera.pos = glm::dvec3( ox + 0.5, 80.0, oz + 0.5 );
            gs.camera.eye_height = PLAYER_EYE_HEIGHT;
            check_bool( "repheim ocean travel lands", portal_travel_to_dimension( gs, DIM_REPHEIM ) );
            const int feet_rep_y = repheim_gen_block_y( static_cast<int>( floor( feet_of( gs ).y ) ) );
            check_bool( "repheim ocean landing is below sea level", feet_rep_y < 0 );
        }
    }

    // ---- Overworld band still generates overworld terrain ----
    {
        int overworld_blocks = 0, nether_leaks = 0;
        for ( int x = -64; x < 64; x += 4 ) {
            for ( int z = -64; z < 64; z += 4 ) {
                for ( int y = -105; y < 60; y += 5 ) {
                    const BlockID b = MapGen::gen_block_id( x, y, z );
                    if ( b == GRASS || b == STONE || b == DIRT || b == WATER || b == SAND || b == BEDROCK ) {
                        overworld_blocks++;
                    }
                    if ( b == NETHERRACK || b == SOUL_SAND || b == CRIMSON_NYLIUM ) {
                        nether_leaks++;
                    }
                }
            }
        }
        check_bool( "overworld terrain still generates", overworld_blocks > 100 );
        check_bool( "no nether blocks in overworld", nether_leaks == 0 );
    }

    // ---- Portal frame detection on a hand-built ring ----
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 0, 0, 0 );
        test_setup_world( gs.world );
        World &world = gs.world;
        // 4x5 obsidian ring in the x-y plane at (10..13, 10..14, 10):
        // interior (11..12, 11..13).
        const glm::ivec3 o( 10, 10, 10 );
        for ( int dx = 0; dx < 4; dx++ ) {
            for ( int dy = 0; dy < 5; dy++ ) {
                const bool edge = dx == 0 || dx == 3 || dy == 0 || dy == 4;
                if ( edge ) {
                    world.set_loaded_block( o + glm::ivec3( dx, dy, 0 ), { OBSIDIAN, 0, 0, OBSIDIAN, 0 } );
                }
            }
        }
        PortalFrame frame;
        check_bool( "portal frame detected", portal_find_frame( world, glm::ivec3( 11, 11, 10 ), frame ) );
        check_bool( "frame interior is 2x3 in x", frame.axis == 0 && frame.lo == glm::ivec3( 11, 11, 10 ) && frame.hi == glm::ivec3( 12, 13, 10 ) );
        check_bool( "no frame at a plain air cell", !portal_find_frame( world, glm::ivec3( 20, 20, 20 ), frame ) );
        check_bool( "ignite fills interior with PORTAL", portal_ignite( gs, glm::ivec3( 11, 11, 10 ) ) );
        test_run_game_ticks( gs, 2 );
        check_bool( "interior holds portal blocks", world.get_loaded_block( glm::ivec3( 11, 12, 10 ) ).id == PORTAL );
        // The survive rule: a full frame's cells survive; breaking a frame
        // block pops the adjacent portal cell.
        const BlockState portal_cell = world.get_loaded_block( glm::ivec3( 11, 12, 10 ) );
        check_bool( "portal cell survives in ring", portal_cell_survives( world, glm::ivec3( 11, 12, 10 ), portal_cell ) );
        world.set_loaded_block( glm::ivec3( 10, 12, 10 ), BLOCK_STATE_AIR );
        check_bool( "broken ring kills portal cell", !portal_cell_survives( world, glm::ivec3( 11, 12, 10 ), portal_cell ) );
    }

    // ---- z-facing frames: detection, ignite, build/carve sizing ----
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 0, 0, 0 );
        test_setup_world( gs.world );
        World &world = gs.world;
        // Obsidian ring in the y-z plane at x=4: ring z 4..8, y 8..14 —
        // interior (x 4, y 9..13, z 5..7), 3 wide x 5 tall.
        for ( int dz = 4; dz <= 8; dz++ ) {
            for ( int dy = 8; dy <= 14; dy++ ) {
                const bool edge = dz == 4 || dz == 8 || dy == 8 || dy == 14;
                if ( edge ) {
                    world.set_loaded_block( glm::ivec3( 4, dy, dz ), { OBSIDIAN, 0, 0, OBSIDIAN, 0 } );
                }
            }
        }
        PortalFrame frame;
        check_bool( "z-axis frame detected", portal_find_frame( world, glm::ivec3( 4, 10, 6 ), frame ) );
        check_bool( "frame spans z, interior 3x5", frame.axis == 1 && frame.lo == glm::ivec3( 4, 9, 5 ) && frame.hi == glm::ivec3( 4, 13, 7 ) );
        check_bool( "z-axis ignite fills interior", portal_ignite( gs, glm::ivec3( 4, 10, 6 ) ) );
        const BlockState lit = world.get_loaded_block( glm::ivec3( 4, 10, 6 ) );
        check_bool( "lit cell is PORTAL axis 1", lit.id == PORTAL && lit.rotation == 1 );
        // Travel seeds find_frame on a lit cell — it must still report the ring.
        check_bool( "lit interior still detects frame", portal_find_frame( world, glm::ivec3( 4, 11, 7 ), frame ) && frame.axis == 1 );

        // portal_carve_pocket clears rock across the frame's footprint plus
        // 3 deep on each open face (x 17..23 here), sparing obsidian. It
        // runs before the build, same as the arrival path.
        world.set_loaded_block( glm::ivec3( 23, 10, 11 ), { STONE, 0, 0, STONE, 0 } );
        world.set_loaded_block( glm::ivec3( 23, 10, 12 ), { OBSIDIAN, 0, 0, OBSIDIAN, 0 } );
        world.set_loaded_block( glm::ivec3( 23, 11, 10 ), { PORTAL, 1, 0, PORTAL, 0 } );
        world.set_loaded_block( glm::ivec3( 17, 12, 12 ), { BEDROCK, 0, 0, BEDROCK, 0 } );
        portal_carve_pocket( gs, glm::ivec3( 20, 8, 10 ), 1, 3, 5 );
        failures += check_id( world, "carve clears stone", glm::ivec3( 23, 10, 11 ), AIR );
        failures += check_id( world, "carve keeps obsidian", glm::ivec3( 23, 10, 12 ), OBSIDIAN );
        failures += check_id( world, "carve keeps portal", glm::ivec3( 23, 11, 10 ), PORTAL );
        failures += check_id( world, "carve keeps bedrock", glm::ivec3( 17, 12, 12 ), BEDROCK );

        // portal_build_frame honours axis + interior w/h (3x5 along z).
        portal_build_frame( gs, glm::ivec3( 20, 8, 10 ), 1, 3, 5, PORTAL_KIND_NETHER );
        failures += check_id( world, "built sill", glm::ivec3( 20, 8, 11 ), OBSIDIAN );
        failures += check_id( world, "built lintel", glm::ivec3( 20, 14, 11 ), OBSIDIAN );
        failures += check_id( world, "built side -z", glm::ivec3( 20, 10, 9 ), OBSIDIAN );
        failures += check_id( world, "built side +z", glm::ivec3( 20, 10, 13 ), OBSIDIAN );
        check_bool( "built interior is PORTAL", world.get_loaded_block( glm::ivec3( 20, 10, 10 ) ).id == PORTAL &&
                                                world.get_loaded_block( glm::ivec3( 20, 12, 12 ) ).id == PORTAL );
        check_bool( "built cells store axis", world.get_loaded_block( glm::ivec3( 20, 11, 11 ) ).rotation == 1 );

        // A found destination portal drops the player inside its plate, on
        // the sill row of the nearest interior column. The readiness gate
        // needs the loader window on the hold chunk plus every in-window
        // search-box chunk live.
        gs.camera.eye_height = PLAYER_EYE_HEIGHT;
        gs.world.chunkLoader.chunk_center = glm::ivec3( 0, 0, 0 );
        stage_pending( gs, DIM_OVERWORLD, glm::dvec3( 4.5, 10.4, 6.5 ), glm::ivec3( 4, 10, 6 ) );
        live_search_box( world, gs.portal.dst_center, DIM_OVERWORLD, nullptr );
        repgame_portal_tick( gs );
        const glm::dvec3 feet = feet_of( gs );
        check_bool( "arrival inside the plate", floor( feet.x ) == 4 && floor( feet.z ) == 6 && feet.y == 9.0 );
        check_bool( "arrival keeps must_exit", gs.portal.must_exit == 1 );
        check_bool( "arrival cleared pending", gs.portal.pending_build == 0 );
    }

    // ---- Travel copies the source frame; must_exit survives unloaded cells ----
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        World &world = gs.world;
        gs.camera.eye_height = PLAYER_EYE_HEIGHT;
        // Same 3x5 z-facing ring as above, ignited.
        for ( int dz = 4; dz <= 8; dz++ ) {
            for ( int dy = 8; dy <= 14; dy++ ) {
                const bool edge = dz == 4 || dz == 8 || dy == 8 || dy == 14;
                if ( edge ) {
                    world.set_loaded_block( glm::ivec3( 4, dy, dz ), { OBSIDIAN, 0, 0, OBSIDIAN, 0 } );
                }
            }
        }
        portal_ignite( gs, glm::ivec3( 4, 10, 6 ) );
        // Feet + body inside the lit interior (feet cell (4,10,6)).
        gs.camera.pos = glm::dvec3( 4.5, 10.4 + PLAYER_EYE_HEIGHT, 6.5 );
        for ( int i = 0; i < PORTAL_TRAVEL_TICKS + 2; i++ ) {
            repgame_portal_tick( gs );
        }
        check_bool( "dwell travelled to nether", dimension_of_pos( gs.camera.pos ) == DIM_NETHER );
        // The 8:1 scale: the ring's centre (x 4, z 6) maps to (0, 0) in the
        // nether — floor division toward -inf, not truncation.
        check_bool( "destination x/z scaled by 8", gs.portal.dst_center.x == 0 && gs.portal.dst_center.z == 0 );
        check_bool( "destination copies axis", gs.portal.pending_axis == 1 );
        check_bool( "destination copies size", gs.portal.pending_w == 3 && gs.portal.pending_h == 5 );
        check_bool( "arrival sets must_exit", gs.portal.must_exit == 1 && gs.portal.pending_build == 1 );
        // Slow-load regression: the drop cell's chunk isn't live yet (only
        // chunk 0 is loaded) — the tick must not clear must_exit or consume
        // the pending frame.
        repgame_portal_tick( gs );
        check_bool( "unloaded cells keep must_exit", gs.portal.must_exit == 1 );
        check_bool( "unloaded cells keep pending build", gs.portal.pending_build == 1 );
    }

    // ---- Nether -> overworld travel multiplies x/z by 8 ----
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        World &world = gs.world;
        gs.camera.eye_height = PLAYER_EYE_HEIGHT;
        // Same 3x5 z-facing ring shape, staged in the nether band — the
        // covering chunk must be live with cells for the writes to land.
        const int ny = DIM_BY_MIN_N + 300;
        make_chunk_live( world, glm::ivec3( glm::floor( glm::vec3( 4, ny, 6 ) / glm::vec3( CHUNK_SIZE_I ) ) ), 1 );
        for ( int dz = 4; dz <= 8; dz++ ) {
            for ( int dy = ny; dy <= ny + 6; dy++ ) {
                const bool edge = dz == 4 || dz == 8 || dy == ny || dy == ny + 6;
                if ( edge ) {
                    world.set_loaded_block( glm::ivec3( 4, dy, dz ), { OBSIDIAN, 0, 0, OBSIDIAN, 0 } );
                }
            }
        }
        check_bool( "nether ring ignites", portal_ignite( gs, glm::ivec3( 4, ny + 2, 6 ) ) );
        gs.camera.pos = glm::dvec3( 4.5, ny + 2.4 + PLAYER_EYE_HEIGHT, 6.5 );
        for ( int i = 0; i < PORTAL_TRAVEL_TICKS + 2; i++ ) {
            repgame_portal_tick( gs );
        }
        check_bool( "dwell travelled to overworld", dimension_of_pos( gs.camera.pos ) == DIM_OVERWORLD );
        // Centre x 4, z 6 in the nether -> x 32, z 48 in the overworld.
        check_bool( "overworld x/z scaled by 8", gs.portal.dst_center.x == 32 && gs.portal.dst_center.z == 48 );
    }

    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        World &world = gs.world;
        const int ry = repheim_encoded_block_y( 200 );
        make_chunk_live( world, glm::ivec3( glm::floor( glm::vec3( 10, ry, 10 ) / glm::vec3( CHUNK_SIZE_I ) ) ), 1 );
        const glm::ivec3 o( 10, ry, 10 );
        for ( int dx = 0; dx < 4; dx++ ) {
            for ( int dy = 0; dy < 5; dy++ ) {
                const bool edge = dx == 0 || dx == 3 || dy == 0 || dy == 4;
                if ( edge ) {
                    world.set_loaded_block( o + glm::ivec3( dx, dy, 0 ), { OBSIDIAN, 0, 0, OBSIDIAN, 0 } );
                }
            }
        }
        PortalFrame frame;
        check_bool( "repheim obsidian frame detects as nether kind", portal_find_frame( world, glm::ivec3( 11, ry + 1, 10 ), frame ) &&
                                                                          frame.kind == PORTAL_KIND_NETHER );
        check_bool( "repheim nether portal ignition refused", !portal_ignite( gs, glm::ivec3( 11, ry + 1, 10 ) ) );
        check_bool( "repheim obsidian interior stays air", world.get_loaded_block( glm::ivec3( 11, ry + 1, 10 ) ).id == AIR );
    }

    // ---- Repgate: gold-block ring + REPHEIM_PORTAL interior, 1x2 min ----
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 0, 0, 0 );
        test_setup_world( gs.world );
        World &world = gs.world;
        // 3x4 gold ring in the x-y plane at (10..12, 10..13, 10):
        // a 1x2 interior (11, 11..12) — the repgate's minimum.
        const glm::ivec3 o( 10, 10, 10 );
        for ( int dx = 0; dx < 3; dx++ ) {
            for ( int dy = 0; dy < 4; dy++ ) {
                const bool edge = dx == 0 || dx == 2 || dy == 0 || dy == 3;
                if ( edge ) {
                    world.set_loaded_block( o + glm::ivec3( dx, dy, 0 ), { GOLD_BLOCK, 0, 0, GOLD_BLOCK, 0 } );
                }
            }
        }
        PortalFrame frame;
        check_bool( "repgate: 1x2 gold frame detected", portal_find_frame( world, glm::ivec3( 11, 11, 10 ), frame ) );
        check_bool( "repgate: kind is repheim", frame.kind == PORTAL_KIND_REPHEIM );
        check_bool( "repgate: frame interior is 1x2", frame.axis == 0 && frame.lo == glm::ivec3( 11, 11, 10 ) &&
                                                    frame.hi == glm::ivec3( 11, 12, 10 ) );
        check_bool( "repgate: ignite fills with REPHEIM_PORTAL", portal_ignite( gs, glm::ivec3( 11, 11, 10 ) ) );
        test_run_game_ticks( gs, 2 );
        check_bool( "repgate: interior holds repheim portal", world.get_loaded_block( glm::ivec3( 11, 12, 10 ) ).id == REPHEIM_PORTAL );
        const BlockState rep_cell = world.get_loaded_block( glm::ivec3( 11, 12, 10 ) );
        check_bool( "repgate: cell survives in gold ring", portal_cell_survives( world, glm::ivec3( 11, 12, 10 ), rep_cell ) );
        world.set_loaded_block( glm::ivec3( 10, 12, 10 ), BLOCK_STATE_AIR );
        check_bool( "repgate: broken ring kills cell", !portal_cell_survives( world, glm::ivec3( 11, 12, 10 ), rep_cell ) );
    }

    // ---- Repgate min-size: a 1x2 obsidian ring must NOT ignite (nether min 2x3) ----
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 0, 0, 0 );
        test_setup_world( gs.world );
        World &world = gs.world;
        const glm::ivec3 o( 10, 10, 10 );
        for ( int dx = 0; dx < 3; dx++ ) {
            for ( int dy = 0; dy < 4; dy++ ) {
                const bool edge = dx == 0 || dx == 2 || dy == 0 || dy == 3;
                if ( edge ) {
                    world.set_loaded_block( o + glm::ivec3( dx, dy, 0 ), { OBSIDIAN, 0, 0, OBSIDIAN, 0 } );
                }
            }
        }
        PortalFrame frame;
        check_bool( "nether: 1x2 interior refused", !portal_find_frame( world, glm::ivec3( 11, 11, 10 ), frame ) );
        check_bool( "nether: 1x2 ignite refused", !portal_ignite( gs, glm::ivec3( 11, 11, 10 ) ) );
    }

    // ---- Repgate travel: overworld -> repheim at 1:1 x/z ----
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        World &world = gs.world;
        gs.camera.eye_height = PLAYER_EYE_HEIGHT;
        // 1x2 repgate in the x-y plane at (10..12, 10..13, 10).
        for ( int dx = 10; dx <= 12; dx++ ) {
            for ( int dy = 10; dy <= 13; dy++ ) {
                const bool edge = dx == 10 || dx == 12 || dy == 10 || dy == 13;
                if ( edge ) {
                    world.set_loaded_block( glm::ivec3( dx, dy, 10 ), { GOLD_BLOCK, 0, 0, GOLD_BLOCK, 0 } );
                }
            }
        }
        portal_ignite( gs, glm::ivec3( 11, 11, 10 ) );
        gs.camera.pos = glm::dvec3( 11.5, 11.4 + PLAYER_EYE_HEIGHT, 10.5 );
        for ( int i = 0; i < PORTAL_TRAVEL_TICKS + 2; i++ ) {
            repgame_portal_tick( gs );
        }
        check_bool( "repgate: dwell travelled to repheim", dimension_of_pos( gs.camera.pos ) == DIM_REPHEIM );
        // 1:1 mapping: the ring's centre x/z carries over unscaled.
        check_bool( "repgate: anchor x/z unscaled", gs.portal.dst_center.x == 11 && gs.portal.dst_center.z == 10 );
        check_bool( "repgate: pending kind is repheim", gs.portal.pending_kind == PORTAL_KIND_REPHEIM );
        check_bool( "repgate: destination copies 1x2", gs.portal.pending_w == 1 && gs.portal.pending_h == 2 );
    }

    // ---- Repgate travel: repheim -> overworld at 1:1 x/z ----
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        World &world = gs.world;
        gs.camera.eye_height = PLAYER_EYE_HEIGHT;
        // Gold ring staged in the repheim band — encoded y for rep frame
        // ~200 lands in the band's lower half.
        const int ry = repheim_encoded_block_y( 200 );
        make_chunk_live( world, glm::ivec3( glm::floor( glm::vec3( 11, ry, 10 ) / glm::vec3( CHUNK_SIZE_I ) ) ), 1 );
        for ( int dx = 10; dx <= 12; dx++ ) {
            for ( int dy = ry; dy <= ry + 3; dy++ ) {
                const bool edge = dx == 10 || dx == 12 || dy == ry || dy == ry + 3;
                if ( edge ) {
                    world.set_loaded_block( glm::ivec3( dx, dy, 10 ), { GOLD_BLOCK, 0, 0, GOLD_BLOCK, 0 } );
                }
            }
        }
        check_bool( "repgate: repheim ring ignites", portal_ignite( gs, glm::ivec3( 11, ry + 1, 10 ) ) );
        gs.camera.pos = glm::dvec3( 11.5, ry + 1.4 + PLAYER_EYE_HEIGHT, 10.5 );
        for ( int i = 0; i < PORTAL_TRAVEL_TICKS + 2; i++ ) {
            repgame_portal_tick( gs );
        }
        check_bool( "repgate: dwell travelled to overworld", dimension_of_pos( gs.camera.pos ) == DIM_OVERWORLD );
        check_bool( "repgate: return anchor x/z unscaled", gs.portal.dst_center.x == 11 && gs.portal.dst_center.z == 10 );
    }

    // ---- portal-less travel (portal_travel_to_dimension): same x/z, lands in the band ----
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 8.5, 80.0, 8.5 );
        gs.camera.eye_height = PLAYER_EYE_HEIGHT;
        check_bool( "same-dimension refused", !portal_travel_to_dimension( gs, DIM_OVERWORLD ) );
        check_bool( "nether travel lands", portal_travel_to_dimension( gs, DIM_NETHER ) );
        const DimensionId now = dimension_of_pos( gs.camera.pos );
        check_bool( "player is in the nether band", now == DIM_NETHER );
        // Feet sit on generated ground (eye is eye_height above the floor).
        const int feet_y = static_cast<int>( floor( gs.camera.pos.y - gs.camera.eye_height ) );
        check_bool( "feet inside nether cavern band", feet_y > DIM_BY_MIN_N + 55 && feet_y < DIM_BY_MIN_N + 220 );
        check_bool( "x/z carried over", abs( int( gs.camera.pos.x ) - 8 ) <= 33 );
    }

    // ---- /nether-style travel (portal_travel_no_build): scaled anchor, pending + flag ----
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 64.5, 80.0, 40.5 );
        gs.camera.eye_height = PLAYER_EYE_HEIGHT;
        check_bool( "no_build: repheim refused", !portal_travel_no_build( gs, DIM_REPHEIM ) );
        check_bool( "no_build: same-dimension refused", !portal_travel_no_build( gs, DIM_OVERWORLD ) );
        check_bool( "no_build: nether travel lands", portal_travel_no_build( gs, DIM_NETHER ) );
        check_bool( "no_build: nether kind", gs.portal.pending_kind == PORTAL_KIND_NETHER );
        check_bool( "no_build: anchor x/z scaled /8", gs.portal.dst_center.x == 8 && gs.portal.dst_center.z == 5 );
        check_bool( "no_build: pending + flag", gs.portal.pending_build == 1 && gs.portal.pending_no_build == 1 );
        check_bool( "no_build: player in nether band", dimension_of_pos( gs.camera.pos ) == DIM_NETHER );
    }

    // ---- repheim -> /overworld: no nether on either side, x/z unscaled ----
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 64.5, 80.0, 40.5 );
        gs.camera.eye_height = PLAYER_EYE_HEIGHT;
        check_bool( "repheim leg lands", portal_travel_to_dimension( gs, DIM_REPHEIM ) );
        const int rx = static_cast<int>( floor( gs.camera.pos.x ) );
        const int rz = static_cast<int>( floor( gs.camera.pos.z ) );
        check_bool( "repheim->overworld travels", portal_travel_no_build( gs, DIM_OVERWORLD ) );
        check_bool( "repheim->overworld anchor x/z unscaled", gs.portal.dst_center.x == rx && gs.portal.dst_center.z == rz );
        check_bool( "repheim->overworld adopts repgates", gs.portal.pending_kind == PORTAL_KIND_REPHEIM );
        check_bool( "repheim->overworld lands in overworld", dimension_of_pos( gs.camera.pos ) == DIM_OVERWORLD );
    }

    // ---- Pending-travel readiness gate + freeze ----
    // A search-box chunk inside the active window that isn't live yet holds
    // the resolve off; the player is re-snapped to the hold feet each tick.
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        World &world = gs.world;
        gs.camera.eye_height = PLAYER_EYE_HEIGHT;
        gs.world.chunkLoader.chunk_center = glm::ivec3( 0, 0, 0 );
        // Ground under the hold point so the player has somewhere to stand.
        world.set_loaded_block( glm::ivec3( 10, 7, 10 ), { STONE, 0, 0, STONE, 0 } );
        stage_pending( gs, DIM_OVERWORLD, glm::dvec3( 10.5, 8.0, 10.5 ), glm::ivec3( 10, 10, 10 ) );
        // Every in-window box chunk live except (1,0,1).
        const glm::ivec3 missing( 1, 0, 1 );
        const int n_live = live_search_box( world, gs.portal.dst_center, DIM_OVERWORLD, &missing );
        check_bool( "gate: search box covered by test", n_live >= 80 );
        // Drift the camera — the freeze must re-snap it back to the hold.
        gs.camera.pos = glm::dvec3( 30.0, 60.0, 30.0 );
        repgame_portal_tick( gs );
        const glm::dvec3 feet = feet_of( gs );
        check_bool( "gate: not live -> still pending", gs.portal.pending_build == 1 );
        check_bool( "gate: freeze re-snaps to hold feet", glm::distance( feet, glm::dvec3( 10.5, 8.0, 10.5 ) ) < 0.001 );
        repgame_portal_tick( gs );
        check_bool( "gate: still pending on second tick", gs.portal.pending_build == 1 );
        // The missing chunk goes live -> the next tick resolves (a build,
        // since no PORTAL cells exist anywhere).
        make_chunk_live( world, missing, 0 );
        repgame_portal_tick( gs );
        check_bool( "gate: resolves once box is live", gs.portal.pending_build == 0 );
    }

    // ---- Gate step 1: the loader window must reach the hold chunk ----
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        World &world = gs.world;
        gs.camera.eye_height = PLAYER_EYE_HEIGHT;
        gs.world.chunkLoader.chunk_center = glm::ivec3( 0, 0, 0 );
        stage_pending( gs, DIM_OVERWORLD, glm::dvec3( 10.5, 8.0, 10.5 ), glm::ivec3( 10, 10, 10 ) );
        live_search_box( world, gs.portal.dst_center, DIM_OVERWORLD, nullptr );
        // Window still centred elsewhere (right after a hop it holds the
        // old dimension's centre).
        gs.world.chunkLoader.chunk_center = glm::ivec3( 0, -60, 0 );
        repgame_portal_tick( gs );
        check_bool( "gate: wrong centre stays pending", gs.portal.pending_build == 1 );
        // The window catches up: resolve on the next tick.
        gs.world.chunkLoader.chunk_center = glm::ivec3( 0, 0, 0 );
        repgame_portal_tick( gs );
        check_bool( "gate: centre arrived -> resolves", gs.portal.pending_build == 0 );
    }

    // ---- Far existing portal is found (not re-built) ----
    // A lit frame ~50 blocks from dst_center and >40 above the hold y —
    // the old ±48/±40 drop-centred box would have missed it.
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        World &world = gs.world;
        gs.camera.eye_height = PLAYER_EYE_HEIGHT;
        gs.world.chunkLoader.chunk_center = glm::ivec3( 0, 0, 0 );
        // Lit 2x3 x-facing frame: ring x 53..56, y 55..59, z 10; interior
        // (54..55, 56..58).
        for ( int dx = 53; dx <= 56; dx++ ) {
            for ( int dy = 55; dy <= 59; dy++ ) {
                const bool edge = dx == 53 || dx == 56 || dy == 55 || dy == 59;
                world.set_loaded_block( glm::ivec3( dx, dy, 10 ),
                                        edge ? BlockState{ OBSIDIAN, 0, 0, OBSIDIAN, 0 } : BlockState{ PORTAL, 0, 0, PORTAL, 0 } );
            }
        }
        world.set_loaded_block( glm::ivec3( 10, 7, 10 ), { STONE, 0, 0, STONE, 0 } );
        stage_pending( gs, DIM_OVERWORLD, glm::dvec3( 10.5, 8.0, 10.5 ), glm::ivec3( 5, 10, 5 ) );
        live_search_box( world, gs.portal.dst_center, DIM_OVERWORLD, nullptr );
        repgame_portal_tick( gs );
        const glm::dvec3 feet = feet_of( gs );
        check_bool( "far portal: resolved", gs.portal.pending_build == 0 );
        check_bool( "far portal: player inside its plate", floor( feet.z ) == 10 && feet.y == 56.0 &&
                                                           feet.x >= 54.0 && feet.x <= 56.0 );
        check_bool( "far portal: keeps must_exit", gs.portal.must_exit == 1 );
        check_bool( "far portal: ring still lit", world.get_loaded_block( glm::ivec3( 54, 57, 10 ) ).id == PORTAL );
        // Nothing built near the hold column.
        bool stray = false;
        for ( int dx = -2; dx <= 2 && !stray; dx++ ) {
            for ( int dy = 5; dy <= 12 && !stray; dy++ ) {
                for ( int dz = -2; dz <= 2 && !stray; dz++ ) {
                    const BlockID id = world.get_loaded_block( glm::ivec3( 10 + dx, dy, 10 + dz ) ).id;
                    stray = id == OBSIDIAN || id == PORTAL;
                }
            }
        }
        check_bool( "far portal: nothing built at the hold site", !stray );
    }

    // ---- Non-destructive build: an existing unlit ring vetoes the site ----
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        World &world = gs.world;
        gs.camera.eye_height = PLAYER_EYE_HEIGHT;
        gs.world.chunkLoader.chunk_center = glm::ivec3( 0, 0, 0 );
        // Flat ground: stone floor at y=5 over the spiral's early columns.
        for ( int x = 0; x <= 30; x++ ) {
            for ( int z = 0; z <= 30; z++ ) {
                world.set_loaded_block( glm::ivec3( x, 5, z ), { STONE, 0, 0, STONE, 0 } );
            }
        }
        // An unlit obsidian ring sitting on the first site the spiral tries.
        for ( int dx = 9; dx <= 12; dx++ ) {
            world.set_loaded_block( glm::ivec3( dx, 6, 10 ), { OBSIDIAN, 0, 0, OBSIDIAN, 0 } );
            world.set_loaded_block( glm::ivec3( dx, 9, 10 ), { OBSIDIAN, 0, 0, OBSIDIAN, 0 } );
        }
        for ( int dy = 6; dy <= 9; dy++ ) {
            world.set_loaded_block( glm::ivec3( 9, dy, 10 ), { OBSIDIAN, 0, 0, OBSIDIAN, 0 } );
            world.set_loaded_block( glm::ivec3( 12, dy, 10 ), { OBSIDIAN, 0, 0, OBSIDIAN, 0 } );
        }
        stage_pending( gs, DIM_OVERWORLD, glm::dvec3( 10.5, 6.0, 10.5 ), glm::ivec3( 10, 10, 10 ) );
        live_search_box( world, gs.portal.dst_center, DIM_OVERWORLD, nullptr );
        repgame_portal_tick( gs );
        check_bool( "veto: resolved", gs.portal.pending_build == 0 );
        check_bool( "veto: planted ring untouched", world.get_loaded_block( glm::ivec3( 10, 9, 10 ) ).id == OBSIDIAN &&
                                                    world.get_loaded_block( glm::ivec3( 9, 7, 10 ) ).id == OBSIDIAN &&
                                                    world.get_loaded_block( glm::ivec3( 12, 8, 10 ) ).id == OBSIDIAN );
        // The build landed elsewhere — a PORTAL cell exists, but not inside
        // the vetoed site column's clearance.
        bool built = false;
        for ( int x = 0; x <= 30 && !built; x++ ) {
            for ( int y = 5; y <= 15 && !built; y++ ) {
                for ( int z = 0; z <= 30 && !built; z++ ) {
                    built = world.get_loaded_block( glm::ivec3( x, y, z ) ).id == PORTAL;
                }
            }
        }
        check_bool( "veto: a frame was built off-site", built );
    }

    // ---- Window-edge site scan: unloaded rows don't veto the column ----
    // The overworld build-site scan range (300..-90) is wider than the
    // loaded chunk window — the gate passes because every in-window
    // search-box chunk is live, but most scan rows are still absent.
    // LAST_BLOCK_ID must skip the row, not poison the column, or every
    // overworld build falls through to the WATER_LEVEL+2 ledge.
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        World &world = gs.world;
        gs.camera.eye_height = PLAYER_EYE_HEIGHT;
        gs.world.chunkLoader.chunk_center = glm::ivec3( 0, 0, 0 );
        // One loaded surface: stone floor at y=10 under a clear cavity.
        for ( int x = 6; x <= 16; x++ ) {
            for ( int z = 6; z <= 14; z++ ) {
                world.set_loaded_block( glm::ivec3( x, 10, z ), { STONE, 0, 0, STONE, 0 } );
            }
        }
        stage_pending( gs, DIM_OVERWORLD, glm::dvec3( 10.5, 11.0, 10.5 ), glm::ivec3( 10, 10, 10 ) );
        live_search_box( world, gs.portal.dst_center, DIM_OVERWORLD, nullptr );
        repgame_portal_tick( gs );
        check_bool( "surface scan: resolved once box is live", gs.portal.pending_build == 0 );
        // Pass A must land on the loaded floor: sill row at y=10, portal
        // interior y 11..13 — NOT the y=2 ledge fallback.
        check_bool( "surface scan: sill on the loaded floor", world.get_loaded_block( glm::ivec3( 9, 10, 10 ) ).id == OBSIDIAN &&
                                                              world.get_loaded_block( glm::ivec3( 12, 10, 10 ) ).id == OBSIDIAN );
        check_bool( "surface scan: portal above the floor", world.get_loaded_block( glm::ivec3( 10, 12, 10 ) ).id == PORTAL &&
                                                            world.get_loaded_block( glm::ivec3( 11, 11, 10 ) ).id == PORTAL );
        check_bool( "surface scan: no ledge frame", world.get_loaded_block( glm::ivec3( 10, 3, 10 ) ).id != PORTAL &&
                                                    world.get_loaded_block( glm::ivec3( 11, 4, 10 ) ).id != PORTAL );
    }

    // ---- No-build resolve (/nether): lands on the site, never writes a frame ----
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        World &world = gs.world;
        gs.camera.eye_height = PLAYER_EYE_HEIGHT;
        gs.world.chunkLoader.chunk_center = glm::ivec3( 0, 0, 0 );
        // Flat stone floor under a clear cavity — the spiral's first site.
        for ( int x = 6; x <= 16; x++ ) {
            for ( int z = 6; z <= 14; z++ ) {
                world.set_loaded_block( glm::ivec3( x, 10, z ), { STONE, 0, 0, STONE, 0 } );
            }
        }
        stage_pending( gs, DIM_OVERWORLD, glm::dvec3( 10.5, 11.0, 10.5 ), glm::ivec3( 10, 10, 10 ) );
        gs.portal.pending_no_build = 1;
        live_search_box( world, gs.portal.dst_center, DIM_OVERWORLD, nullptr );
        repgame_portal_tick( gs );
        check_bool( "no_build resolve: pending cleared", gs.portal.pending_build == 0 );
        const glm::dvec3 feet = feet_of( gs );
        check_bool( "no_build resolve: feet on the site floor", feet.y == 11.0 && floor( feet.x ) == 11.0 && feet.z == 10.5 );
        // Plain ground releases must_exit the same tick — only a landing
        // inside a plate keeps it.
        check_bool( "no_build resolve: must_exit released on ground", gs.portal.must_exit == 0 );
        // Nothing was built — no PORTAL or OBSIDIAN anywhere near the site.
        bool stray = false;
        for ( int x = -10; x <= 30 && !stray; x++ ) {
            for ( int y = 5; y <= 20 && !stray; y++ ) {
                for ( int z = -10; z <= 30 && !stray; z++ ) {
                    const BlockID id = world.get_loaded_block( glm::ivec3( x, y, z ) ).id;
                    stray = id == PORTAL || id == OBSIDIAN;
                }
            }
        }
        check_bool( "no_build resolve: no frame written", !stray );
    }

    // ---- Floating site: a frame over open lava/water floats one above the
    // surface on an obsidian standing ring, instead of sinking to the sea
    // floor (water) or drifting off to a far shore (lava). ----
    for ( const BlockID fluid : { LAVA, WATER } ) {
        const char *fname = fluid == LAVA ? "lava" : "water";
        char name[ 96 ];
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        World &world = gs.world;
        gs.camera.eye_height = PLAYER_EYE_HEIGHT;
        gs.world.chunkLoader.chunk_center = glm::ivec3( 0, 0, 0 );
        // A pool 6 deep (y 5..10) on a stone bed covering the whole spiral.
        for ( int x = 0; x < CHUNK_SIZE_X; x++ ) {
            for ( int z = 0; z < CHUNK_SIZE_Z; z++ ) {
                world.set_loaded_block( glm::ivec3( x, 4, z ), { STONE, 0, 0, STONE, 0 } );
                for ( int y = 5; y <= 10; y++ ) {
                    world.set_loaded_block( glm::ivec3( x, y, z ), fluid_state( fluid, 0 ) );
                }
            }
        }
        stage_pending( gs, DIM_OVERWORLD, glm::dvec3( 31.0, 12.0, 30.5 ), glm::ivec3( 30, 10, 30 ) );
        live_search_box( world, gs.portal.dst_center, DIM_OVERWORLD, nullptr );
        repgame_portal_tick( gs );
        snprintf( name, sizeof( name ), "float %s: resolved", fname );
        check_bool( name, gs.portal.pending_build == 0 );
        // Frame origin (30, 11, 30) on the anchor: ring x 29..32, interior
        // x 30..31, y 12..14; slab x 28..33, z 29..31 at y 11.
        bool slab = true;
        for ( int x = 28; x <= 33; x++ ) {
            for ( int z = 29; z <= 31; z++ ) {
                slab = slab && world.get_loaded_block( glm::ivec3( x, 11, z ) ).id == OBSIDIAN;
            }
        }
        snprintf( name, sizeof( name ), "float %s: obsidian slab above the surface", fname );
        check_bool( name, slab );
        snprintf( name, sizeof( name ), "float %s: slab is one ring wide", fname );
        check_bool( name, world.get_loaded_block( glm::ivec3( 27, 11, 30 ) ).id == AIR &&
                              world.get_loaded_block( glm::ivec3( 30, 11, 32 ) ).id == AIR );
        snprintf( name, sizeof( name ), "float %s: portal on the slab", fname );
        check_bool( name, world.get_loaded_block( glm::ivec3( 30, 12, 30 ) ).id == PORTAL &&
                              world.get_loaded_block( glm::ivec3( 31, 14, 30 ) ).id == PORTAL &&
                              world.get_loaded_block( glm::ivec3( 30, 15, 30 ) ).id == OBSIDIAN );
        snprintf( name, sizeof( name ), "float %s: surface left in place", fname );
        check_bool( name, world.get_loaded_block( glm::ivec3( 30, 10, 30 ) ).id == fluid &&
                              world.get_loaded_block( glm::ivec3( 33, 10, 31 ) ).id == fluid );
        snprintf( name, sizeof( name ), "float %s: nothing on the sea floor", fname );
        check_bool( name, world.get_loaded_block( glm::ivec3( 30, 4, 30 ) ).id == STONE &&
                              world.get_loaded_block( glm::ivec3( 30, 6, 30 ) ).id == fluid );
        const glm::dvec3 feet = feet_of( gs );
        snprintf( name, sizeof( name ), "float %s: player stands in the plate", fname );
        check_bool( name, feet.y == 12.0 && floor( feet.z ) == 30 && feet.x >= 30.0 && feet.x <= 32.0 );
    }

    // ---- Generated nether: a trip anchored over the open lava sea floats
    // beside the anchor (the hold scan reads generated terrain) instead of
    // drifting to a shore up to 24 blocks off — 192 overworld blocks on the
    // way back, far outside the return search. ----
    {
        const int sea = DIM_BY_MIN_N + MGN_LAVA_SEA;
        int ax = 0, az = 0;
        bool found_sea = false;
        for ( int x = -1024; x <= 1024 && !found_sea; x += 8 ) {
            for ( int z = -1024; z <= 1024 && !found_sea; z += 8 ) {
                bool open = true;
                // Open past the nether drift cap (7) + the 2-wide frame,
                // so no dry site can win.
                for ( int dx = -10; dx <= 10 && open; dx++ ) {
                    for ( int dz = -10; dz <= 10 && open; dz++ ) {
                        open = MapGen::gen_block_id( x + dx, sea, z + dz ) == LAVA &&
                               MapGen::gen_block_id( x + dx, sea + 1, z + dz ) == AIR &&
                               MapGen::gen_block_id( x + dx, sea + 8, z + dz ) == AIR;
                    }
                }
                if ( open ) {
                    ax = x;
                    az = z;
                    found_sea = true;
                }
            }
        }
        check_bool( "found an open nether lava sea", found_sea );
        if ( found_sea ) {
            RepGameState &gs = *new RepGameState( );
            gs.tick_number = 0;
            gs.camera.pos = glm::dvec3( ax * PORTAL_COORD_SCALE + 0.5, 80.0, az * PORTAL_COORD_SCALE + 0.5 );
            gs.camera.eye_height = PLAYER_EYE_HEIGHT;
            check_bool( "lava sea: travel lands", portal_travel_no_build( gs, DIM_NETHER ) );
            const glm::dvec3 feet = feet_of( gs );
            check_bool( "lava sea: hold floats on the slab over the sea", feet.y == sea + 2.0 );
            check_bool( "lava sea: hold stays beside the anchor", fabs( feet.x - ax ) <= 6.0 && fabs( feet.z - az ) <= 6.0 );
        }
    }

    // ---- The nether search box is PORTAL_SEARCH_R / PORTAL_COORD_SCALE:
    // a nether portal 15 blocks off the anchor (120 overworld blocks) is
    // not adopted; one 7 blocks off is. ----
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        World &world = gs.world;
        const int ny = DIM_BY_MIN_N + 300;
        make_chunk_live( world, glm::ivec3( glm::floor( glm::vec3( 5, ny, 5 ) / glm::vec3( CHUNK_SIZE_I ) ) ), 1 );
        check_bool( "nether search radius is scaled", portal_search_radius( DIM_NETHER ) == PORTAL_SEARCH_R / PORTAL_COORD_SCALE &&
                                                          portal_search_radius( DIM_OVERWORLD ) == PORTAL_SEARCH_R );
        world.set_loaded_block( glm::ivec3( 20, ny, 5 ), { PORTAL, 0, 0, PORTAL, 0 } );
        glm::ivec3 found;
        check_bool( "nether search: 15 off the anchor is missed",
                    !portal_find_nearest( world, DIM_NETHER, glm::ivec3( 5, ny, 5 ), DIM_BY_MIN_N, DIM_BY_MAX_N, found, PORTAL ) );
        world.set_loaded_block( glm::ivec3( 12, ny, 5 ), { PORTAL, 0, 0, PORTAL, 0 } );
        check_bool( "nether search: 7 off the anchor is found",
                    portal_find_nearest( world, DIM_NETHER, glm::ivec3( 5, ny, 5 ), DIM_BY_MIN_N, DIM_BY_MAX_N, found, PORTAL ) &&
                        found == glm::ivec3( 12, ny, 5 ) );
    }

    // ---- MP gate: pending until the diff boxes in flight come back DONE ----
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        World &world = gs.world;
        gs.camera.eye_height = PLAYER_EYE_HEIGHT;
        gs.world.chunkLoader.chunk_center = glm::ivec3( 0, 0, 0 );
        stage_pending( gs, DIM_OVERWORLD, glm::dvec3( 10.5, 8.0, 10.5 ), glm::ivec3( 10, 10, 10 ) );
        live_search_box( world, gs.portal.dst_center, DIM_OVERWORLD, nullptr );
        gs.multiplayer.active = true;
        gs.multiplayer.diff_boxes_sent = 5;
        gs.multiplayer.diff_boxes_done = 3;
        repgame_portal_tick( gs );
        check_bool( "mp gate: unconfirmed boxes hold pending", gs.portal.pending_build == 1 );
        repgame_portal_tick( gs );
        check_bool( "mp gate: snapshot latched", gs.portal.pending_diff_snap == 1 &&
                                                gs.portal.pending_diff_target == 5 );
        // Past the soft timeout an unconfirmed box still holds the resolve.
        gs.portal.pending_start_tick = gs.tick_number - PORTAL_RESOLVE_TIMEOUT_TICKS - 1;
        repgame_portal_tick( gs );
        check_bool( "mp gate: pending past soft timeout", gs.portal.pending_build == 1 &&
                                                        gs.portal.pending_wait_logged == 1 );
        gs.multiplayer.diff_boxes_done = 5;
        repgame_portal_tick( gs );
        check_bool( "mp gate: done catches up -> resolves", gs.portal.pending_build == 0 );
        gs.multiplayer.active = false;
    }

    // ---- MP gate: disconnect resolves; reconnect re-snapshots ----
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        World &world = gs.world;
        gs.camera.eye_height = PLAYER_EYE_HEIGHT;
        gs.world.chunkLoader.chunk_center = glm::ivec3( 0, 0, 0 );
        world.set_loaded_block( glm::ivec3( 10, 7, 10 ), { STONE, 0, 0, STONE, 0 } );
        stage_pending( gs, DIM_OVERWORLD, glm::dvec3( 10.5, 8.0, 10.5 ), glm::ivec3( 10, 10, 10 ) );
        live_search_box( world, gs.portal.dst_center, DIM_OVERWORLD, nullptr );
        gs.multiplayer.active = true;
        gs.multiplayer.diff_boxes_sent = 5;
        gs.multiplayer.diff_boxes_done = 3;
        repgame_portal_tick( gs );
        check_bool( "mp drop: pending while connected", gs.portal.pending_build == 1 );
        gs.multiplayer.active = false;
        repgame_portal_tick( gs );
        check_bool( "mp drop: disconnect resolves", gs.portal.pending_build == 0 );
        // Reconnect resets both counters — sent below the old target must
        // re-snapshot or the gate could never pass.
        stage_pending( gs, DIM_OVERWORLD, glm::dvec3( 10.5, 8.0, 10.5 ), glm::ivec3( 10, 10, 10 ) );
        live_search_box( world, gs.portal.dst_center, DIM_OVERWORLD, nullptr );
        gs.multiplayer.active = true;
        gs.multiplayer.diff_boxes_sent = 9;
        gs.multiplayer.diff_boxes_done = 6;
        repgame_portal_tick( gs );
        check_bool( "mp reconn: snapshot taken", gs.portal.pending_diff_target == 9 );
        // "Reconnect": counters restart from a smaller epoch.
        gs.multiplayer.diff_boxes_sent = 2;
        gs.multiplayer.diff_boxes_done = 2;
        repgame_portal_tick( gs );
        check_bool( "mp reconn: target re-snapshotted + resolves", gs.portal.pending_diff_target == 2 &&
                                                                 gs.portal.pending_build == 0 );
        gs.multiplayer.active = false;
    }

    // ---- Give-up: soft timeout logs; the hard cap never builds ----
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        World &world = gs.world;
        gs.camera.eye_height = PLAYER_EYE_HEIGHT;
        gs.world.chunkLoader.chunk_center = glm::ivec3( 0, 0, 0 );
        world.set_loaded_block( glm::ivec3( 10, 7, 10 ), { STONE, 0, 0, STONE, 0 } );
        stage_pending( gs, DIM_OVERWORLD, glm::dvec3( 10.5, 8.0, 10.5 ), glm::ivec3( 10, 10, 10 ) );
        // The whole search box stays non-live: the gate never passes.
        // Soft timeout only logs — the travel stays pending and builds nothing.
        gs.portal.pending_start_tick = gs.tick_number - PORTAL_RESOLVE_TIMEOUT_TICKS - 1;
        repgame_portal_tick( gs );
        check_bool( "give-up: still pending past soft timeout", gs.portal.pending_build == 1 );
        check_bool( "give-up: wait logged once", gs.portal.pending_wait_logged == 1 );
        check_bool( "give-up: feet still at hold", glm::distance( feet_of( gs ), glm::dvec3( 10.5, 8.0, 10.5 ) ) < 0.001 );
        // Hard cap: pending clears, nothing is built, the player is left at
        // the hold feet.
        gs.portal.pending_start_tick = gs.tick_number - PORTAL_RESOLVE_GIVEUP_TICKS - 1;
        repgame_portal_tick( gs );
        check_bool( "give-up: pending cleared", gs.portal.pending_build == 0 );
        check_bool( "give-up: feet at hold", glm::distance( feet_of( gs ), glm::dvec3( 10.5, 8.0, 10.5 ) ) < 0.001 );
        // A wrongly-built frame would land inside the ±24 site spiral of
        // dst_center or on the ledge — all covered by this window.
        bool stray = false;
        for ( int x = -20; x <= 40 && !stray; x++ ) {
            for ( int y = -5; y <= 25 && !stray; y++ ) {
                for ( int z = -20; z <= 40 && !stray; z++ ) {
                    const BlockID id = world.get_loaded_block( glm::ivec3( x, y, z ) ).id;
                    stray = id == PORTAL || id == OBSIDIAN;
                }
            }
        }
        check_bool( "give-up: no frame written in the box", !stray );
    }

    // ---- Give-up adopts an already-loaded portal ----
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        World &world = gs.world;
        gs.camera.eye_height = PLAYER_EYE_HEIGHT;
        gs.world.chunkLoader.chunk_center = glm::ivec3( 0, 0, 0 );
        // Lit 2x3 x-facing frame, same shape as the far-portal case.
        for ( int dx = 53; dx <= 56; dx++ ) {
            for ( int dy = 55; dy <= 59; dy++ ) {
                const bool edge = dx == 53 || dx == 56 || dy == 55 || dy == 59;
                world.set_loaded_block( glm::ivec3( dx, dy, 10 ),
                                        edge ? BlockState{ OBSIDIAN, 0, 0, OBSIDIAN, 0 } : BlockState{ PORTAL, 0, 0, PORTAL, 0 } );
            }
        }
        stage_pending( gs, DIM_OVERWORLD, glm::dvec3( 10.5, 8.0, 10.5 ), glm::ivec3( 5, 10, 5 ) );
        live_search_box( world, gs.portal.dst_center, DIM_OVERWORLD, nullptr );
        // MP diffs outstanding keep the gate unmet until the hard cap.
        gs.multiplayer.active = true;
        gs.multiplayer.diff_boxes_sent = 4;
        gs.multiplayer.diff_boxes_done = 1;
        gs.portal.pending_start_tick = gs.tick_number - PORTAL_RESOLVE_GIVEUP_TICKS - 1;
        repgame_portal_tick( gs );
        const glm::dvec3 feet = feet_of( gs );
        check_bool( "give-up adopt: resolved", gs.portal.pending_build == 0 );
        check_bool( "give-up adopt: inside the loaded plate", floor( feet.z ) == 10 && feet.y == 56.0 &&
                                                              feet.x >= 54.0 && feet.x <= 56.0 );
        check_bool( "give-up adopt: must_exit set", gs.portal.must_exit == 1 );
        gs.multiplayer.active = false;
    }

    // ---- Early adopt: a revealed portal moves the hold mid-wait ----
    // While the gate is unmet the periodic scan adopts any PORTAL the
    // loaded chunks already show — the hold re-aims inside it so the
    // eventual release is a no-op teleport, not a snap.
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        World &world = gs.world;
        gs.camera.eye_height = PLAYER_EYE_HEIGHT;
        gs.world.chunkLoader.chunk_center = glm::ivec3( 0, 0, 0 );
        // Lit 2x3 x-facing frame, same shape as the give-up adopt case.
        for ( int dx = 53; dx <= 56; dx++ ) {
            for ( int dy = 55; dy <= 59; dy++ ) {
                const bool edge = dx == 53 || dx == 56 || dy == 55 || dy == 59;
                world.set_loaded_block( glm::ivec3( dx, dy, 10 ),
                                        edge ? BlockState{ OBSIDIAN, 0, 0, OBSIDIAN, 0 } : BlockState{ PORTAL, 0, 0, PORTAL, 0 } );
            }
        }
        stage_pending( gs, DIM_OVERWORLD, glm::dvec3( 10.5, 8.0, 10.5 ), glm::ivec3( 5, 10, 5 ) );
        // One in-window box chunk still missing -> the gate stays unmet.
        const glm::ivec3 missing( 1, 0, 1 );
        live_search_box( world, gs.portal.dst_center, DIM_OVERWORLD, &missing );
        // Land exactly on a scan tick so the wait's periodic adopt runs.
        gs.portal.pending_start_tick = gs.tick_number - PORTAL_ADOPT_SCAN_TICKS;
        repgame_portal_tick( gs );
        const glm::dvec3 feet = feet_of( gs );
        check_bool( "early adopt: still pending", gs.portal.pending_build == 1 );
        check_bool( "early adopt: inside the loaded plate", floor( feet.z ) == 10 && feet.y == 56.0 &&
                                                            feet.x >= 54.0 && feet.x <= 56.0 );
        check_bool( "early adopt: hold re-aimed at the plate", glm::distance( gs.portal.hold_feet, feet ) < 0.001 );
        check_bool( "early adopt: must_exit set", gs.portal.must_exit == 1 );
        // The missing chunk goes live -> resolve adopts the same plate,
        // so the release teleports nowhere.
        make_chunk_live( world, missing, 0 );
        repgame_portal_tick( gs );
        check_bool( "early adopt: resolve finishes", gs.portal.pending_build == 0 );
        check_bool( "early adopt: feet unchanged at resolve", glm::distance( feet_of( gs ), feet ) < 0.001 );
    }

    return failures;
}
