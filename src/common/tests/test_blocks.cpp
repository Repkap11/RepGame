// Block behaviour tests — split out of rep_tests.cpp.
#include "test_util.hpp"
#include "common/block_update_events/LeafDecayEvent.hpp"
#include "common/block_update_events/BlockNextToChangeEvent.hpp"
#include "common/block_mesh_emit.hpp"
#include "common/fluid.hpp"
#include "common/precipitation.hpp"
#include "common/weather.hpp"
#include "common/tree_grow.hpp"
#include "common/break_drops.hpp"
#include "common/ui_overlay_buffers.hpp"
#include "common/mesh_gen.hpp"
#include "common/creative_order_gen.hpp"
#include "common/texture_ids_gen.hpp"
// Same CPU-side include as chunk_mesh.cpp: pulls mesh_face_seethrough et al. in
// as static inline helpers for the slab coverage checks.
#define MG_QUAL static inline
#include "common/mesh_gen_fns.hpp"
#include "common/constants_sim.hpp"
#include "common/chunk_dimensions.hpp"
#include "common/constants_physics.hpp"
#include "common/constants_player.hpp"
// Fences and fence gates: connection rules, box geometry, the right-click
// toggle rotation, the generated definitions, creative listing, and the
// block-world showcase layout.
int test_fences( ) {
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

    // Every emitted box must stay inside the 0..16 cell.
    auto boxes_in_bounds = [ & ]( const BlockBox *boxes, int n ) {
        for ( int i = 0; i < n; i++ ) {
            for ( int a = 0; a < 3; a++ ) {
                if ( boxes[ i ].offset[ a ] < 0 || boxes[ i ].scale[ a ] <= 0 || boxes[ i ].offset[ a ] + boxes[ i ].scale[ a ] > 16 ) {
                    return false;
                }
            }
        }
        return true;
    };

    // --- fence_boxes -----------------------------------------------------
    BlockBox boxes[ FENCE_GATE_MAX_BOXES ];
    check_bool( "fence: no connections gives just the post",
                fence_boxes( 0, boxes ) == 1 &&                                                            //
                    boxes[ 0 ].scale[ 0 ] == 4 && boxes[ 0 ].scale[ 1 ] == 16 && boxes[ 0 ].scale[ 2 ] == 4 && //
                    boxes[ 0 ].offset[ 0 ] == 6 && boxes[ 0 ].offset[ 1 ] == 0 && boxes[ 0 ].offset[ 2 ] == 6 );
    check_bool( "fence: one side gives post + 2 rails", fence_boxes( FENCE_CONNECT_POS_X, boxes ) == 3 );
    check_bool( "fence: +x lower rail x 10..16 y 6..9",
                boxes[ 1 ].offset[ 0 ] == 10 && boxes[ 1 ].scale[ 0 ] == 6 && //
                    boxes[ 1 ].offset[ 1 ] == 6 && boxes[ 1 ].scale[ 1 ] == 3 && //
                    boxes[ 1 ].offset[ 2 ] == 7 && boxes[ 1 ].scale[ 2 ] == 2 );
    check_bool( "fence: +x upper rail y 12..15",
                boxes[ 2 ].offset[ 1 ] == 12 && boxes[ 2 ].scale[ 1 ] == 3 );
    check_bool( "fence: rail ends skip both x faces",
                boxes[ 1 ].skip_faces == ( ( 1u << FACE_LEFT ) | ( 1u << FACE_RIGHT ) ) );
    check_bool( "fence: opposite sides merge into 3 boxes",
                fence_boxes( FENCE_CONNECT_POS_X | FENCE_CONNECT_NEG_X, boxes ) == 3 && //
                    boxes[ 1 ].offset[ 0 ] == 0 && boxes[ 1 ].scale[ 0 ] == 16 );
    check_bool( "fence: all four sides give 5 boxes", fence_boxes( 0xF, boxes ) == 5 );
    bool all_bounds = true;
    for ( unsigned conn = 0; conn < 16; conn++ ) {
        const int n = fence_boxes( conn, boxes );
        all_bounds &= n == 1 + 2 * ( ( conn & ( FENCE_CONNECT_POS_X | FENCE_CONNECT_NEG_X ) ) != 0 ) + 2 * ( ( conn & ( FENCE_CONNECT_POS_Z | FENCE_CONNECT_NEG_Z ) ) != 0 );
        all_bounds &= boxes_in_bounds( boxes, n );
    }
    check_bool( "fence: every connection mask stays in bounds", all_bounds );

    // --- fence_pick_boxes -------------------------------------------------
    check_bool( "pick: no connections gives just the post",
                fence_pick_boxes( 0, boxes ) == 1 &&                                                            //
                    boxes[ 0 ].scale[ 0 ] == 4 && boxes[ 0 ].scale[ 1 ] == 16 && boxes[ 0 ].scale[ 2 ] == 4 && //
                    boxes[ 0 ].offset[ 0 ] == 6 && boxes[ 0 ].offset[ 1 ] == 0 && boxes[ 0 ].offset[ 2 ] == 6 );
    check_bool( "pick: one side gives post + 1 merged rail",
                fence_pick_boxes( FENCE_CONNECT_POS_X, boxes ) == 2 &&                                  //
                    boxes[ 1 ].offset[ 0 ] == 10 && boxes[ 1 ].scale[ 0 ] == 6 &&                       //
                    boxes[ 1 ].offset[ 1 ] == 6 && boxes[ 1 ].scale[ 1 ] == 9 && /* rails y 6..9 and    //
                        12..15 merge into y 6..15 */                                                    //
                    boxes[ 1 ].offset[ 2 ] == 7 && boxes[ 1 ].scale[ 2 ] == 2 );
    check_bool( "pick: opposite sides merge into one rail",
                fence_pick_boxes( FENCE_CONNECT_POS_X | FENCE_CONNECT_NEG_X, boxes ) == 2 && //
                    boxes[ 1 ].offset[ 0 ] == 0 && boxes[ 1 ].scale[ 0 ] == 16 );
    check_bool( "pick: all four sides give 3 boxes", fence_pick_boxes( 0xF, boxes ) == 3 );
    all_bounds = true;
    for ( unsigned conn = 0; conn < 16; conn++ ) {
        const int n = fence_pick_boxes( conn, boxes );
        all_bounds &= n == 1 + ( ( conn & ( FENCE_CONNECT_POS_X | FENCE_CONNECT_NEG_X ) ) != 0 ) + ( ( conn & ( FENCE_CONNECT_POS_Z | FENCE_CONNECT_NEG_Z ) ) != 0 );
        all_bounds &= boxes_in_bounds( boxes, n );
    }
    check_bool( "pick: every connection mask stays in bounds", all_bounds );

    // --- fence_connects_to -------------------------------------------------
    const Block *oak = block_definition_get_definition( OAK_FENCE );
    const Block *nether = block_definition_get_definition( NETHER_BRICK_FENCE );
    check_bool( "fence: oak connects to spruce fence", fence_connects_to( oak, SPRUCE_FENCE, 0, true ) );
    check_bool( "fence: nether connects to nether", fence_connects_to( nether, NETHER_BRICK_FENCE, 0, true ) );
    check_bool( "fence: oak connects to solid stone", fence_connects_to( oak, STONE, 0, true ) );
    check_bool( "fence: oak does not connect to nether", !fence_connects_to( oak, NETHER_BRICK_FENCE, 0, true ) );
    check_bool( "fence: oak does not connect to glass", !fence_connects_to( oak, GLASS, 0, true ) );
    check_bool( "fence: oak does not connect to air", !fence_connects_to( oak, AIR, 0, true ) );
    check_bool( "fence: gate rot 0 connects along x", fence_connects_to( oak, FENCE_GATE, 0, true ) );
    check_bool( "fence: gate rot 0 not along z", !fence_connects_to( oak, FENCE_GATE, 0, false ) );
    check_bool( "fence: gate rot 1 connects along z", fence_connects_to( oak, FENCE_GATE, 1, false ) );
    check_bool( "fence: gate rot 4 (open) still along x", fence_connects_to( oak, FENCE_GATE, BLOCK_ROTATE_GATE_OPEN, true ) );

    // --- fence_gate_boxes (definition space, spans x) ----------------------
    check_bool( "gate: closed gives 7 boxes", fence_gate_boxes( false, boxes ) == 7 );
    check_bool( "gate: closed posts at x 0..2 and 14..16",
                boxes[ 0 ].offset[ 0 ] == 0 && boxes[ 0 ].scale[ 0 ] == 2 && boxes[ 1 ].offset[ 0 ] == 14 && //
                    boxes[ 0 ].offset[ 1 ] == 5 && boxes[ 0 ].scale[ 1 ] == 11 && boxes[ 0 ].offset[ 2 ] == 7 && boxes[ 0 ].scale[ 2 ] == 2 );
    // Rails split at the center upright — an unsplit rail's z faces would sit
    // coplanar with the upright's and z-fight.
    check_bool( "gate: closed rail halves x 2..6 and 10..14 y 6..9",
                boxes[ 2 ].offset[ 0 ] == 2 && boxes[ 2 ].scale[ 0 ] == 4 && boxes[ 2 ].offset[ 1 ] == 6 && boxes[ 2 ].scale[ 1 ] == 3 && //
                    boxes[ 3 ].offset[ 0 ] == 10 && boxes[ 3 ].scale[ 0 ] == 4 );
    check_bool( "gate: closed rail ends skip both x faces",
                boxes[ 2 ].skip_faces == ( ( 1u << FACE_LEFT ) | ( 1u << FACE_RIGHT ) ) );
    check_bool( "gate: closed upright x 6..10 y 6..15",
                boxes[ 6 ].offset[ 0 ] == 6 && boxes[ 6 ].scale[ 0 ] == 4 && boxes[ 6 ].offset[ 1 ] == 6 && boxes[ 6 ].scale[ 1 ] == 9 );
    check_bool( "gate: closed in bounds", boxes_in_bounds( boxes, 7 ) );
    check_bool( "gate: open gives 8 boxes", fence_gate_boxes( true, boxes ) == 8 );
    check_bool( "gate: open leaves fold to z<7",
                boxes[ 2 ].offset[ 2 ] == 3 && boxes[ 2 ].scale[ 2 ] == 4 && //
                    boxes[ 4 ].offset[ 2 ] == 1 && boxes[ 4 ].scale[ 2 ] == 2 && boxes[ 4 ].offset[ 1 ] == 6 && boxes[ 4 ].scale[ 1 ] == 9 );
    check_bool( "gate: open in bounds", boxes_in_bounds( boxes, 8 ) );

    // --- fence_gate_toggle_rotation ----------------------------------------
    check_bool( "gate toggle: closed 0 + player 0 -> open 0", fence_gate_toggle_rotation( 0, 0 ) == 4 );
    check_bool( "gate toggle: closed 0 + player 2 -> open 2", fence_gate_toggle_rotation( 0, 2 ) == 6 );
    check_bool( "gate toggle: closed 0 + player 1 -> open 0", fence_gate_toggle_rotation( 0, 1 ) == 4 );
    check_bool( "gate toggle: open 2 -> closed 2", fence_gate_toggle_rotation( 6, 0 ) == 2 );

    // --- generated definitions ----------------------------------------------
    check_bool( "def: OAK_FENCE is_fence + post box",
                oak->is_fence && !oak->is_fence_gate &&           //
                    oak->scale.x == 4 && oak->scale.y == 16 && oak->scale.z == 4 && //
                    oak->offset.x == 6 && oak->offset.y == 0 && oak->offset.z == 6 );
    const Block *spruce_gate = block_definition_get_definition( SPRUCE_FENCE_GATE );
    check_bool( "def: SPRUCE_FENCE_GATE is_fence_gate + rotates",
                spruce_gate->is_fence_gate && !spruce_gate->is_fence && spruce_gate->rotate_on_placement && //
                    spruce_gate->scale.x == 16 && spruce_gate->scale.y == 11 && spruce_gate->scale.z == 4 && //
                    spruce_gate->offset.x == 0 && spruce_gate->offset.y == 5 && spruce_gate->offset.z == 6 );
    check_bool( "def: NETHER_BRICK_FENCE is_fence", nether->is_fence );

    // --- item icons: the real model boxes, emitted back-to-front ------------
    const Block *oak_gate = block_definition_get_definition( FENCE_GATE );
    check_bool( "icon: fence + gate are isometric", oak->icon_is_isometric && oak_gate->icon_is_isometric );
    const int n_fence_icon = fence_icon_boxes( boxes );
    check_bool( "icon: fence shows a connected segment", n_fence_icon == 5 );
    check_bool( "icon: fence rails split at the post",
                boxes[ 0 ].offset[ 2 ] == 0 && boxes[ 0 ].scale[ 2 ] == 6 && boxes[ 0 ].scale[ 0 ] == 2 && // back half
                    boxes[ 1 ].offset[ 2 ] == 0 && boxes[ 1 ].scale[ 2 ] == 6 &&                              // back half
                    boxes[ 2 ].scale[ 0 ] == 4 && boxes[ 2 ].scale[ 1 ] == 16 && boxes[ 2 ].offset[ 0 ] == 6 && // post
                    boxes[ 3 ].offset[ 2 ] == 10 && boxes[ 3 ].scale[ 2 ] == 6 &&                             // front half
                    boxes[ 4 ].offset[ 2 ] == 10 && boxes[ 4 ].scale[ 2 ] == 6 );                             // front half
    const int n_gate_icon = fence_gate_icon_boxes( boxes );
    check_bool( "icon: gate shows the closed leaf", n_gate_icon == 7 );
    check_bool( "icon: gate rails split at the upright",
                boxes[ 1 ].offset[ 2 ] == 2 && boxes[ 1 ].scale[ 2 ] == 4 && // back rail half z 2..6
                    boxes[ 3 ].offset[ 2 ] == 6 && boxes[ 3 ].scale[ 2 ] == 4 && // upright z 6..10
                    boxes[ 4 ].offset[ 2 ] == 10 && boxes[ 4 ].scale[ 2 ] == 4 ); // front rail half z 10..14
    check_bool( "icon: gate posts bracket the leaf",
                boxes[ 0 ].offset[ 2 ] == 0 && boxes[ 0 ].scale[ 1 ] == 11 && // far post first
                    boxes[ n_gate_icon - 1 ].offset[ 2 ] == 14 && boxes[ n_gate_icon - 1 ].scale[ 1 ] == 11 ); // near post last
    check_bool( "icon: box counts", block_icon_box_count( oak ) == 5 && block_icon_box_count( oak_gate ) == 7 );

    // Creative listing: the oak fence/gate show up as the legacy FENCE and
    // FENCE_GATE ids (they win the dedupe now that OAK_FENCE shares the fence
    // model signature — there is no separate OAK_FENCE_GATE block).
    unsigned char in_creative[ LAST_BLOCK_ID ] = { 0 };
    for ( unsigned int i = 0; i < CREATIVE_BLOCK_COUNT; i++ ) {
        // Skip the pure items that tail the creative list.
        if ( item_is_block( CREATIVE_BLOCKS[ i ] ) ) {
            in_creative[ CREATIVE_BLOCKS[ i ] ] = 1;
        }
    }
    check_bool( "creative: FENCE (oak) listed", in_creative[ FENCE ] != 0 );
    check_bool( "creative: FENCE_GATE (oak) listed", in_creative[ FENCE_GATE ] != 0 );

    // --- block-world showcase (z<0, y=1) ------------------------------------
    check_bool( "showcase: gate inline in oak run", MapGen::block_world_id( -6, 1, -2 ) == FENCE_GATE );
    check_bool( "showcase: oak fence beside gate", MapGen::block_world_id( -7, 1, -2 ) == OAK_FENCE && MapGen::block_world_id( -5, 1, -2 ) == OAK_FENCE );
    check_bool( "showcase: cross center", MapGen::block_world_id( 0, 1, -5 ) == OAK_FENCE );
    check_bool( "showcase: cross arm -z", MapGen::block_world_id( 0, 1, -4 ) == OAK_FENCE );
    check_bool( "showcase: lone post", MapGen::block_world_id( 4, 1, -4 ) == OAK_FENCE );
    check_bool( "showcase: planks connector", MapGen::block_world_id( 7, 1, -4 ) == OAK_PLANKS );
    check_bool( "showcase: oak vs nether pair", MapGen::block_world_id( 6, 1, -8 ) == OAK_FENCE && MapGen::block_world_id( 7, 1, -8 ) == NETHER_BRICK_FENCE );
    check_bool( "showcase: nether run", MapGen::block_world_id( 10, 1, -8 ) == NETHER_BRICK_FENCE );
    check_bool( "showcase: air around layout", MapGen::block_world_id( -2, 1, -4 ) == AIR );

    // --- fence_collision_boxes ----------------------------------------------
    check_bool( "collision: no connections gives just the post",
                fence_collision_boxes( 0, boxes ) == 1 &&                                                            //
                    boxes[ 0 ].scale[ 0 ] == 4 && boxes[ 0 ].scale[ 1 ] == 24 && boxes[ 0 ].scale[ 2 ] == 4 && //
                    boxes[ 0 ].offset[ 0 ] == 6 && boxes[ 0 ].offset[ 1 ] == 0 && boxes[ 0 ].offset[ 2 ] == 6 );
    check_bool( "collision: one side gives post + 1 bar",
                fence_collision_boxes( FENCE_CONNECT_POS_X, boxes ) == 2 &&                                     //
                    boxes[ 1 ].offset[ 0 ] == 10 && boxes[ 1 ].scale[ 0 ] == 6 &&                             //
                    boxes[ 1 ].scale[ 1 ] == 24 &&                                                            //
                    boxes[ 1 ].offset[ 2 ] == 6 && boxes[ 1 ].scale[ 2 ] == 4 );
    check_bool( "collision: opposite sides merge into one bar",
                fence_collision_boxes( FENCE_CONNECT_POS_X | FENCE_CONNECT_NEG_X, boxes ) == 2 && //
                    boxes[ 1 ].offset[ 0 ] == 0 && boxes[ 1 ].scale[ 0 ] == 16 );
    check_bool( "collision: all four sides give 3 boxes", fence_collision_boxes( 0xF, boxes ) == 3 );
    // Collision boxes stay in the cell horizontally but stand 24px tall
    // (1.5 blocks) on purpose.
    auto collision_in_bounds = [ & ]( unsigned mask ) {
        const int n = fence_collision_boxes( mask, boxes );
        for ( int i = 0; i < n; i++ ) {
            if ( boxes[ i ].offset[ 0 ] < 0 || boxes[ i ].offset[ 0 ] + boxes[ i ].scale[ 0 ] > 16 ||
                 boxes[ i ].offset[ 2 ] < 0 || boxes[ i ].offset[ 2 ] + boxes[ i ].scale[ 2 ] > 16 ||
                 boxes[ i ].offset[ 1 ] != 0 || boxes[ i ].scale[ 1 ] != 24 ) {
                return false;
            }
        }
        return true;
    };
    check_bool( "collision: every box within cell xz, 1.5 tall", collision_in_bounds( 0xF ) && collision_in_bounds( 0 ) && collision_in_bounds( FENCE_CONNECT_POS_X | FENCE_CONNECT_POS_Z ) );

    // World-level: two adjacent fences wall off the gap between their posts.
    {
        RepGameState &gs2 = *new RepGameState( );
        gs2.tick_number = 0;
        gs2.camera.pos = glm::dvec3( 0, 0, 0 );
        test_setup_world( gs2.world );
        World &world = gs2.world;
        const BlockState stone = { STONE, 0, 0, STONE, 0 };
        const BlockState fence = { OAK_FENCE, 0, 0, OAK_FENCE, 0 };
        for ( int x = 19; x <= 22; x++ ) {
            for ( int z = 19; z <= 22; z++ ) {
                world.set_loaded_block( glm::ivec3( x, 10, z ), stone );
            }
        }
        const double eye_y = 11.0 + PLAYER_EYE_HEIGHT;
        world.set_loaded_block( glm::ivec3( 20, 11, 20 ), fence );
        world.set_loaded_block( glm::ivec3( 21, 11, 20 ), fence );
        check_bool( "collision: gap between connected posts blocked",
                    Collision::collides_at( world, glm::dvec3( 21.0, eye_y, 20.5 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
        world.set_loaded_block( glm::ivec3( 21, 11, 20 ), BLOCK_STATE_AIR );
        check_bool( "collision: lone post leaves the gap open",
                    !Collision::collides_at( world, glm::dvec3( 21.0, eye_y, 20.5 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
        world.set_loaded_block( glm::ivec3( 21, 11, 20 ), fence );
        glm::dvec3 pos( 21.0, eye_y, 19.5 );
        int standing = 0;
        for ( int i = 0; i < 30; i++ ) {
            glm::dvec3 vec( 0.0, -0.05, 0.05 );
            Collision::check_move( world, vec, pos, &standing, PLAYER_HEIGHT, PLAYER_EYE_HEIGHT, false );
            pos += vec;
        }
        check_bool( "collision: walking through the gap gets stopped", pos.z < 20.2 );

        // Raycast: connected rails pick as one merged bar — a ray through
        // the +x rail (x 10..16px, z 7..9px, merged y 6..15px) hits the
        // fence even though the post box never reaches x>10px, and a ray
        // aimed at the rendered gap between the two rails (y 9..12px) hits
        // it too; only the unconnected -x side stays transparent. These are
        // the same boxes the MouseSelection outline draws.
        glm::ivec3 out( -1, -1, -1 );
        int which_face = -1;
        check_bool( "ray: +z ray hits the connected +x rail",
                    RayTraversal::find_block_from_to( world, glm::dvec3( 20.8, 11.5, 20.2 ), glm::dvec3( 20.8, 11.5, 20.8 ), out, &which_face ) &&
                        out == glm::ivec3( 20, 11, 20 ) && which_face == FACE_FRONT );
        check_bool( "ray: the merged rail covers the gap between rails",
                    RayTraversal::find_block_from_to( world, glm::dvec3( 20.8, 11.65, 20.2 ), glm::dvec3( 20.8, 11.65, 20.8 ), out, &which_face ) &&
                        out == glm::ivec3( 20, 11, 20 ) && which_face == FACE_FRONT );
        check_bool( "ray: the unconnected -x side stays open",
                    !RayTraversal::find_block_from_to( world, glm::dvec3( 20.2, 11.5, 20.2 ), glm::dvec3( 20.2, 11.5, 20.8 ), out, &which_face ) );

        // 1.5-block height: feet 1.2 above the fence cell overlap the
        // (extended) box even though that box's top sits in the next cell
        // down — exercising the extra scan layer below the AABB.
        check_bool( "collision: feet at fence+1.2 over the post collide",
                    Collision::collides_at( world, glm::dvec3( 20.5, 11.0 + 1.2 + PLAYER_EYE_HEIGHT, 20.5 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
        check_bool( "collision: feet above fence+1.5 don't collide",
                    !Collision::collides_at( world, glm::dvec3( 20.5, 11.0 + 1.5 + 0.01 + PLAYER_EYE_HEIGHT, 20.5 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );

        // Jump-over: standing next to the row, jumping while pushing across
        // the fence line never reaches the far side (jump apex ~1.22 < 1.5).
        pos = glm::dvec3( 21.0, eye_y, 19.5 );
        double vy = JUMP_STRENGTH;
        for ( int i = 0; i < 80; i++ ) {
            glm::dvec3 vec( 0.0, vy, 0.05 );
            Collision::check_move( world, vec, pos, &standing, PLAYER_HEIGHT, PLAYER_EYE_HEIGHT, false );
            pos += vec;
            vy = pos.y > 11.0 + PLAYER_EYE_HEIGHT ? vy - GRAVITY_STRENGTH : vy;
        }
        check_bool( "collision: jumping over the fence row stays on near side", pos.z < 20.5 );

        // Closed gate collides at fence height; open gate doesn't at all.
        world.set_loaded_block( glm::ivec3( 20, 11, 24 ), { FENCE_GATE, 0, 0, FENCE_GATE, 0 } );
        check_bool( "collision: closed gate blocks at fence+1.2",
                    Collision::collides_at( world, glm::dvec3( 20.5, 11.0 + 1.2 + PLAYER_EYE_HEIGHT, 24.5 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
        check_bool( "collision: closed gate blocks the bottom gap",
                    Collision::collides_at( world, glm::dvec3( 20.5, eye_y, 24.5 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
        world.set_loaded_block( glm::ivec3( 20, 11, 24 ), { FENCE_GATE, BLOCK_ROTATE_GATE_OPEN, 0, FENCE_GATE, 0 } );
        check_bool( "collision: open gate lets the player through",
                    !Collision::collides_at( world, glm::dvec3( 20.5, eye_y, 24.5 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
        world.set_loaded_block( glm::ivec3( 20, 11, 24 ), BLOCK_STATE_AIR );

        // A player dropped onto a fence stands on top of it at fence+1.5.
        pos = glm::dvec3( 20.5, 11.0 + 2.2 + PLAYER_EYE_HEIGHT, 20.5 );
        standing = 0;
        for ( int i = 0; i < 40 && standing == 0; i++ ) {
            glm::dvec3 vec( 0.0, -0.05, 0.0 );
            Collision::check_move( world, vec, pos, &standing, PLAYER_HEIGHT, PLAYER_EYE_HEIGHT, false );
            pos += vec;
        }
        check_bool( "collision: dropped player lands on the fence", standing == 1 );
        const double feet = pos.y - PLAYER_EYE_HEIGHT;
        pr_test( "  %-55s value=%-9.4f expected=%-9.4f  %s", "collision: standing on fence top at +1.5", feet, 12.5, fabs( feet - 12.5 ) < 0.05 ? "PASS" : "FAIL" );
        if ( fabs( feet - 12.5 ) >= 0.05 ) {
            failures++;
        }
    }
    return failures;
}

// Walls: the fence multi-box pipeline with thicker geometry — post + arms
// (wall_boxes), the post/tall-arm rules from the cell above, connection
// rules, collision height, and the generated definitions.
int test_walls( ) {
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
    auto boxes_in_bounds = [ & ]( const BlockBox *boxes, int n ) {
        for ( int i = 0; i < n; i++ ) {
            for ( int a = 0; a < 3; a++ ) {
                if ( boxes[ i ].offset[ a ] < 0 || boxes[ i ].scale[ a ] <= 0 || boxes[ i ].offset[ a ] + boxes[ i ].scale[ a ] > 16 ) {
                    return false;
                }
            }
        }
        return true;
    };

    // --- wall_boxes -----------------------------------------------------
    BlockBox boxes[ FENCE_MAX_BOXES ];
    check_bool( "wall: no connections gives just the post",
                wall_boxes( 0, boxes ) == 1 &&                                                            //
                    boxes[ 0 ].scale[ 0 ] == 8 && boxes[ 0 ].scale[ 1 ] == 16 && boxes[ 0 ].scale[ 2 ] == 8 && //
                    boxes[ 0 ].offset[ 0 ] == 4 && boxes[ 0 ].offset[ 1 ] == 0 && boxes[ 0 ].offset[ 2 ] == 4 );
    check_bool( "wall: one side gives post + 1 arm", wall_boxes( FENCE_CONNECT_POS_X, boxes ) == 2 );
    check_bool( "wall: +x arm x 12..16 z 5..11 y 0..14",
                boxes[ 1 ].offset[ 0 ] == 12 && boxes[ 1 ].scale[ 0 ] == 4 && //
                    boxes[ 1 ].offset[ 1 ] == 0 && boxes[ 1 ].scale[ 1 ] == 14 && //
                    boxes[ 1 ].offset[ 2 ] == 5 && boxes[ 1 ].scale[ 2 ] == 6 );
    check_bool( "wall: +x arm skips only the post-side (-x) face",
                boxes[ 1 ].skip_faces == ( 1u << FACE_LEFT ) );
    check_bool( "wall: -x arm skips only the post-side (+x) face",
                wall_boxes( FENCE_CONNECT_NEG_X, boxes ) == 2 && boxes[ 1 ].skip_faces == ( 1u << FACE_RIGHT ) );
    check_bool( "wall: straight run drops the post",
                wall_boxes( FENCE_CONNECT_POS_X | FENCE_CONNECT_NEG_X, boxes ) == 1 && //
                    boxes[ 0 ].offset[ 0 ] == 0 && boxes[ 0 ].scale[ 0 ] == 16 &&        //
                    boxes[ 0 ].offset[ 2 ] == 5 && boxes[ 0 ].scale[ 2 ] == 6 &&         //
                    boxes[ 0 ].offset[ 1 ] == 0 && boxes[ 0 ].scale[ 1 ] == 14 &&        //
                    boxes[ 0 ].skip_faces == 0 );
    check_bool( "wall: straight z run drops the post",
                wall_boxes( FENCE_CONNECT_POS_Z | FENCE_CONNECT_NEG_Z, boxes ) == 1 && //
                    boxes[ 0 ].offset[ 2 ] == 0 && boxes[ 0 ].scale[ 2 ] == 16 &&        //
                    boxes[ 0 ].offset[ 0 ] == 5 && boxes[ 0 ].scale[ 0 ] == 6 );
    check_bool( "wall: occupied above restores the post",
                wall_boxes( FENCE_CONNECT_POS_X | FENCE_CONNECT_NEG_X | WALL_ABOVE_OCCUPIED, boxes ) == 3 && //
                    boxes[ 0 ].scale[ 0 ] == 8 && boxes[ 1 ].offset[ 0 ] == 12 && boxes[ 2 ].offset[ 0 ] == 0 );
    check_bool( "wall: wall above raises the arms to 16",
                wall_boxes( FENCE_CONNECT_POS_X | FENCE_CONNECT_NEG_X | WALL_ABOVE_OCCUPIED | WALL_ABOVE_WALL, boxes ) == 3 && //
                    boxes[ 1 ].scale[ 1 ] == 16 && boxes[ 2 ].scale[ 1 ] == 16 );
    check_bool( "wall: all four sides give 5 boxes", wall_boxes( 0xF, boxes ) == 5 );
    check_bool( "wall: corner gives post + 2 arms", wall_boxes( FENCE_CONNECT_POS_X | FENCE_CONNECT_POS_Z, boxes ) == 3 );
    bool all_ok = true;
    for ( unsigned mask = 0; mask < 64; mask++ ) {
        const int n = wall_boxes( mask, boxes );
        all_ok &= n <= FENCE_MAX_BOXES && boxes_in_bounds( boxes, n );
        // No pair of boxes may strictly overlap (arms stop at the post
        // face so the coplanar top doesn't z-fight).
        for ( int i = 0; i < n; i++ ) {
            for ( int j = i + 1; j < n; j++ ) {
                bool overlap = true;
                for ( int a = 0; a < 3; a++ ) {
                    overlap &= boxes[ i ].offset[ a ] < boxes[ j ].offset[ a ] + boxes[ j ].scale[ a ] &&
                               boxes[ i ].offset[ a ] + boxes[ i ].scale[ a ] > boxes[ j ].offset[ a ];
                }
                all_ok &= !overlap;
            }
        }
    }
    check_bool( "wall: every mask in bounds, <= FENCE_MAX_BOXES, no overlaps", all_ok );

    // --- wall_collision_boxes ----------------------------------------------
    check_bool( "wall collision: post is 1.5 tall",
                wall_collision_boxes( 0, boxes ) == 1 && boxes[ 0 ].scale[ 1 ] == 24 && boxes[ 0 ].offset[ 1 ] == 0 );
    all_ok = true;
    for ( unsigned mask = 0; mask < 64; mask++ ) {
        const int n = wall_collision_boxes( mask, boxes );
        for ( int i = 0; i < n; i++ ) {
            all_ok &= boxes[ i ].offset[ 1 ] == 0 && boxes[ i ].scale[ 1 ] == 24;
        }
    }
    check_bool( "wall collision: every box is 1.5 tall", all_ok );

    // --- wall_connects_to ---------------------------------------------------
    const Block *oak = block_definition_get_definition( OAK_FENCE );
    check_bool( "wall: connects to another wall material", wall_connects_to( STONE_BRICK_WALL, 0, true ) );
    check_bool( "wall: connects to solid stone", wall_connects_to( STONE, 0, true ) );
    check_bool( "wall: does not connect to glass", !wall_connects_to( GLASS, 0, true ) );
    check_bool( "wall: does not connect to air", !wall_connects_to( AIR, 0, true ) );
    check_bool( "wall: does not connect to fences", !wall_connects_to( OAK_FENCE, 0, true ) );
    check_bool( "wall: gate rot 0 connects along x", wall_connects_to( FENCE_GATE, 0, true ) );
    check_bool( "wall: gate rot 0 not along z", !wall_connects_to( FENCE_GATE, 0, false ) );
    check_bool( "wall: gate rot 1 connects along z", wall_connects_to( FENCE_GATE, 1, false ) );
    check_bool( "wall: fence does not connect back", !fence_connects_to( oak, COBBLESTONE_WALL, 0, true ) );

    // --- generated definitions + icon -----------------------------------------
    const Block *cobble_wall = block_definition_get_definition( COBBLESTONE_WALL );
    check_bool( "def: COBBLESTONE_WALL is_wall + post box",
                cobble_wall->is_wall && !cobble_wall->is_fence &&           //
                    cobble_wall->scale.x == 8 && cobble_wall->scale.y == 16 && cobble_wall->scale.z == 8 && //
                    cobble_wall->offset.x == 4 && cobble_wall->offset.y == 0 && cobble_wall->offset.z == 4 );
    check_bool( "def: wall icon is isometric", cobble_wall->icon_is_isometric );
    check_bool( "icon: wall shows post + 2 arm halves",
                block_icon_boxes( cobble_wall, boxes ) == 3 &&              //
                    boxes[ 0 ].offset[ 2 ] == 0 && boxes[ 0 ].scale[ 2 ] == 4 &&  // -z arm half
                    boxes[ 1 ].scale[ 0 ] == 8 && boxes[ 1 ].scale[ 1 ] == 16 &&  // post
                    boxes[ 2 ].offset[ 2 ] == 12 && boxes[ 2 ].scale[ 2 ] == 4 ); // +z arm half
    return failures;
}

// Bars (iron/copper): the pane model — a 2x2 post plus a 2-thick plate arm
// per connected side (bars_boxes/bars_connection_mask), arm-end culling on
// full-face neighbors, connection rules, the generated defs, and
// collision/raycast against the real thin plates.
int test_bars( ) {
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
    auto boxes_in_bounds = [ & ]( const BlockBox *boxes, int n ) {
        for ( int i = 0; i < n; i++ ) {
            for ( int a = 0; a < 3; a++ ) {
                if ( boxes[ i ].offset[ a ] < 0 || boxes[ i ].scale[ a ] <= 0 || boxes[ i ].offset[ a ] + boxes[ i ].scale[ a ] > 16 ) {
                    return false;
                }
            }
        }
        return true;
    };

    // --- bars_boxes ----------------------------------------------------------
    BlockBox boxes[ FENCE_MAX_BOXES ];
    check_bool( "bars: no connections gives just the post",
                bars_boxes( 0, boxes ) == 1 &&                                                            //
                    boxes[ 0 ].scale[ 0 ] == 2 && boxes[ 0 ].scale[ 1 ] == 16 && boxes[ 0 ].scale[ 2 ] == 2 && //
                    boxes[ 0 ].offset[ 0 ] == 7 && boxes[ 0 ].offset[ 1 ] == 0 && boxes[ 0 ].offset[ 2 ] == 7 );
    check_bool( "bars: one side gives post + 1 arm", bars_boxes( FENCE_CONNECT_POS_X, boxes ) == 2 );
    check_bool( "bars: +x arm x 9..16 z 7..9 y 0..16",
                boxes[ 1 ].offset[ 0 ] == 9 && boxes[ 1 ].scale[ 0 ] == 7 && //
                    boxes[ 1 ].offset[ 1 ] == 0 && boxes[ 1 ].scale[ 1 ] == 16 && //
                    boxes[ 1 ].offset[ 2 ] == 7 && boxes[ 1 ].scale[ 2 ] == 2 );
    check_bool( "bars: +x arm skips only the post-side (-x) face",
                boxes[ 1 ].skip_faces == ( 1u << FACE_LEFT ) );
    check_bool( "bars: solid neighbor also skips the outer (+x) end",
                bars_boxes( FENCE_CONNECT_POS_X | BARS_SOLID_POS_X, boxes ) == 2 && //
                    boxes[ 1 ].skip_faces == ( ( 1u << FACE_LEFT ) | ( 1u << FACE_RIGHT ) ) );
    check_bool( "bars: -x arm skips its post-side (+x) face",
                bars_boxes( FENCE_CONNECT_NEG_X, boxes ) == 2 && boxes[ 1 ].skip_faces == ( 1u << FACE_RIGHT ) );
    check_bool( "bars: +z arm skips its post-side (-z) face",
                bars_boxes( FENCE_CONNECT_POS_Z, boxes ) == 2 && boxes[ 1 ].skip_faces == ( 1u << FACE_FRONT ) );
    check_bool( "bars: -z arm skips its post-side (+z) face",
                bars_boxes( FENCE_CONNECT_NEG_Z, boxes ) == 2 && boxes[ 1 ].skip_faces == ( 1u << FACE_BACK ) );
    check_bool( "bars: straight run keeps post + 2 arms",
                bars_boxes( FENCE_CONNECT_POS_X | FENCE_CONNECT_NEG_X, boxes ) == 3 && //
                    boxes[ 1 ].offset[ 0 ] == 9 && boxes[ 2 ].offset[ 0 ] == 0 );
    check_bool( "bars: all four sides give 5 boxes", bars_boxes( 0xF, boxes ) == 5 );
    bool all_ok = true;
    for ( unsigned mask = 0; mask < 256; mask++ ) {
        const int n = bars_boxes( mask, boxes );
        all_ok &= n <= FENCE_MAX_BOXES && boxes_in_bounds( boxes, n );
        // No pair of boxes may strictly overlap (arms stop at the post
        // face so their flat faces only tile the post's planes).
        for ( int i = 0; i < n; i++ ) {
            for ( int j = i + 1; j < n; j++ ) {
                bool overlap = true;
                for ( int a = 0; a < 3; a++ ) {
                    overlap &= boxes[ i ].offset[ a ] < boxes[ j ].offset[ a ] + boxes[ j ].scale[ a ] &&
                               boxes[ i ].offset[ a ] + boxes[ i ].scale[ a ] > boxes[ j ].offset[ a ];
                }
                all_ok &= !overlap;
            }
        }
    }
    check_bool( "bars: every mask in bounds, <= FENCE_MAX_BOXES, no overlaps", all_ok );

    // --- generated definitions + icon -----------------------------------------
    const Block *iron = block_definition_get_definition( IRON_BARS );
    check_bool( "def: IRON_BARS is_bars + post box",
                iron->is_bars && !iron->is_fence && !iron->is_wall &&        //
                    iron->scale.x == 2 && iron->scale.y == 16 && iron->scale.z == 2 && //
                    iron->offset.x == 7 && iron->offset.y == 0 && iron->offset.z == 7 );
    check_bool( "def: bars keep the cutout set", iron->is_seethrough && !iron->casts_shadow );
    check_bool( "def: bars icon is isometric", iron->icon_is_isometric );
    check_bool( "icon: bars show a z segment",
                block_icon_boxes( iron, boxes ) == 3 &&                     //
                    boxes[ 0 ].offset[ 2 ] == 0 && boxes[ 0 ].scale[ 2 ] == 7 &&    // -z arm half
                    boxes[ 1 ].scale[ 0 ] == 2 && boxes[ 1 ].scale[ 2 ] == 2 &&     // post
                    boxes[ 2 ].offset[ 2 ] == 9 && boxes[ 2 ].scale[ 2 ] == 7 );    // +z arm half
    check_bool( "icon: box count", block_icon_box_count( iron ) == 3 );

    // Panes: the def plate is thin in z, but the item icon draws it yawed
    // 90 (block_icon_yaw) so the broad face lands on the iso RIGHT like the
    // bars/fence/gate thin items — thin in x, spanning z.
    const Block *pane = block_definition_get_definition( GLASS_PANE );
    check_bool( "icon: pane yaws its plate", block_icon_yaw( pane ) == BLOCK_ROTATE_90 && block_icon_yaw( iron ) == 0 );
    check_bool( "icon: stained panes yaw too",
                block_icon_yaw( block_definition_get_definition( RED_STAINED_GLASS_PANE ) ) == BLOCK_ROTATE_90 );
    check_bool( "icon: pane box spans z",
                block_icon_boxes( pane, boxes ) == 1 &&                     //
                    boxes[ 0 ].scale[ 0 ] == 2 && boxes[ 0 ].scale[ 1 ] == 16 && boxes[ 0 ].scale[ 2 ] == 16 && //
                    boxes[ 0 ].offset[ 0 ] == 7 && boxes[ 0 ].offset[ 1 ] == 0 && boxes[ 0 ].offset[ 2 ] == 0 );
    check_bool( "icon: pane faces remap — broad glass on the drawn sides",
                block_icon_face( pane, FACE_RIGHT ) == FACE_BACK && block_icon_face( pane, FACE_LEFT ) == FACE_FRONT && //
                    block_icon_face( pane, FACE_FRONT ) == FACE_RIGHT && block_icon_face( pane, FACE_BACK ) == FACE_LEFT && //
                    block_icon_face( pane, FACE_TOP ) == FACE_TOP && block_icon_face( iron, FACE_RIGHT ) == FACE_RIGHT );
    // The def's tex_offset yaws with the plate: the strip window moves from
    // the x-normal edges (def) to the z-normal edges (icon), so the drawn
    // broad faces sample the full glass tile like a placed yaw-1 pane.
    const glm::vec3 pane_tex_offset = block_icon_tex_offset( pane, boxes[ 0 ], 0 );
    check_bool( "icon: pane tex_offset yaws too",
                pane_tex_offset.x == 0.0f && pane_tex_offset.y == 0.0f && pane_tex_offset.z == -7.0f );

    // --- block-world showcase (z<0, y=1) --------------------------------------
    check_bool( "showcase: iron/copper run joins materials",
                MapGen::block_world_id( -8, 1, -26 ) == IRON_BARS && MapGen::block_world_id( -7, 1, -26 ) == COPPER_BARS );
    check_bool( "showcase: solid end", MapGen::block_world_id( -3, 1, -26 ) == STONE );
    check_bool( "showcase: L corner", MapGen::block_world_id( 0, 1, -27 ) == IRON_BARS );
    check_bool( "showcase: T junction", MapGen::block_world_id( 4, 1, -27 ) == IRON_BARS && MapGen::block_world_id( 4, 1, -28 ) == IRON_BARS );
    check_bool( "showcase: lone post", MapGen::block_world_id( 8, 1, -26 ) == IRON_BARS );
    check_bool( "showcase: pane/glass pair",
                MapGen::block_world_id( 11, 1, -26 ) == GLASS_PANE && MapGen::block_world_id( 11, 1, -27 ) == GLASS );

    // World-level: the connection mask drives the collision plates.
    {
        RepGameState &gs2 = *new RepGameState( );
        gs2.tick_number = 0;
        gs2.camera.pos = glm::dvec3( 0, 0, 0 );
        test_setup_world( gs2.world );
        World &world = gs2.world;
        const BlockState stone = { STONE, 0, 0, STONE, 0 };
        const BlockState bars = { IRON_BARS, 0, 0, IRON_BARS, 0 };
        for ( int x = 19; x <= 22; x++ ) {
            for ( int z = 19; z <= 22; z++ ) {
                world.set_loaded_block( glm::ivec3( x, 10, z ), stone );
            }
        }
        const double eye_y = 11.0 + PLAYER_EYE_HEIGHT;
        world.set_loaded_block( glm::ivec3( 20, 11, 20 ), bars );

        // Connection rules through the shared mask gather: another bars (any
        // material) or a full-face block connects; the solid bit marks the
        // arm's outer end buried in the full face.
        auto mask_of = [ & ]( const glm::ivec3 &p ) {
            return bars_connection_mask( [ & ]( int dx, int dy, int dz ) {
                return world.get_loaded_block( p + glm::ivec3( dx, dy, dz ) );
            } );
        };
        check_bool( "mask: lone bars has no connections", mask_of( glm::ivec3( 20, 11, 20 ) ) == 0 );
        world.set_loaded_block( glm::ivec3( 21, 11, 20 ), { COPPER_BARS, 0, 0, COPPER_BARS, 0 } );
        check_bool( "mask: copper bars neighbor connects +x",
                    ( mask_of( glm::ivec3( 20, 11, 20 ) ) & ( FENCE_CONNECT_POS_X | BARS_SOLID_POS_X ) ) == FENCE_CONNECT_POS_X );
        world.set_loaded_block( glm::ivec3( 21, 11, 20 ), stone );
        check_bool( "mask: solid connects +x and marks the end buried",
                    ( mask_of( glm::ivec3( 20, 11, 20 ) ) & ( FENCE_CONNECT_POS_X | BARS_SOLID_POS_X ) ) == ( FENCE_CONNECT_POS_X | BARS_SOLID_POS_X ) );
        world.set_loaded_block( glm::ivec3( 21, 11, 20 ), { GLASS, 0, 0, GLASS, 0 } );
        check_bool( "mask: glass connects like a full face",
                    ( mask_of( glm::ivec3( 20, 11, 20 ) ) & ( FENCE_CONNECT_POS_X | BARS_SOLID_POS_X ) ) == ( FENCE_CONNECT_POS_X | BARS_SOLID_POS_X ) );
        world.set_loaded_block( glm::ivec3( 21, 11, 20 ), { GLASS_PANE, 0, 0, GLASS_PANE, 0 } );
        check_bool( "mask: glass pane does not connect", ( mask_of( glm::ivec3( 20, 11, 20 ) ) & FENCE_CONNECT_POS_X ) == 0 );
        world.set_loaded_block( glm::ivec3( 21, 11, 20 ), { OAK_FENCE, 0, 0, OAK_FENCE, 0 } );
        check_bool( "mask: fence does not connect", ( mask_of( glm::ivec3( 20, 11, 20 ) ) & FENCE_CONNECT_POS_X ) == 0 );

        // A lone bars is just the post (x/z 7..9px of the cell): standing in
        // the cell's middle collides, the open sides don't.
        world.set_loaded_block( glm::ivec3( 21, 11, 20 ), BLOCK_STATE_AIR );
        check_bool( "collision: lone bars post collides",
                    Collision::collides_at( world, glm::dvec3( 20.5, eye_y, 20.5 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
        check_bool( "collision: lone bars leaves the gap open",
                    !Collision::collides_at( world, glm::dvec3( 20.9, eye_y, 20.5 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
        // A second bars cell pulls the +x arm out (x 9..16px): the gap
        // between the two posts is now plated and blocks.
        world.set_loaded_block( glm::ivec3( 21, 11, 20 ), bars );
        check_bool( "collision: connected arm plates the gap",
                    Collision::collides_at( world, glm::dvec3( 20.9, eye_y, 20.5 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
        // Bars connect to a solid block the same way.
        world.set_loaded_block( glm::ivec3( 21, 11, 20 ), stone );
        check_bool( "collision: arm reaches a solid block too",
                    Collision::collides_at( world, glm::dvec3( 20.9, eye_y, 20.5 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
        world.set_loaded_block( glm::ivec3( 21, 11, 20 ), bars );

        // Raycast: the connected +x arm plate is pickable — a ray through
        // the plate band (x 9..16px, z 7..9px) hits the bars; the
        // unconnected -x side stays transparent.
        glm::ivec3 out( -1, -1, -1 );
        int which_face = -1;
        check_bool( "ray: +z ray hits the connected +x arm",
                    RayTraversal::find_block_from_to( world, glm::dvec3( 20.8, 11.5, 20.2 ), glm::dvec3( 20.8, 11.5, 20.8 ), out, &which_face ) &&
                        out == glm::ivec3( 20, 11, 20 ) && which_face == FACE_FRONT );
        check_bool( "ray: the unconnected -x side stays open",
                    !RayTraversal::find_block_from_to( world, glm::dvec3( 20.2, 11.5, 20.2 ), glm::dvec3( 20.2, 11.5, 20.8 ), out, &which_face ) );
        world.set_loaded_block( glm::ivec3( 21, 11, 20 ), BLOCK_STATE_AIR );
    }
    return failures;
}

// Chorus plants: the connected-stem model — an 8px core cube plus an
// 8x8-cross-section arm per connected side (chorus_boxes/
// chorus_connection_mask), both arm end faces skipped, connection rules,
// the generated defs, and the survival rules in block_can_survive_at.
int test_chorus( ) {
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

    // --- chorus_boxes ------------------------------------------------------
    BlockBox boxes[ CHORUS_MAX_BOXES ];
    check_bool( "chorus: no connections gives just the core",
                chorus_boxes( 0, boxes ) == 1 &&                                                            //
                    boxes[ 0 ].offset[ 0 ] == 4 && boxes[ 0 ].offset[ 1 ] == 4 && boxes[ 0 ].offset[ 2 ] == 4 && //
                    boxes[ 0 ].scale[ 0 ] == 8 && boxes[ 0 ].scale[ 1 ] == 8 && boxes[ 0 ].scale[ 2 ] == 8 &&    //
                    boxes[ 0 ].skip_faces == 0 );
    check_bool( "chorus: +x arm from core face to cell edge",
                chorus_boxes( CHORUS_CONNECT_POS_X, boxes ) == 2 &&                    //
                    boxes[ 1 ].offset[ 0 ] == 12 && boxes[ 1 ].scale[ 0 ] == 4 &&     //
                    boxes[ 1 ].offset[ 1 ] == 4 && boxes[ 1 ].scale[ 1 ] == 8 &&      //
                    boxes[ 1 ].offset[ 2 ] == 4 && boxes[ 1 ].scale[ 2 ] == 8 &&      //
                    boxes[ 1 ].skip_faces == ( ( 1u << FACE_LEFT ) | ( 1u << FACE_RIGHT ) ) );
    check_bool( "chorus: -x arm skips both x faces",
                chorus_boxes( CHORUS_CONNECT_NEG_X, boxes ) == 2 && boxes[ 1 ].offset[ 0 ] == 0 &&
                    boxes[ 1 ].skip_faces == ( ( 1u << FACE_LEFT ) | ( 1u << FACE_RIGHT ) ) );
    check_bool( "chorus: +z arm skips both z faces",
                chorus_boxes( CHORUS_CONNECT_POS_Z, boxes ) == 2 && boxes[ 1 ].offset[ 2 ] == 12 &&
                    boxes[ 1 ].skip_faces == ( ( 1u << FACE_FRONT ) | ( 1u << FACE_BACK ) ) );
    check_bool( "chorus: up arm rises to the cell top",
                chorus_boxes( CHORUS_CONNECT_UP, boxes ) == 2 &&                       //
                    boxes[ 1 ].offset[ 1 ] == 12 && boxes[ 1 ].scale[ 1 ] == 4 &&     //
                    boxes[ 1 ].skip_faces == ( ( 1u << FACE_TOP ) | ( 1u << FACE_BOTTOM ) ) );
    check_bool( "chorus: down arm reaches the cell floor",
                chorus_boxes( CHORUS_CONNECT_DOWN, boxes ) == 2 && boxes[ 1 ].offset[ 1 ] == 0 &&
                    boxes[ 1 ].skip_faces == ( ( 1u << FACE_TOP ) | ( 1u << FACE_BOTTOM ) ) );
    check_bool( "chorus: all six sides give 7 boxes", chorus_boxes( 0x3F, boxes ) == CHORUS_MAX_BOXES );
    auto boxes_in_bounds = [ & ]( unsigned mask ) {
        const int n = chorus_boxes( mask, boxes );
        for ( int i = 0; i < n; i++ ) {
            for ( int a = 0; a < 3; a++ ) {
                if ( boxes[ i ].offset[ a ] < 0 || boxes[ i ].scale[ a ] <= 0 || boxes[ i ].offset[ a ] + boxes[ i ].scale[ a ] > 16 ) {
                    return false;
                }
            }
        }
        return true;
    };
    bool all_ok = true;
    for ( unsigned mask = 0; mask < 64; mask++ ) {
        all_ok &= chorus_boxes( mask, boxes ) <= CHORUS_MAX_BOXES && boxes_in_bounds( mask );
    }
    check_bool( "chorus: every mask in bounds, <= CHORUS_MAX_BOXES", all_ok );

    // --- chorus_connection_mask on a fake neighbour field ------------------
    {
        // field[x+2][y+2][z+2] ids around the centre cell.
        BlockID field[ 5 ][ 5 ][ 5 ] = {};
        for ( int x = 0; x < 5; x++ ) {
            for ( int y = 0; y < 5; y++ ) {
                for ( int z = 0; z < 5; z++ ) {
                    field[ x ][ y ][ z ] = AIR;
                }
            }
        }
        auto mask_of = [ & ]( ) {
            return chorus_connection_mask( [ & ]( int dx, int dy, int dz ) {
                BlockState s = BLOCK_STATE_AIR;
                s.id = field[ dx + 2 ][ dy + 2 ][ dz + 2 ];
                return s;
            } );
        };
        check_bool( "mask: lone stem has no connections", mask_of( ) == 0 );
        field[ 3 ][ 2 ][ 2 ] = CHORUS_PLANT;
        check_bool( "mask: plant sideways connects", ( mask_of( ) & CHORUS_CONNECT_POS_X ) != 0 );
        field[ 3 ][ 2 ][ 2 ] = CHORUS_FLOWER;
        check_bool( "mask: flower sideways does not connect", ( mask_of( ) & CHORUS_CONNECT_POS_X ) == 0 );
        field[ 3 ][ 2 ][ 2 ] = AIR;
        field[ 2 ][ 3 ][ 2 ] = CHORUS_FLOWER;
        check_bool( "mask: flower above connects", ( mask_of( ) & CHORUS_CONNECT_UP ) != 0 );
        field[ 2 ][ 3 ][ 2 ] = CHORUS_2;
        check_bool( "mask: dead flower above connects too", ( mask_of( ) & CHORUS_CONNECT_UP ) != 0 );
        field[ 2 ][ 3 ][ 2 ] = AIR;
        field[ 2 ][ 1 ][ 2 ] = END_STONE;
        check_bool( "mask: end stone below connects", ( mask_of( ) & CHORUS_CONNECT_DOWN ) != 0 );
        field[ 2 ][ 1 ][ 2 ] = CHORUS_FLOWER;
        check_bool( "mask: flower below connects as a full face", ( mask_of( ) & CHORUS_CONNECT_DOWN ) != 0 );
        field[ 2 ][ 1 ][ 2 ] = CHORUS_PLANT;
        check_bool( "mask: plant below connects", ( mask_of( ) & CHORUS_CONNECT_DOWN ) != 0 );
    }

    // --- generated defs -----------------------------------------------------
    const Block *plant = block_definition_get_definition( CHORUS_PLANT );
    const Block *flower = block_definition_get_definition( CHORUS_FLOWER );
    const Block *dead = block_definition_get_definition( CHORUS_2 );
    check_bool( "def: CHORUS_PLANT is_chorus_plant + non-full core",
                plant->is_chorus_plant && plant->is_seethrough && !plant->casts_shadow &&       //
                    plant->collides_with_player && plant->non_full_size && plant->is_pickable && //
                    plant->icon_is_isometric && plant->hardness == 0.4f );
    check_bool( "def: flowers are plain opaque cubes",
                !flower->is_chorus_plant && !dead->is_chorus_plant &&       //
                    !flower->is_seethrough && !dead->is_seethrough &&      //
                    !flower->non_full_size && !dead->non_full_size &&      //
                    flower->collides_with_player && dead->collides_with_player );
    check_bool( "icon: stem is the vertical segment",
                block_icon_boxes( plant, boxes ) == 3 &&                       //
                    boxes[ 0 ].offset[ 1 ] == 0 && boxes[ 1 ].offset[ 1 ] == 4 && //
                    boxes[ 2 ].offset[ 1 ] == 12 );

    // --- world: survival rules ----------------------------------------------
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 0, 0, 0 );
        test_setup_world( gs.world );
        World &world = gs.world;
        const BlockState end_stone = { END_STONE, 0, 0, END_STONE, 0 };
        const BlockState stem = { CHORUS_PLANT, 0, 0, CHORUS_PLANT, 0 };
        const BlockState cap = { CHORUS_FLOWER, 0, 0, CHORUS_FLOWER, 0 };
        const glm::ivec3 base( 10, 11, 10 );

        // A trunk stalk on end stone survives; the flower cap on top of the
        // stalk survives; a stalk on air fails.
        world.set_loaded_block( base + glm::ivec3( 0, -1, 0 ), end_stone );
        check_bool( "survive: trunk on end stone", block_can_survive_at( world, base, stem ) );
        world.set_loaded_block( base, stem );
        check_bool( "survive: flower caps a stalk", block_can_survive_at( world, base + glm::ivec3( 0, 1, 0 ), cap ) );
        check_bool( "survive: stacked stalk", block_can_survive_at( world, base + glm::ivec3( 0, 1, 0 ), stem ) );
        world.set_loaded_block( base + glm::ivec3( 0, -1, 0 ), BLOCK_STATE_AIR );
        check_bool( "survive: stalk on air fails", !block_can_survive_at( world, base, stem ) );
        world.set_loaded_block( base + glm::ivec3( 0, -1, 0 ), end_stone );

        // A flower can't carry a plant: a stalk on a flower fails.
        world.set_loaded_block( base + glm::ivec3( 0, 2, 0 ), cap );
        check_bool( "survive: stalk on a flower fails", !block_can_survive_at( world, base + glm::ivec3( 0, 3, 0 ), stem ) );
        world.set_loaded_block( base + glm::ivec3( 0, 2, 0 ), BLOCK_STATE_AIR );

        // The 2-cell arm: both cells survive through the chain to the
        // grounded trunk; cutting the trunk cell below the arm's far cell
        // leaves the chain intact, cutting the trunk itself drops the arm.
        const glm::ivec3 trunk = base + glm::ivec3( 0, 1, 0 );
        world.set_loaded_block( trunk, stem );
        const glm::ivec3 arm1 = trunk + glm::ivec3( 1, 0, 0 );
        const glm::ivec3 arm2 = trunk + glm::ivec3( 2, 0, 0 );
        check_bool( "survive: first arm cell hangs off the trunk", block_can_survive_at( world, arm1, stem ) );
        world.set_loaded_block( arm1, stem );
        // The far cell reaches the trunk through the written near cell —
        // exactly the 2-cell chain limit.
        check_bool( "survive: second arm cell survives two deep", block_can_survive_at( world, arm2, stem ) );
        world.set_loaded_block( arm2, stem );
        // A third cell out is past the chain limit.
        check_bool( "survive: third arm cell out fails", !block_can_survive_at( world, arm2 + glm::ivec3( 1, 0, 0 ), stem ) );
        // Breaking the trunk cell the arm hangs from drops both arm cells.
        world.set_loaded_block( trunk, BLOCK_STATE_AIR );
        check_bool( "survive: arm dies without its trunk",
                    !block_can_survive_at( world, arm1, stem ) && !block_can_survive_at( world, arm2, stem ) );
        world.set_loaded_block( arm1, BLOCK_STATE_AIR );
        world.set_loaded_block( arm2, BLOCK_STATE_AIR );
    }
    return failures;
}

// Stairs: the MC getStairsShape corner derive, def-space box geometry, the
// world yaw remap, the top-half bit, generated defs, and world-level
// collision/raycast including a walk-up-the-staircase sim. stair_rots[]
// indexes the same direction space as rotation & 3: 0=-z(front), 1=+x
// (right of -z), 2=+z(back), 3=-x(left).
int test_stairs( ) {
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
    auto boxes_in_bounds = [ & ]( const BlockBox *boxes, int n ) {
        for ( int i = 0; i < n; i++ ) {
            for ( int a = 0; a < 3; a++ ) {
                if ( boxes[ i ].offset[ a ] < 0 || boxes[ i ].scale[ a ] <= 0 || boxes[ i ].offset[ a ] + boxes[ i ].scale[ a ] > 16 ) {
                    return false;
                }
            }
        }
        return true;
    };
    const int TOP = BLOCK_ROTATE_STAIRS_TOP;

    // --- stairs_shape_derive (facing 0 = -z: front idx 0, back idx 2, left idx 3, right idx 1)
    {
        int r[ 4 ] = { -1, -1, -1, -1 };
        check_bool( "derive: lone stair is straight", stairs_shape_derive( 0, r ) == STAIRS_STRAIGHT );
        check_bool( "derive: lone top-half stair is straight", stairs_shape_derive( TOP, r ) == STAIRS_STRAIGHT );

        r[ 0 ] = 0;
        check_bool( "derive: same-facing stair in front stays straight", stairs_shape_derive( 0, r ) == STAIRS_STRAIGHT );
        r[ 0 ] = 2;
        check_bool( "derive: back-facing stair in front stays straight", stairs_shape_derive( 0, r ) == STAIRS_STRAIGHT );
        r[ 0 ] = 1;
        check_bool( "derive: front stair facing right -> outer right", stairs_shape_derive( 0, r ) == STAIRS_OUTER_RIGHT );
        check_bool( "derive: bottom-half front stair ignored for top half", stairs_shape_derive( TOP, r ) == STAIRS_STRAIGHT );
        r[ 0 ] = 3;
        check_bool( "derive: front stair facing left -> outer left", stairs_shape_derive( 0, r ) == STAIRS_OUTER_LEFT );
        r[ 0 ] = 1 | TOP;
        check_bool( "derive: different-half front stair ignored", stairs_shape_derive( 0, r ) == STAIRS_STRAIGHT );
        check_bool( "derive: top half merges with top half", stairs_shape_derive( TOP, r ) == STAIRS_OUTER_RIGHT );

        // Third-side suppression: with the front stair facing +x, a stair
        // at -x (dir 3) facing our way keeps us straight.
        r[ 0 ] = 1;
        r[ 3 ] = 0;
        check_bool( "derive: outer corner suppressed by third-side stair", stairs_shape_derive( 0, r ) == STAIRS_STRAIGHT );
        r[ 3 ] = 1;
        check_bool( "derive: perpendicular third side doesn't suppress", stairs_shape_derive( 0, r ) == STAIRS_OUTER_RIGHT );
        r[ 3 ] = -1;
        r[ 0 ] = -1;

        r[ 2 ] = 3;
        check_bool( "derive: back stair facing left -> inner left", stairs_shape_derive( 0, r ) == STAIRS_INNER_LEFT );
        // MC probes the merge-side cell (pos + back stair facing) for a
        // same-facing stair to suppress the corner.
        r[ 3 ] = 0;
        check_bool( "derive: inner left suppressed by -x stair", stairs_shape_derive( 0, r ) == STAIRS_STRAIGHT );
        r[ 3 ] = 1;
        check_bool( "derive: perpendicular -x stair doesn't suppress", stairs_shape_derive( 0, r ) == STAIRS_INNER_LEFT );
        r[ 3 ] = -1;
        r[ 2 ] = 1;
        check_bool( "derive: back stair facing right -> inner right", stairs_shape_derive( 0, r ) == STAIRS_INNER_RIGHT );
        r[ 1 ] = 0;
        check_bool( "derive: inner right suppressed by +x stair", stairs_shape_derive( 0, r ) == STAIRS_STRAIGHT );
        r[ 1 ] = -1;
        r[ 0 ] = 1;
        check_bool( "derive: outer beats inner when both match", stairs_shape_derive( 0, r ) == STAIRS_OUTER_RIGHT );
        r[ 0 ] = -1;
        r[ 2 ] = -1;

        // Facing 1 = +x: front idx 1, back idx 3, left = -z (idx 0), right = +z (idx 2).
        r[ 1 ] = 0;
        check_bool( "derive: +x facing, front stair faces left(-z) -> outer left", stairs_shape_derive( 1, r ) == STAIRS_OUTER_LEFT );
        r[ 1 ] = 2;
        check_bool( "derive: +x facing, front stair faces right(+z) -> outer right", stairs_shape_derive( 1, r ) == STAIRS_OUTER_RIGHT );
        r[ 1 ] = -1;
        r[ 3 ] = 0;
        check_bool( "derive: +x facing, back stair faces left -> inner left", stairs_shape_derive( 1, r ) == STAIRS_INNER_LEFT );
    }

    // --- stairs_boxes (def space: facing -z, full-height step at z 0..8) -----
    {
        BlockBox boxes[ STAIRS_MAX_BOXES ];
        check_bool( "boxes: straight bottom = slab + step",
                    stairs_boxes( STAIRS_STRAIGHT, false, boxes ) == 2 &&                       //
                        boxes[ 0 ].scale[ 1 ] == 8 && boxes[ 0 ].offset[ 1 ] == 0 &&            //
                        boxes[ 1 ].scale[ 0 ] == 16 && boxes[ 1 ].scale[ 2 ] == 8 &&            //
                        boxes[ 1 ].offset[ 1 ] == 8 && boxes[ 1 ].offset[ 2 ] == 0 );
        check_bool( "boxes: straight top flips the halves",
                    stairs_boxes( STAIRS_STRAIGHT, true, boxes ) == 2 &&                        //
                        boxes[ 0 ].offset[ 1 ] == 8 && boxes[ 1 ].offset[ 1 ] == 0 );
        check_bool( "boxes: step skips the coplanar slab face",
                    boxes[ 1 ].skip_faces == ( 1u << FACE_TOP ) );
        check_bool( "boxes: bottom step skips FACE_BOTTOM",
                    stairs_boxes( STAIRS_STRAIGHT, false, boxes ) == 2 && boxes[ 1 ].skip_faces == ( 1u << FACE_BOTTOM ) );
        check_bool( "boxes: outer left = slab + corner octet at (-x,-z)",
                    stairs_boxes( STAIRS_OUTER_LEFT, false, boxes ) == 2 &&                     //
                        boxes[ 1 ].scale[ 0 ] == 8 && boxes[ 1 ].scale[ 2 ] == 8 &&             //
                        boxes[ 1 ].offset[ 0 ] == 0 && boxes[ 1 ].offset[ 2 ] == 0 );
        check_bool( "boxes: outer right octet at (+x,-z)",
                    stairs_boxes( STAIRS_OUTER_RIGHT, false, boxes ) == 2 && boxes[ 1 ].offset[ 0 ] == 8 && boxes[ 1 ].offset[ 2 ] == 0 );
        check_bool( "boxes: inner left = slab + strip + octet at (-x,+z)",
                    stairs_boxes( STAIRS_INNER_LEFT, false, boxes ) == 3 &&                     //
                        boxes[ 1 ].scale[ 0 ] == 16 &&                                          //
                        boxes[ 2 ].scale[ 0 ] == 8 && boxes[ 2 ].offset[ 0 ] == 0 && boxes[ 2 ].offset[ 2 ] == 8 );
        check_bool( "boxes: inner right octet at (+x,+z)",
                    stairs_boxes( STAIRS_INNER_RIGHT, false, boxes ) == 3 && boxes[ 2 ].offset[ 0 ] == 8 && boxes[ 2 ].offset[ 2 ] == 8 );
        check_bool( "boxes: inner octet skips the -z seam",
                    ( boxes[ 2 ].skip_faces & ( 1u << FACE_BACK ) ) != 0 && ( boxes[ 2 ].skip_faces & ( 1u << FACE_BOTTOM ) ) != 0 );
        bool all_bounds = true;
        for ( int s = STAIRS_STRAIGHT; s <= STAIRS_OUTER_RIGHT; s++ ) {
            all_bounds &= boxes_in_bounds( boxes, stairs_boxes( static_cast<StairShape>( s ), false, boxes ) );
            all_bounds &= boxes_in_bounds( boxes, stairs_boxes( static_cast<StairShape>( s ), true, boxes ) );
        }
        check_bool( "boxes: every shape x half stays in bounds", all_bounds );
    }

    // --- stairs_collision_boxes: def-space boxes yawed to world --------------
    {
        BlockBox boxes[ STAIRS_MAX_BOXES ];
        int r[ 4 ] = { -1, -1, -1, -1 };
        check_bool( "collide: rot 0 step at -z",
                    stairs_collision_boxes( 0, r, boxes ) == 2 &&                               //
                        boxes[ 1 ].offset[ 2 ] == 0 && boxes[ 1 ].scale[ 2 ] == 8 );
        check_bool( "collide: rot 1 step at +x",
                    stairs_collision_boxes( 1, r, boxes ) == 2 &&                               //
                        boxes[ 1 ].offset[ 0 ] == 8 && boxes[ 1 ].scale[ 0 ] == 8 && boxes[ 1 ].scale[ 2 ] == 16 );
        check_bool( "collide: rot 2 step at +z",
                    stairs_collision_boxes( 2, r, boxes ) == 2 &&                               //
                        boxes[ 1 ].offset[ 2 ] == 8 && boxes[ 1 ].scale[ 2 ] == 8 );
        check_bool( "collide: rot 3 step at -x",
                    stairs_collision_boxes( 3, r, boxes ) == 2 &&                               //
                        boxes[ 1 ].offset[ 0 ] == 0 && boxes[ 1 ].scale[ 0 ] == 8 && boxes[ 1 ].scale[ 2 ] == 16 );
        check_bool( "collide: top-half slab on top",
                    stairs_collision_boxes( TOP, r, boxes ) == 2 && boxes[ 0 ].offset[ 1 ] == 8 );
        // Same neighbor merge the mesher sees: front stair facing +x gives
        // the outer-right octet in world space.
        r[ 0 ] = 1;
        check_bool( "collide: corner merge shrinks the step",
                    stairs_collision_boxes( 0, r, boxes ) == 2 &&                               //
                        boxes[ 1 ].offset[ 0 ] == 8 && boxes[ 1 ].scale[ 0 ] == 8 && boxes[ 1 ].scale[ 2 ] == 8 );
    }

    // --- generated definitions ------------------------------------------------
    const Block *oak_stairs = block_definition_get_definition( OAK_STAIRS );
    check_bool( "def: OAK_STAIRS is_stairs + rotates",
                oak_stairs->is_stairs && oak_stairs->rotate_on_placement &&                    //
                    oak_stairs->non_full_size && oak_stairs->collides_with_player &&           //
                    !oak_stairs->is_solid && oak_stairs->is_seethrough );
    check_bool( "def: stair yaw masks the top-half bit",
                block_yaw( oak_stairs, 0 | TOP ) == 0 && block_yaw( oak_stairs, 3 | TOP ) == 3 );
    check_bool( "def: plain side faces (no mask tile)",
                strstr( texture_name( oak_stairs->textures[ FACE_LEFT ] ), "__stairs" ) == nullptr );
    check_bool( "def: isometric stair icon", oak_stairs->icon_is_isometric );

    // Icon shape: slab + step yawed 270 so the tread faces +z (iso FRONT).
    BlockBox icon_boxes[ STAIRS_MAX_BOXES ];
    const int n_icon = stairs_icon_boxes( icon_boxes );
    check_bool( "icon: slab + step", n_icon == 2 );
    check_bool( "icon: slab is the bottom half", icon_boxes[ 0 ].scale[ 1 ] == 8 && icon_boxes[ 0 ].offset[ 1 ] == 0 );
    check_bool( "icon: step atop the far -x half",
                icon_boxes[ 1 ].scale[ 1 ] == 8 && icon_boxes[ 1 ].offset[ 1 ] == 8 && //
                    icon_boxes[ 1 ].scale[ 0 ] == 8 && icon_boxes[ 1 ].offset[ 0 ] == 0 );
    check_bool( "icon: two icon boxes", block_icon_box_count( oak_stairs ) == 2 );
    check_bool( "icon: stone is one", item_icon_box_count( STONE ) == 1 );

    check_bool( "showcase: stair run along z", MapGen::block_world_id( -2, 1, -14 ) == OAK_STAIRS );
    check_bool( "showcase: mixed row", MapGen::block_world_id( 6, 1, -14 ) == STONE_STAIRS );

    // --- world-level collision + raycast --------------------------------------
    {
        RepGameState &gs2 = *new RepGameState( );
        gs2.tick_number = 0;
        gs2.camera.pos = glm::dvec3( 0, 0, 0 );
        test_setup_world( gs2.world );
        World &world = gs2.world;
        const BlockState stone = { STONE, 0, 0, STONE, 0 };
        for ( int x = 18; x <= 23; x++ ) {
            for ( int z = 17; z <= 24; z++ ) {
                world.set_loaded_block( glm::ivec3( x, 10, z ), stone );
            }
        }
        const BlockState stair = { OAK_STAIRS, 0, 0, OAK_STAIRS, 0 };
        world.set_loaded_block( glm::ivec3( 20, 11, 20 ), stair );

        // rot 0 faces -z: step at z 20..20.5 (top y=12), slab top at y=11.5.
        // Probes sit on the front half, >half-width (0.3) clear of the step.
        const double eye_y = 11.0 + PLAYER_EYE_HEIGHT;
        check_bool( "world: feet on front slab collide at +0.4",
                    Collision::collides_at( world, glm::dvec3( 20.5, eye_y + 0.4, 20.95 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
        check_bool( "world: open air above front slab at +0.6",
                    !Collision::collides_at( world, glm::dvec3( 20.5, eye_y + 0.6, 20.95 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
        check_bool( "world: step top collides at +0.9",
                    Collision::collides_at( world, glm::dvec3( 20.5, eye_y + 0.9, 20.25 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
        check_bool( "world: clear above the step at +1.1",
                    !Collision::collides_at( world, glm::dvec3( 20.5, eye_y + 1.1, 20.25 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );

        // Top-half stair: the upper slab collides where the bottom stair
        // leaves air (feet +0.6), and the void under its step is open space.
        world.set_loaded_block( glm::ivec3( 22, 11, 20 ), { OAK_STAIRS, 0 | TOP, 0, OAK_STAIRS, 0 } );
        check_bool( "world: top stair's upper slab collides at +0.6",
                    Collision::collides_at( world, glm::dvec3( 22.5, eye_y + 0.6, 20.75 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
        check_bool( "world: top stair is clear above at +1.1",
                    !Collision::collides_at( world, glm::dvec3( 22.5, eye_y + 1.1, 20.75 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );

        // Neighbor merge in collision: a front stair facing +x shrinks our
        // step to the +x octet; a same-facing stair at -x un-shrinks it.
        world.set_loaded_block( glm::ivec3( 20, 11, 19 ), { OAK_STAIRS, 1, 0, OAK_STAIRS, 0 } );
        check_bool( "world: outer corner leaves -x open at step height",
                    !Collision::collides_at( world, glm::dvec3( 20.15, eye_y + 0.9, 20.25 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
        check_bool( "world: outer corner still steps at +x",
                    Collision::collides_at( world, glm::dvec3( 20.75, eye_y + 0.9, 20.25 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
        world.set_loaded_block( glm::ivec3( 19, 11, 20 ), { OAK_STAIRS, 0, 0, OAK_STAIRS, 0 } );
        check_bool( "world: third-side stair restores the straight step",
                    Collision::collides_at( world, glm::dvec3( 20.15, eye_y + 0.9, 20.25 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
        world.set_loaded_block( glm::ivec3( 19, 11, 20 ), BLOCK_STATE_AIR );
        world.set_loaded_block( glm::ivec3( 20, 11, 19 ), BLOCK_STATE_AIR );

        // Walking up a staircase: stair run ascending -z (+0.5 per cell
        // step) via the same STEP_HEIGHT step-up path slabs use.
        world.set_loaded_block( glm::ivec3( 20, 12, 19 ), { OAK_STAIRS, 0, 0, OAK_STAIRS, 0 } );
        glm::dvec3 pos( 20.5, eye_y + 0.5, 20.9 );
        int standing = 0;
        for ( int i = 0; i < 40 && pos.z > 19.2; i++ ) {
            glm::dvec3 vec( 0.0, -0.05, -0.05 );
            Collision::check_move( world, vec, pos, &standing, PLAYER_HEIGHT, PLAYER_EYE_HEIGHT, false );
            pos += vec;
        }
        const double feet = pos.y - PLAYER_EYE_HEIGHT;
        check_bool( "world: walked up the staircase to +13", pos.z < 19.6 && fabs( feet - 13.0 ) < 0.05 );
        world.set_loaded_block( glm::ivec3( 20, 12, 19 ), BLOCK_STATE_AIR );

        // Raycast: the upper-front void misses, the step and slab hit with
        // correct faces, and the hit t gives the in-cell y fraction.
        glm::ivec3 out( -1, -1, -1 );
        int which_face = -1;
        double hit_t = -1.0;
        check_bool( "ray: upper-front void misses",
                    !RayTraversal::find_block_from_to( world, glm::dvec3( 20.5, 11.75, 22.0 ), glm::dvec3( 20.5, 11.75, 20.75 ), out, &which_face ) );
        check_bool( "ray: step's +z face hits the stair",
                    RayTraversal::find_block_from_to( world, glm::dvec3( 20.5, 11.75, 22.0 ), glm::dvec3( 20.5, 11.75, 18.5 ), out, &which_face, 0, &hit_t ) &&
                        out == glm::ivec3( 20, 11, 20 ) && which_face == FACE_BACK );
        // Crossing the void horizontally, the ray ignores the stair's cell
        // and hits the top-half stair's upper slab on the far side.
        check_bool( "ray: through the void hits the top stair behind",
                    RayTraversal::find_block_from_to( world, glm::dvec3( 18.5, 11.75, 20.75 ), glm::dvec3( 22.5, 11.75, 20.75 ), out, &which_face ) &&
                        out == glm::ivec3( 22, 11, 20 ) && which_face == FACE_LEFT );
        hit_t = -1.0;
        check_bool( "ray: slab top hit reports t at +0.5",
                    RayTraversal::find_block_from_to( world, glm::dvec3( 20.5, 12.5, 20.75 ), glm::dvec3( 20.5, 10.5, 20.75 ), out, &which_face, 0, &hit_t ) &&
                        out == glm::ivec3( 20, 11, 20 ) && which_face == FACE_TOP && fabs( hit_t - 1.0 ) < 0.01 );
    }
    return failures;
}

// Buttons and pressure plates: their item icons are real isometric boxes —
// buttons a small centered 6x4x4 box (button_icon_boxes), plates their own
// thin def slab — while carpets and trapdoors keep flat icons through the
// shapes.json template override.
int test_buttons( ) {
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

    const Block *stone_button = block_definition_get_definition( STONE_BUTTON );
    const Block *wooden_button = block_definition_get_definition( WOODEN_BUTTON );
    check_bool( "def: buttons are buttons + isometric icons",
                stone_button->is_button && wooden_button->is_button &&       //
                    stone_button->icon_is_isometric && wooden_button->icon_is_isometric );

    // Icon shape: one centered 6x4x4 box (MC's button_inventory model), so
    // the held/dropped button reads as a button, not the flat mount plate.
    BlockBox boxes[ ICON_MAX_BOXES ];
    check_bool( "icon: button is one centered box",
                block_icon_boxes( stone_button, boxes ) == 1 &&            //
                    boxes[ 0 ].scale[ 0 ] == 6 && boxes[ 0 ].scale[ 1 ] == 4 && boxes[ 0 ].scale[ 2 ] == 4 && //
                    boxes[ 0 ].offset[ 0 ] == 5 && boxes[ 0 ].offset[ 1 ] == 6 && boxes[ 0 ].offset[ 2 ] == 6 && //
                    boxes[ 0 ].skip_faces == 0 );
    check_bool( "icon: box counts", block_icon_box_count( stone_button ) == 1 && block_icon_box_count( wooden_button ) == 1 );

    // Pressure plates are isometric straight off their own 14x2x14 def
    // slab — no icon box override.
    const Block *stone_plate = block_definition_get_definition( STONE_PRESSURE_PLATE );
    const Block *spruce_plate = block_definition_get_definition( SPRUCE_PRESSURE_PLATE );
    check_bool( "def: plates are plates + isometric icons",
                stone_plate->is_pressure_plate && spruce_plate->is_pressure_plate && //
                    stone_plate->icon_is_isometric && spruce_plate->icon_is_isometric );
    check_bool( "icon: plates draw their own def box",
                block_icon_boxes( stone_plate, boxes ) == 0 && block_icon_boxes( spruce_plate, boxes ) == 0 && //
                    block_icon_box_count( stone_plate ) == 1 );
    check_bool( "icon: plate def box is the thin slab",
                stone_plate->scale.x == 14 && stone_plate->scale.y == 2 && stone_plate->scale.z == 14 );

    // Carpets and trapdoors template off SPRUCE_PRESSURE_PLATE but keep
    // flat icons via the shapes.json override.
    check_bool( "icon: carpet + trapdoor stay flat",
                !block_definition_get_definition( WHITE_CARPET )->icon_is_isometric && //
                    !block_definition_get_definition( ACACIA_TRAPDOOR )->icon_is_isometric );

    // Floor/ceiling mounts reuse the lever 4-7 mount space: floor z/x at
    // 4/6, ceiling z/x at 5/7. The packed rotation field is only 3 bits, so
    // these values must stay inside it.
    check_bool( "mount: vertical button rotations fit the packed field", BUTTON_ROT_CEILING_X <= 7 );
    check_bool( "mount: vertical buttons mask to yaw 0",
                block_yaw( stone_button, BUTTON_ROT_FLOOR ) == 0 && block_yaw( stone_button, BUTTON_ROT_CEILING_X ) == 0 &&
                    block_yaw( stone_button, 2 ) == 2 );

    // Vertical geometry: the wall plate's height becomes the short horizontal
    // axis, its depth becomes vertical thickness, and pressing keeps the pixel
    // touching the mount.
    short bscale[ 3 ], boffset[ 3 ];
    button_vertical_shape( stone_button, BUTTON_ROT_FLOOR, false, bscale, boffset );
    check_bool( "shape: z-long floor plate sits on y=0",
                bscale[ 0 ] == 4 && bscale[ 1 ] == 2 && bscale[ 2 ] == 6 && //
                    boffset[ 0 ] == 6 && boffset[ 1 ] == 0 && boffset[ 2 ] == 5 );
    button_vertical_shape( stone_button, BUTTON_ROT_FLOOR_X, false, bscale, boffset );
    check_bool( "shape: x-long floor plate swaps horizontal axes",
                bscale[ 0 ] == 6 && bscale[ 1 ] == 2 && bscale[ 2 ] == 4 && //
                    boffset[ 0 ] == 5 && boffset[ 1 ] == 0 && boffset[ 2 ] == 6 );
    button_vertical_shape( stone_button, BUTTON_ROT_CEILING, true, bscale, boffset );
    check_bool( "shape: pressed ceiling plate stays against the mount",
                bscale[ 1 ] == 1 && boffset[ 1 ] == 15 );
    button_vertical_shape( stone_button, BUTTON_ROT_FLOOR, true, bscale, boffset );
    check_bool( "shape: pressed floor plate stays against the mount",
                bscale[ 1 ] == 1 && boffset[ 1 ] == 0 );

    // Placement: top/bottom clicks choose vertical mounts. A player looking
    // along z gets the plate's long axis on x (left-right in view); looking
    // along x turns it 90 degrees.
    check_bool( "placement: floor click looking along z uses x-long plate",
                block_placement_rotation( stone_button, 0, 0, glm::ivec3( 0, 1, 0 ), FACE_TOP, 0.5 ) == BUTTON_ROT_FLOOR_X );
    check_bool( "placement: floor click looking along x uses z-long plate",
                block_placement_rotation( stone_button, 90, 0, glm::ivec3( 0, 1, 0 ), FACE_TOP, 0.5 ) == BUTTON_ROT_FLOOR );
    check_bool( "placement: ceiling click uses a ceiling mount",
                block_placement_rotation( stone_button, 0, 0, glm::ivec3( 0, -1, 0 ), FACE_BOTTOM, 0.5 ) == BUTTON_ROT_CEILING_X );

    // World support and picking: vertical buttons require the block below or
    // above, and rays hit only the horizontal plate inside their cell.
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 0, 0, 0 );
        test_setup_world( gs.world );
        World &world = gs.world;
        const BlockState stone = { STONE, 0, 0, STONE, 0 };
        const glm::ivec3 pos( 30, 11, 30 );
        const BlockState floor_button = { STONE_BUTTON, BUTTON_ROT_FLOOR, 0, STONE_BUTTON, 0 };
        const BlockState ceiling_button = { STONE_BUTTON, BUTTON_ROT_CEILING, 0, STONE_BUTTON, 0 };

        world.set_loaded_block( pos + glm::ivec3( 0, -1, 0 ), stone );
        check_bool( "survive: floor button on a block", block_can_survive_at( world, pos, floor_button ) );
        world.set_loaded_block( pos + glm::ivec3( 0, -1, 0 ), BLOCK_STATE_AIR );
        world.set_loaded_block( pos + glm::ivec3( 0, 0, -1 ), stone );
        check_bool( "survive: floor button ignores a side wall", !block_can_survive_at( world, pos, floor_button ) );
        world.set_loaded_block( pos + glm::ivec3( 0, 0, -1 ), BLOCK_STATE_AIR );

        world.set_loaded_block( pos + glm::ivec3( 0, 1, 0 ), stone );
        check_bool( "survive: ceiling button on a block above", block_can_survive_at( world, pos, ceiling_button ) );
        world.set_loaded_block( pos + glm::ivec3( 0, 1, 0 ), BLOCK_STATE_AIR );
        check_bool( "survive: ceiling button needs the ceiling", !block_can_survive_at( world, pos, ceiling_button ) );

        world.set_loaded_block( pos + glm::ivec3( 0, -1, 0 ), stone );
        world.set_loaded_block( pos, floor_button );
        glm::ivec3 out( -1, -1, -1 );
        int which_face = -1;
        check_bool( "ray: descending on the plate selects the button",
                    RayTraversal::find_block_from_to( world, glm::dvec3( 30.45, 12.0, 30.45 ), glm::dvec3( 30.45, 11.0, 30.45 ), out, &which_face ) &&
                        out == pos );
        out = glm::ivec3( -1, -1, -1 );
        check_bool( "ray: through the empty corner hits the floor",
                    RayTraversal::find_block_from_to( world, glm::dvec3( 30.05, 12.0, 30.05 ), glm::dvec3( 30.05, 10.5, 30.05 ), out, &which_face ) &&
                        out == pos + glm::ivec3( 0, -1, 0 ) );
        world.set_loaded_block( pos, BLOCK_STATE_AIR );
        world.set_loaded_block( pos + glm::ivec3( 0, -1, 0 ), BLOCK_STATE_AIR );
    }
    return failures;
}

// Levers: the is_lever def flag, the mount-encoded rotation (0-3 wall yaw
// on the needs.front convention, LEVER_ROT_* floor/ceiling variants), the
// two-box lever_boxes model with the powered stick throw, the isometric
// icon pair with the spruce stick faces, and the mount support rules in
// block_can_survive_at.
int test_levers( ) {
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

    const Block *lever = block_definition_get_definition( LEVER );
    check_bool( "def: lever is a lever + isometric icon",
                lever->is_lever && lever->icon_is_isometric && lever->rotate_on_placement && //
                    lever->connects_to_redstone_dust && !lever->collides_with_player && lever->non_full_size );
    check_bool( "def: wall mounts ride the front-face support rule",
                lever->needs_place_on_any_solid[ FACE_FRONT ] && !lever->needs_place_on_any_solid[ FACE_TOP ] &&
                    !lever->needs_place_on_any_solid[ FACE_BOTTOM ] );

    // --- lever_boxes: box 0 is the base, box 1 the stick; powered throws ---
    BlockBox boxes[ LEVER_MAX_BOXES ];
    check_bool( "model: wall mount is the canonical -z plate",
                lever_boxes( 0, false, boxes ) == LEVER_MAX_BOXES &&                       //
                    boxes[ 0 ].offset[ 2 ] == 0 && boxes[ 0 ].scale[ 2 ] == 3 &&          //
                    boxes[ 0 ].skip_faces == 0 );
    lever_boxes( 0, false, boxes );
    check_bool( "model: unpowered wall stick rides low",
                boxes[ 1 ].offset[ 1 ] == 5 && boxes[ 1 ].scale[ 2 ] == 8 && //
                    ( boxes[ 1 ].skip_faces & ( 1u << FACE_BACK ) ) != 0 );
    lever_boxes( 0, true, boxes );
    check_bool( "model: powered wall stick rides high", boxes[ 1 ].offset[ 1 ] == 9 );
    lever_boxes( LEVER_ROT_FLOOR, false, boxes );
    check_bool( "model: floor base sits at y=0", boxes[ 0 ].offset[ 1 ] == 0 && boxes[ 0 ].scale[ 1 ] == 3 &&
                                                     boxes[ 0 ].skip_faces == 0 &&
                                                     ( boxes[ 1 ].skip_faces & ( 1u << FACE_BOTTOM ) ) != 0 );
    check_bool( "model: unpowered floor stick sits back", boxes[ 1 ].offset[ 2 ] == 5 && boxes[ 1 ].offset[ 0 ] == 7 );
    lever_boxes( LEVER_ROT_FLOOR, true, boxes );
    check_bool( "model: powered floor stick throws along z", boxes[ 1 ].offset[ 2 ] == 9 );
    lever_boxes( LEVER_ROT_FLOOR_X, true, boxes );
    check_bool( "model: x-axis floor throws along x", boxes[ 1 ].offset[ 0 ] == 9 && boxes[ 0 ].scale[ 0 ] == 10 );
    lever_boxes( LEVER_ROT_CEILING, false, boxes );
    check_bool( "model: ceiling base hangs from the cell top",
                boxes[ 0 ].offset[ 1 ] == 13 && boxes[ 1 ].offset[ 1 ] == 4 && //
                    boxes[ 0 ].skip_faces == 0 && ( boxes[ 1 ].skip_faces & ( 1u << FACE_TOP ) ) != 0 );

    // Pick boxes: wall mounts yaw the def model to world space — rot 2
    // lands the -z plate on the +z wall.
    lever_pick_boxes( 2, false, boxes );
    check_bool( "pick: rot-2 wall plate hugs the +z edge", boxes[ 0 ].offset[ 2 ] == 13 && boxes[ 0 ].scale[ 2 ] == 3 );
    lever_pick_boxes( LEVER_ROT_FLOOR, false, boxes );
    check_bool( "pick: floor boxes are world-baked already", boxes[ 0 ].offset[ 1 ] == 0 );

    // Icon: the floor-model pair, stick on spruce faces.
    check_bool( "icon: floor-model pair", block_icon_boxes( lever, boxes ) == 2 && block_icon_box_count( lever ) == 2 );
    unsigned short icon_face[ NUM_FACES_IN_CUBE ];
    for ( int f = 0; f < NUM_FACES_IN_CUBE; f++ ) {
        icon_face[ f ] = lever->textures[ f ];
    }
    block_icon_box_faces( lever, 0, icon_face );
    check_bool( "icon: base box keeps def faces", icon_face[ FACE_TOP ] == lever->textures[ FACE_TOP ] );
    block_icon_box_faces( lever, 1, icon_face );
    check_bool( "icon: stick box faces spruce",
                icon_face[ FACE_TOP ] == TEX_PLANKS_SPRUCE && icon_face[ FACE_RIGHT ] == TEX_PLANKS_SPRUCE );

    // --- world: mount support rules + pick ------------------------------
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 0, 0, 0 );
        test_setup_world( gs.world );
        World &world = gs.world;
        const BlockState stone = { STONE, 0, 0, STONE, 0 };
        const glm::ivec3 pos( 10, 11, 10 );

        // Floor mount (rot 4): the cell below must be solid; a side wall
        // doesn't substitute.
        const BlockState floor_lever = { LEVER, LEVER_ROT_FLOOR, 0, LEVER, 0 };
        world.set_loaded_block( pos + glm::ivec3( 0, -1, 0 ), stone );
        check_bool( "survive: floor lever on a block", block_can_survive_at( world, pos, floor_lever ) );
        world.set_loaded_block( pos + glm::ivec3( 0, -1, 0 ), BLOCK_STATE_AIR );
        world.set_loaded_block( pos + glm::ivec3( 0, 0, -1 ), stone );
        check_bool( "survive: floor lever ignores a side wall", !block_can_survive_at( world, pos, floor_lever ) );

        // Wall mount (rot 0): the -z cell must be solid; a floor doesn't
        // substitute.
        const BlockState wall_lever = { LEVER, 0, 0, LEVER, 0 };
        check_bool( "survive: rot-0 wall lever on its -z support", block_can_survive_at( world, pos, wall_lever ) );
        world.set_loaded_block( pos + glm::ivec3( 0, 0, -1 ), BLOCK_STATE_AIR );
        world.set_loaded_block( pos + glm::ivec3( 0, -1, 0 ), stone );
        check_bool( "survive: wall lever ignores the floor", !block_can_survive_at( world, pos, wall_lever ) );
        world.set_loaded_block( pos + glm::ivec3( 0, -1, 0 ), BLOCK_STATE_AIR );

        // Ceiling mount (rot 5): the cell above must be solid.
        const BlockState ceiling_lever = { LEVER, LEVER_ROT_CEILING, 0, LEVER, 0 };
        world.set_loaded_block( pos + glm::ivec3( 0, 1, 0 ), stone );
        check_bool( "survive: ceiling lever on a block above", block_can_survive_at( world, pos, ceiling_lever ) );
        world.set_loaded_block( pos + glm::ivec3( 0, 1, 0 ), BLOCK_STATE_AIR );
        check_bool( "survive: ceiling lever needs the ceiling", !block_can_survive_at( world, pos, ceiling_lever ) );

        // Raycast: a ray down onto the stick selects the lever; a ray
        // through the empty corner reaches the block below.
        world.set_loaded_block( pos + glm::ivec3( 0, -1, 0 ), stone );
        world.set_loaded_block( pos, floor_lever );
        glm::ivec3 out( -1, -1, -1 );
        int which_face = -1;
        check_bool( "ray: descending on the stick selects the lever",
                    RayTraversal::find_block_from_to( world, glm::dvec3( 10.45, 12.0, 10.4 ), glm::dvec3( 10.45, 11.0, 10.4 ), out, &which_face ) &&
                        out == pos );
        out = glm::ivec3( -1, -1, -1 );
        check_bool( "ray: through the empty corner hits the floor",
                    RayTraversal::find_block_from_to( world, glm::dvec3( 10.05, 12.0, 10.05 ), glm::dvec3( 10.05, 10.5, 10.05 ), out, &which_face ) &&
                        out == pos + glm::ivec3( 0, -1, 0 ) );
        world.set_loaded_block( pos, BLOCK_STATE_AIR );
        world.set_loaded_block( pos + glm::ivec3( 0, -1, 0 ), BLOCK_STATE_AIR );
    }
    return failures;
}

// Half slabs: the derived is_slab flag, rotation bit 2 as the top-half
// marker (BLOCK_ROTATE_SLAB_TOP — shared with stairs/gates/doors), the
// mirrored collision/raycast box, the block_adjust geometry flip, and the
// mesh coverage flip. The placement rule itself (bottom face or upper side
// hit => top half) is the same branch stairs ride in getPlacedRotation.
int test_slabs( ) {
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
    const int TOP = BLOCK_ROTATE_SLAB_TOP;

    // --- generated definitions ---------------------------------------------
    const Block *oak_slab = block_definition_get_definition( OAK_SLAB );
    check_bool( "def: OAK_SLAB is_slab + bottom half box",
                oak_slab->is_slab && oak_slab->non_full_size && oak_slab->collides_with_player && //
                    oak_slab->scale.x == 16 && oak_slab->scale.y == 8 && oak_slab->scale.z == 16 && //
                    oak_slab->offset.x == 0 && oak_slab->offset.y == 0 && oak_slab->offset.z == 0 );
    check_bool( "def: doubles and lookalikes aren't slabs",
                !block_definition_get_definition( DOUBLE_STONE_SLAB )->is_slab && // full cube double
                    !block_definition_get_definition( STONE_SLAB2 )->is_slab &&   // SLAB-named full cube
                    !block_definition_get_definition( BEETROOT_2 )->is_slab &&    // slab box, no collision
                    !block_definition_get_definition( STONE )->is_slab );
    check_bool( "def: slab yaw masks the top-half bit", block_yaw( oak_slab, TOP ) == 0 && block_yaw( oak_slab, 0 ) == 0 );

    // --- block_adjust_coord_based_on_state ----------------------------------
    {
        BlockState top_state = { OAK_SLAB, TOP, 0, OAK_SLAB, 0 };
        BlockCoords coords = {};
        coords.scale_y = oak_slab->scale.y;
        coords.offset_y = oak_slab->offset.y;
        block_adjust_coord_based_on_state( oak_slab, &top_state, &coords );
        check_bool( "adjust: top slab box mirrors to y 8..16", coords.offset_y == 8 && coords.scale_y == 8 );
        BlockState bottom_state = { OAK_SLAB, 0, 0, OAK_SLAB, 0 };
        coords.offset_y = oak_slab->offset.y;
        block_adjust_coord_based_on_state( oak_slab, &bottom_state, &coords );
        check_bool( "adjust: bottom slab stays at y 0..8", coords.offset_y == 0 && coords.scale_y == 8 );
    }

    // --- mesh coverage: the mirrored box flips the y coverage lookups --------
    // A top slab covers its cell top like a bottom slab covers its bottom —
    // so the neighbor above's underside culls, and the slab's own top face
    // draws on the boundary instead of mid-cell.
    const GPUBlockDef *defs = mesh_def_table( );
    check_bool( "mesh: bottom slab covers its bottom, top open",
                !mesh_face_seethrough( defs[ OAK_SLAB ], 0, 0, FACE_BOTTOM ) && //
                    mesh_face_seethrough( defs[ OAK_SLAB ], 0, 0, FACE_TOP ) != 0 );
    check_bool( "mesh: top slab covers its top, bottom open",
                !mesh_face_seethrough( defs[ OAK_SLAB ], 0, TOP, FACE_TOP ) && //
                    mesh_face_seethrough( defs[ OAK_SLAB ], 0, TOP, FACE_BOTTOM ) != 0 );
    check_bool( "mesh: slab sides stay half-open on both halves",
                mesh_face_seethrough( defs[ OAK_SLAB ], 0, TOP, FACE_RIGHT ) != 0 && //
                    mesh_face_seethrough( defs[ OAK_SLAB ], 0, 0, FACE_RIGHT ) != 0 && //
                    mesh_slab_face( defs[ OAK_SLAB ], TOP, FACE_RIGHT ) == FACE_RIGHT );
    check_bool( "mesh: coverage face is identity for non-slabs",
                mesh_slab_face( defs[ STONE ], TOP, FACE_TOP ) == FACE_TOP && //
                    mesh_slab_face( defs[ OAK_SLAB ], 0, FACE_TOP ) == FACE_TOP );

    // --- piston head coverage -------------------------------------------------
    // A head plate only ever covers its head-end boundary — every other
    // side stays open (the arm doesn't cover a face), so a solid neighbor
    // beside a vertical head must still draw its face instead of culling
    // into a see-through hole.
    check_bool( "mesh: piston head covers only the head-end face",
                !mesh_face_seethrough( defs[ PISTON_ARM_COLLISION ], 0, 0, FACE_FRONT ) && //
                    mesh_face_seethrough( defs[ PISTON_ARM_COLLISION ], 0, 0, FACE_BACK ) != 0 && //
                    mesh_face_seethrough( defs[ PISTON_ARM_COLLISION ], 0, 0, FACE_TOP ) != 0 && //
                    mesh_face_seethrough( defs[ PISTON_ARM_COLLISION ], 0, 0, FACE_RIGHT ) != 0 );
    check_bool( "mesh: up/down piston heads cover only the plate plane",
                !mesh_face_seethrough( defs[ PISTON_ARM_COLLISION ], 0, PISTON_ROTATE_UP, FACE_TOP ) &&   //
                    mesh_face_seethrough( defs[ PISTON_ARM_COLLISION ], 0, PISTON_ROTATE_UP, FACE_BOTTOM ) != 0 && //
                    mesh_face_seethrough( defs[ PISTON_ARM_COLLISION ], 0, PISTON_ROTATE_UP, FACE_FRONT ) != 0 && //
                    !mesh_face_seethrough( defs[ PISTON_ARM_COLLISION ], 0, PISTON_ROTATE_DOWN, FACE_BOTTOM ) && //
                    mesh_face_seethrough( defs[ PISTON_ARM_COLLISION ], 0, PISTON_ROTATE_DOWN, FACE_TOP ) != 0 && //
                    mesh_face_seethrough( defs[ PISTON_ARM_COLLISION ], 0, PISTON_ROTATE_DOWN, FACE_BACK ) != 0 );

    // --- world-level collision + raycast -------------------------------------
    {
        RepGameState &gs2 = *new RepGameState( );
        gs2.tick_number = 0;
        gs2.camera.pos = glm::dvec3( 0, 0, 0 );
        test_setup_world( gs2.world );
        World &world = gs2.world;
        const BlockState stone = { STONE, 0, 0, STONE, 0 };
        for ( int x = 19; x <= 23; x++ ) {
            for ( int z = 19; z <= 22; z++ ) {
                world.set_loaded_block( glm::ivec3( x, 10, z ), stone );
            }
        }
        const double eye_y = 11.0 + PLAYER_EYE_HEIGHT;
        const BlockState bottom_slab = { OAK_SLAB, 0, 0, OAK_SLAB, 0 };
        const BlockState top_slab = { OAK_SLAB, TOP, 0, OAK_SLAB, 0 };
        world.set_loaded_block( glm::ivec3( 20, 11, 20 ), bottom_slab );
        world.set_loaded_block( glm::ivec3( 22, 11, 20 ), top_slab );
        world.set_loaded_block( glm::ivec3( 23, 11, 20 ), stone );
        // Air under the top slab's column so the up-ray can reach its
        // underside without crossing the floor's top face.
        world.set_loaded_block( glm::ivec3( 22, 10, 20 ), BLOCK_STATE_AIR );

        // The single collision box mirrors into the upper half.
        check_bool( "world: bottom slab collides at +0.4",
                    Collision::collides_at( world, glm::dvec3( 20.5, eye_y + 0.4, 20.75 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
        check_bool( "world: bottom slab open at +0.6",
                    !Collision::collides_at( world, glm::dvec3( 20.5, eye_y + 0.6, 20.75 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
        check_bool( "world: top slab collides at +0.6",
                    Collision::collides_at( world, glm::dvec3( 22.5, eye_y + 0.6, 20.75 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
        check_bool( "world: top slab clear above the cell at +1.1",
                    !Collision::collides_at( world, glm::dvec3( 22.5, eye_y + 1.1, 20.75 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
        const double bottom_top = Collision::block_collision_top( world, glm::ivec3( 20, 11, 20 ) );
        const double top_top = Collision::block_collision_top( world, glm::ivec3( 22, 11, 20 ) );
        check_bool( "world: collision tops at 11.5 / 12.0", fabs( bottom_top - 11.5 ) < 0.001 && fabs( top_top - 12.0 ) < 0.001 );

        // A dropped player lands on the top slab's surface, flush with the
        // cell top — same as standing on the full block that would be there.
        glm::dvec3 pos( 22.5, 11.0 + 1.6 + PLAYER_EYE_HEIGHT, 20.75 );
        int standing = 0;
        for ( int i = 0; i < 40 && standing == 0; i++ ) {
            glm::dvec3 vec( 0.0, -0.05, 0.0 );
            Collision::check_move( world, vec, pos, &standing, PLAYER_HEIGHT, PLAYER_EYE_HEIGHT, false );
            pos += vec;
        }
        const double feet = pos.y - PLAYER_EYE_HEIGHT;
        check_bool( "world: dropped player lands on top slab at 12.0", standing == 1 && fabs( feet - 12.0 ) < 0.05 );

        // Raycast: the pick box mirrors — rays hit the moved surfaces and
        // pass straight through the empty lower half to what's behind.
        glm::ivec3 out( -1, -1, -1 );
        int which_face = -1;
        double hit_t = -1.0;
        check_bool( "ray: down at top slab hits the cell-top face",
                    RayTraversal::find_block_from_to( world, glm::dvec3( 22.5, 12.5, 20.75 ), glm::dvec3( 22.5, 10.5, 20.75 ), out, &which_face, 0, &hit_t ) &&
                        out == glm::ivec3( 22, 11, 20 ) && which_face == FACE_TOP && fabs( hit_t - 0.5 ) < 0.01 );
        hit_t = -1.0;
        check_bool( "ray: up at top slab hits the mid-cell underside",
                    RayTraversal::find_block_from_to( world, glm::dvec3( 22.5, 10.5, 20.75 ), glm::dvec3( 22.5, 12.5, 20.75 ), out, &which_face, 0, &hit_t ) &&
                        out == glm::ivec3( 22, 11, 20 ) && which_face == FACE_BOTTOM && fabs( hit_t - 1.0 ) < 0.01 );
        check_bool( "ray: through the open lower half hits the stone behind",
                    RayTraversal::find_block_from_to( world, glm::dvec3( 21.5, 11.25, 20.75 ), glm::dvec3( 23.5, 11.25, 20.75 ), out, &which_face ) &&
                        out == glm::ivec3( 23, 11, 20 ) && which_face == FACE_LEFT );
        check_bool( "ray: upper half picks the slab's own side",
                    RayTraversal::find_block_from_to( world, glm::dvec3( 21.5, 11.75, 20.75 ), glm::dvec3( 22.5, 11.75, 20.75 ), out, &which_face ) &&
                        out == glm::ivec3( 22, 11, 20 ) && which_face == FACE_LEFT );
        check_bool( "ray: down at bottom slab hits the half-height top",
                    RayTraversal::find_block_from_to( world, glm::dvec3( 20.5, 12.5, 20.75 ), glm::dvec3( 20.5, 10.5, 20.75 ), out, &which_face, 0, &hit_t ) &&
                        out == glm::ivec3( 20, 11, 20 ) && which_face == FACE_TOP && fabs( hit_t - 1.0 ) < 0.01 );
    }
    return failures;
}

// Cake eating: the is_cake flag, bites stored in rotation (never a yaw —
// block_yaw masks it to 0 so the wall-torch branch can't see it), the +x
// edge shrinking 2px per bite across block_adjust/collision/raycast, the
// interior face texture, and the support check keeping the floor face.
int test_cake( ) {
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

    // --- generated definitions ---------------------------------------------
    const Block *cake = block_definition_get_definition( CAKE );
    check_bool( "def: CAKE is_cake partial box",
                cake->is_cake && cake->non_full_size &&                                          //
                    cake->scale.x == 14 && cake->scale.y == 8 && cake->scale.z == 14 &&          //
                    cake->offset.x == 1 && cake->offset.y == 0 && cake->offset.z == 1 );
    check_bool( "def: CAKE does not rotate on placement", !cake->rotate_on_placement );
    // The cake cell is mostly air — it must not be light-opaque or a bitten
    // sliver still casts a whole-cell shadow on the floor.
    check_bool( "def: CAKE casts no shadow", !cake->casts_shadow );
    check_bool( "def: candles are not edible", !block_definition_get_definition( BLACK_CANDLE )->is_cake );
    check_bool( "def: BED is_bed, dirt is not", block_definition_get_definition( BED )->is_bed && !block_definition_get_definition( DIRT )->is_bed );
    const Block *bed_foot = block_definition_get_definition( BED );
    const Block *bed_head = block_definition_get_definition( BED_HEAD );
    check_bool( "def: BED pairs to BED_HEAD", bed_foot->bed_partner == BED_HEAD && !bed_foot->is_bed_head );
    check_bool( "def: BED_HEAD pairs back", bed_head->is_bed && bed_head->is_bed_head && bed_head->bed_partner == BED );
    check_bool( "def: BED_HEAD hidden, foot listed", !bed_head->is_pickable );
    check_bool( "def: bites fit the rotation field", CAKE_MAX_BITES <= 7 );
    check_bool( "def: bite count is never a yaw", block_yaw( cake, CAKE_MAX_BITES ) == 0 && block_yaw( cake, 4 ) == 0 );

    // --- block_adjust_coord_based_on_state ----------------------------------
    {
        auto cake_coords = [ & ]( int bites ) {
            BlockCoords coords = {};
            coords.scale_x = static_cast<signed char>( cake->scale.x );
            for ( int i = 0; i < NUM_FACES_IN_CUBE; i++ ) {
                coords.face[ i ] = cake->textures[ i ];
            }
            BlockState state = { CAKE, static_cast<unsigned char>( bites ), 0, CAKE, 0 };
            block_adjust_coord_based_on_state( cake, &state, &coords );
            return coords;
        };
        const BlockCoords whole = cake_coords( 0 );
        check_bool( "adjust: whole cake keeps the box + frosting", whole.scale_x == 14 && whole.face[ FACE_RIGHT ] == TEX_CAKE_SIDE );
        const BlockCoords half = cake_coords( 3 );
        check_bool( "adjust: 3 bites shrink to 8px", half.scale_x == 8 && half.face[ FACE_RIGHT ] == TEX_CAKE_INNER );
        check_bool( "adjust: bite keeps the other faces", half.face[ FACE_LEFT ] == TEX_CAKE_SIDE && half.face[ FACE_FRONT ] == TEX_CAKE_SIDE );
        check_bool( "adjust: last bite leaves 2px", cake_coords( CAKE_MAX_BITES ).scale_x == 2 );
    }

    // --- world: support rule, collision, raycast -----------------------------
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 0, 0, 0 );
        test_setup_world( gs.world );
        World &world = gs.world;
        const glm::ivec3 pos( 10, 11, 10 );
        const BlockState stone = { STONE, 0, 0, STONE, 0 };
        world.set_loaded_block( pos + glm::ivec3( 0, -1, 0 ), stone );
        world.set_loaded_block( pos, { CAKE, 4, 0, CAKE, 0 } );
        // Bites aren't a yaw: 4 slices gone, the support check still reads
        // the floor face (needs_place_on_any_solid top), not a side face.
        check_bool( "survive: bitten cake keeps the floor check", block_can_survive_at( world, pos, world.get_loaded_block( pos ) ) );
        world.set_loaded_block( pos + glm::ivec3( 0, -1, 0 ), BLOCK_STATE_AIR );
        check_bool( "survive: bitten cake still needs the floor", !block_can_survive_at( world, pos, world.get_loaded_block( pos ) ) );
        world.set_loaded_block( pos + glm::ivec3( 0, -1, 0 ), stone );

        // Collision: 4 bites leave x in [1,7]px — a body inside the eaten
        // band doesn't collide, one inside the remaining cake does.
        const double mid_cake = 11.0 + PLAYER_EYE_HEIGHT + 4.0 / 16.0; // feet at y+0.25, inside the 8px-tall box
        check_bool( "world: eaten band doesn't collide",
                    !Collision::collides_at( world, glm::dvec3( 10.9, mid_cake, 10.5 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
        check_bool( "world: remaining cake collides",
                    Collision::collides_at( world, glm::dvec3( 10.1, mid_cake, 10.5 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );

        // Raycast: the interior face picks at the shrunken +x edge, and a
        // ray crossing only the eaten band passes to the block behind.
        world.set_loaded_block( pos + glm::ivec3( 1, 0, 0 ), stone );
        glm::ivec3 out( -1, -1, -1 );
        int which_face = -1;
        double hit_t = -1.0;
        check_bool( "ray: -x hits the cut face at x=7/16",
                    RayTraversal::find_block_from_to( world, glm::dvec3( 10.9, 11.25, 10.5 ), glm::dvec3( 9.5, 11.25, 10.5 ), out, &which_face, 0, &hit_t ) &&
                        out == pos && which_face == FACE_RIGHT && fabs( hit_t - 0.4625 ) < 0.01 );
        check_bool( "ray: through the eaten band hits the block behind",
                    RayTraversal::find_block_from_to( world, glm::dvec3( 10.9, 11.25, 10.5 ), glm::dvec3( 11.5, 11.25, 10.5 ), out, &which_face ) &&
                        out == pos + glm::ivec3( 1, 0, 0 ) && which_face == FACE_LEFT );

        // --- the eat click: the state-update write lands the bite, the
        // final slice's AIR write removes the block (BreakDrops::None) -----
        const glm::ivec3 pos2( 14, 11, 10 );
        world.set_loaded_block( pos2 + glm::ivec3( 0, -1, 0 ), stone );
        world.set_loaded_block( pos2, { CAKE, 0, 0, CAKE, 0 } );
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos2, BlockState{ CAKE, 1, 0, CAKE, 0 }, true );
        gs.tick_number++;
        repgame_drain_block_updates( gs );
        check_bool( "eat: bite write lands the rotation", world.get_loaded_block( pos2 ).rotation == 1 );
        world.set_loaded_block( pos2, { CAKE, CAKE_MAX_BITES, 0, CAKE, 0 } );
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos2, BLOCK_STATE_AIR, false, BreakDrops::None, BreakDebris::None );
        gs.tick_number++;
        repgame_drain_block_updates( gs );
        failures += check_id( world, "eat: last slice removes the block", pos2, AIR );
        // The last slice is eaten, not mined — no break debris. A plain
        // removal still spawns it, so the flag isn't a global no-op.
        check_bool( "eat: last slice spawns no debris", world.blockDebris.count( ) == 0 );
        const glm::ivec3 pos3( 18, 11, 10 );
        world.set_loaded_block( pos3 + glm::ivec3( 0, -1, 0 ), stone );
        world.set_loaded_block( pos3, { CAKE, 0, 0, CAKE, 0 } );
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos3, BLOCK_STATE_AIR, false );
        gs.tick_number++;
        repgame_drain_block_updates( gs );
        check_bool( "break: normal removal still spawns debris", world.blockDebris.count( ) > 0 );
    }
    return failures;
}

// Block-world debug layout (REPGAME_BLOCK_WORLD path — block_world_id itself
// is env-independent): sandstone floor, static blocks on the +x grid,
// animated blocks on the mirrored -x grid; each ordered CREATIVE_BLOCKS
// then remaining defined ids ascending, one air cell between neighbours.
int test_block_world( ) {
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

    check_bool( "bw: floor is sandstone at y=0", MapGen::block_world_id( 0, 0, 0 ) == SANDSTONE );
    check_bool( "bw: floor is sandstone far away", MapGen::block_world_id( -500, 0, 700 ) == SANDSTONE );
    check_bool( "bw: air above floor", MapGen::block_world_id( 2, 2, 2 ) == AIR );
    check_bool( "bw: sandstone below floor", MapGen::block_world_id( 2, -1, 2 ) == SANDSTONE );
    check_bool( "bw: air gap between slots", MapGen::block_world_id( 3, 1, 2 ) == AIR );
    check_bool( "bw: air gap between rows", MapGen::block_world_id( 2, 1, 3 ) == AIR );
    check_bool( "bw: air before grid start", MapGen::block_world_id( 1, 1, 2 ) == AIR );
    check_bool( "bw: air past row width", MapGen::block_world_id( 2 + 64, 1, 2 ) == AIR );

    // Expected grid order per section: creative blocks (skipping the pure
    // items at the list tail) then remaining defined ids ascending, split
    // by whether any face texture is animated.
    auto anim = []( unsigned int id ) {
        const Block *def = block_definition_get_definition( static_cast<BlockID>( id ) );
        for ( int f = 0; f < NUM_FACES_IN_CUBE; f++ ) {
            if ( def->textures[ f ] >= TEXTURE_ANIM_BASE ) {
                return true;
            }
        }
        return false;
    };
    unsigned char expected[ LAST_BLOCK_ID ] = { 0 };
    std::vector<BlockID> grid_still, grid_anim;
    for ( unsigned int i = 0; i < CREATIVE_BLOCK_COUNT; i++ ) {
        if ( !item_is_block( CREATIVE_BLOCKS[ i ] ) ) {
            continue;
        }
        expected[ CREATIVE_BLOCKS[ i ] ] = 1;
        ( anim( CREATIVE_BLOCKS[ i ] ) ? grid_anim : grid_still ).push_back( static_cast<BlockID>( CREATIVE_BLOCKS[ i ] ) );
    }
    for ( unsigned int id = 1; id < (unsigned int)LAST_BLOCK_ID; id++ ) {
        if ( !expected[ id ] && block_id_defined( id ) ) {
            expected[ id ] = 1;
            ( anim( id ) ? grid_anim : grid_still ).push_back( static_cast<BlockID>( id ) );
        }
    }
    expected[ AIR ] = 0;
    int expected_count = (int)grid_still.size( ) + (int)grid_anim.size( );

    // Every expected id must fill its grid slot in order on the matching
    // section: +x for static, -x mirrored for animated. Slot equality also
    // proves no dupes or strays.
    int misplaced = 0;
    for ( size_t i = 0; i < grid_still.size( ); i++ ) {
        misplaced += MapGen::block_world_id( 2 + 2 * (int)( i % 32 ), 1, 2 + 2 * (int)( i / 32 ) ) != grid_still[ i ];
    }
    for ( size_t i = 0; i < grid_anim.size( ); i++ ) {
        misplaced += MapGen::block_world_id( -8 - 2 * (int)( i % 32 ), 1, 2 + 2 * (int)( i / 32 ) ) != grid_anim[ i ];
    }
    check_bool( "bw: every defined non-AIR id placed once in order", misplaced == 0 && expected_count > 0 );
    check_bool( "bw: animated section is populated", !grid_anim.empty( ) );
    // Just past the last animated slot must be air, and the cells between
    // the animated section and the mob column at x=-3 stay clear.
    const size_t last_anim = grid_anim.size( );
    check_bool( "bw: air past animated section",
                MapGen::block_world_id( -8 - 2 * (int)( last_anim % 32 ), 1, 2 + 2 * (int)( last_anim / 32 ) ) == AIR );
    check_bool( "bw: air between animated section and mob column",
                MapGen::block_world_id( -4, 1, 2 ) == AIR && MapGen::block_world_id( -6, 1, 2 ) == AIR );

    // Sign showcase (z<0): standing signs on the floor, wall signs on the
    // +z face of the stones at z=-21, hanging signs under the y=2 beam.
    check_bool( "bw: standing sign on floor", MapGen::block_world_id( -9, 1, -19 ) == STANDING_SIGN );
    check_bool( "bw: wall sign in front of its stone", MapGen::block_world_id( -9, 1, -20 ) == WALL_SIGN && MapGen::block_world_id( -9, 1, -21 ) == STONE );
    check_bool( "bw: hanging sign below beam", MapGen::block_world_id( -9, 1, -24 ) == OAK_HANGING_SIGN && MapGen::block_world_id( -9, 2, -24 ) == STONE );
    check_bool( "bw: beam ends at x=-3", MapGen::block_world_id( -2, 2, -24 ) == AIR );

    // Coral showcase (z<0): a pillar per fan species with its wall form on
    // all four faces (rot 0 on the +z edge, 2 on -z, 3 on +x, 1 on -x),
    // standing fans/plants/blocks in the rows around it.
    check_bool( "bw: coral pillar stone", MapGen::block_world_id( -9, 1, -40 ) == STONE );
    check_bool( "bw: coral wall fan +z face rot0",
                MapGen::block_world_cell( -9, 1, -39 ) == block_cell_pack( TUBE_CORAL_WALL_FAN, 0, 0 ) );
    check_bool( "bw: coral wall fan -z face rot2",
                MapGen::block_world_cell( -9, 1, -41 ) == block_cell_pack( TUBE_CORAL_WALL_FAN, 0, 2 ) );
    check_bool( "bw: coral wall fan side faces",
                MapGen::block_world_cell( -10, 1, -40 ) == block_cell_pack( TUBE_CORAL_WALL_FAN, 0, 1 ) &&
                    MapGen::block_world_cell( -8, 1, -40 ) == block_cell_pack( TUBE_CORAL_WALL_FAN, 0, 3 ) );
    check_bool( "bw: coral hang forms mounted",
                MapGen::block_world_id( 11, 1, -39 ) == CORAL_FAN_HANG && MapGen::block_world_id( 15, 1, -39 ) == CORAL_FAN_HANG2 &&
                    MapGen::block_world_id( 11, 1, -45 ) == CORAL_FAN_HANG3 );
    check_bool( "bw: dead coral wall pillar", MapGen::block_world_id( -9, 1, -45 ) == DEAD_TUBE_CORAL_WALL_FAN );
    check_bool( "bw: standing coral fans",
                MapGen::block_world_id( -9, 1, -38 ) == TUBE_CORAL_FAN && MapGen::block_world_id( 15, 1, -38 ) == CORAL_FAN_DEAD &&
                    MapGen::block_world_id( -9, 1, -44 ) == DEAD_TUBE_CORAL_FAN );
    check_bool( "bw: standing coral plants",
                MapGen::block_world_id( -9, 1, -50 ) == TUBE_CORAL && MapGen::block_world_id( 15, 1, -50 ) == CORAL &&
                    MapGen::block_world_id( -9, 1, -52 ) == DEAD_TUBE_CORAL );
    check_bool( "bw: solid coral blocks",
                MapGen::block_world_id( -9, 1, -56 ) == TUBE_CORAL_BLOCK && MapGen::block_world_id( 11, 1, -56 ) == CORAL_BLOCK &&
                    MapGen::block_world_id( -9, 1, -58 ) == DEAD_TUBE_CORAL_BLOCK );

    // Flying machine showcase at z=-62/-63, hovering at y=3-4.
    check_bool( "bw: flying machine pistons",
                MapGen::block_world_id( -8, 3, -63 ) == STICKY_PISTON && MapGen::block_world_id( -7, 3, -62 ) == STICKY_PISTON );
    check_bool( "bw: flying machine slimes",
                MapGen::block_world_id( -8, 3, -62 ) == SLIME && MapGen::block_world_id( -7, 3, -63 ) == SLIME );
    check_bool( "bw: flying machine observers",
                MapGen::block_world_id( -8, 4, -62 ) == OBSERVER && MapGen::block_world_id( -7, 4, -63 ) == OBSERVER );
    check_bool( "bw: flying machine floor gap", MapGen::block_world_id( -8, 2, -63 ) == AIR && MapGen::block_world_id( -8, 1, -63 ) == AIR );

    // Flat world (world_type `flat`): sandstone floor at y=0, air above —
    // same ground as block world without the grid.
    check_bool( "flat: floor is sandstone at y=0", MapGen::flat_world_id( 0, 0, 0 ) == SANDSTONE );
    check_bool( "flat: sandstone below floor", MapGen::flat_world_id( 5, -3, 9 ) == SANDSTONE );
    check_bool( "flat: air above floor", MapGen::flat_world_id( 0, 1, 0 ) == AIR );
    check_bool( "flat: air far above", MapGen::flat_world_id( 100, 50, -7 ) == AIR );
    return failures;
}

// Waterlogging: the per-cell `waterlogged` flag vs the per-type
// `waterloggable` property, and the water-expansion loop regression — an
// expansion into an already-waterlogged cell used to re-queue forever,
// spawning debris each cycle until the event queue overflowed.
int test_waterlog( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    // Heap, not stack: RepGameState embeds megabytes of light queues (the
    // game keeps it in static storage via globalGameState) — a stack local
    // overflows the default 8MB stack. Leaked on purpose: the process exits
    // right after the tests and destructors would touch GL state.
    RepGameState &gs = *new RepGameState( );
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;

    const BlockState stone = { STONE, 0, 0, STONE, 0 };
    // Floor under the whole play area: the single loaded chunk refuses
    // writes to its boundary cells (no neighbour chunk to fix up), which
    // would leave falling water retrying a write that can never land.
    for ( int x = 2; x <= 19; x++ ) {
        for ( int z = 2; z <= 19; z++ ) {
            world.set_loaded_block( glm::ivec3( x, 9, z ), stone );
        }
    }
    world.set_loaded_block( glm::ivec3( 20, 9, 20 ), stone );  // floor under dry coral
    world.set_loaded_block( glm::ivec3( 11, 10, 10 ), { WATER, 0, 0, WATER, 0 } );
    world.set_loaded_block( glm::ivec3( 10, 10, 10 ), { WATER, 0, 0, WATER, 0 } );

    int failures = 0;
    auto check_bool = [ & ]( const char *name, bool cond ) {
        pr_test( "  %-55s %s", name, cond ? "PASS" : "FAIL" );
        if ( !cond ) {
            failures++;
        }
    };

    // Coral written into a water cell becomes waterlogged; on dry land it
    // does not (the original "always waterlogged" bug).
    world.set_loaded_block( glm::ivec3( 10, 10, 10 ), { KELP, 0, 0, KELP, 0 } );
    const BlockState wet = world.get_loaded_block( glm::ivec3( 10, 10, 10 ) );
    check_bool( "plant placed in water keeps id", wet.id == KELP );
    check_bool( "plant placed in water is waterlogged", wet.waterlogged == 1 );
    world.set_loaded_block( glm::ivec3( 20, 10, 20 ), { KELP, 0, 0, KELP, 0 } );
    const BlockState dry = world.get_loaded_block( glm::ivec3( 20, 10, 20 ) );
    check_bool( "plant placed on land is not waterlogged", dry.id == KELP && dry.waterlogged == 0 );

    // Water expanding onto a waterloggable block waterlogs it instead of
    // replacing it; into an already-waterlogged cell it must not fire at
    // all — that was the infinite re-queue/debris loop.
    auto place = [ & ]( const glm::ivec3 &pos, const BlockState &block_state ) {
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos, block_state, false );
    };
    place( glm::ivec3( 10, 10, 10 ), { WATER, 0, 0, WATER, 0 } ); // water "onto" the wet coral
    place( glm::ivec3( 12, 10, 10 ), { STONE, 0, 0, STONE, 0 } ); // a change beside the water
    for ( int i = 0; i < 1500; i++ ) {
        gs.tick_number++;
        repgame_drain_block_updates( gs );
    }
    // With the loop, ~14 neighbor updates per expansion re-arm every 20
    // ticks and the queue explodes past the 100k-event guard (exit). The
    // state must also hold: coral stays waterlogged, neighbor stays water.
    const BlockState after = world.get_loaded_block( glm::ivec3( 10, 10, 10 ) );
    check_bool( "waterlogged coral survives water expansion", after.id == KELP && after.waterlogged == 1 );
    failures += check_id( world, "water cell beside coral stays water", glm::ivec3( 11, 10, 10 ), WATER );
    check_bool( "fluid updates drain after the expansion", gs.pending_fluid_updates.empty( ) );

    // Breaking a waterlogged block leaves its water behind.
    world.set_loaded_block( glm::ivec3( 10, 10, 10 ), BLOCK_STATE_AIR );
    failures += check_id( world, "breaking waterlogged plant leaves water", glm::ivec3( 10, 10, 10 ), WATER );

    // Face-adjacent flow + falls: a boxed-in source with only its +x face
    // open pours over the edge — water reaches (31,10,30) by falling from
    // (31,11,30). A fully sealed cell stays dry no matter how the flow
    // wraps around.
    for ( int x = 22; x <= 42; x++ ) {
        for ( int z = 21; z <= 39; z++ ) {
            world.set_loaded_block( glm::ivec3( x, 9, z ), stone );
        }
    }
    world.set_loaded_block( glm::ivec3( 30, 10, 30 ), stone ); // floor under the water
    world.set_loaded_block( glm::ivec3( 29, 11, 30 ), stone ); // -x face sealed
    world.set_loaded_block( glm::ivec3( 30, 11, 29 ), stone ); // -z face sealed
    world.set_loaded_block( glm::ivec3( 30, 11, 31 ), stone ); // +z face sealed
    world.set_loaded_block( glm::ivec3( 30, 12, 30 ), stone ); // top sealed
    world.set_loaded_block( glm::ivec3( 31, 9, 30 ), stone );  // plug under the landing cell
    // A sealed stone box at (33,11,30): all 6 faces are stone.
    world.set_loaded_block( glm::ivec3( 33, 10, 30 ), stone );
    world.set_loaded_block( glm::ivec3( 33, 12, 30 ), stone );
    world.set_loaded_block( glm::ivec3( 33, 11, 29 ), stone );
    world.set_loaded_block( glm::ivec3( 33, 11, 31 ), stone );
    world.set_loaded_block( glm::ivec3( 32, 11, 30 ), stone );
    world.set_loaded_block( glm::ivec3( 34, 11, 30 ), stone );
    place( glm::ivec3( 30, 11, 30 ), { WATER, 0, 0, WATER, 0 } ); // wakes the source
    for ( int i = 0; i < 1500; i++ ) {
        gs.tick_number++;
        repgame_drain_block_updates( gs );
    }
    failures += check_id( world, "water falls into the open cell", glm::ivec3( 31, 10, 30 ), WATER );
    failures += check_id( world, "sealed box interior stays air", glm::ivec3( 33, 11, 30 ), AIR );
    failures += check_id( world, "source water remains", glm::ivec3( 30, 11, 30 ), WATER );
    check_bool( "fluid updates drain after the fall", gs.pending_fluid_updates.empty( ) );
    return failures;
}

// TNT: a powered TNT ignites — the cell goes air while the primed entity
// (a renderer-side cube, not a block) flashes — and the fuse event blasts a
// sphere that destroys stone, spares bedrock, and chain-ignites a second
// TNT which launches away and detonates on a shorter fuse.
int test_tnt( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    // Heap, not stack: RepGameState embeds megabytes of light queues (the
    // game keeps it in static storage via globalGameState) — a stack local
    // overflows the default 8MB stack. Leaked on purpose: the process exits
    // right after the tests and destructors would touch GL state.
    RepGameState &gs = *new RepGameState( );
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;
    int failures = 0;
    auto check_bool = [ & ]( const char *name, bool cond ) {
        pr_test( "  %-55s %s", name, cond ? "PASS" : "FAIL" );
        if ( !cond ) {
            failures++;
        }
    };
    auto tick = [ & ]( ) {
        gs.tick_number++;
        world.bodies.tick( gs );
        repgame_drain_block_updates( gs );
    };

    const BlockState stone = { STONE, 0, 0, STONE, 0 };
    const BlockState bedrock = { BEDROCK, 0, 0, BEDROCK, 0 };
    // Stone floor on an indestructible bedrock slab.
    for ( int x = 6; x <= 16; x++ ) {
        for ( int z = 6; z <= 16; z++ ) {
            world.set_loaded_block( glm::ivec3( x, 9, z ), bedrock );
            world.set_loaded_block( glm::ivec3( x, 10, z ), stone );
        }
    }
    // Chain-ignition target inside the blast radius but NOT adjacent to the
    // redstone block (which would ignite it directly). Launches +x (away
    // from the blast center) and lands ~4-5 blocks out, over the platform.
    world.set_loaded_block( glm::ivec3( 13, 11, 10 ), { TNT, 0, 0, TNT, 0 } );
    // Far TNT behind the launch direction: survives both blasts.
    world.set_loaded_block( glm::ivec3( 8, 11, 16 ), { TNT, 0, 0, TNT, 0 } );
    // Stone well outside every blast radius.
    world.set_loaded_block( glm::ivec3( 25, 10, 25 ), stone );

    // A 3x3, 3-deep pit (air for y=8..10 over a stone floor at y=7) beside
    // the platform: a TNT ignited at y=11 over it must fall in and explode
    // at the pit floor, not at the ignite cell.
    for ( int x = 19; x <= 21; x++ ) {
        for ( int z = 19; z <= 21; z++ ) {
            world.set_loaded_block( glm::ivec3( x, 7, z ), stone );
        }
    }
    // Rim stone: only survives if the blast lands at the pit floor (y=8);
    // a blast at the ignite cell (y=11) is 3.6 blocks away and destroys it.
    world.set_loaded_block( glm::ivec3( 18, 11, 18 ), stone );

    auto place = [ & ]( const glm::ivec3 &pos, const BlockState &block_state ) {
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos, block_state, false );
    };
    place( glm::ivec3( 10, 11, 10 ), { TNT, 0, 0, TNT, 0 } );
    place( glm::ivec3( 11, 11, 10 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
    // Primed TNT over the pit, ignited by an adjacent redstone block.
    place( glm::ivec3( 20, 11, 20 ), { TNT, 0, 0, TNT, 0 } );
    place( glm::ivec3( 20, 11, 21 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );

    // Ignition propagates within a few ticks — the powered TNT cell turns to
    // air long before the fuse event lands.
    for ( int i = 0; i < 10; i++ ) {
        tick( );
    }
    failures += check_id( world, "ignited TNT cell is air", glm::ivec3( 10, 11, 10 ), AIR );
    failures += check_id( world, "chain TNT not yet blasted", glm::ivec3( 13, 11, 10 ), TNT );
    failures += check_id( world, "platform intact before blast", glm::ivec3( 10, 10, 10 ), STONE );
    check_bool( "two primed TNT bodies live", world.bodies.count_tnt( ) == 2 );

    // A primed TNT resting on the floor beside the main blast gets shoved by
    // it. Spawned directly (its cell was already air) with a long fuse.
    const glm::dvec3 shoved_spawn( 10.5, 11.5, 14.5 );
    const uint32_t shoved = world.bodies.spawn_primed_tnt( gs, shoved_spawn, glm::dvec3( 0.0 ), TNT, TNT_FUSE_TICKS * 20, gs.tick_number );
    check_bool( "shove-test primed TNT spawned", shoved != 0 );

    // Outlast the main fuse plus the longest possible chain fuse.
    const long wait = TNT_FUSE_TICKS + TNT_CHAIN_FUSE_MIN_TICKS + TNT_CHAIN_FUSE_SPREAD_TICKS + 40;
    for ( long i = 0; i < wait; i++ ) {
        tick( );
    }
    failures += check_id( world, "blast cell stays air", glm::ivec3( 10, 11, 10 ), AIR );
    failures += check_id( world, "stone under blast destroyed", glm::ivec3( 10, 10, 10 ), AIR );
    failures += check_id( world, "bedrock survives blast", glm::ivec3( 10, 9, 10 ), BEDROCK );
    failures += check_id( world, "chained TNT detonated", glm::ivec3( 13, 11, 10 ), AIR );
    failures += check_id( world, "far TNT untouched", glm::ivec3( 8, 11, 16 ), TNT );
    failures += check_id( world, "distant stone untouched", glm::ivec3( 25, 10, 25 ), STONE );
    failures += check_id( world, "pit rim stone survives (blast was at pit floor)", glm::ivec3( 18, 11, 18 ), STONE );
    failures += check_id( world, "pit floor block destroyed by blast", glm::ivec3( 20, 7, 20 ), AIR );

    glm::dvec3 shoved_pos = shoved_spawn;
    world.bodies.take( shoved, &shoved_pos );
    check_bool( "primed TNT pushed by nearby blast", glm::distance( shoved_pos, shoved_spawn ) > 0.05 );
    check_bool( "no primed TNT bodies remain", world.bodies.count_tnt( ) == 0 );

    // --- Inverse TNT: the restore blast chain-ignites TNT caught in its
    // sphere instead of silently overwriting it with regenerated terrain. ---
    world.set_loaded_block( glm::ivec3( 40, 10, 40 ), stone ); // floor for the primed body
    world.set_loaded_block( glm::ivec3( 43, 10, 40 ), stone );
    world.set_loaded_block( glm::ivec3( 37, 10, 40 ), stone );
    world.set_loaded_block( glm::ivec3( 43, 11, 40 ), { TNT, 0, 0, TNT, 0 } );
    world.set_loaded_block( glm::ivec3( 37, 11, 40 ), { INVERSE_TNT, 0, 0, INVERSE_TNT, 0 } );
    place( glm::ivec3( 40, 11, 40 ), { INVERSE_TNT, 0, 0, INVERSE_TNT, 0 } );
    place( glm::ivec3( 40, 11, 41 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );

    for ( int i = 0; i < 10; i++ ) {
        tick( );
    }
    failures += check_id( world, "inverse: ignited cell is air", glm::ivec3( 40, 11, 40 ), AIR );
    check_bool( "inverse: one primed body", world.bodies.count_tnt( ) == 1 );

    // Once the main fuse has elapsed, both in-sphere TNT blocks must be
    // airborne primed bodies — not deleted by the terrain restore. The
    // shortest chain fuse is far longer than the few ticks since the blast.
    for ( long i = 0; i < TNT_FUSE_TICKS; i++ ) {
        tick( );
    }
    check_bool( "inverse: two chained bodies launched", world.bodies.count_tnt( ) == 2 );

    for ( long i = 0; i < wait; i++ ) {
        tick( );
    }
    check_bool( "inverse: no primed TNT bodies remain", world.bodies.count_tnt( ) == 0 );
    check_bool( "inverse: chained TNT cell restored", world.get_loaded_block( glm::ivec3( 43, 11, 40 ) ).id != TNT && world.get_loaded_block( glm::ivec3( 43, 11, 40 ) ).id != INVERSE_TNT );
    check_bool( "inverse: chained inverse TNT cell restored", world.get_loaded_block( glm::ivec3( 37, 11, 40 ) ).id != TNT && world.get_loaded_block( glm::ivec3( 37, 11, 40 ) ).id != INVERSE_TNT );
    return failures;
}

// Falling blocks: gravity blocks released by a support change become FALLING
// bodies that land and write themselves back. Cover columns, a 1-wide gap
// drop, water drag, anvil + concrete powder, blast behavior (in-world sand is
// destroyed; already-falling bodies are pushed), unloaded cells below, and
// landing on a non-replaceable torch cell.
int test_falling_blocks( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    RepGameState &gs = *new RepGameState( ); // leaked on purpose — see test_tnt
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;
    int failures = 0;
    auto check_bool = [ & ]( const char *name, bool cond ) {
        pr_test( "  %-55s %s", name, cond ? "PASS" : "FAIL" );
        if ( !cond ) {
            failures++;
        }
    };
    // Each game tick: the bodies integrate, then queued block events fire.
    auto tick = [ & ]( ) {
        gs.tick_number++;
        world.bodies.tick( gs );
        repgame_drain_block_updates( gs );
    };
    auto run = [ & ]( const int ticks ) {
        for ( int i = 0; i < ticks; i++ ) {
            tick( );
        }
    };
    auto place = [ & ]( const glm::ivec3 &pos, const BlockState &block_state ) {
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos, block_state, false );
    };

    const BlockState stone = { STONE, 0, 0, STONE, 0 };
    const BlockState sand = { SAND, 0, 0, SAND, 0 };

    // --- Column: three stacked sand collapse onto a stone floor. ---
    for ( int x = 9; x <= 12; x++ ) {
        for ( int z = 9; z <= 11; z++ ) {
            world.set_loaded_block( glm::ivec3( x, 10, z ), stone );
        }
    }
    world.set_loaded_block( glm::ivec3( 10, 16, 10 ), sand );
    world.set_loaded_block( glm::ivec3( 10, 17, 10 ), sand );
    place( glm::ivec3( 10, 15, 10 ), sand );
    run( 4 * UPS_RATE );
    failures += check_id( world, "column: sand landed lowest", glm::ivec3( 10, 11, 10 ), SAND );
    failures += check_id( world, "column: sand stacked at 12", glm::ivec3( 10, 12, 10 ), SAND );
    failures += check_id( world, "column: sand stacked at 13", glm::ivec3( 10, 13, 10 ), SAND );
    failures += check_id( world, "column: air above the stack", glm::ivec3( 10, 14, 10 ), AIR );
    failures += check_id( world, "column: air at the top", glm::ivec3( 10, 17, 10 ), AIR );
    check_bool( "column: no bodies remain", world.bodies.count_falling( ) == 0 );

    // --- Gap: sand over a 1x1 hole drops one level into the gap cell. ---
    for ( int x = 4; x <= 8; x++ ) {
        for ( int z = 9; z <= 11; z++ ) {
            world.set_loaded_block( glm::ivec3( x, 10, z ), stone );
        }
    }
    world.set_loaded_block( glm::ivec3( 7, 10, 10 ), BLOCK_STATE_AIR ); // the gap cell
    world.set_loaded_block( glm::ivec3( 7, 9, 10 ), stone );            // under the gap
    place( glm::ivec3( 7, 11, 10 ), sand );
    run( 2 * UPS_RATE );
    failures += check_id( world, "gap: sand fell into the hole", glm::ivec3( 7, 10, 10 ), SAND );
    check_bool( "gap: no bodies remain", world.bodies.count_falling( ) == 0 );

    // --- Stacked release: breaking the support under stacked sand must not
    // let an upper body dip into the block a lower body just wrote (the
    // "falls into the just-landed block, then pops up" bug). Each tick, no
    // falling body may sit below the top of the highest written sand cell. ---
    auto stack_test = [ & ]( const char *name, const glm::ivec3 &base, const int count ) {
        world.set_loaded_block( base + glm::ivec3( 0, -1, 0 ), stone ); // floor
        world.set_loaded_block( base, stone );
        for ( int i = 0; i < count; i++ ) {
            world.set_loaded_block( base + glm::ivec3( 0, 1 + i, 0 ), sand );
        }
        place( base, BLOCK_STATE_AIR ); // break the support
        bool dipped = false;
        for ( int t = 0; t < 4 * UPS_RATE; t++ ) {
            tick( );
            int top_y = -1;
            for ( int i = 0; i < count; i++ ) {
                if ( world.get_loaded_block( base + glm::ivec3( 0, i, 0 ) ).id == SAND ) {
                    top_y = base.y + i;
                }
            }
            if ( top_y < 0 ) {
                continue;
            }
            for ( const auto &db : world.bodies.debug_bodies( ) ) {
                if ( db.kind == BlockBodies::BODY_FALLING && db.min.y < top_y + 1.0 - 0.03 ) {
                    dipped = true;
                }
            }
        }
        char label[ 96 ];
        snprintf( label, sizeof( label ), "%s: body never dips below landed sand", name );
        check_bool( label, !dipped );
        for ( int i = 0; i < count; i++ ) {
            snprintf( label, sizeof( label ), "%s: sand at %d", name, base.y + i );
            failures += check_id( world, label, base + glm::ivec3( 0, i, 0 ), SAND );
        }
        snprintf( label, sizeof( label ), "%s: air above the stack", name );
        failures += check_id( world, label, base + glm::ivec3( 0, count, 0 ), AIR );
        snprintf( label, sizeof( label ), "%s: no bodies remain", name );
        check_bool( label, world.bodies.count_falling( ) == 0 );
    };
    stack_test( "stack2", glm::ivec3( 34, 10, 34 ), 2 );
    stack_test( "stack3", glm::ivec3( 37, 10, 37 ), 3 );

    // --- Water: a drop through water is slower than the same drop in air. ---
    world.set_loaded_block( glm::ivec3( 20, 10, 20 ), stone );
    for ( int y = 11; y <= 15; y++ ) {
        world.set_loaded_block( glm::ivec3( 20, y, 20 ), { WATER, 0, 0, WATER, 0 } );
    }
    world.set_loaded_block( glm::ivec3( 24, 10, 20 ), stone );
    place( glm::ivec3( 20, 16, 20 ), sand );
    int ticks_water = 0;
    for ( ; ticks_water < 24 * UPS_RATE; ticks_water++ ) {
        tick( );
        if ( world.bodies.count_falling( ) == 0 && world.get_loaded_block( glm::ivec3( 20, 11, 20 ) ).id == SAND ) {
            break;
        }
    }
    place( glm::ivec3( 24, 16, 20 ), sand );
    int ticks_air = 0;
    for ( ; ticks_air < 24 * UPS_RATE; ticks_air++ ) {
        tick( );
        if ( world.bodies.count_falling( ) == 0 && world.get_loaded_block( glm::ivec3( 24, 11, 20 ) ).id == SAND ) {
            break;
        }
    }
    failures += check_id( world, "water: sand landed at the bottom", glm::ivec3( 20, 11, 20 ), SAND );
    failures += check_id( world, "air: sand landed at the bottom", glm::ivec3( 24, 11, 20 ), SAND );
    pr_test( "  %-55s water=%d air=%d", "water drop slower than air drop", ticks_water, ticks_air );
    check_bool( "water drop slower than air drop", ticks_water > ticks_air );

    // --- Anvil + concrete powder also fall. ---
    world.set_loaded_block( glm::ivec3( 26, 10, 26 ), stone );
    world.set_loaded_block( glm::ivec3( 28, 10, 26 ), stone );
    place( glm::ivec3( 26, 12, 26 ), { ANVIL, 0, 0, ANVIL, 0 } );
    place( glm::ivec3( 28, 12, 26 ), { CONCRETEPOWDER, 0, 0, CONCRETEPOWDER, 0 } );
    run( 2 * UPS_RATE );
    failures += check_id( world, "anvil fell", glm::ivec3( 26, 11, 26 ), ANVIL );
    failures += check_id( world, "concrete powder fell", glm::ivec3( 28, 11, 26 ), CONCRETEPOWDER );

    // --- Explosion: in-world gravity blocks are destroyed, not flung; a
    // body already in flight near the blast is pushed. ---
    const glm::ivec3 blast( 12, 11, 12 );
    for ( int x = 9; x <= 15; x++ ) {
        for ( int z = 9; z <= 15; z++ ) {
            world.set_loaded_block( glm::ivec3( x, 9, z ), { BEDROCK, 0, 0, BEDROCK, 0 } );
            world.set_loaded_block( glm::ivec3( x, 10, z ), stone );
        }
    }
    // Sand column straddling the sphere: cells up to y=15 are inside the
    // blast (destroyed), y=16 sits outside and only loses support.
    for ( int y = 11; y <= 16; y++ ) {
        world.set_loaded_block( glm::ivec3( 13, y, 12 ), sand );
    }
    // An already-falling body in mid-air beside the blast — left un-landed so
    // the impulse can be measured on it.
    const uint32_t flyer = world.bodies.spawn_falling( glm::ivec3( 14, 15, 14 ), sand, glm::dvec3( 0.0 ) );
    check_bool( "blast: mid-air body spawned", flyer != 0 );
    gs.blockUpdateQueue.addBlockUpdate<TntExplodeEvent>( gs.tick_number, blast, 0, false );
    // One tick: the explosion event runs, but the outside-sand FallingBlockEvent
    // (+2 ticks) hasn't fired yet — any body now would have come from the blast.
    tick( );
    failures += check_id( world, "blast: sand inside radius destroyed", glm::ivec3( 13, 11, 12 ), AIR );
    failures += check_id( world, "blast: sand inside radius destroyed (top)", glm::ivec3( 13, 14, 12 ), AIR );
    check_bool( "blast: no bodies from in-radius blocks", world.bodies.count_falling( ) == 1 );
    // The impulse pushed the flyer away from the blast center.
    const glm::dvec3 blast_center = glm::dvec3( blast ) + glm::dvec3( 0.5 );
    glm::dvec3 flyer_min( 0.0 ), flyer_vel( 0.0 );
    for ( const auto &db : world.bodies.debug_bodies( ) ) {
        if ( db.id == flyer ) {
            flyer_min = db.min;
            flyer_vel = db.vel;
        }
    }
    const glm::dvec3 push_away = ( flyer_min + glm::dvec3( 0.5 ) ) - blast_center;
    check_bool( "blast: falling body pushed away", glm::dot( flyer_vel, push_away ) > 0.0 );
    // The outside sand then falls through the normal FallingBlockEvent path.
    run( 4 * UPS_RATE );
    check_bool( "blast: no bodies remain", world.bodies.count_falling( ) == 0 );
    failures += check_id( world, "blast: support-lost sand landed in crater", glm::ivec3( 13, 10, 12 ), SAND );
    failures += check_id( world, "blast: second outside sand stacked on it", glm::ivec3( 13, 11, 12 ), SAND );

    // --- Unloaded below: a cell whose below is unloaded never falls. ---
    // (Writes can't go through set_loaded_block at a chunk face — the halo
    // fixup needs the missing neighbor — so the sand is written directly
    // into chunk storage and a neighbor placement triggers the check.)
    Chunk &chunk = world.chunkLoader.chunkArray[ chunk_slot_from_pos( glm::ivec3( 0, 0, 0 ) ) ];
    chunk.set_block( glm::ivec3( 5, 0, 10 ), sand );
    place( glm::ivec3( 5, 1, 10 ), stone );
    run( 30 );
    failures += check_id( world, "unloaded below: sand stays", glm::ivec3( 5, 0, 10 ), SAND );
    check_bool( "unloaded below: no body spawned", world.bodies.count_falling( ) == 0 );

    // --- Torch: a falling block into a torch cell breaks into debris. ---
    world.set_loaded_block( glm::ivec3( 10, 10, 5 ), stone );
    world.set_loaded_block( glm::ivec3( 10, 11, 5 ), { TORCH, 0, 0, TORCH, 0 } );
    place( glm::ivec3( 10, 12, 5 ), sand );
    run( 2 * UPS_RATE );
    check_bool( "torch: cell has no sand", world.get_loaded_block( glm::ivec3( 10, 11, 5 ) ).id != SAND );
    check_bool( "torch: no body remains", world.bodies.count_falling( ) == 0 );
    return failures;
}


// Count live item entities carrying `item` (sum of stack counts).
static int test_count_items( World &world, const ItemID item ) {
    int total = 0;
    for ( const auto &it : world.items.debug_items( ) ) {
        if ( it.item == item ) {
            total += it.count;
        }
    }
    return total;
}

// Leaf decay: a severed trunk's natural leaves decay through LeafDecayEvent;
// persistent (player-placed) leaves never do; leaves within LEAF_DECAY_RANGE
// of a second trunk stay; decays drop their rolled items.
int test_leaf_decay( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    RepGameState &gs = *new RepGameState( );
    gs.tick_number = 0;
    gs.game_mode = GameMode_Survival;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;
    int failures = 0;
    auto check_bool = [ & ]( const char *name, bool cond ) {
        pr_test( "  %-55s %s", name, cond ? "PASS" : "FAIL" );
        if ( !cond ) {
            failures++;
        }
    };
    auto tick = [ & ]( ) {
        gs.tick_number++;
        repgame_drain_block_updates( gs );
    };
    auto run = [ & ]( const int ticks ) {
        for ( int i = 0; i < ticks; i++ ) {
            tick( );
        }
    };
    auto place = [ & ]( const glm::ivec3 &pos, const BlockState &block_state ) {
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos, block_state, false );
    };
    const BlockState log = { OAK_LOG, 0, 0, OAK_LOG, 0 };
    const BlockState leaf = { OAK_LEAVES, 0, 0, OAK_LEAVES, 0 };
    const BlockState pleaf = { OAK_LEAVES_PERSISTENT, 0, 0, OAK_LEAVES_PERSISTENT, 0 };

    // Tree 1: trunk at x=10 (y 10-13), a leaf cell above it and a horizontal
    // leaf chain out to x=18 at y=14. Tree 2's trunk at x=20 with its own
    // leaves at x=19..20 touches the chain end — after tree 1 falls, chain
    // leaves close enough to trunk 2 (x=14..18 within 6 of its canopy) keep
    // their support while the near end (x=10..13) decays.
    for ( int y = 10; y <= 13; y++ ) {
        world.set_loaded_block( glm::ivec3( 10, y, 10 ), log );
        world.set_loaded_block( glm::ivec3( 20, y, 10 ), log );
    }
    for ( int x = 10; x <= 18; x++ ) {
        world.set_loaded_block( glm::ivec3( x, 14, 10 ), leaf );
    }
    // Extra leaf mass around the trunk so at least one drop roll lands (leaf
    // drop chances are 2-7.5%; ~40 cells make a dry run essentially
    // impossible).
    for ( int x = 9; x <= 11; x++ ) {
        for ( int z = 9; z <= 11; z++ ) {
            for ( int y = 14; y <= 16; y++ ) {
                const glm::ivec3 p( x, y, z );
                if ( world.get_loaded_block( p ).id == AIR ) {
                    world.set_loaded_block( p, leaf );
                }
            }
        }
    }
    // A player-placed leaf beyond the canopy edge: unsupported, but
    // persistent variants never decay.
    world.set_loaded_block( glm::ivec3( 10, 17, 10 ), pleaf );
    world.set_loaded_block( glm::ivec3( 19, 14, 10 ), leaf );
    world.set_loaded_block( glm::ivec3( 20, 14, 10 ), leaf );

    check_bool( "decay: supported leaf before break", leaf_has_log_support( world, glm::ivec3( 11, 14, 10 ) ) );
    check_bool( "decay: unloaded edge counts as supported", leaf_has_log_support( world, glm::ivec3( 61, 30, 10 ) ) );

    // Fell the whole trunk — four separate AIR writes, logs don't collapse.
    for ( int y = 10; y <= 13; y++ ) {
        place( glm::ivec3( 10, y, 10 ), BLOCK_STATE_AIR );
    }
    // ~20 s: each cascade hop lands 0.5-2.5 s after the leaf before it.
    run( 20 * UPS_RATE );

    failures += check_id( world, "decay: leaf at dead trunk gone", glm::ivec3( 10, 14, 10 ), AIR );
    failures += check_id( world, "decay: near-end chain leaf gone", glm::ivec3( 12, 14, 10 ), AIR );
    failures += check_id( world, "decay: canopy mass leaf gone", glm::ivec3( 10, 16, 10 ), AIR );
    failures += check_id( world, "decay: persistent leaf stays", glm::ivec3( 10, 17, 10 ), OAK_LEAVES_PERSISTENT );
    failures += check_id( world, "decay: leaf near second trunk stays", glm::ivec3( 18, 14, 10 ), OAK_LEAVES );
    failures += check_id( world, "decay: leaf in range of second stays", glm::ivec3( 16, 14, 10 ), OAK_LEAVES );
    failures += check_id( world, "decay: second trunk leaf stays", glm::ivec3( 20, 14, 10 ), OAK_LEAVES );
    check_bool( "decay: at least one item dropped", world.items.count( ) >= 1 );
    check_bool( "decay: no checks left pending", gs.pending_leaf_decay.empty( ) );
    return failures;
}

// Support-loss drops (BreakDrops::Survival on the queued AIR write): torches
// and both halves of a two-cell door each yield exactly one item per break,
// nothing in creative.
int test_support_drops( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    RepGameState &gs = *new RepGameState( );
    gs.tick_number = 0;
    gs.game_mode = GameMode_Survival;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;
    int failures = 0;
    auto check_bool = [ & ]( const char *name, bool cond ) {
        pr_test( "  %-55s %s", name, cond ? "PASS" : "FAIL" );
        if ( !cond ) {
            failures++;
        }
    };
    auto tick = [ & ]( ) {
        gs.tick_number++;
        repgame_drain_block_updates( gs );
    };
    auto run = [ & ]( const int ticks ) {
        for ( int i = 0; i < ticks; i++ ) {
            tick( );
        }
    };
    auto place = [ & ]( const glm::ivec3 &pos, const BlockState &block_state ) {
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos, block_state, false );
    };
    const BlockState stone = { STONE, 0, 0, STONE, 0 };

    // --- Torch on stone: breaking the support drops exactly one torch. ---
    world.set_loaded_block( glm::ivec3( 10, 10, 10 ), stone );
    world.set_loaded_block( glm::ivec3( 10, 11, 10 ), { TORCH, 0, 0, TORCH, 0 } );
    int before = test_count_items( world, TORCH );
    place( glm::ivec3( 10, 10, 10 ), BLOCK_STATE_AIR );
    run( 20 );
    check_bool( "support: torch dropped exactly once", test_count_items( world, TORCH ) - before == 1 );
    failures += check_id( world, "support: torch cell cleared", glm::ivec3( 10, 11, 10 ), AIR );

    // --- Door, three ways. Each scenario stands a fresh lower+upper pair on
    // a stone floor, removes one piece, and expects exactly one door item.
    const BlockState door_lower = { WOODEN_DOOR, 0, 0, WOODEN_DOOR, 0 };
    const BlockState door_upper = { WOODEN_DOOR_UPPER, 0, 0, WOODEN_DOOR_UPPER, 0 };
    auto door_case = [ & ]( const char *name, const glm::ivec3 &base, const glm::ivec3 &kill_pos, const bool kill_is_door ) {
        world.set_loaded_block( base + glm::ivec3( 0, -1, 0 ), stone );
        world.set_loaded_block( base, door_lower );
        world.set_loaded_block( base + glm::ivec3( 0, 1, 0 ), door_upper );
        const int had = test_count_items( world, WOODEN_DOOR );
        // The AIR write carries BreakDrops::Survival like the player/support
        // paths; a floor break goes through the support-loss kill instead.
        if ( kill_is_door ) {
            gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, kill_pos, BLOCK_STATE_AIR, false, BreakDrops::Survival );
        } else {
            place( kill_pos, BLOCK_STATE_AIR );
        }
        run( 20 );
        char label[ 96 ];
        snprintf( label, sizeof( label ), "support: %s drops exactly one door item", name );
        check_bool( label, test_count_items( world, WOODEN_DOOR ) - had == 1 );
        snprintf( label, sizeof( label ), "support: %s lower cleared", name );
        failures += check_id( world, label, base, AIR );
        snprintf( label, sizeof( label ), "support: %s upper cleared", name );
        failures += check_id( world, label, base + glm::ivec3( 0, 1, 0 ), AIR );
    };
    // Remove the lower half directly: the upper pops partnerless.
    door_case( "lower break", glm::ivec3( 10, 21, 20 ), glm::ivec3( 10, 21, 20 ), true );
    // Remove the upper half directly: the lower pops partnerless.
    door_case( "upper break", glm::ivec3( 14, 21, 20 ), glm::ivec3( 14, 22, 20 ), true );
    // Break the floor: the lower fails its ground check (drops), the upper
    // then finds no partner (no drop).
    door_case( "floor break", glm::ivec3( 18, 21, 20 ), glm::ivec3( 18, 20, 20 ), false );

    // --- Bed, same one-item rule: the pair lies horizontally (foot at
    // base, head at base -z for yaw 0). Whichever half dies first yields
    // the BED item, the partnerless pop drops nothing.
    const BlockState bed_foot = { BED, 0, 0, BED, 0 };
    const BlockState bed_head = { BED_HEAD, 0, 0, BED_HEAD, 0 };
    const glm::ivec3 head_off( 0, 0, -1 );
    auto bed_case = [ & ]( const char *name, const glm::ivec3 &base, const glm::ivec3 &kill_pos, const bool kill_is_bed ) {
        world.set_loaded_block( base + glm::ivec3( 0, -1, 0 ), stone );
        world.set_loaded_block( base + head_off + glm::ivec3( 0, -1, 0 ), stone );
        world.set_loaded_block( base, bed_foot );
        world.set_loaded_block( base + head_off, bed_head );
        const int had = test_count_items( world, BED );
        if ( kill_is_bed ) {
            gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, kill_pos, BLOCK_STATE_AIR, false, BreakDrops::Survival );
        } else {
            place( kill_pos, BLOCK_STATE_AIR );
        }
        run( 20 );
        char label[ 96 ];
        snprintf( label, sizeof( label ), "support: %s drops exactly one bed item", name );
        check_bool( label, test_count_items( world, BED ) - had == 1 );
        snprintf( label, sizeof( label ), "support: %s foot cleared", name );
        failures += check_id( world, label, base, AIR );
        snprintf( label, sizeof( label ), "support: %s head cleared", name );
        failures += check_id( world, label, base + head_off, AIR );
    };
    bed_case( "foot break", glm::ivec3( 10, 21, 30 ), glm::ivec3( 10, 21, 30 ), true );
    bed_case( "head break", glm::ivec3( 14, 21, 30 ), glm::ivec3( 14, 21, 29 ), true );
    bed_case( "floor break", glm::ivec3( 18, 21, 30 ), glm::ivec3( 18, 20, 30 ), false );

    // --- Signs: each variant rides one support face through
    // needs_place_on_any_solid and pops when that support is removed. ---
    const Block *standing_sign_def = block_definition_get_definition( STANDING_SIGN );
    check_bool( "sign def: standing sign is a floor column",
                standing_sign_def->needs_place_on_any_solid[ FACE_TOP ] && !standing_sign_def->collides_with_player &&
                    standing_sign_def->scale.x == 8 && standing_sign_def->scale.y == 16 && standing_sign_def->offset.x == 4 );
    const Block *wall_sign_def = block_definition_get_definition( WALL_SIGN );
    check_bool( "sign def: wall sign mounts like a ladder",
                wall_sign_def->rotate_on_placement && wall_sign_def->needs_place_on_any_solid[ FACE_FRONT ] &&
                    wall_sign_def->scale.z == 2 && !wall_sign_def->collides_with_player );
    const Block *hanging_sign_def = block_definition_get_definition( OAK_HANGING_SIGN );
    check_bool( "sign def: hanging sign hangs from above",
                hanging_sign_def->needs_place_on_any_solid[ FACE_BOTTOM ] && !hanging_sign_def->collides_with_player &&
                    hanging_sign_def->rotate_on_placement );
    // The hanging sign renders and picks as board plate + two chain
    // strands (hanging_sign_boxes, yawed like the standing pair).
    BlockBox hanging_boxes[ SIGN_MAX_BOXES ];
    check_bool( "sign def: hanging sign renders board + chains",
                hanging_sign_def->is_hanging_sign && hanging_sign_boxes( hanging_boxes ) == 3 &&
                    hanging_boxes[ 0 ].scale[ 0 ] == 16 && hanging_boxes[ 0 ].scale[ 1 ] == 9 && hanging_boxes[ 0 ].offset[ 1 ] == 0 &&
                    hanging_boxes[ 1 ].scale[ 1 ] == 7 && hanging_boxes[ 2 ].offset[ 0 ] == 12 &&
                    ( hanging_boxes[ 1 ].skip_faces & ( 1u << FACE_TOP ) ) != 0 );
    check_bool( "sign def: signs waterlog instead of breaking",
                standing_sign_def->waterloggable && wall_sign_def->waterloggable && hanging_sign_def->waterloggable &&
                    standing_sign_def->breaks_in_liquid && wall_sign_def->breaks_in_liquid && hanging_sign_def->breaks_in_liquid );
    // The two forms share one item: standing names its wall variant, the
    // wall block points back, and block_item_id hands drops/pick-block the
    // standing item — wall signs stay out of the creative list.
    check_bool( "sign def: standing/wall variants paired",
                standing_sign_def->wall_variant == WALL_SIGN && wall_sign_def->standing_variant == STANDING_SIGN &&
                    block_item_id( WALL_SIGN ) == STANDING_SIGN );
    // The standing sign renders and picks as board plate + post
    // (standing_sign_boxes, yawed by block_rotate_box for the ray/outline).
    BlockBox sign_boxes[ SIGN_MAX_BOXES ];
    check_bool( "sign def: standing sign renders board + post",
                standing_sign_def->is_standing_sign && standing_sign_boxes( sign_boxes ) == 2 &&
                    sign_boxes[ 0 ].scale[ 0 ] == 16 && sign_boxes[ 0 ].scale[ 1 ] == 9 && sign_boxes[ 0 ].scale[ 2 ] == 2 &&
                    sign_boxes[ 0 ].offset[ 1 ] == 7 &&
                    sign_boxes[ 1 ].scale[ 0 ] == 2 && sign_boxes[ 1 ].scale[ 1 ] == 7 && sign_boxes[ 1 ].scale[ 2 ] == 2 &&
                    sign_boxes[ 1 ].offset[ 0 ] == 7 && sign_boxes[ 1 ].offset[ 2 ] == 7 &&
                    ( sign_boxes[ 1 ].skip_faces & ( 1u << FACE_TOP ) ) != 0 );
    // Yawed 90 the board plate spans z — the pick/outline box follows the
    // drawn orientation.
    block_rotate_box( BLOCK_ROTATE_90, &sign_boxes[ 0 ] );
    check_bool( "sign def: pick box yaws with the board",
                sign_boxes[ 0 ].scale[ 0 ] == 2 && sign_boxes[ 0 ].scale[ 2 ] == 16 && sign_boxes[ 0 ].offset[ 2 ] == 0 );

    // Lantern renders as body + lid + a bail cross (lantern_boxes — the
    // bail emits as a Flowers-channel cross, not a box); pick/outline
    // uses the lid+bail union (lantern_pick_boxes) since the cross quads
    // span ~4px on the diagonal. Lightning rod is shaft + head
    // (lightning_rod_boxes) — all axisymmetric.
    const Block *lantern_def = block_definition_get_definition( LANTERN );
    BlockBox lantern_bx[ LANTERN_MAX_BOXES ], lantern_pk[ LANTERN_MAX_BOXES ];
    check_bool( "lantern def: renders body + lid",
                lantern_def->is_lantern && lantern_boxes( lantern_bx ) == 2 &&
                    lantern_bx[ 0 ].scale[ 0 ] == 6 && lantern_bx[ 0 ].scale[ 1 ] == 7 && lantern_bx[ 0 ].offset[ 0 ] == 5 &&
                    lantern_bx[ 1 ].scale[ 0 ] == 4 && lantern_bx[ 1 ].scale[ 1 ] == 2 && lantern_bx[ 1 ].offset[ 1 ] == 7 &&
                    ( lantern_bx[ 1 ].skip_faces & ( 1u << FACE_BOTTOM ) ) != 0 );
    check_bool( "lantern def: pick box covers lid + bail",
                lantern_pick_boxes( lantern_pk ) == 2 && lantern_pk[ 1 ].scale[ 0 ] == 4 && lantern_pk[ 1 ].scale[ 1 ] == 4 &&
                    lantern_pk[ 1 ].scale[ 2 ] == 4 && lantern_pk[ 1 ].offset[ 1 ] == 7 );
    const Block *rod_def = block_definition_get_definition( LIGHTNING_ROD );
    BlockBox rod_bx[ ROD_MAX_BOXES ];
    check_bool( "rod def: renders shaft + head",
                rod_def->is_lightning_rod && lightning_rod_boxes( rod_bx ) == 2 &&
                    rod_bx[ 0 ].scale[ 0 ] == 2 && rod_bx[ 0 ].scale[ 1 ] == 12 && rod_bx[ 0 ].offset[ 0 ] == 7 &&
                    rod_bx[ 1 ].scale[ 0 ] == 4 && rod_bx[ 1 ].offset[ 1 ] == 12 &&
                    ( rod_bx[ 0 ].skip_faces & ( 1u << FACE_TOP ) ) != 0 );
    // End rod: 4x4x4 bulb base + 2x12 shaft (end_rod_boxes) — the reverse
    // of the lightning rod's shaft + head; also the iso icon pair and the
    // pick model. The def box is the 4x16x4 collision column.
    const Block *end_rod_def = block_definition_get_definition( END_ROD );
    BlockBox end_bx[ ROD_MAX_BOXES ];
    check_bool( "end rod def: renders bulb + shaft",
                end_rod_def->is_end_rod && end_rod_boxes( end_bx ) == 2 &&
                    end_bx[ 0 ].scale[ 0 ] == 4 && end_bx[ 0 ].scale[ 1 ] == 4 && end_bx[ 0 ].offset[ 0 ] == 6 &&
                    end_bx[ 1 ].scale[ 0 ] == 2 && end_bx[ 1 ].scale[ 1 ] == 12 && end_bx[ 1 ].offset[ 1 ] == 4 &&
                    ( end_bx[ 1 ].skip_faces & ( 1u << FACE_BOTTOM ) ) != 0 );
    check_bool( "end rod def: icon is the rod pair",
                block_icon_boxes( end_rod_def, end_bx ) == 2 && end_bx[ 0 ].scale[ 0 ] == 4 && end_bx[ 1 ].scale[ 0 ] == 2 );
    check_bool( "end rod def: solid 4x16x4 hitbox",
                end_rod_def->collides_with_player && end_rod_def->scale.x == 4 && end_rod_def->scale.y == 16 &&
                    end_rod_def->offset.x == 6 );

    // Dragon egg: an eight-slice stepped shape, narrow at the foot/tip and
    // widest at the equator. The item icon uses the same boxes instead of
    // the old flat cross-quad sprite.
    const Block *dragon_egg_def = block_definition_get_definition( DRAGON_EGG );
    BlockBox egg_bx[ DRAGON_EGG_MAX_BOXES ];
    check_bool( "dragon egg def: renders eight stepped slices",
                dragon_egg_def->is_dragon_egg && dragon_egg_boxes( egg_bx ) == DRAGON_EGG_MAX_BOXES &&
                    egg_bx[ 0 ].scale[ 0 ] == 6 && egg_bx[ 0 ].offset[ 0 ] == 5 && egg_bx[ 0 ].offset[ 1 ] == 0 &&
                    egg_bx[ 2 ].scale[ 0 ] == 14 && egg_bx[ 2 ].scale[ 1 ] == 5 && egg_bx[ 2 ].offset[ 0 ] == 1 &&
                    egg_bx[ 7 ].scale[ 0 ] == 4 && egg_bx[ 7 ].offset[ 1 ] == 15 );
    check_bool( "dragon egg def: icon is the stepped egg",
                dragon_egg_def->icon_is_isometric && block_icon_boxes( dragon_egg_def, egg_bx ) == DRAGON_EGG_MAX_BOXES );
    const glm::ivec3 egg_pos( 20, 11, 30 );
    world.set_loaded_block( egg_pos, { DRAGON_EGG, 0, 0, DRAGON_EGG, 0 } );
    glm::ivec3 egg_hit( -1, -1, -1 );
    int egg_face = -1;
    check_bool( "dragon egg ray: foot centre hits",
                RayTraversal::find_block_from_to( world, glm::dvec3( 18.5, 11.0 + 0.5 / 16.0, 30.5 ), glm::dvec3( 22.5, 11.0 + 0.5 / 16.0, 30.5 ),
                                                  egg_hit, &egg_face ) &&
                    egg_hit == egg_pos );
    egg_hit = glm::ivec3( -1, -1, -1 );
    check_bool( "dragon egg ray: beside the narrow foot misses",
                !RayTraversal::find_block_from_to( world, glm::dvec3( 18.5, 11.0 + 0.5 / 16.0, 30.5 + 4.0 / 16.0 ),
                                                   glm::dvec3( 22.5, 11.0 + 0.5 / 16.0, 30.5 + 4.0 / 16.0 ), egg_hit, &egg_face ) );
    egg_hit = glm::ivec3( -1, -1, -1 );
    check_bool( "dragon egg ray: tip centre hits",
                RayTraversal::find_block_from_to( world, glm::dvec3( 18.5, 11.0 + 15.5 / 16.0, 30.5 ), glm::dvec3( 22.5, 11.0 + 15.5 / 16.0, 30.5 ),
                                                  egg_hit, &egg_face ) &&
                    egg_hit == egg_pos );
    egg_hit = glm::ivec3( -1, -1, -1 );
    check_bool( "dragon egg ray: beside the narrow tip misses",
                !RayTraversal::find_block_from_to( world, glm::dvec3( 18.5, 11.0 + 15.5 / 16.0, 30.5 + 3.0 / 16.0 ),
                                                   glm::dvec3( 22.5, 11.0 + 15.5 / 16.0, 30.5 + 3.0 / 16.0 ), egg_hit, &egg_face ) );
    // Fire picks/outlines cover the region the fire texture draws: both
    // fires' crossed quads span the full cell and the tallest flipbook
    // frames end 1px below the top (16x15x16).
    const Block *fire_def = block_definition_get_definition( FIRE );
    const Block *soul_fire_def = block_definition_get_definition( SOUL_FIRE );
    BlockBox fire_bx[ FENCE_MAX_BOXES ];
    check_bool( "fire: pick box covers the drawn flames",
                fire_pick_boxes( fire_def, fire_bx ) == 1 && fire_bx[ 0 ].scale[ 0 ] == 16 && fire_bx[ 0 ].scale[ 1 ] == 15 &&
                    fire_bx[ 0 ].scale[ 2 ] == 16 && fire_bx[ 0 ].offset[ 0 ] == 0 && fire_bx[ 0 ].offset[ 1 ] == 0 &&
                    fire_bx[ 0 ].offset[ 2 ] == 0 && fire_bx[ 0 ].skip_faces == 0 );
    check_bool( "fire: soul fire pick box matches fire's",
                fire_pick_boxes( soul_fire_def, fire_bx ) == 1 && fire_bx[ 0 ].scale[ 0 ] == 16 && fire_bx[ 0 ].scale[ 1 ] == 15 &&
                    fire_bx[ 0 ].scale[ 2 ] == 16 && fire_bx[ 0 ].offset[ 0 ] == 0 && fire_bx[ 0 ].offset[ 1 ] == 0 &&
                    fire_bx[ 0 ].offset[ 2 ] == 0 && fire_bx[ 0 ].skip_faces == 0 );
    check_bool( "fire: FIRE and SOUL_FIRE are fire, campfires aren't",
                block_is_fire( FIRE ) && block_is_fire( SOUL_FIRE ) && !block_is_fire( CAMPFIRE ) && !block_is_fire( SOUL_CAMPFIRE ) );
    {
        // Raycast: the box only reaches y 15/16 — a horizontal ray at
        // y+0.5 hits the flames, one at y+0.95 clears the top; a downward
        // ray stops on the top face (hit_t 0.5625 of the 2-block drop).
        world.set_loaded_block( glm::ivec3( 30, 10, 40 ), stone );
        world.set_loaded_block( glm::ivec3( 30, 11, 40 ), { FIRE, 0, 0, FIRE, 0 } );
        glm::ivec3 out( -1, -1, -1 );
        int which_face = -1;
        double hit_t = -1.0;
        check_bool( "fire ray: horizontal ray through the flames hits",
                    RayTraversal::find_block_from_to( world, glm::dvec3( 28.5, 11.5, 40.5 ), glm::dvec3( 32.5, 11.5, 40.5 ), out, &which_face ) &&
                        out == glm::ivec3( 30, 11, 40 ) );
        check_bool( "fire ray: horizontal ray above the flames misses",
                    !RayTraversal::find_block_from_to( world, glm::dvec3( 28.5, 11.95, 40.5 ), glm::dvec3( 32.5, 11.95, 40.5 ), out, &which_face ) );
        check_bool( "fire ray: downward ray hits the flames' top",
                    RayTraversal::find_block_from_to( world, glm::dvec3( 30.5, 12.5, 40.5 ), glm::dvec3( 30.5, 10.5, 40.5 ), out, &which_face, 0, &hit_t ) &&
                        out == glm::ivec3( 30, 11, 40 ) && which_face == FACE_TOP && fabs( hit_t - 0.5625 ) < 0.001 );
        // Soul fire picks through the same 16x15x16 box — the downward
        // ray stops on the same 15/16 top.
        world.set_loaded_block( glm::ivec3( 30, 11, 40 ), { SOUL_FIRE, 0, 0, SOUL_FIRE, 0 } );
        check_bool( "fire ray: soul fire downward ray hits the flames' top",
                    RayTraversal::find_block_from_to( world, glm::dvec3( 30.5, 12.5, 40.5 ), glm::dvec3( 30.5, 10.5, 40.5 ), out, &which_face, 0, &hit_t ) &&
                        out == glm::ivec3( 30, 11, 40 ) && which_face == FACE_TOP && fabs( hit_t - 0.5625 ) < 0.001 );
        check_bool( "fire ray: soul fire ray above the flames misses",
                    !RayTraversal::find_block_from_to( world, glm::dvec3( 28.5, 11.95, 40.5 ), glm::dvec3( 32.5, 11.95, 40.5 ), out, &which_face ) );
        world.set_loaded_block( glm::ivec3( 30, 11, 40 ), BLOCK_STATE_AIR );
    }

    // The emit must not let a box inherit a previous box's skip_faces:
    // the rod head keeps its top/bottom caps despite the shaft's
    // buried-cap skips.
    {
        BlockState rod_state = { LIGHTNING_ROD, 0, 0, LIGHTNING_ROD, 0 };
        BlockEmitParams emit = {};
        emit.block = rod_def;
        emit.state = &rod_state;
        emit.mesh_x = emit.mesh_y = emit.mesh_z = 1;
        for ( int f = 0; f < NUM_FACES_IN_CUBE; f++ ) {
            emit.packed_lighting[ f ] = NO_LIGHT_BRIGHT;
        }
        emit.cull_against_neighbors = false;
        struct EmitBuf {
            BlockCoords buf[ 4 ];
            int n = 0;
        } own_out, cross_out;
        auto buf_alloc = []( void *ctx ) -> BlockCoords * {
            EmitBuf &b = *static_cast<EmitBuf *>( ctx );
            return b.n < 4 ? &b.buf[ b.n++ ] : nullptr;
        };
        const BlockEmitSink sink = { &own_out, buf_alloc, &cross_out, buf_alloc };
        int extra = -1;
        const int count = block_emit_count( emit, &extra );
        check_bool( "rod emit: two channel-1 instances, no cross", count == 2 && extra == 0 );
        block_emit_cell( emit, sink );
        check_bool( "rod emit: head keeps its caps",
                    own_out.n == 2 && own_out.buf[ 1 ].packed_lighting[ FACE_TOP ] != NO_LIGHT_NO_DRAW &&
                        own_out.buf[ 1 ].packed_lighting[ FACE_BOTTOM ] != NO_LIGHT_NO_DRAW );
        check_bool( "rod emit: shaft top cap skipped",
                    own_out.buf[ 0 ].packed_lighting[ FACE_TOP ] == NO_LIGHT_NO_DRAW );
        check_bool( "rod emit: shaft bottom drawn without support cull",
                    own_out.buf[ 0 ].packed_lighting[ FACE_BOTTOM ] != NO_LIGHT_NO_DRAW );
        // The shaft's bottom sits coplanar on the support: cull it only
        // when the block below's top face is opaque — through glass the
        // underside must draw (same rule as the rail underside).
        emit.cull_against_neighbors = true;
        emit.nb.at( 0, -1, 0 ) = { STONE, 0, 0, STONE, 0 };
        own_out.n = cross_out.n = 0;
        block_emit_cell( emit, sink );
        check_bool( "rod emit: shaft bottom culled on opaque support",
                    own_out.n == 2 && own_out.buf[ 0 ].packed_lighting[ FACE_BOTTOM ] == NO_LIGHT_NO_DRAW );
        emit.nb.at( 0, -1, 0 ) = { GLASS, 0, 0, GLASS, 0 };
        own_out.n = cross_out.n = 0;
        block_emit_cell( emit, sink );
        check_bool( "rod emit: shaft bottom drawn over glass",
                    own_out.n == 2 && own_out.buf[ 0 ].packed_lighting[ FACE_BOTTOM ] != NO_LIGHT_NO_DRAW );
        emit.cull_against_neighbors = false;
        emit.nb.at( 0, -1, 0 ) = { AIR, 0, 0, AIR, 0 };
        // The lantern's bail emits as an add-on on the second channel —
        // a cross, not a solid channel-1 box.
        BlockState lantern_state = { LANTERN, 0, 0, LANTERN, 0 };
        emit.block = lantern_def;
        emit.state = &lantern_state;
        own_out.n = cross_out.n = 0;
        const int lcount = block_emit_count( emit, &extra );
        check_bool( "lantern emit: body + lid on channel 1, bail cross on 2", lcount == 2 && extra == 1 );
        block_emit_cell( emit, sink );
        // The cross sits at half-pixel bounds [6.5,9,6.5]-[9.5,11,9.5]
        // (1/32-unit fields) so the quads centre on the block axis.
        check_bool( "lantern emit: bail is a cross on channel 2",
                    own_out.n == 2 && cross_out.n == 1 && cross_out.buf[ 0 ].face[ FACE_BACK ] == lantern_def->textures[ FACE_BACK ] &&
                        cross_out.buf[ 0 ].offset_x == 13 && cross_out.buf[ 0 ].offset_y == 18 &&
                        ( cross_out.buf[ 0 ].face_shift & BLOCK_COORDS_HALF_PIXEL ) != 0 );
    }
    {
        bool standing_listed = false, wall_listed = false;
        for ( unsigned int i = 0; i < CREATIVE_BLOCK_COUNT; i++ ) {
            standing_listed |= CREATIVE_BLOCKS[ i ] == STANDING_SIGN;
            wall_listed |= CREATIVE_BLOCKS[ i ] == WALL_SIGN;
        }
        check_bool( "sign def: standing listed, wall hidden in creative", standing_listed && !wall_listed );
    }

    // Wall sign (rotation 0: plate hugs -z, support at z-1 like a ladder);
    // the shared item means the drop is the standing sign's item.
    world.set_loaded_block( glm::ivec3( 34, 10, 30 ), stone );
    world.set_loaded_block( glm::ivec3( 34, 10, 31 ), { WALL_SIGN, 0, 0, WALL_SIGN, 0 } );
    before = test_count_items( world, STANDING_SIGN );
    place( glm::ivec3( 34, 10, 30 ), BLOCK_STATE_AIR );
    run( 20 );
    check_bool( "support: wall sign dropped once", test_count_items( world, STANDING_SIGN ) - before == 1 );
    failures += check_id( world, "support: wall sign cell cleared", glm::ivec3( 34, 10, 31 ), AIR );

    // Standing sign sits on the floor cell below.
    world.set_loaded_block( glm::ivec3( 38, 10, 30 ), stone );
    world.set_loaded_block( glm::ivec3( 38, 11, 30 ), { STANDING_SIGN, 0, 0, STANDING_SIGN, 0 } );
    before = test_count_items( world, STANDING_SIGN );
    place( glm::ivec3( 38, 10, 30 ), BLOCK_STATE_AIR );
    run( 20 );
    check_bool( "support: standing sign dropped once", test_count_items( world, STANDING_SIGN ) - before == 1 );
    failures += check_id( world, "support: standing sign cell cleared", glm::ivec3( 38, 11, 30 ), AIR );

    // Hanging sign needs the block above (needs bottom => support at +y).
    world.set_loaded_block( glm::ivec3( 42, 10, 30 ), stone );
    world.set_loaded_block( glm::ivec3( 42, 9, 30 ), { OAK_HANGING_SIGN, 0, 0, OAK_HANGING_SIGN, 0 } );
    before = test_count_items( world, OAK_HANGING_SIGN );
    place( glm::ivec3( 42, 10, 30 ), BLOCK_STATE_AIR );
    run( 20 );
    check_bool( "support: hanging sign dropped once", test_count_items( world, OAK_HANGING_SIGN ) - before == 1 );
    failures += check_id( world, "support: hanging sign cell cleared", glm::ivec3( 42, 9, 30 ), AIR );

    // --- Creative: support loss spawns nothing. ---
    gs.game_mode = GameMode_Creative;
    world.set_loaded_block( glm::ivec3( 30, 10, 30 ), stone );
    world.set_loaded_block( glm::ivec3( 30, 11, 30 ), { TORCH, 0, 0, TORCH, 0 } );
    before = test_count_items( world, TORCH );
    place( glm::ivec3( 30, 10, 30 ), BLOCK_STATE_AIR );
    run( 20 );
    check_bool( "support: creative torch drops nothing", test_count_items( world, TORCH ) - before == 0 );
    return failures;
}

// Sapling growth: tree_grow_try writes the shared tree shapes; the shape is
// a pure function of position, natural leaves are used, and bad placements
// fail cleanly.
int test_sapling_grow( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    RepGameState &gs = *new RepGameState( );
    gs.tick_number = 0;
    gs.game_mode = GameMode_Survival;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;
    int failures = 0;
    auto check_bool = [ & ]( const char *name, bool cond ) {
        pr_test( "  %-55s %s", name, cond ? "PASS" : "FAIL" );
        if ( !cond ) {
            failures++;
        }
    };
    const BlockState grass = { GRASS, 0, 0, GRASS, 0 };
    const BlockState stone = { STONE, 0, 0, STONE, 0 };
    const BlockState sapling = { OAK_SAPLING, 0, 0, OAK_SAPLING, 0 };

    // --- Oak on grass under open sky. ---
    const glm::ivec3 pos( 10, 11, 10 );
    world.set_loaded_block( pos + glm::ivec3( 0, -1, 0 ), grass );
    world.set_loaded_block( pos, sapling );
    check_bool( "grow: oak sapling grows", tree_grow_try( gs, pos ) );
    check_bool( "grow: sapling cell is now a log", world.get_loaded_block( pos ).id == OAK_LOG );
    // Trunk column: logs up through the spec's height.
    TreeSpec spec;
    check_bool( "grow: oak spec resolved", tree_spec_for_sapling( OAK_SAPLING, pos, &spec ) );
    bool trunk_ok = world.get_loaded_block( pos + glm::ivec3( 0, spec.trunk_h - 1, 0 ) ).id == OAK_LOG;
    check_bool( "grow: trunk column filled with logs", trunk_ok );
    bool natural_leaf_found = false;
    for ( int dy = spec.trunk_h - 3; dy <= spec.trunk_h + 2 && !natural_leaf_found; dy++ ) {
        for ( int dx = -spec.canopy_r; dx <= spec.canopy_r && !natural_leaf_found; dx++ ) {
            for ( int dz = -spec.canopy_r; dz <= spec.canopy_r && !natural_leaf_found; dz++ ) {
                if ( world.get_loaded_block( pos + glm::ivec3( dx, dy, dz ) ).id == OAK_LEAVES ) {
                    natural_leaf_found = true;
                }
            }
        }
    }
    check_bool( "grow: canopy uses natural (not persistent) leaves", natural_leaf_found );

    // --- Determinism: snapshot, replant at the same position, regrow. ---
    std::vector<BlockID> first_ids;
    const glm::ivec3 lo( -5, 0, -5 ), hi( 5, spec.trunk_h + 5, 5 );
    for ( int x = lo.x; x <= hi.x; x++ ) {
        for ( int y = lo.y; y <= hi.y; y++ ) {
            for ( int z = lo.z; z <= hi.z; z++ ) {
                first_ids.push_back( world.get_loaded_block( pos + glm::ivec3( x, y, z ) ).id );
            }
        }
    }
    for ( int x = lo.x; x <= hi.x; x++ ) {
        for ( int y = lo.y; y <= hi.y; y++ ) {
            for ( int z = lo.z; z <= hi.z; z++ ) {
                world.set_loaded_block( pos + glm::ivec3( x, y, z ), BLOCK_STATE_AIR );
            }
        }
    }
    world.set_loaded_block( pos + glm::ivec3( 0, -1, 0 ), grass );
    world.set_loaded_block( pos, sapling );
    check_bool( "grow: replanted oak grows again", tree_grow_try( gs, pos ) );
    bool same = true;
    int idx = 0;
    for ( int x = lo.x; x <= hi.x; x++ ) {
        for ( int y = lo.y; y <= hi.y; y++ ) {
            for ( int z = lo.z; z <= hi.z; z++ ) {
                if ( world.get_loaded_block( pos + glm::ivec3( x, y, z ) ).id != first_ids[ idx++ ] ) {
                    same = false;
                }
            }
        }
    }
    check_bool( "grow: same position writes the same cells", same );

    // --- Rejections. ---
    // Stone under the sapling: no soil.
    const glm::ivec3 bad_soil( 30, 11, 30 );
    world.set_loaded_block( bad_soil + glm::ivec3( 0, -1, 0 ), stone );
    world.set_loaded_block( bad_soil, sapling );
    check_bool( "grow: stone underneath fails", !tree_grow_try( gs, bad_soil ) );
    // A stone cell inside the future trunk.
    const glm::ivec3 blocked( 40, 11, 40 );
    world.set_loaded_block( blocked + glm::ivec3( 0, -1, 0 ), grass );
    world.set_loaded_block( blocked, sapling );
    world.set_loaded_block( blocked + glm::ivec3( 0, 2, 0 ), stone );
    check_bool( "grow: blocked trunk fails", !tree_grow_try( gs, blocked ) );
    // Bamboo never grows into a tree.
    check_bool( "grow: bamboo returns false", !tree_spec_for_sapling( BAMBOO_SAPLING, pos, &spec ) );
    const glm::ivec3 bamboo( 50, 11, 50 );
    world.set_loaded_block( bamboo + glm::ivec3( 0, -1, 0 ), grass );
    world.set_loaded_block( bamboo, { BAMBOO_SAPLING, 0, 0, BAMBOO_SAPLING, 0 } );
    check_bool( "grow: bamboo sapling fails", !tree_grow_try( gs, bamboo ) );
    return failures;
}

// Bamboo column growth: the shoot converts on soil (or stacked on more
// bamboo — the worldgen decor path) and the column's top stacks segments
// into air under a hashed 11-16 cap. Leaf tiers ride in rotation:
// top large (2), second small (1), deeper none (0).
int test_bamboo_grow( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    RepGameState &gs = *new RepGameState( );
    gs.tick_number = 0;
    gs.game_mode = GameMode_Survival;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;
    int failures = 0;
    auto check_bool = [ & ]( const char *name, bool cond ) {
        pr_test( "  %-55s %s", name, cond ? "PASS" : "FAIL" );
        if ( !cond ) {
            failures++;
        }
    };
    const BlockState grass = { GRASS, 0, 0, GRASS, 0 };
    const BlockState stone = { STONE, 0, 0, STONE, 0 };

    // --- Shoot converts and a small column pops. ---
    const glm::ivec3 pos( 10, 11, 10 );
    world.set_loaded_block( pos + glm::ivec3( 0, -1, 0 ), grass );
    world.set_loaded_block( pos, { BAMBOO_SAPLING, 0, 0, BAMBOO_SAPLING, 0 } );
    check_bool( "bamboo: shoot converts and grows", bamboo_grow_try( gs, pos, 3 ) );
    check_bool( "bamboo: shoot cell is bamboo", world.get_loaded_block( pos ).id == BAMBOO );
    check_bool( "bamboo: column grew 3 more", world.get_loaded_block( pos + glm::ivec3( 0, 3, 0 ) ).id == BAMBOO );
    check_bool( "bamboo: growth stopped at 4", world.get_loaded_block( pos + glm::ivec3( 0, 4, 0 ) ).id == AIR );
    check_bool( "bamboo: top tier is large", world.get_loaded_block( pos + glm::ivec3( 0, 3, 0 ) ).rotation == 2 );
    check_bool( "bamboo: second tier is small", world.get_loaded_block( pos + glm::ivec3( 0, 2, 0 ) ).rotation == 1 );
    check_bool( "bamboo: deeper tier is none", world.get_loaded_block( pos + glm::ivec3( 0, 1, 0 ) ).rotation == 0 );

    // --- Top grows one segment per call, demoting the old tip. ---
    check_bool( "bamboo: top grows one", bamboo_grow_try( gs, pos + glm::ivec3( 0, 3, 0 ), 1 ) );
    check_bool( "bamboo: column is 5", world.get_loaded_block( pos + glm::ivec3( 0, 4, 0 ) ).id == BAMBOO );
    check_bool( "bamboo: new top is large", world.get_loaded_block( pos + glm::ivec3( 0, 4, 0 ) ).rotation == 2 );
    check_bool( "bamboo: old top demoted", world.get_loaded_block( pos + glm::ivec3( 0, 3, 0 ) ).rotation == 1 );
    check_bool( "bamboo: old second cleared", world.get_loaded_block( pos + glm::ivec3( 0, 2, 0 ) ).rotation == 0 );

    // --- Bonemeal-style call on an interior cell still grows the top. ---
    check_bool( "bamboo: interior call grows top", bamboo_grow_try( gs, pos, 1 ) );
    check_bool( "bamboo: column is 6", world.get_loaded_block( pos + glm::ivec3( 0, 5, 0 ) ).id == BAMBOO );

    // --- Bad ground and a covered top fail. ---
    const glm::ivec3 bad( 30, 11, 30 );
    world.set_loaded_block( bad + glm::ivec3( 0, -1, 0 ), stone );
    world.set_loaded_block( bad, { BAMBOO_SAPLING, 0, 0, BAMBOO_SAPLING, 0 } );
    check_bool( "bamboo: shoot on stone fails", !bamboo_grow_try( gs, bad, 3 ) );
    check_bool( "bamboo: shoot unchanged", world.get_loaded_block( bad ).id == BAMBOO_SAPLING );
    const glm::ivec3 covered( 40, 11, 40 );
    world.set_loaded_block( covered + glm::ivec3( 0, -1, 0 ), grass );
    world.set_loaded_block( covered, { BAMBOO, 0, 0, BAMBOO, 0 } );
    world.set_loaded_block( covered + glm::ivec3( 0, 1, 0 ), stone );
    check_bool( "bamboo: covered top fails", !bamboo_grow_try( gs, covered, 1 ) );

    // --- The hashed cap is at most 16: a 16-tall column never grows. ---
    const glm::ivec3 tall( 50, 11, 50 );
    world.set_loaded_block( tall + glm::ivec3( 0, -1, 0 ), grass );
    for ( int i = 0; i < 16; i++ ) {
        world.set_loaded_block( tall + glm::ivec3( 0, i, 0 ), { BAMBOO, 0, 0, BAMBOO, 0 } );
    }
    check_bool( "bamboo: 16-tall column is capped", !bamboo_grow_try( gs, tall + glm::ivec3( 0, 15, 0 ), 2 ) );

    // --- Worldgen's stacked shoots convert bottom-up. ---
    const glm::ivec3 stacked( 60, 11, 60 );
    world.set_loaded_block( stacked + glm::ivec3( 0, -1, 0 ), grass );
    world.set_loaded_block( stacked, { BAMBOO_SAPLING, 0, 0, BAMBOO_SAPLING, 0 } );
    world.set_loaded_block( stacked + glm::ivec3( 0, 1, 0 ), { BAMBOO_SAPLING, 0, 0, BAMBOO_SAPLING, 0 } );
    check_bool( "bamboo: stacked shoot converts", bamboo_grow_try( gs, stacked, 0 ) );
    check_bool( "bamboo: bottom is bamboo", world.get_loaded_block( stacked ).id == BAMBOO );
    check_bool( "bamboo: upper shoot untouched", world.get_loaded_block( stacked + glm::ivec3( 0, 1, 0 ) ).id == BAMBOO_SAPLING );
    check_bool( "bamboo: upper converts on stalk", bamboo_grow_try( gs, stacked + glm::ivec3( 0, 1, 0 ), 0 ) );
    check_bool( "bamboo: column continues", world.get_loaded_block( stacked + glm::ivec3( 0, 1, 0 ) ).id == BAMBOO );

    // --- Def boxes: the shoot's pick box is a thin sprout, not the full
    // cell; the stalk is its own 4px box. ---
    const Block *shoot_def = block_definition_get_definition( BAMBOO_SAPLING );
    check_bool( "bamboo: shoot pick box is thin", shoot_def->scale.x == 6 && shoot_def->scale.y == 14 && shoot_def->offset.x == 5 );

    // --- Placement validity: stalk on stalk, stalk on shoot, floating. ---
    const glm::ivec3 sup( 55, 11, 55 );
    world.set_loaded_block( sup + glm::ivec3( 0, -1, 0 ), grass );
    world.set_loaded_block( sup, { BAMBOO, 0, 0, BAMBOO, 0 } );
    const BlockState stalk = { BAMBOO, 0, 0, BAMBOO, 0 };
    const BlockState shoot = { BAMBOO_SAPLING, 0, 0, BAMBOO_SAPLING, 0 };
    check_bool( "bamboo: stalk on stalk is valid", player_placement_valid( world, sup + glm::ivec3( 0, 1, 0 ), stalk ) );
    check_bool( "bamboo: shoot on stalk is valid", player_placement_valid( world, sup + glm::ivec3( 0, 1, 0 ), shoot ) );
    world.set_loaded_block( sup + glm::ivec3( 0, 1, 0 ), shoot );
    check_bool( "bamboo: stalk on shoot is valid", player_placement_valid( world, sup + glm::ivec3( 0, 2, 0 ), stalk ) );
    // Mid-air in the loaded chunk: nothing colliding or bamboo below.
    check_bool( "bamboo: floating stalk is invalid", !player_placement_valid( world, glm::ivec3( 20, 20, 20 ), stalk ) );

    // --- Emit: the stalk is the block's own instance; a tiered cell also
    // drops a leaf cross on the sink's second channel. ---
    const Block *bamboo_def = block_definition_get_definition( BAMBOO );
    BlockState leafy = { BAMBOO, 2, 0, BAMBOO, 0 };
    BlockEmitParams emit = {};
    emit.block = bamboo_def;
    emit.state = &leafy;
    emit.mesh_x = emit.mesh_y = emit.mesh_z = 1;
    for ( int f = 0; f < NUM_FACES_IN_CUBE; f++ ) {
        emit.packed_lighting[ f ] = NO_LIGHT_BRIGHT;
    }
    emit.fluid_corners = FLUID_CORNERS_FLAT;
    emit.cull_against_neighbors = false;
    int extra = -1;
    const int own_count = block_emit_count( emit, &extra );
    check_bool( "emit: stalk is one instance", own_count == 1 );
    check_bool( "emit: tier 2 reserves a leaf cross", extra == 1 );
    struct EmitBuf {
        BlockCoords buf[ 4 ];
        int n = 0;
    } own_out, leaf_out;
    auto buf_alloc = []( void *ctx ) -> BlockCoords * {
        EmitBuf &b = *static_cast<EmitBuf *>( ctx );
        return b.n < 4 ? &b.buf[ b.n++ ] : nullptr;
    };
    const BlockEmitSink sink = { &own_out, buf_alloc, &leaf_out, buf_alloc };
    block_emit_cell( emit, sink );
    check_bool( "emit: one stalk instance", own_out.n == 1 );
    check_bool( "emit: one leaf cross instance", leaf_out.n == 1 );
    if ( own_out.n == 1 ) {
        check_bool( "emit: stalk box is thin", own_out.buf[ 0 ].scale_x == 4 && own_out.buf[ 0 ].offset_x == 6 );
        check_bool( "emit: stalk bottom cap culled", own_out.buf[ 0 ].packed_lighting[ FACE_BOTTOM ] == NO_LIGHT_NO_DRAW );
    }
    if ( leaf_out.n == 1 ) {
        check_bool( "emit: large leaf is a full cross", leaf_out.buf[ 0 ].scale_x == 16 && leaf_out.buf[ 0 ].scale_z == 16 );
        check_bool( "emit: leaf uses the def's top tile", leaf_out.buf[ 0 ].face[ FACE_BACK ] == bamboo_def->textures[ FACE_TOP ] );
    }
    // A bare stalk emits no leaf instance.
    BlockState bare = { BAMBOO, 0, 0, BAMBOO, 0 };
    emit.state = &bare;
    own_out.n = leaf_out.n = 0;
    int bare_extra = -1;
    block_emit_count( emit, &bare_extra );
    check_bool( "emit: bare stalk reserves no leaf", bare_extra == 0 );
    block_emit_cell( emit, sink );
    check_bool( "emit: bare emits no leaf", leaf_out.n == 0 && own_out.n == 1 );
    return failures;
}

// Placing natural leaves from the hotbar writes the persistent variant;
// block_item_id maps persistent blocks back to the natural leaf item.
int test_leaf_placement( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    RepGameState &gs = *new RepGameState( );
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;
    int failures = 0;
    auto check_bool = [ & ]( const char *name, bool cond ) {
        pr_test( "  %-55s %s", name, cond ? "PASS" : "FAIL" );
        if ( !cond ) {
            failures++;
        }
    };
    check_bool( "place: natural leaf maps to persistent", block_placed_leaf_id( OAK_LEAVES ) == OAK_LEAVES_PERSISTENT );
    check_bool( "place: persistent leaf maps to natural item", block_item_id( OAK_LEAVES_PERSISTENT ) == OAK_LEAVES );
    check_bool( "place: natural leaf is a leaf", block_is_leaf( OAK_LEAVES ) );
    check_bool( "place: persistent leaf is a leaf", block_is_leaf( OAK_LEAVES_PERSISTENT ) );
    check_bool( "place: persistent is not natural", !block_is_natural_leaf( block_definition_get_definition( OAK_LEAVES_PERSISTENT ) ) );

    // The hotbar path runs the item through block_placed_leaf_id before the
    // queued write — replicate that and land it through the normal event.
    const BlockID placed_id = block_placed_leaf_id( OAK_LEAVES );
    const glm::ivec3 pos( 10, 11, 10 );
    world.set_loaded_block( pos + glm::ivec3( 0, -1, 0 ), { STONE, 0, 0, STONE, 0 } );
    gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos, BlockState{ placed_id, 0, 0, placed_id, 0 }, false );
    const glm::ivec3 pos2( 12, 11, 10 );
    gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos2, BlockState{ OAK_LEAVES, 0, 0, OAK_LEAVES, 0 }, false );
    gs.tick_number++;
    repgame_drain_block_updates( gs );
    failures += check_id( world, "place: cell holds persistent leaves", pos, OAK_LEAVES_PERSISTENT );
    failures += check_id( world, "place: natural id lands as-is", pos2, OAK_LEAVES );
    return failures;
}

// Shears harvest the leaf item itself; bone meal grows a sapling instantly
// and consumes one in survival.
int test_shears_bonemeal( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    RepGameState &gs = *new RepGameState( );
    gs.tick_number = 0;
    gs.game_mode = GameMode_Survival;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    test_setup_inventories( gs );
    World &world = gs.world;
    int failures = 0;
    auto check_bool = [ & ]( const char *name, bool cond ) {
        pr_test( "  %-55s %s", name, cond ? "PASS" : "FAIL" );
        if ( !cond ) {
            failures++;
        }
    };

    // Shears: the player path calls break_drops with force_item = the leaf
    // item (block_item_id maps both variants to the natural one).
    world.set_loaded_block( glm::ivec3( 10, 11, 10 ), { OAK_LEAVES_PERSISTENT, 0, 0, OAK_LEAVES_PERSISTENT, 0 } );
    const int had_leaves = test_count_items( world, OAK_LEAVES );
    break_drops( gs, glm::ivec3( 10, 11, 10 ), BlockState{ OAK_LEAVES_PERSISTENT, 0, 0, OAK_LEAVES_PERSISTENT, 0 }, block_item_id( OAK_LEAVES_PERSISTENT ) );
    check_bool( "shears: leaf item dropped", test_count_items( world, OAK_LEAVES ) - had_leaves == 1 );

    // Bone meal: grows the sapling immediately and consumes one.
    gs.hotbar.addItemWithQuantity( BONE_MEAL, 3, true );
    const glm::ivec3 pos( 20, 11, 20 );
    world.set_loaded_block( pos + glm::ivec3( 0, -1, 0 ), { GRASS, 0, 0, GRASS, 0 } );
    world.set_loaded_block( pos, { BIRCH_SAPLING, 0, 0, BIRCH_SAPLING, 0 } );
    check_bool( "bonemeal: sapling grows", tree_grow_try( gs, pos ) );
    check_bool( "bonemeal: trunk wrote logs", world.get_loaded_block( pos ).id == BIRCH_LOG );
    check_bool( "bonemeal: one consumed", gs.hotbar.consumeSelected( 1 ) && gs.hotbar.getSelectedQuantity( ) == 2 );
    return failures;
}
// Grass lifecycle (World::grass_random_tick — the sampler calls it per
// sampled grass-family cell; the test drives it directly since looping the
// full process_random_ticks over MAX_LOADED_CHUNKS is too slow): covered
// grass dies to dirt, open grass spreads to uncovered dirt in reach
// (±1 xz, -3..+1 y), snowy grass spreads plain grass, mycelium spreads
// mycelium.
int test_grass( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    RepGameState &gs = *new RepGameState( );
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;
    int failures = 0;
    auto check_bool = [ & ]( const char *name, bool cond ) {
        pr_test( "  %-55s %s", name, cond ? "PASS" : "FAIL" );
        if ( !cond ) {
            failures++;
        }
    };
    const BlockState grass = { GRASS, 0, 0, GRASS, 0 };
    const BlockState dirt = { DIRT, 0, 0, DIRT, 0 };
    const BlockState stone = { STONE, 0, 0, STONE, 0 };
    const BlockState mycelium = { MYCELIUM, 0, 0, MYCELIUM, 0 };
    const BlockState snowy = { SNOWY_GRASS, 0, 0, SNOWY_GRASS, 0 };

    // Covered grass dies deterministically — the death path has no roll.
    const glm::ivec3 covered_src( 10, 10, 10 );
    world.set_loaded_block( covered_src, grass );
    world.set_loaded_block( covered_src + glm::ivec3( 0, 1, 0 ), stone );
    world.grass_random_tick( gs, covered_src, grass );
    failures += check_id( world, "grass: covered grass dies to dirt", covered_src, DIRT );

    // Open grass survives its tick (spread picks land on air here).
    const glm::ivec3 open_src( 20, 10, 20 );
    world.set_loaded_block( open_src, grass );
    world.grass_random_tick( gs, open_src, grass );
    failures += check_id( world, "grass: open grass survives", open_src, GRASS );

    // Cover means light-opaque (casts_shadow), not just a block above: a
    // torch or a leaf canopy shades but never kills the grass under it.
    const BlockState torch = { TORCH, 0, 0, TORCH, 0 };
    const glm::ivec3 torch_src( 20, 14, 20 );
    world.set_loaded_block( torch_src, grass );
    world.set_loaded_block( torch_src + glm::ivec3( 0, 1, 0 ), torch );
    world.grass_random_tick( gs, torch_src, grass );
    failures += check_id( world, "grass: torch overhead doesn't kill", torch_src, GRASS );

    const BlockState leaves = { OAK_LEAVES, 0, 0, OAK_LEAVES, 0 };
    const glm::ivec3 leaves_src( 20, 18, 20 );
    world.set_loaded_block( leaves_src, grass );
    world.set_loaded_block( leaves_src + glm::ivec3( 0, 1, 0 ), leaves );
    world.grass_random_tick( gs, leaves_src, grass );
    failures += check_id( world, "grass: leaf canopy doesn't kill", leaves_src, GRASS );

    // A fluid cell above is cover too (MC's opacity-3 water): source and
    // flowing cells both kill, and so does a waterlogged cell.
    const glm::ivec3 water_src( 20, 22, 20 );
    world.set_loaded_block( water_src, grass );
    world.set_loaded_block( water_src + glm::ivec3( 0, 1, 0 ), { WATER, 0, 0, WATER, 0 } );
    world.grass_random_tick( gs, water_src, grass );
    failures += check_id( world, "grass: underwater grass dies", water_src, DIRT );

    const glm::ivec3 flow_src( 20, 26, 20 );
    world.set_loaded_block( flow_src, grass );
    world.set_loaded_block( flow_src + glm::ivec3( 0, 1, 0 ), { WATER, 4, 0, WATER, 0 } );
    world.grass_random_tick( gs, flow_src, grass );
    failures += check_id( world, "grass: grass under a flow dies", flow_src, DIRT );

    const glm::ivec3 wlog_src( 20, 30, 20 );
    world.set_loaded_block( wlog_src, grass );
    world.set_loaded_block( wlog_src + glm::ivec3( 0, 1, 0 ), { KELP, 0, 0, KELP, 0 } );
    world.set_loaded_block( wlog_src + glm::ivec3( 0, 1, 0 ), { WATER, 0, 0, WATER, 0 } ); // waterlogs the kelp
    world.grass_random_tick( gs, wlog_src, grass );
    failures += check_id( world, "grass: waterlogged above kills too", wlog_src, DIRT );

    // Spread garden: dirt floor at dy=-3 plus a same-level dirt ring, all
    // open-topped — 17 of the 45 picks are eligible, so a passing roll
    // (~1-in-3 per call, deterministic stream) converts something fast.
    auto garden = [ & ]( const glm::ivec3 &src, const BlockState &src_state, const BlockID expected ) {
        for ( int dx = -1; dx <= 1; dx++ ) {
            for ( int dz = -1; dz <= 1; dz++ ) {
                world.set_loaded_block( src + glm::ivec3( dx, -3, dz ), dirt );
                if ( dx != 0 || dz != 0 ) {
                    world.set_loaded_block( src + glm::ivec3( dx, 0, dz ), dirt );
                }
            }
        }
        world.set_loaded_block( src, src_state );
        for ( int i = 0; i < 40; i++ ) {
            world.grass_random_tick( gs, src, src_state );
        }
        int converted = 0;
        for ( int dx = -1; dx <= 1; dx++ ) {
            for ( int dy = -3; dy <= 1; dy++ ) {
                for ( int dz = -1; dz <= 1; dz++ ) {
                    if ( world.get_loaded_block( src + glm::ivec3( dx, dy, dz ) ).id == expected ) {
                        converted++;
                    }
                }
            }
        }
        return converted;
    };
    check_bool( "grass: grass spreads to dirt", garden( glm::ivec3( 30, 10, 30 ), grass, GRASS ) > 0 );
    check_bool( "grass: mycelium spreads mycelium", garden( glm::ivec3( 41, 10, 41 ), mycelium, MYCELIUM ) > 0 );
    check_bool( "grass: snowy grass spreads grass", garden( glm::ivec3( 52, 10, 52 ), snowy, GRASS ) > 0 );

    // A covered dirt cell is not a valid target: the open floor cells around
    // it convert, the covered one stays dirt.
    const glm::ivec3 gated_src( 10, 10, 45 );
    world.set_loaded_block( gated_src + glm::ivec3( 1, 0, 1 ), dirt );
    world.set_loaded_block( gated_src + glm::ivec3( 1, 1, 1 ), stone );
    world.set_loaded_block( gated_src + glm::ivec3( -1, 0, -1 ), dirt );
    world.set_loaded_block( gated_src + glm::ivec3( -1, 1, -1 ), { WATER, 0, 0, WATER, 0 } );
    for ( int dx = -1; dx <= 1; dx++ ) {
        for ( int dz = -1; dz <= 1; dz++ ) {
            world.set_loaded_block( gated_src + glm::ivec3( dx, -3, dz ), dirt );
        }
    }
    world.set_loaded_block( gated_src, grass );
    for ( int i = 0; i < 40; i++ ) {
        world.grass_random_tick( gs, gated_src, grass );
    }
    failures += check_id( world, "grass: covered dirt untouched", gated_src + glm::ivec3( 1, 0, 1 ), DIRT );
    failures += check_id( world, "grass: water-covered dirt untouched", gated_src + glm::ivec3( -1, 0, -1 ), DIRT );
    int opened = 0;
    for ( int dx = -1; dx <= 1; dx++ ) {
        for ( int dz = -1; dz <= 1; dz++ ) {
            if ( world.get_loaded_block( gated_src + glm::ivec3( dx, -3, dz ) ).id == GRASS ) {
                opened++;
            }
        }
    }
    check_bool( "grass: open dirt still converts nearby", opened > 0 );

    // Nothing writes grass spontaneously — a lone dirt with no source in
    // reach stays dirt.
    world.set_loaded_block( glm::ivec3( 58, 20, 58 ), dirt );
    failures += check_id( world, "grass: lone dirt stays dirt", glm::ivec3( 58, 20, 58 ), DIRT );
    return failures;
}

// Weather random ticks (World::weather_random_tick — the sampler calls it
// per sampled water-source/cauldron cell; the test drives it directly like
// test_grass): a still water source with air above in a snowing column
// ices over, but only at the shoreline; an open-sky empty cauldron fills
// while it rains.
int test_weather_ticks( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    RepGameState &gs = *new RepGameState( );
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    // A second live chunk at chunk y=1 (block y 62..123, still the
    // overworld band) gives columns cold enough to snow (snow factor is
    // 1 at display y >= PRECIP_SNOW_O_HI).
    test_setup_chunk( gs.world, glm::ivec3( 0, 1, 0 ) );
    World &world = gs.world;
    int failures = 0;
    const BlockState water = { WATER, 0, 0, WATER, 0 };
    const BlockState stone = { STONE, 0, 0, STONE, 0 };
    const BlockState cauldron = { CAULDRON, 0, 0, CAULDRON, 0 };

    // Cold open shoreline source -> freezes (64 calls >> mean of 2).
    const glm::ivec3 cold( 10, 80, 10 );
    world.set_loaded_block( cold, water );
    world.set_loaded_block( cold + glm::ivec3( 1, 0, 0 ), stone ); // shore
    for ( int i = 0; i < 64 && world.get_loaded_block( cold ).id == WATER; i++ ) {
        world.weather_random_tick( gs, cold, water );
    }
    failures += check_id( world, "freeze: cold open shoreline freezes", cold, ICE );

    // Same setup in a warm column (low overworld y -> snow factor 0).
    const glm::ivec3 warm( 10, 10, 10 );
    world.set_loaded_block( warm, water );
    world.set_loaded_block( warm + glm::ivec3( 1, 0, 0 ), stone );
    for ( int i = 0; i < 64; i++ ) {
        world.weather_random_tick( gs, warm, water );
    }
    failures += check_id( world, "freeze: warm column stays water", warm, WATER );

    // Cold but roofed — no open sky.
    const glm::ivec3 roofed( 20, 80, 20 );
    world.set_loaded_block( roofed, water );
    world.set_loaded_block( roofed + glm::ivec3( 1, 0, 0 ), stone );
    world.set_loaded_block( roofed + glm::ivec3( 0, 5, 0 ), stone );
    for ( int i = 0; i < 64; i++ ) {
        world.weather_random_tick( gs, roofed, water );
    }
    failures += check_id( world, "freeze: roofed column stays water", roofed, WATER );

    // Cold and open but no dry edge — surrounded by water on all sides.
    const glm::ivec3 mid( 30, 80, 30 );
    world.set_loaded_block( mid, water );
    world.set_loaded_block( mid + glm::ivec3( 1, 0, 0 ), water );
    world.set_loaded_block( mid + glm::ivec3( -1, 0, 0 ), water );
    world.set_loaded_block( mid + glm::ivec3( 0, 0, 1 ), water );
    world.set_loaded_block( mid + glm::ivec3( 0, 0, -1 ), water );
    for ( int i = 0; i < 64; i++ ) {
        world.weather_random_tick( gs, mid, water );
    }
    failures += check_id( world, "freeze: mid-ocean stays water", mid, WATER );

    // Cauldron in a warm open column. RAIN at full strength: jump the
    // transition straight to progress 1 (weather_set starts a fade).
    weather_set( gs.weather, WEATHER_RAIN, 100000 );
    gs.weather.transition_elapsed = gs.weather.transition_ticks;
    const glm::ivec3 pot( 40, 10, 40 );
    world.set_loaded_block( pot, cauldron );
    for ( int i = 0; i < 64 && world.get_loaded_block( pot ).id == CAULDRON; i++ ) {
        world.weather_random_tick( gs, pot, cauldron );
    }
    failures += check_id( world, "cauldron: rain fills an open cauldron", pot, WATER_CAULDRON );

    // Same under CLEAR — no precipitation, never fills.
    weather_set( gs.weather, WEATHER_CLEAR, 100000 );
    gs.weather.transition_elapsed = gs.weather.transition_ticks;
    const glm::ivec3 pot_clear( 50, 10, 50 );
    world.set_loaded_block( pot_clear, cauldron );
    for ( int i = 0; i < 64; i++ ) {
        world.weather_random_tick( gs, pot_clear, cauldron );
    }
    failures += check_id( world, "cauldron: clear sky stays empty", pot_clear, CAULDRON );

    // Rain but roofed — no open sky.
    weather_set( gs.weather, WEATHER_RAIN, 100000 );
    gs.weather.transition_elapsed = gs.weather.transition_ticks;
    const glm::ivec3 pot_roof( 60, 10, 40 );
    world.set_loaded_block( pot_roof, cauldron );
    world.set_loaded_block( pot_roof + glm::ivec3( 0, 5, 0 ), stone );
    for ( int i = 0; i < 64; i++ ) {
        world.weather_random_tick( gs, pot_roof, cauldron );
    }
    failures += check_id( world, "cauldron: roofed stays empty", pot_roof, CAULDRON );
    gs.weather = WeatherState( );
    return failures;
}

// Empirical: how many freshly generated chunks do natural random ticks
// dirty (and therefore persist on departure)? Mapgens a real 7x3x7 grid —
// the ±2/±1 tick window covers the inner 5x3x5; the outer ring only
// receives boundary halo writes — and counts dirty/player_edited flags at
// checkpoints. sidecars.player_edited must stay 0 everywhere: natural writes keep
// the pen rule out, so every dirty chunk here is a purely natural change
// that would still be written to disk.
int test_grass_persist( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    setenv( "REPGAME_MOB_TEST", "1", 1 ); // skip the mob roll — irrelevant to block ticks
    RepGameState &gs = *new RepGameState( );
    gs.tick_number = 0;
    test_setup_world( gs.world );
    World &world = gs.world;
    ChunkLoader &cl = world.chunkLoader;

    MapStorage ms;
    ms.init_readonly( "/nonexistent/grass_persist" ); // no save files -> pure mapgen

    const glm::ivec3 center( 32, 0, 32 );
    const float surf = MapGen::calculateTerrainHeight( center.x * CHUNK_SIZE_X + 31, center.z * CHUNK_SIZE_Z + 31 );
    const int cy = static_cast<int>( floorf( surf / static_cast<float>( CHUNK_SIZE_Y ) ) );
    const int ring = 2 * CHUNK_RADIUS_XZ + 1, yring = 2 * CHUNK_RADIUS_Y + 1;
    std::vector<Chunk *> inner, outer;
    for ( int dx = -3; dx <= 3; dx++ ) {
        for ( int dy = -1; dy <= 1; dy++ ) {
            for ( int dz = -3; dz <= 3; dz++ ) {
                const glm::ivec3 cpos( center.x + dx, cy + dy, center.z + dz );
                Chunk &chunk = cl.chunkArray[ chunk_slot_from_pos( cpos ) ];
                chunk.chunk_pos = cpos;
                chunk.chunk_mod = glm::ivec3( ( ( cpos.x % ring ) + ring ) % ring, ( ( cpos.y % yring ) + yring ) % yring, ( ( cpos.z % ring ) + ring ) % ring );
                chunk.load_state = CHUNK_LIVE;
                chunk.load_terrain( ms );
                ( abs( dx ) <= 2 && abs( dz ) <= 2 ? inner : outer ).push_back( &chunk );
            }
        }
    }
    // Pin the camera to the middle of the center chunk so the tick window
    // is exactly the inner 5x3x5.
    gs.camera.pos = glm::dvec3( center.x * CHUNK_SIZE_X + 31.0, cy * CHUNK_SIZE_Y + 31.0, center.z * CHUNK_SIZE_Z + 31.0 );

    auto count_grass = [ & ]( Chunk *chunk ) {
        for ( int x = 0; x < CHUNK_SIZE_X; x++ ) {
            for ( int y = 0; y < CHUNK_SIZE_Y; y++ ) {
                for ( int z = 0; z < CHUNK_SIZE_Z; z++ ) {
                    const BlockID id = chunk->get_block( glm::ivec3( x, y, z ) ).id;
                    if ( id == GRASS || id == SNOWY_GRASS || id == MYCELIUM ) {
                        return 1;
                    }
                }
            }
        }
        return 0;
    };
    int grass_chunks = 0;
    for ( Chunk *chunk : inner ) {
        grass_chunks += count_grass( chunk );
    }
    pr_test( "  persist probe: %zu inner chunks (%d with grass sources), %zu outer ring", inner.size( ), grass_chunks, outer.size( ) );

    auto count_flags = [ & ]( const std::vector<Chunk *> &set, int *dirty, int *edited ) {
        *dirty = 0;
        *edited = 0;
        for ( Chunk *chunk : set ) {
            *dirty += chunk->dirty ? 1 : 0;
            *edited += chunk->sidecars.player_edited ? 1 : 0;
        }
    };
    const int checkpoints[] = { 0, 100, 1000, 5000, 20000 };
    int ran = 0;
    int failures = 0;
    int final_inner_dirty = 0, final_edited = 0;
    for ( const int checkpoint : checkpoints ) {
        for ( ; ran < checkpoint; ran++ ) {
            world.process_random_ticks( gs );
        }
        int in_dirty, in_edited, out_dirty, out_edited;
        count_flags( inner, &in_dirty, &in_edited );
        count_flags( outer, &out_dirty, &out_edited );
        pr_test( "  persist probe: after %5d ticks (~%4ds game time): inner dirty %d/%zu, outer dirty %d/%zu, player_edited %d",
                 checkpoint, checkpoint / 144, in_dirty, inner.size( ), out_dirty, outer.size( ), in_edited + out_edited );
        final_inner_dirty = in_dirty;
        final_edited = in_edited + out_edited;
    }
    // Attribute the dirties: regenerate each dirty chunk pristine and diff —
    // structures are pure functions of position too, so every remaining
    // difference is a genuine tick write. DIRT->grass-family = spread,
    // grass-family->DIRT = covered-grass death.
    int spread_writes = 0, death_writes = 0, other_writes = 0;
    for ( Chunk *chunk : inner ) {
        if ( !chunk->dirty ) {
            continue;
        }
        Chunk *pristine = new Chunk( );
        std::atomic<uint64_t> stale_bits{ 0 };
        pristine->light.stale_word = &stale_bits;
        pristine->light.stale_bit = 1;
        pristine->chunk_pos = chunk->chunk_pos;
        pristine->chunk_mod = chunk->chunk_mod;
        pristine->load_terrain( ms );
        for ( int x = 0; x < CHUNK_SIZE_X; x++ ) {
            for ( int y = 0; y < CHUNK_SIZE_Y; y++ ) {
                for ( int z = 0; z < CHUNK_SIZE_Z; z++ ) {
                    const glm::ivec3 local( x, y, z );
                    const BlockID actual = chunk->get_block( local ).id;
                    const BlockID before = pristine->get_block( local ).id;
                    const bool was_grass = before == GRASS || before == SNOWY_GRASS || before == MYCELIUM;
                    const bool is_grass = actual == GRASS || actual == SNOWY_GRASS || actual == MYCELIUM;
                    if ( before == DIRT && is_grass ) {
                        spread_writes++;
                    } else if ( was_grass && actual == DIRT ) {
                        death_writes++;
                    } else if ( actual != before ) {
                        other_writes++;
                    }
                }
            }
        }
        delete pristine;
    }
    pr_test( "  persist probe: dirty-chunk tick writes — %d spread (dirt->grass), %d death (grass->dirt), %d other", spread_writes, death_writes, other_writes );

    auto check_bool = [ & ]( const char *name, bool cond ) {
        pr_test( "  %-55s %s", name, cond ? "PASS" : "FAIL" );
        if ( !cond ) {
            failures++;
        }
    };
    check_bool( "persist: natural ticks dirty real chunks", final_inner_dirty > 0 );
    check_bool( "persist: natural writes never set player_edited", final_edited == 0 );
    return failures;
}

// Coral family: standing plants/fans are full-cell cutout crosses needing a
// solid floor; the ten *_WALL_FAN forms are thin plates mounted on a solid
// side face, paired with their standing fan so one item drives both. The
// live plant↔fan sprites and dead grayscale sprite families were swapped in
// the original import; these checks pin the corrected shapes.
int test_coral( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    RepGameState &gs = *new RepGameState( );
    gs.tick_number = 0;
    gs.game_mode = GameMode_Survival;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;
    int failures = 0;
    auto check_bool = [ & ]( const char *name, bool cond ) {
        pr_test( "  %-55s %s", name, cond ? "PASS" : "FAIL" );
        if ( !cond ) {
            failures++;
        }
    };
    auto tick = [ & ]( ) {
        gs.tick_number++;
        repgame_drain_block_updates( gs );
    };
    auto run = [ & ]( const int ticks ) {
        for ( int i = 0; i < ticks; i++ ) {
            tick( );
        }
    };
    auto place = [ & ]( const glm::ivec3 &pos, const BlockState &block_state ) {
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos, block_state, false );
    };
    const BlockState stone = { STONE, 0, 0, STONE, 0 };

    // Standing corals (plants + fans, live + dead): bottom-anchored Flowers
    // crosses whose height matches the sprite's opaque rows — the flower
    // template's 6x11 crop (scale/offset/tex_offset) used to cut the sprite
    // to its center strip, and a full 16px box made the pick outline reach
    // above the art. tex_offset shifts the sampled window so the sprite's
    // bottom rows land on the shortened quads.
    const struct { BlockID id; int h; } standing[] = {
        { TUBE_CORAL, 14 }, { BRAIN_CORAL, 15 }, { BUBBLE_CORAL, 12 }, { FIRE_CORAL, 16 }, { HORN_CORAL, 14 },
        { PURPLE_CORAL2, 12 }, { CORAL, 14 },
        { TUBE_CORAL_FAN, 9 }, { BRAIN_CORAL_FAN, 11 }, { BUBBLE_CORAL_FAN, 10 }, { FIRE_CORAL_FAN, 12 }, { HORN_CORAL_FAN, 10 },
        { CORAL_FAN, 9 }, { CORAL_FAN_DEAD, 9 },
        { DEAD_TUBE_CORAL, 14 }, { DEAD_BRAIN_CORAL, 15 }, { DEAD_BUBBLE_CORAL, 12 }, { DEAD_FIRE_CORAL, 16 }, { DEAD_HORN_CORAL, 14 },
        { DEAD_TUBE_CORAL_FAN, 9 }, { DEAD_BRAIN_CORAL_FAN, 11 }, { DEAD_BUBBLE_CORAL_FAN, 10 }, { DEAD_FIRE_CORAL_FAN, 12 }, { DEAD_HORN_CORAL_FAN, 10 },
    };
    bool all_cross = true, all_floor = true, all_waterlog = true;
    for ( const auto &s : standing ) {
        const Block *b = block_definition_get_definition( s.id );
        all_cross &= b->renderOrder == RenderOrder_Flowers && b->is_seethrough && !b->casts_shadow && !b->collides_with_player &&
                     b->scale.x == 16 && b->scale.y == s.h && b->scale.z == 16 &&
                     b->offset.x == 0 && b->offset.y == 0 && b->offset.z == 0 &&
                     b->tex_offset.x == 0 && b->tex_offset.y == 0 && b->tex_offset.z == 0;
        all_floor &= b->needs_place_on_any_solid[ FACE_TOP ] && b->breaks_in_liquid;
        all_waterlog &= b->waterloggable;
    }
    check_bool( "coral def: standing corals are sprite-height crosses", all_cross );
    check_bool( "coral def: standing corals need a solid floor", all_floor );
    check_bool( "coral def: standing corals waterloggable", all_waterlog );

    const Block *seagrass = block_definition_get_definition( SEAGRASS );
    check_bool( "seagrass def: pick box is sprite-height",
                seagrass->renderOrder == RenderOrder_Flowers && seagrass->scale.x == 16 && seagrass->scale.y == 12 && seagrass->scale.z == 16 &&
                    seagrass->offset.x == 0 && seagrass->offset.y == 0 && seagrass->offset.z == 0 && seagrass->tex_offset.y == 0 );

    // Live sprite families: plants wear coral_plant_*, fans wear coral_fan_* —
    // the two were swapped in the original definitions.
    const BlockID plant_ids[] = { TUBE_CORAL, BRAIN_CORAL, BUBBLE_CORAL, FIRE_CORAL, HORN_CORAL, PURPLE_CORAL2, CORAL };
    const TextureID plant_tex[] = {
        TEX_CORAL_PLANT_BLUE, TEX_CORAL_PLANT_PINK, TEX_CORAL_PLANT_PURPLE, TEX_CORAL_PLANT_RED, TEX_CORAL_PLANT_YELLOW,
        TEX_CORAL_PLANT_PURPLE, TEX_CORAL_PLANT_BLUE,
    };
    const BlockID fan_ids[] = { TUBE_CORAL_FAN, BRAIN_CORAL_FAN, BUBBLE_CORAL_FAN, FIRE_CORAL_FAN, HORN_CORAL_FAN };
    const TextureID fan_tex[] = {
        TEX_CORAL_FAN_BLUE, TEX_CORAL_FAN_PINK, TEX_CORAL_FAN_PURPLE, TEX_CORAL_FAN_RED, TEX_CORAL_FAN_YELLOW,
    };
    bool plants_ok = true, fans_ok = true;
    for ( size_t i = 0; i < sizeof( plant_ids ) / sizeof( plant_ids[ 0 ] ); i++ ) {
        plants_ok &= block_definition_get_definition( plant_ids[ i ] )->textures[ FACE_FRONT ] == plant_tex[ i ];
    }
    for ( size_t i = 0; i < sizeof( fan_ids ) / sizeof( fan_ids[ 0 ] ); i++ ) {
        fans_ok &= block_definition_get_definition( fan_ids[ i ] )->textures[ FACE_FRONT ] == fan_tex[ i ];
    }
    check_bool( "coral def: live plants use coral_plant_* sprites", plants_ok );
    check_bool( "coral def: live fans use coral_fan_* sprites", fans_ok );

    // Dead sprite families: dead plants use the plant-shaped grayscale tiles
    // (graycale_coral_6-10 — no dead plant art exists), dead fans use the
    // Bedrock dead fan sprites, matching their wall variants.
    const struct { BlockID id; TextureID tex; } dead_map[] = {
        { DEAD_TUBE_CORAL, TEX_GRAYCALE_CORAL_6 }, { DEAD_BRAIN_CORAL, TEX_GRAYCALE_CORAL_7 },
        { DEAD_BUBBLE_CORAL, TEX_GRAYCALE_CORAL_8 }, { DEAD_FIRE_CORAL, TEX_GRAYCALE_CORAL_9 },
        { DEAD_HORN_CORAL, TEX_GRAYCALE_CORAL_10 },
        { DEAD_TUBE_CORAL_FAN, TEX_CORAL_FAN_BLUE_DEAD }, { DEAD_BRAIN_CORAL_FAN, TEX_CORAL_FAN_PINK_DEAD },
        { DEAD_BUBBLE_CORAL_FAN, TEX_CORAL_FAN_PURPLE_DEAD }, { DEAD_FIRE_CORAL_FAN, TEX_CORAL_FAN_RED_DEAD },
        { DEAD_HORN_CORAL_FAN, TEX_CORAL_FAN_YELLOW_DEAD },
    };
    bool dead_ok = true;
    for ( const auto &d : dead_map ) {
        dead_ok &= block_definition_get_definition( d.id )->textures[ FACE_FRONT ] == d.tex;
    }
    check_bool( "coral def: dead corals use correct grayscale sprites", dead_ok );

    // The fan ↔ wall-fan pairs: the wall form is a 2px plate one pixel off
    // the -z edge at rotation 0, front-mounted on a solid block, sprite-height
    // like its standing form, visible from both sides (the fan sprite sits on
    // front AND back — a one-sided plate disappears from behind), and the two
    // share one item.
    const struct { BlockID fan, wall; int h; } pairs[] = {
        { TUBE_CORAL_FAN, TUBE_CORAL_WALL_FAN, 9 }, { BRAIN_CORAL_FAN, BRAIN_CORAL_WALL_FAN, 11 },
        { BUBBLE_CORAL_FAN, BUBBLE_CORAL_WALL_FAN, 10 }, { FIRE_CORAL_FAN, FIRE_CORAL_WALL_FAN, 12 },
        { HORN_CORAL_FAN, HORN_CORAL_WALL_FAN, 10 }, { DEAD_TUBE_CORAL_FAN, DEAD_TUBE_CORAL_WALL_FAN, 9 },
        { DEAD_BRAIN_CORAL_FAN, DEAD_BRAIN_CORAL_WALL_FAN, 11 }, { DEAD_BUBBLE_CORAL_FAN, DEAD_BUBBLE_CORAL_WALL_FAN, 10 },
        { DEAD_FIRE_CORAL_FAN, DEAD_FIRE_CORAL_WALL_FAN, 12 }, { DEAD_HORN_CORAL_FAN, DEAD_HORN_CORAL_WALL_FAN, 10 },
        // CORAL_FAN_HANG is the old family's blue wall fan — CORAL_FAN's wall
        // variant; HANG2/HANG3 are unpaired purple/yellow wall forms.
        { CORAL_FAN, CORAL_FAN_HANG, 9 },
    };
    bool all_plate = true, all_pair = true, all_sprite = true;
    for ( const auto &p : pairs ) {
        const Block *fan = block_definition_get_definition( p.fan );
        const Block *wall = block_definition_get_definition( p.wall );
        all_plate &= wall->rotate_on_placement && wall->needs_place_on_any_solid[ FACE_FRONT ] &&
                     !wall->collides_with_player && wall->is_seethrough && !wall->casts_shadow && wall->waterloggable &&
                     wall->scale.x == 16 && wall->scale.y == p.h && wall->scale.z <= 4 &&
                     wall->offset.z > 0 && wall->offset.z + wall->scale.z < 16 && wall->tex_offset.y == 0 &&
                     wall->textures[ FACE_LEFT ] == TEX_AIR && wall->textures[ FACE_RIGHT ] == TEX_AIR &&
                     wall->textures[ FACE_TOP ] == TEX_AIR && wall->textures[ FACE_BOTTOM ] == TEX_AIR;
        all_pair &= fan->wall_variant == p.wall && wall->standing_variant == p.fan && block_item_id( p.wall ) == p.fan;
        all_sprite &= wall->textures[ FACE_FRONT ] == fan->textures[ FACE_FRONT ] && wall->textures[ FACE_BACK ] == fan->textures[ FACE_FRONT ];
    }
    check_bool( "coral def: wall fans are thin front-mounted plates", all_plate );
    check_bool( "coral def: fan/wall variants share one item", all_pair );
    check_bool( "coral def: wall plate shows the fan both-sided", all_sprite );
    // The unpaired purple/yellow wall forms get the plate shape too (they
    // were standing crosses wearing the wrong role in the old import).
    for ( const BlockID id : { CORAL_FAN_HANG2, CORAL_FAN_HANG3 } ) {
        const Block *b = block_definition_get_definition( id );
        check_bool( id == CORAL_FAN_HANG2 ? "coral def: hang2 is a wall plate" : "coral def: hang3 is a wall plate",
                    b->needs_place_on_any_solid[ FACE_FRONT ] && b->rotate_on_placement && b->scale.z <= 4 &&
                        b->textures[ FACE_FRONT ] == b->textures[ FACE_BACK ] );
    }

    {
        bool fan_listed = false, wall_listed = false;
        for ( unsigned int i = 0; i < CREATIVE_BLOCK_COUNT; i++ ) {
            fan_listed |= CREATIVE_BLOCKS[ i ] == TUBE_CORAL_FAN;
            wall_listed |= CREATIVE_BLOCKS[ i ] == TUBE_CORAL_WALL_FAN;
        }
        check_bool( "coral def: standing fan listed, wall fan hidden", fan_listed && !wall_listed );
    }

    // Support removal: a rot-0 wall fan mounted on stone's +z face pops and
    // drops the standing fan item (shared item like the sign pair).
    world.set_loaded_block( glm::ivec3( 10, 10, 40 ), stone );
    world.set_loaded_block( glm::ivec3( 10, 10, 41 ), { TUBE_CORAL_WALL_FAN, 0, 0, TUBE_CORAL_WALL_FAN, 0 } );
    const int before = test_count_items( world, TUBE_CORAL_FAN );
    place( glm::ivec3( 10, 10, 40 ), BLOCK_STATE_AIR );
    run( 20 );
    check_bool( "support: wall fan dropped one standing item", test_count_items( world, TUBE_CORAL_FAN ) - before == 1 );
    failures += check_id( world, "support: wall fan cell cleared", glm::ivec3( 10, 10, 41 ), AIR );

    // Every horizontal mount: all four rotations survive only when their
    // required support face has a solid block.
    const struct { int rot; glm::ivec3 fan_off; } mounts[] = {
        { 0, glm::ivec3( 0, 0, 1 ) },   // support -z: fan sits at +z of stone
        { 1, glm::ivec3( -1, 0, 0 ) },  // support +x: fan sits at -x
        { 2, glm::ivec3( 0, 0, -1 ) },  // support +z: fan sits at -z
        { 3, glm::ivec3( 1, 0, 0 ) },   // support -x: fan sits at +x
    };
    {
        const glm::ivec3 base( 20, 10, 50 );
        world.set_loaded_block( base, stone );
        bool survived = true;
        for ( const auto &m : mounts ) {
            const glm::ivec3 pos = base + m.fan_off;
            world.set_loaded_block( pos, { FIRE_CORAL_WALL_FAN, static_cast<unsigned char>( m.rot ), 0, FIRE_CORAL_WALL_FAN, 0 } );
        }
        run( 20 );
        for ( const auto &m : mounts ) {
            survived &= world.get_loaded_block( base + m.fan_off ).id == FIRE_CORAL_WALL_FAN;
        }
        check_bool( "support: all four wall mounts survive", survived );
    }

    return failures;
}

// End portal frames are 13px-tall base slabs; filling one adds the centred
// 8x3x8 eye cube. The same two boxes drive rendering, picking, selection
// outlines, and collision.
int test_end_portal_frame( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    RepGameState &gs = *new RepGameState( );
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;

    int failures = 0;
    auto check_bool = [ & ]( const char *name, bool cond ) {
        if ( !cond ) {
            failures++;
        }
        pr_test( "  %-58s %s", name, cond ? "PASS" : "FAIL" );
    };

    const Block *frame_def = block_definition_get_definition( END_PORTAL_FRAME );
    const Block *eye_def = block_definition_get_definition( END_PORTAL_FRAME_EYE );
    check_bool( "end portal def: both variants use the frame shape",
                frame_def->is_end_portal_frame && eye_def->is_end_portal_frame && frame_def->scale.y == 13 &&
                    frame_def->tex_offset.y == -3 );

    BlockBox frame_boxes[ END_PORTAL_FRAME_MAX_BOXES ];
    check_bool( "end portal boxes: empty frame is one 13px base",
                end_portal_frame_boxes( false, frame_boxes ) == 1 && frame_boxes[ 0 ].scale[ 0 ] == 16 &&
                    frame_boxes[ 0 ].scale[ 1 ] == 13 && frame_boxes[ 0 ].scale[ 2 ] == 16 && frame_boxes[ 0 ].offset[ 1 ] == 0 );
    check_bool( "end portal boxes: filled frame adds the protruding eye",
                end_portal_frame_boxes( true, frame_boxes ) == 2 && frame_boxes[ 1 ].scale[ 0 ] == 8 &&
                    frame_boxes[ 1 ].scale[ 1 ] == 3 && frame_boxes[ 1 ].scale[ 2 ] == 8 && frame_boxes[ 1 ].offset[ 0 ] == 4 &&
                    frame_boxes[ 1 ].offset[ 1 ] == 13 && frame_boxes[ 1 ].offset[ 2 ] == 4 &&
                    ( frame_boxes[ 1 ].skip_faces & ( 1u << FACE_BOTTOM ) ) != 0 );

    {
        const BlockState empty_state = { END_PORTAL_FRAME, 0, 0, END_PORTAL_FRAME, 0 };
        const BlockState eye_state = { END_PORTAL_FRAME, 0, 0, END_PORTAL_FRAME_EYE, 0 };
        BlockEmitParams emit = {};
        emit.block = frame_def;
        emit.state = &eye_state;
        emit.mesh_x = emit.mesh_y = emit.mesh_z = 1;
        for ( int f = 0; f < NUM_FACES_IN_CUBE; f++ ) {
            emit.packed_lighting[ f ] = NO_LIGHT_BRIGHT;
        }
        emit.cull_against_neighbors = false;
        struct EmitBuf {
            BlockCoords buf[ 3 ];
            int n = 0;
        } own_out, cross_out;
        auto buf_alloc = []( void *ctx ) -> BlockCoords * {
            EmitBuf &b = *static_cast<EmitBuf *>( ctx );
            return b.n < 3 ? &b.buf[ b.n++ ] : nullptr;
        };
        const BlockEmitSink sink = { &own_out, buf_alloc, &cross_out, buf_alloc };
        int extra = -1;
        check_bool( "end portal emit: filled frame has two solid boxes", block_emit_count( emit, &extra ) == 2 && extra == 0 );
        block_emit_cell( emit, sink );
        bool eye_faces = own_out.n == 2;
        for ( int f = 0; f < NUM_FACES_IN_CUBE && eye_faces; f++ ) {
            eye_faces = own_out.buf[ 1 ].face[ f ] == TEX_ENDFRAME_EYE;
        }
        check_bool( "end portal emit: base is short and samples the frame band",
                    own_out.n == 2 && own_out.buf[ 0 ].scale_y == 13 && own_out.buf[ 0 ].tex_offset_y == -3 &&
                        own_out.buf[ 0 ].face[ FACE_TOP ] == TEX_ENDFRAME_TOP && own_out.buf[ 0 ].face[ FACE_RIGHT ] == TEX_ENDFRAME_SIDE );
        check_bool( "end portal emit: eye uses its strip and skips the buried bottom",
                    eye_faces && own_out.buf[ 1 ].scale_x == 8 && own_out.buf[ 1 ].scale_y == 3 && own_out.buf[ 1 ].scale_z == 8 &&
                        own_out.buf[ 1 ].offset_x == 4 && own_out.buf[ 1 ].offset_y == 13 && own_out.buf[ 1 ].offset_z == 4 &&
                        own_out.buf[ 1 ].tex_offset_x == -4 && own_out.buf[ 1 ].tex_offset_y == -13 && own_out.buf[ 1 ].tex_offset_z == -4 &&
                        own_out.buf[ 1 ].packed_lighting[ FACE_BOTTOM ] == NO_LIGHT_NO_DRAW &&
                        own_out.buf[ 1 ].packed_lighting[ FACE_TOP ] != NO_LIGHT_NO_DRAW );

        emit.state = &empty_state;
        own_out.n = cross_out.n = 0;
        check_bool( "end portal emit: empty frame has only the base", block_emit_count( emit, &extra ) == 1 && extra == 0 );
        block_emit_cell( emit, sink );
        check_bool( "end portal emit: empty frame emits one instance", own_out.n == 1 && cross_out.n == 0 );
    }

    const glm::ivec3 pos( 30, 11, 40 );
    glm::ivec3 out( -1, -1, -1 );
    int which_face = -1;
    double hit_t = -1.0;
    world.set_loaded_block( pos, { END_PORTAL_FRAME, 0, 0, END_PORTAL_FRAME, 0 } );
    check_bool( "end portal ray: empty frame hit through the base",
                RayTraversal::find_block_from_to( world, glm::dvec3( 28.5, 11.5, 40.5 ), glm::dvec3( 32.5, 11.5, 40.5 ), out, &which_face ) &&
                    out == pos );
    check_bool( "end portal ray: empty frame clears the eye height",
                !RayTraversal::find_block_from_to( world, glm::dvec3( 28.5, 11.9, 40.5 ), glm::dvec3( 32.5, 11.9, 40.5 ), out, &which_face ) );
    check_bool( "end portal ray: downward ray stops on the 13px base top",
                RayTraversal::find_block_from_to( world, glm::dvec3( 30.5, 12.5, 40.5 ), glm::dvec3( 30.5, 10.5, 40.5 ), out, &which_face, 0,
                                                  &hit_t ) &&
                    out == pos && which_face == FACE_TOP && fabs( hit_t - 0.6875 ) < 0.001 );
    check_bool( "end portal collision: empty frame top is 13px",
                fabs( Collision::block_collision_top( world, pos ) - ( 11.0 + 13.0 / 16.0 ) ) < 0.001 );

    world.set_loaded_block( pos, { END_PORTAL_FRAME, 0, 0, END_PORTAL_FRAME_EYE, 0 } );
    check_bool( "end portal ray: filled frame hits the protruding eye",
                RayTraversal::find_block_from_to( world, glm::dvec3( 28.5, 11.9, 40.5 ), glm::dvec3( 32.5, 11.9, 40.5 ), out, &which_face ) &&
                    out == pos );
    check_bool( "end portal ray: ray beside the eye still misses",
                !RayTraversal::find_block_from_to( world, glm::dvec3( 28.5, 11.9, 40.9 ), glm::dvec3( 32.5, 11.9, 40.9 ), out, &which_face ) );
    check_bool( "end portal ray: downward ray stops on the eye top",
                RayTraversal::find_block_from_to( world, glm::dvec3( 30.5, 12.5, 40.5 ), glm::dvec3( 30.5, 10.5, 40.5 ), out, &which_face, 0,
                                                  &hit_t ) &&
                    out == pos && which_face == FACE_TOP && fabs( hit_t - 0.5 ) < 0.001 );
    check_bool( "end portal collision: filled frame reaches the cell top",
                fabs( Collision::block_collision_top( world, pos ) - 12.0 ) < 0.001 );

    return failures;
}

// Anvils are Java's template_anvil: four boxes (base, foot, waist, top slab)
// yawed like signs — rendering, picking, selection and collision share them.
int test_anvil( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    RepGameState &gs = *new RepGameState( );
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;

    int failures = 0;
    auto check_bool = [ & ]( const char *name, bool cond ) {
        if ( !cond ) {
            failures++;
        }
        pr_test( "  %-58s %s", name, cond ? "PASS" : "FAIL" );
    };

    const Block *anvil_def = block_definition_get_definition( ANVIL );
    const Block *chipped_def = block_definition_get_definition( CHIPPED_ANVIL );
    const Block *damaged_def = block_definition_get_definition( DAMAGED_ANVIL );
    check_bool( "anvil def: all three variants use the anvil shape",
                anvil_def->is_anvil && chipped_def->is_anvil && damaged_def->is_anvil &&
                    anvil_def->rotate_on_placement && chipped_def->rotate_on_placement && damaged_def->rotate_on_placement );
    check_bool( "anvil def: the old deprecated anvil stays a full cube",
                !block_definition_get_definition( DEPRECATED_ANVIL )->is_anvil );
    check_bool( "anvil def: each stage keeps its own damaged top tile",
                anvil_def->textures[ FACE_TOP ] == TEX_ANVIL_TOP_DAMAGED_0 &&
                    chipped_def->textures[ FACE_TOP ] == TEX_ANVIL_TOP_DAMAGED_1 &&
                    damaged_def->textures[ FACE_TOP ] == TEX_ANVIL_TOP_DAMAGED_2 );

    BlockBox boxes[ ANVIL_MAX_BOXES ];
    check_bool( "anvil boxes: base plate is 12x4x12 centred",
                anvil_boxes( boxes ) == 4 && boxes[ 0 ].scale[ 0 ] == 12 && boxes[ 0 ].scale[ 1 ] == 4 && boxes[ 0 ].scale[ 2 ] == 12 &&
                    boxes[ 0 ].offset[ 0 ] == 2 && boxes[ 0 ].offset[ 1 ] == 0 && boxes[ 0 ].offset[ 2 ] == 2 && boxes[ 0 ].skip_faces == 0 );
    check_bool( "anvil boxes: foot buries its bottom cap",
                boxes[ 1 ].scale[ 0 ] == 8 && boxes[ 1 ].scale[ 1 ] == 1 && boxes[ 1 ].scale[ 2 ] == 10 &&
                    boxes[ 1 ].offset[ 0 ] == 4 && boxes[ 1 ].offset[ 1 ] == 4 && boxes[ 1 ].offset[ 2 ] == 3 &&
                    boxes[ 1 ].skip_faces == ( 1u << FACE_BOTTOM ) );
    check_bool( "anvil boxes: waist buries both caps",
                boxes[ 2 ].scale[ 0 ] == 4 && boxes[ 2 ].scale[ 1 ] == 5 && boxes[ 2 ].scale[ 2 ] == 8 &&
                    boxes[ 2 ].offset[ 0 ] == 6 && boxes[ 2 ].offset[ 1 ] == 5 && boxes[ 2 ].offset[ 2 ] == 4 &&
                    boxes[ 2 ].skip_faces == ( ( 1u << FACE_TOP ) | ( 1u << FACE_BOTTOM ) ) );
    check_bool( "anvil boxes: top slab runs the full long axis",
                boxes[ 3 ].scale[ 0 ] == 10 && boxes[ 3 ].scale[ 1 ] == 6 && boxes[ 3 ].scale[ 2 ] == 16 &&
                    boxes[ 3 ].offset[ 0 ] == 3 && boxes[ 3 ].offset[ 1 ] == 10 && boxes[ 3 ].offset[ 2 ] == 0 && boxes[ 3 ].skip_faces == 0 );
    {
        // rot 1 turns the def's z-long model x-long in world space.
        BlockBox world_boxes[ ANVIL_MAX_BOXES ];
        check_bool( "anvil boxes: yaw 1 swaps the top slab's long axis to x",
                    anvil_world_boxes( BLOCK_ROTATE_90, world_boxes ) == 4 &&
                        world_boxes[ 3 ].scale[ 0 ] == 16 && world_boxes[ 3 ].scale[ 2 ] == 10 &&
                        world_boxes[ 3 ].offset[ 0 ] == 0 && world_boxes[ 3 ].offset[ 2 ] == 3 );
    }
    check_bool( "anvil placement: facing turns the yaw bucket clockwise",
                anvil_placed_yaw( 0 ) == 1 && anvil_placed_yaw( 1 ) == 2 && anvil_placed_yaw( 2 ) == 3 && anvil_placed_yaw( 3 ) == 0 );

    {
        const BlockState anvil_state = { ANVIL, 0, 0, ANVIL, 0 };
        BlockEmitParams emit = {};
        emit.block = anvil_def;
        emit.state = &anvil_state;
        emit.mesh_x = emit.mesh_y = emit.mesh_z = 1;
        for ( int f = 0; f < NUM_FACES_IN_CUBE; f++ ) {
            emit.packed_lighting[ f ] = NO_LIGHT_BRIGHT;
        }
        emit.cull_against_neighbors = false;
        struct EmitBuf {
            BlockCoords buf[ 4 ];
            int n = 0;
        } own_out, cross_out;
        auto buf_alloc = []( void *ctx ) -> BlockCoords * {
            EmitBuf &b = *static_cast<EmitBuf *>( ctx );
            return b.n < 4 ? &b.buf[ b.n++ ] : nullptr;
        };
        const BlockEmitSink sink = { &own_out, buf_alloc, &cross_out, buf_alloc };
        int extra = -1;
        check_bool( "anvil emit: four solid boxes", block_emit_count( emit, &extra ) == 4 && extra == 0 );
        block_emit_cell( emit, sink );
        check_bool( "anvil emit: only the top slab shows the damaged top tile",
                    own_out.n == 4 && own_out.buf[ 3 ].face[ FACE_TOP ] == TEX_ANVIL_TOP_DAMAGED_0 &&
                        own_out.buf[ 0 ].face[ FACE_TOP ] == TEX_ANVIL_BASE &&
                        own_out.buf[ 1 ].face[ FACE_TOP ] == TEX_ANVIL_BASE &&
                        own_out.buf[ 2 ].face[ FACE_TOP ] == TEX_ANVIL_BASE );
        check_bool( "anvil emit: waist caps are culled by skip_faces",
                    own_out.n == 4 && own_out.buf[ 2 ].packed_lighting[ FACE_TOP ] == NO_LIGHT_NO_DRAW &&
                        own_out.buf[ 2 ].packed_lighting[ FACE_BOTTOM ] == NO_LIGHT_NO_DRAW );
        check_bool( "anvil emit: rot 0 leaves face_shift 0", own_out.n == 4 && own_out.buf[ 3 ].face_shift == 0 );

        const BlockState anvil_rot1 = { ANVIL, 1, 0, ANVIL, 0 };
        emit.state = &anvil_rot1;
        own_out.n = cross_out.n = 0;
        block_emit_cell( emit, sink );
        check_bool( "anvil emit: rot 1 yaws every box", own_out.n == 4 && own_out.buf[ 3 ].face_shift == 1 );
    }

    {
        // The item icon is the un-yawed four-box model; boxes 0-2 cap with
        // the base tile there too.
        BlockBox icon_boxes[ ICON_MAX_BOXES ];
        unsigned short icon_faces[ NUM_FACES_IN_CUBE ];
        for ( int f = 0; f < NUM_FACES_IN_CUBE; f++ ) {
            icon_faces[ f ] = anvil_def->textures[ f ];
        }
        block_icon_box_faces( anvil_def, 0, icon_faces );
        check_bool( "anvil icon: four boxes, base box caps with the base tile",
                    block_icon_boxes( anvil_def, icon_boxes ) == 4 && icon_faces[ FACE_TOP ] == TEX_ANVIL_BASE );
        for ( int f = 0; f < NUM_FACES_IN_CUBE; f++ ) {
            icon_faces[ f ] = anvil_def->textures[ f ];
        }
        block_icon_box_faces( anvil_def, 3, icon_faces );
        check_bool( "anvil icon: top slab keeps the damaged top tile", icon_faces[ FACE_TOP ] == TEX_ANVIL_TOP_DAMAGED_0 );
    }

    const glm::ivec3 pos( 30, 11, 40 );
    glm::ivec3 out( -1, -1, -1 );
    int which_face = -1;
    double hit_t = -1.0;
    world.set_loaded_block( pos, { ANVIL, 0, 0, ANVIL, 0 } );
    check_bool( "anvil ray: rot 0 hits the waist through the cell centre",
                RayTraversal::find_block_from_to( world, glm::dvec3( 28.5, 11.0 + 7.0 / 16.0, 40.5 ), glm::dvec3( 32.5, 11.0 + 7.0 / 16.0, 40.5 ),
                                                  out, &which_face ) &&
                    out == pos );
    check_bool( "anvil ray: rot 0 clears the waist beside the column",
                !RayTraversal::find_block_from_to( world, glm::dvec3( 28.5, 11.0 + 7.0 / 16.0, 40.0 + 1.5 / 16.0 ),
                                                   glm::dvec3( 32.5, 11.0 + 7.0 / 16.0, 40.0 + 1.5 / 16.0 ), out, &which_face ) );
    check_bool( "anvil ray: rot 0 edge ray still hits the top slab",
                RayTraversal::find_block_from_to( world, glm::dvec3( 28.5, 11.0 + 13.0 / 16.0, 40.0 + 1.5 / 16.0 ),
                                                  glm::dvec3( 32.5, 11.0 + 13.0 / 16.0, 40.0 + 1.5 / 16.0 ), out, &which_face ) &&
                    out == pos );
    check_bool( "anvil collision: rot 0 tops out at the cell top",
                fabs( Collision::block_collision_top( world, pos ) - 12.0 ) < 0.001 );

    world.set_loaded_block( pos, { ANVIL, 1, 0, ANVIL, 0 } );
    check_bool( "anvil ray: rot 1 hits the waist through the cell centre",
                RayTraversal::find_block_from_to( world, glm::dvec3( 30.5, 11.0 + 7.0 / 16.0, 38.5 ), glm::dvec3( 30.5, 11.0 + 7.0 / 16.0, 42.5 ),
                                                  out, &which_face ) &&
                    out == pos );
    check_bool( "anvil ray: rot 1 clears the waist beside the column",
                !RayTraversal::find_block_from_to( world, glm::dvec3( 30.0 + 1.5 / 16.0, 11.0 + 7.0 / 16.0, 38.5 ),
                                                   glm::dvec3( 30.0 + 1.5 / 16.0, 11.0 + 7.0 / 16.0, 42.5 ), out, &which_face ) );
    check_bool( "anvil ray: rot 1 edge ray still hits the top slab",
                RayTraversal::find_block_from_to( world, glm::dvec3( 30.0 + 1.5 / 16.0, 11.0 + 13.0 / 16.0, 38.5 ),
                                                  glm::dvec3( 30.0 + 1.5 / 16.0, 11.0 + 13.0 / 16.0, 42.5 ), out, &which_face ) &&
                    out == pos );
    check_bool( "anvil ray: rot 1 downward ray stops on the slab top",
                RayTraversal::find_block_from_to( world, glm::dvec3( 30.5, 12.5, 40.5 ), glm::dvec3( 30.5, 10.5, 40.5 ), out, &which_face, 0,
                                                  &hit_t ) &&
                    out == pos && which_face == FACE_TOP && fabs( hit_t - 0.5 ) < 0.001 );
    check_bool( "anvil collision: rot 1 tops out at the cell top",
                fabs( Collision::block_collision_top( world, pos ) - 12.0 ) < 0.001 );

    return failures;
}

// Cauldrons are hollow five-box vessels; filled variants add a sixth fluid
// plate. The vessel boxes drive rendering, picking, selection and collision.
int test_cauldron( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    RepGameState &gs = *new RepGameState( );
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;

    int failures = 0;
    auto check_bool = [ & ]( const char *name, bool cond ) {
        if ( !cond ) {
            failures++;
        }
        pr_test( "  %-58s %s", name, cond ? "PASS" : "FAIL" );
    };

    const Block *empty_def = block_definition_get_definition( CAULDRON );
    const Block *water_def = block_definition_get_definition( WATER_CAULDRON );
    const Block *lava_def = block_definition_get_definition( LAVA_CAULDRON );
    check_bool( "cauldron def: all three variants use the cauldron shape", empty_def->is_cauldron && water_def->is_cauldron && lava_def->is_cauldron );
    check_bool( "cauldron def: lava contents emit light", lava_def->emits_light == 15 && empty_def->emits_light == 0 && water_def->emits_light == 0 );
    check_bool( "cauldron item: filled variants map to the empty item", block_item_id( WATER_CAULDRON ) == CAULDRON && block_item_id( LAVA_CAULDRON ) == CAULDRON );

    BlockBox boxes[ CAULDRON_MAX_BOXES ];
    check_bool( "cauldron boxes: empty vessel is floor plus four walls",
                cauldron_boxes( CAULDRON, boxes ) == CAULDRON_COLLISION_BOXES && boxes[ 0 ].scale[ 1 ] == 4 &&
                    boxes[ 1 ].scale[ 0 ] == 2 && boxes[ 2 ].offset[ 0 ] == 14 && boxes[ 3 ].scale[ 2 ] == 2 && boxes[ 4 ].offset[ 2 ] == 14 );
    check_bool( "cauldron boxes: filled vessel adds the interior fluid plate",
                cauldron_boxes( WATER_CAULDRON, boxes ) == CAULDRON_MAX_BOXES && boxes[ 5 ].scale[ 0 ] == 12 && boxes[ 5 ].scale[ 1 ] == 1 &&
                    boxes[ 5 ].scale[ 2 ] == 12 && boxes[ 5 ].offset[ 0 ] == 2 && boxes[ 5 ].offset[ 1 ] == 12 && boxes[ 5 ].offset[ 2 ] == 2 );
    unsigned short faces[ NUM_FACES_IN_CUBE ];
    cauldron_box_faces( empty_def, 1, faces );
    check_bool( "cauldron faces: west wall separates outside and inside", faces[ FACE_LEFT ] == TEX_CAULDRON_SIDE && faces[ FACE_RIGHT ] == TEX_CAULDRON_INNER );
    cauldron_box_faces( water_def, 5, faces );
    check_bool( "cauldron faces: water plate uses opaque cauldron water", faces[ FACE_TOP ] == TEX_CAULDRON_WATER );
    cauldron_box_faces( lava_def, 5, faces );
    check_bool( "cauldron faces: lava plate uses still lava", faces[ FACE_TOP ] == TEX_LAVA_STILL );

    {
        const BlockState water_state = { WATER_CAULDRON, 0, 0, WATER_CAULDRON, 0 };
        BlockEmitParams emit = {};
        emit.block = water_def;
        emit.state = &water_state;
        emit.mesh_x = emit.mesh_y = emit.mesh_z = 1;
        for ( int f = 0; f < NUM_FACES_IN_CUBE; f++ ) {
            emit.packed_lighting[ f ] = NO_LIGHT_BRIGHT;
        }
        emit.cull_against_neighbors = false;
        struct EmitBuf {
            BlockCoords buf[ CAULDRON_MAX_BOXES ];
            int n = 0;
        } own_out, cross_out;
        auto buf_alloc = []( void *ctx ) -> BlockCoords * {
            EmitBuf &b = *static_cast<EmitBuf *>( ctx );
            return b.n < CAULDRON_MAX_BOXES ? &b.buf[ b.n++ ] : nullptr;
        };
        const BlockEmitSink sink = { &own_out, buf_alloc, &cross_out, buf_alloc };
        int extra = -1;
        check_bool( "cauldron emit: filled vessel has six boxes", block_emit_count( emit, &extra ) == CAULDRON_MAX_BOXES && extra == 0 );
        block_emit_cell( emit, sink );
        check_bool( "cauldron emit: wall and fluid faces are specialized",
                    own_out.n == CAULDRON_MAX_BOXES && own_out.buf[ 1 ].face[ FACE_RIGHT ] == TEX_CAULDRON_INNER &&
                        own_out.buf[ 1 ].face[ FACE_LEFT ] == TEX_CAULDRON_SIDE && own_out.buf[ 5 ].face[ FACE_TOP ] == TEX_CAULDRON_WATER );
        check_bool( "cauldron emit: coplanar floor and wall faces are culled",
                    own_out.n == CAULDRON_MAX_BOXES && own_out.buf[ 0 ].packed_lighting[ FACE_RIGHT ] == NO_LIGHT_NO_DRAW &&
                        own_out.buf[ 1 ].packed_lighting[ FACE_BOTTOM ] == NO_LIGHT_NO_DRAW );
    }

    const glm::ivec3 pos( 30, 11, 40 );
    glm::ivec3 out( -1, -1, -1 );
    int which_face = -1;
    double hit_t = -1.0;
    world.set_loaded_block( pos, { CAULDRON, 0, 0, CAULDRON, 0 } );
    check_bool( "cauldron ray: centre ray reaches the inner floor",
                RayTraversal::find_block_from_to( world, glm::dvec3( 30.5, 12.5, 40.5 ), glm::dvec3( 30.5, 10.5, 40.5 ), out, &which_face, 0,
                                                  &hit_t ) &&
                    out == pos && which_face == FACE_TOP && fabs( hit_t - 1.25 ) < 0.001 );
    check_bool( "cauldron ray: wall ray stops on the rim",
                RayTraversal::find_block_from_to( world, glm::dvec3( 30.0 + 1.0 / 16.0, 12.5, 40.5 ), glm::dvec3( 30.0 + 1.0 / 16.0, 10.5, 40.5 ),
                                                  out, &which_face, 0, &hit_t ) &&
                    out == pos && which_face == FACE_TOP && fabs( hit_t - 0.5 ) < 0.001 );
    return failures;
}

// Campfires draw Java's template_campfire: two low z-logs, two x-logs
// stacked on them, a coal bed plate between, and a crossed-quad flame on
// the Flowers channel. The def's 16x7x16 box stays the pick/collision
// shape — MC's own campfire box.
int test_campfire( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    RepGameState &gs = *new RepGameState( );
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;

    int failures = 0;
    auto check_bool = [ & ]( const char *name, bool cond ) {
        if ( !cond ) {
            failures++;
        }
        pr_test( "  %-58s %s", name, cond ? "PASS" : "FAIL" );
    };

    const Block *fire_def = block_definition_get_definition( CAMPFIRE );
    const Block *soul_def = block_definition_get_definition( SOUL_CAMPFIRE );
    check_bool( "campfire def: both variants use the campfire shape",
                fire_def->is_campfire && soul_def->is_campfire &&
                    fire_def->rotate_on_placement && soul_def->rotate_on_placement );
    check_bool( "campfire def: pick/collision is MC's 16x7x16 box",
                fire_def->scale.x == 16 && fire_def->scale.y == 7 && fire_def->scale.z == 16 &&
                    fire_def->non_full_size && fire_def->collides_with_player && fire_def->is_pickable );

    BlockBox boxes[ CAMPFIRE_MAX_BOXES ];
    check_bool( "campfire boxes: low z-logs flank the pit",
                campfire_boxes( boxes ) == CAMPFIRE_MAX_BOXES && boxes[ 0 ].scale[ 0 ] == 4 && boxes[ 0 ].scale[ 2 ] == 16 &&
                    boxes[ 0 ].offset[ 0 ] == 1 && boxes[ 1 ].offset[ 0 ] == 11 && boxes[ 0 ].scale[ 1 ] == 4 );
    check_bool( "campfire boxes: x-logs stack across them at y 3-7",
                boxes[ 2 ].scale[ 0 ] == 16 && boxes[ 2 ].scale[ 2 ] == 4 && boxes[ 2 ].offset[ 1 ] == 3 &&
                    boxes[ 2 ].offset[ 2 ] == 1 && boxes[ 3 ].offset[ 2 ] == 11 );
    check_bool( "campfire boxes: coal bed plate buries its x faces",
                boxes[ 4 ].scale[ 0 ] == 6 && boxes[ 4 ].scale[ 1 ] == 1 && boxes[ 4 ].scale[ 2 ] == 16 &&
                    boxes[ 4 ].offset[ 0 ] == 5 && boxes[ 4 ].skip_faces == ( ( 1u << FACE_LEFT ) | ( 1u << FACE_RIGHT ) ) );

    unsigned short faces[ NUM_FACES_IN_CUBE ];
    campfire_box_faces( fire_def, 0, faces );
    check_bool( "campfire faces: west log pits lit_log, caps bark and ends",
                faces[ FACE_RIGHT ] == TEX_CAMPFIRE_LOG_LIT && faces[ FACE_LEFT ] == TEX_CAMPFIRE_LOG &&
                    faces[ FACE_BACK ] == TEX_CAMPFIRE_LOG_END && faces[ FACE_TOP ] == TEX_CAMPFIRE_LOG_TOP &&
                    faces[ FACE_BOTTOM ] == TEX_CAMPFIRE_LOG_TOP );
    campfire_box_faces( fire_def, 2, faces );
    check_bool( "campfire faces: upper x-log glows under the fire",
                faces[ FACE_BACK ] == TEX_CAMPFIRE_LOG_LIT && faces[ FACE_FRONT ] == TEX_CAMPFIRE_LOG_LIT &&
                    faces[ FACE_BOTTOM ] == TEX_CAMPFIRE_LOG_LIT && faces[ FACE_LEFT ] == TEX_CAMPFIRE_LOG_END );
    campfire_box_faces( fire_def, 4, faces );
    check_bool( "campfire faces: coal bed animates embers over charcoal",
                faces[ FACE_TOP ] == TEX_CAMPFIRE_COALS && faces[ FACE_BOTTOM ] == TEX_CAMPFIRE_DARK &&
                    faces[ FACE_BACK ] == TEX_CAMPFIRE_LOG );
    campfire_box_faces( soul_def, 4, faces );
    check_bool( "campfire faces: soul bed gets its own ember band", faces[ FACE_TOP ] == TEX_SOUL_CAMPFIRE_COALS );

    {
        const BlockState fire_state = { CAMPFIRE, 0, 0, CAMPFIRE, 0 };
        BlockEmitParams emit = {};
        emit.block = fire_def;
        emit.state = &fire_state;
        emit.mesh_x = emit.mesh_y = emit.mesh_z = 1;
        for ( int f = 0; f < NUM_FACES_IN_CUBE; f++ ) {
            emit.packed_lighting[ f ] = NO_LIGHT_BRIGHT;
        }
        emit.cull_against_neighbors = false;
        struct EmitBuf {
            BlockCoords buf[ CAMPFIRE_MAX_BOXES + 1 ];
            int n = 0;
        } own_out, cross_out;
        auto buf_alloc = []( void *ctx ) -> BlockCoords * {
            EmitBuf &b = *static_cast<EmitBuf *>( ctx );
            return b.n < CAMPFIRE_MAX_BOXES + 1 ? &b.buf[ b.n++ ] : nullptr;
        };
        const BlockEmitSink sink = { &own_out, buf_alloc, &cross_out, buf_alloc };
        int extra = -1;
        check_bool( "campfire emit: five boxes plus the fire cross", block_emit_count( emit, &extra ) == CAMPFIRE_MAX_BOXES && extra == 1 );
        block_emit_cell( emit, sink );
        check_bool( "campfire emit: flame cross on the Flowers channel",
                    cross_out.n == 1 && cross_out.buf[ 0 ].face[ FACE_BACK ] == TEX_CAMPFIRE &&
                        cross_out.buf[ 0 ].face[ FACE_FRONT ] == TEX_CAMPFIRE && cross_out.buf[ 0 ].offset_y == 1 &&
                        cross_out.buf[ 0 ].scale_y == 16 &&
                        // A yawed cell's cross reads the rotated texture
                        // slots — all four laterals carry the flame.
                        cross_out.buf[ 0 ].face[ FACE_LEFT ] == TEX_CAMPFIRE &&
                        cross_out.buf[ 0 ].face[ FACE_RIGHT ] == TEX_CAMPFIRE );
        check_bool( "campfire emit: logs sample the bark band, bed its coals",
                    own_out.n == CAMPFIRE_MAX_BOXES && own_out.buf[ 0 ].tex_offset_y == -12 &&
                        own_out.buf[ 0 ].face[ FACE_TOP ] == TEX_CAMPFIRE_LOG_TOP &&
                        own_out.buf[ 4 ].face[ FACE_TOP ] == TEX_CAMPFIRE_COALS &&
                        own_out.buf[ 4 ].packed_lighting[ FACE_LEFT ] == NO_LIGHT_NO_DRAW );
        check_bool( "campfire emit: end caps track the log columns",
                    own_out.n == CAMPFIRE_MAX_BOXES && ( own_out.buf[ 0 ].face_shift & BLOCK_COORDS_WORLD_TEXOFFSET ) != 0 );

        {
            // Yawed 90: the shader turns the lateral faces' extent but reads
            // tex_offset x/z unrotated, so the logs carry their world-space
            // offset — the west log lands at world z 1-5 and the back x-log
            // at world x 11-15, keeping the end caps on campfire_log_end's
            // cut patches. The bed keeps its def-space window (the coals
            // band sits at cols 5-10 of its up face).
            const BlockState yawed_state = { CAMPFIRE, BLOCK_ROTATE_90, 0, CAMPFIRE, 0 };
            BlockEmitParams yawed = emit;
            yawed.state = &yawed_state;
            own_out.n = cross_out.n = 0;
            block_emit_cell( yawed, sink );
            check_bool( "campfire emit: yawed log end caps keep their patches",
                        own_out.n == CAMPFIRE_MAX_BOXES && own_out.buf[ 0 ].tex_offset_x == 0 && own_out.buf[ 0 ].tex_offset_z == -1 &&
                            own_out.buf[ 2 ].tex_offset_x == -11 && own_out.buf[ 2 ].tex_offset_z == 0 &&
                            own_out.buf[ 2 ].tex_offset_y == -12 && own_out.buf[ 4 ].tex_offset_x == -5 &&
                            own_out.buf[ 4 ].tex_offset_z == 0 );
        }

        // A covering neighbor below culls the floor faces; an opaque block
        // on +z culls the front end caps — Java's cullface.
        emit.cull_against_neighbors = true;
        emit.nb.at( 0, -1, 0 ) = { STONE, 0, 0, STONE, 0 };
        emit.nb.at( 0, 0, 1 ) = { STONE, 0, 0, STONE, 0 };
        own_out.n = cross_out.n = 0;
        block_emit_cell( emit, sink );
        check_bool( "campfire emit: covering support culls the undersides",
                    own_out.n == CAMPFIRE_MAX_BOXES && own_out.buf[ 0 ].packed_lighting[ FACE_BOTTOM ] == NO_LIGHT_NO_DRAW &&
                        own_out.buf[ 4 ].packed_lighting[ FACE_BOTTOM ] == NO_LIGHT_NO_DRAW );
        check_bool( "campfire emit: opaque +z neighbor culls the front ends",
                    own_out.n == CAMPFIRE_MAX_BOXES && own_out.buf[ 0 ].packed_lighting[ FACE_FRONT ] == NO_LIGHT_NO_DRAW &&
                        own_out.buf[ 4 ].packed_lighting[ FACE_FRONT ] == NO_LIGHT_NO_DRAW );
        check_bool( "campfire emit: x-logs' open ends stay drawn",
                    own_out.n == CAMPFIRE_MAX_BOXES && own_out.buf[ 2 ].packed_lighting[ FACE_LEFT ] == NO_LIGHT_BRIGHT &&
                        own_out.buf[ 3 ].packed_lighting[ FACE_RIGHT ] == NO_LIGHT_BRIGHT );
    }

    {
        // The icon: the five model boxes plus the fire plate, ordered
        // far-to-near — plate (model 5) sits at icon index 3.
        BlockBox icon_boxes[ ICON_MAX_BOXES ];
        check_bool( "campfire icon: six boxes, fire plate mid-order",
                    block_icon_boxes( fire_def, icon_boxes ) == CAMPFIRE_ICON_BOXES &&
                        icon_boxes[ 3 ].scale[ 1 ] == 15 && icon_boxes[ 5 ].scale[ 2 ] == 4 );
        const glm::vec3 log_off = block_icon_tex_offset( fire_def, icon_boxes[ 0 ], 0 );
        check_bool( "campfire icon: log boxes sample the bark band",
                    log_off.x == -1.0f && log_off.y == -12.0f && log_off.z == 0.0f );
        // The plate's broad face draws the flame tile whole (no u shift
        // splitting it down the middle); its 1px rim stays empty.
        const glm::vec3 plate_off = block_icon_tex_offset( fire_def, icon_boxes[ 3 ], 3 );
        unsigned short plate_faces[ NUM_FACES_IN_CUBE ];
        block_icon_box_faces( fire_def, 3, plate_faces );
        check_bool( "campfire icon: fire plate shows the whole flame",
                    plate_off == glm::vec3( 0.0f ) && plate_faces[ FACE_FRONT ] == TEX_CAMPFIRE &&
                        plate_faces[ FACE_TOP ] == TEX_AIR && plate_faces[ FACE_RIGHT ] == TEX_AIR );
    }

    const glm::ivec3 pos( 30, 11, 40 );
    glm::ivec3 out( -1, -1, -1 );
    int which_face = -1;
    double hit_t = -1.0;
    world.set_loaded_block( pos, { CAMPFIRE, 0, 0, CAMPFIRE, 0 } );
    check_bool( "campfire ray: downward ray stops on the 7px logs",
                RayTraversal::find_block_from_to( world, glm::dvec3( 30.5, 12.5, 40.5 ), glm::dvec3( 30.5, 10.5, 40.5 ), out, &which_face, 0,
                                                  &hit_t ) &&
                    out == pos && which_face == FACE_TOP && fabs( hit_t - 1.0625 ) < 0.001 );
    check_bool( "campfire collision: tops out at 7/16",
                fabs( Collision::block_collision_top( world, pos ) - ( 11.0 + 7.0 / 16.0 ) ) < 0.001 );
    return failures;
}
