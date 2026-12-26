// Redstone + door mechanics tests — split out of rep_tests.cpp.
#include "test_util.hpp"
#include "common/block_update_events/BlockNextToChangeEvent.hpp"
#include "common/block_update_events/PressurePlateEvent.hpp"
#include "common/block_update_events/PistonEvent.hpp"
#include "common/piston_push.hpp"
#include "common/observer.hpp"
#include "common/repeater.hpp"
#include "common/chunk_dimensions.hpp"
#include "common/constants_player.hpp"
#include "common/constants_redstone.hpp"
// Redstone mechanics, focused on the redstone torch:
//
//        dust(D2) lamp2  dust(G_d)  y=13
//  torch(T2) B dust(D) piston lamp glass  y=12   T2 attached to B's -x face
//           T1  S       dust(D3)   T3      y=11
//           S0                     S2      y=10
//
//   lamp3 sits at (9,12,11), beside the powered piston and the OFF torch.
//
// Minecraft semantics being verified:
//  - A torch strongly ("hard") powers the block directly above it: B=15.
//  - A hard-powered block powers adjacent dust: D=14, D2=14.
//  - A torch attached to a powered block turns off: T2=0.
//  - A powered block (weak or strong) activates adjacent mechanisms: the
//    piston extends a head and the lamp lights, both storing "activated" (1).
//  - A powered mechanism does NOT emit: dust beside the lit lamp stays 0.
//  - Only solid blocks hold power: glass above T3 stays 0, so dust on top
//    of the glass is not powered either.
//  - Powered opaque-but-non-solid blocks transmit nothing: the powered
//    piston does not activate the lamp beside it. A powered mechanism is
//    activated, not emitting: the lit lamp does not activate lamp2 above it,
//    so two lamps can't latch each other once their source is gone.
int test_redstone( ) {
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

    // Static terrain: written directly, like a chunk load.
    const BlockState stone = { STONE, 0, 0, STONE, 0 };
    world.set_loaded_block( glm::ivec3( 10, 10, 10 ), stone ); // S0: torch support
    world.set_loaded_block( glm::ivec3( 10, 12, 10 ), stone ); // B: block above the torch
    world.set_loaded_block( glm::ivec3( 11, 11, 10 ), stone ); // support under D
    world.set_loaded_block( glm::ivec3( 10, 11, 8 ), stone );  // support under D3
    world.set_loaded_block( glm::ivec3( 13, 10, 10 ), stone ); // S2: T3 support

    // Dust staircases at x=20-27: glass treads carry power up but not down
    // (the gap above a lower dust, not the side block, decides the diagonal
    // edge); stone treads carry both ways.
    const BlockState glass = { GLASS, 0, 0, GLASS, 0 };
    world.set_loaded_block( glm::ivec3( 20, 10, 10 ), stone ); // s1 tread
    world.set_loaded_block( glm::ivec3( 21, 11, 10 ), glass ); // s2 tread
    world.set_loaded_block( glm::ivec3( 22, 12, 10 ), glass ); // s3 tread
    world.set_loaded_block( glm::ivec3( 25, 10, 10 ), stone ); // s4 tread
    world.set_loaded_block( glm::ivec3( 26, 11, 10 ), stone ); // s5 tread

    // Blocked staircases: the corner cell above the lower dust gates the
    // diagonal edge. A solid corner blocks it entirely; a glass corner stays
    // open. All inside the 32-wide test chunk.
    world.set_loaded_block( glm::ivec3( 28, 10, 10 ), stone ); // b1 tread
    world.set_loaded_block( glm::ivec3( 29, 11, 10 ), stone ); // stair (b2 support)
    world.set_loaded_block( glm::ivec3( 28, 12, 10 ), stone ); // solid corner above b1
    world.set_loaded_block( glm::ivec3( 28, 10, 14 ), stone ); // b3 tread
    world.set_loaded_block( glm::ivec3( 29, 11, 14 ), stone ); // stair (b4 support)
    world.set_loaded_block( glm::ivec3( 28, 12, 14 ), glass ); // glass corner above b3

    // Redstone components placed through the real event path so power updates
    // propagate exactly as in gameplay.
    auto place = [ & ]( const glm::ivec3 &pos, const BlockState &block_state ) {
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos, block_state, false );
    };
    place( glm::ivec3( 10, 11, 10 ), { REDSTONE_TORCH, 0, 0, REDSTONE_TORCH, 0 } );  // T1: floor torch
    place( glm::ivec3( 11, 12, 10 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } ); // D: dust beside B
    place( glm::ivec3( 10, 13, 10 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } ); // D2: dust on top of B
    place( glm::ivec3( 9, 12, 10 ), { REDSTONE_TORCH, 6, 0, REDSTONE_TORCH, 0 } );  // T2: attached to B
    place( glm::ivec3( 10, 12, 11 ), { PISTON, 0, 0, PISTON, 0 } );                // piston beside B, faces +z
    place( glm::ivec3( 10, 12, 9 ), { REDSTONE_LAMP, 0, 0, REDSTONE_LAMP, 0 } );   // lamp beside B
    place( glm::ivec3( 10, 12, 8 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } ); // D3: dust beside lamp
    place( glm::ivec3( 13, 11, 10 ), { REDSTONE_TORCH, 0, 0, REDSTONE_TORCH, 0 } ); // T3: floor torch under glass
    place( glm::ivec3( 13, 12, 10 ), { GLASS, 0, 0, GLASS, 0 } );                  // glass above T3: can't be powered
    place( glm::ivec3( 13, 13, 10 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } ); // G_d: dust on glass
    place( glm::ivec3( 10, 13, 9 ), { REDSTONE_LAMP, 0, 0, REDSTONE_LAMP, 0 } );   // lamp2 above lit lamp
    place( glm::ivec3( 9, 12, 11 ), { REDSTONE_LAMP, 0, 0, REDSTONE_LAMP, 0 } );   // lamp3 beside powered piston

    // Glass staircase: source at the bottom must climb it.
    place( glm::ivec3( 20, 11, 10 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } ); // s1
    place( glm::ivec3( 21, 12, 10 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } ); // s2
    place( glm::ivec3( 22, 13, 10 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } ); // s3
    place( glm::ivec3( 20, 11, 11 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } ); // source beside s1

    // Stone staircase: source at the top must descend it.
    place( glm::ivec3( 25, 11, 10 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } ); // s4
    place( glm::ivec3( 26, 12, 10 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } ); // s5
    place( glm::ivec3( 26, 12, 11 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } ); // source beside s5

    // Blocked staircases.
    place( glm::ivec3( 28, 11, 10 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } ); // b1
    place( glm::ivec3( 29, 12, 10 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } ); // b2 (blocked)
    place( glm::ivec3( 28, 11, 11 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } ); // source beside b1
    place( glm::ivec3( 28, 11, 14 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } ); // b3
    place( glm::ivec3( 29, 12, 14 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } ); // b4 (glass corner)
    place( glm::ivec3( 28, 11, 15 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } ); // source beside b3

    // Latch regression: two adjacent lamps must not sustain each other once
    // the source is removed — a powered mechanism is activated, not emitting.
    place( glm::ivec3( 28, 11, 18 ), { REDSTONE_LAMP, 0, 0, REDSTONE_LAMP, 0 } );   // M1 (sourced)
    place( glm::ivec3( 29, 11, 18 ), { REDSTONE_LAMP, 0, 0, REDSTONE_LAMP, 0 } );   // M2 (only neighbor is M1)
    place( glm::ivec3( 28, 11, 19 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } ); // source beside M1

    test_run_redstone_ticks( gs, 20 );

    int failures = 0;
    failures += check_power( world, "torch T1 (floor torch)", glm::ivec3( 10, 11, 10 ), 15 );
    failures += check_power( world, "B: block above torch (hard powered)", glm::ivec3( 10, 12, 10 ), 15 );
    failures += check_power( world, "D: dust beside hard powered block", glm::ivec3( 11, 12, 10 ), 14 );
    failures += check_power( world, "D2: dust on top of hard powered block", glm::ivec3( 10, 13, 10 ), 14 );
    failures += check_power( world, "T2: torch attached to powered block", glm::ivec3( 9, 12, 10 ), 0 );
    failures += check_power( world, "piston beside powered block", glm::ivec3( 10, 12, 11 ), 1 );
    failures += check_power( world, "lamp beside powered block", glm::ivec3( 10, 12, 9 ), 1 );
    failures += check_id( world, "piston head extended into (10,12,12)", glm::ivec3( 10, 12, 12 ), PISTON_ARM_COLLISION );
    failures += check_power( world, "D3: dust beside powered lamp (no emit)", glm::ivec3( 10, 12, 8 ), 0 );
    failures += check_power( world, "glass above torch (non-solid, no power)", glm::ivec3( 13, 12, 10 ), 0 );
    failures += check_power( world, "dust on glass (no power through glass)", glm::ivec3( 13, 13, 10 ), 0 );
    failures += check_power( world, "lamp2 above powered lamp (no relay)", glm::ivec3( 10, 13, 9 ), 0 );
    failures += check_power( world, "lamp3 beside powered piston (no relay)", glm::ivec3( 9, 12, 11 ), 0 );

    failures += check_power( world, "s1: dust at glass staircase base", glm::ivec3( 20, 11, 10 ), 14 );
    failures += check_power( world, "s2: dust climbing glass stair 1", glm::ivec3( 21, 12, 10 ), 13 );
    failures += check_power( world, "s3: dust climbing glass stair 2", glm::ivec3( 22, 13, 10 ), 12 );
    failures += check_power( world, "s5: dust on stone stair top (sourced)", glm::ivec3( 26, 12, 10 ), 14 );
    failures += check_power( world, "s4: dust descending stone stair", glm::ivec3( 25, 11, 10 ), 13 );

    failures += check_power( world, "b1: dust below blocked corner", glm::ivec3( 28, 11, 10 ), 14 );
    failures += check_power( world, "b2: dust past solid corner (blocked)", glm::ivec3( 29, 12, 10 ), 0 );
    failures += check_power( world, "b3: dust below glass corner", glm::ivec3( 28, 11, 14 ), 14 );
    failures += check_power( world, "b4: dust past glass corner (open)", glm::ivec3( 29, 12, 14 ), 13 );

    failures += check_power( world, "M1: lamp beside source", glm::ivec3( 28, 11, 18 ), 1 );
    failures += check_power( world, "M2: lamp beside powered lamp (no chain)", glm::ivec3( 29, 11, 18 ), 0 );

    // The extended head at (10,12,12) is raycast-targetable on its plate box
    // even though is_pickable stays false (the door upper precedent): a ray
    // at the plate hits the head cell, a ray beside it passes through, and
    // mining retargets the base via piston_head_base.
    {
        auto check_bool = [ & ]( const char *name, bool cond ) {
            pr_test( "  %-55s %s", name, cond ? "PASS" : "FAIL" );
            if ( !cond ) {
                failures++;
            }
        };
        glm::ivec3 out( -1, -1, -1 );
        int face = -1;
        double t = -1.0;
        check_bool( "piston head: -z ray hits the plate face",
                    RayTraversal::find_block_from_to( world, glm::dvec3( 10.5, 12.5, 14.5 ), glm::dvec3( 10.5, 12.5, 11.5 ), out, &face, 0, &t ) &&
                        out == glm::ivec3( 10, 12, 12 ) && face == FACE_BACK && fabs( t - 1.5 ) < 0.01 );
        check_bool( "piston head: side ray at plate depth hits",
                    RayTraversal::find_block_from_to( world, glm::dvec3( 8.5, 12.5, 12.9 ), glm::dvec3( 12.5, 12.5, 12.9 ), out, &face ) &&
                        out == glm::ivec3( 10, 12, 12 ) && face == FACE_LEFT );
        check_bool( "piston head: side ray through the arm shaft hits",
                    RayTraversal::find_block_from_to( world, glm::dvec3( 8.5, 12.5, 12.5 ), glm::dvec3( 12.5, 12.5, 12.5 ), out, &face, 0, &t ) &&
                        out == glm::ivec3( 10, 12, 12 ) && face == FACE_LEFT && fabs( t - 1.875 ) < 0.01 );
        out = glm::ivec3( -1, -1, -1 );
        RayTraversal::find_block_from_to( world, glm::dvec3( 8.5, 12.7, 12.5 ), glm::dvec3( 12.5, 12.7, 12.5 ), out, &face );
        check_bool( "piston head: side ray above the shaft misses it", out != glm::ivec3( 10, 12, 12 ) );
        // The extended base's open throat: a ray threading the recess meets
        // the 4x4x4 arm stub, not the void behind it.
        t = -1.0;
        check_bool( "piston base: ray through the throat hits the arm stub",
                    RayTraversal::find_block_from_to( world, glm::dvec3( 12.5, 12.5, 11.9 ), glm::dvec3( 8.5, 12.5, 11.9 ), out, &face, 0, &t ) &&
                        out == glm::ivec3( 10, 12, 11 ) && face == FACE_RIGHT && fabs( t - 1.875 ) < 0.01 );
        // Collision matches the same boxes: a player can't clip through the
        // shaft region, while a narrow body still threads the arm gap.
        check_bool( "piston head: player can't clip through the arm",
                    Collision::collides_at( world, glm::dvec3( 10.5, 14.0, 12.4 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
        check_bool( "piston head: thin body still slips beside the arm",
                    !Collision::collides_at( world, glm::dvec3( 10.2, 14.0, 12.4 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT, 0.1 ) );
        check_bool( "piston head: placement cell beyond the plate",
                    RayTraversal::placement_cell( glm::ivec3( 10, 12, 12 ), FACE_BACK ) == glm::ivec3( 10, 12, 13 ) );
        const BlockState head_state = world.get_loaded_block( glm::ivec3( 10, 12, 12 ) );
        check_bool( "piston head: base pairing finds (10,12,11)",
                    piston_head_base( world, glm::ivec3( 10, 12, 12 ), head_state ) == glm::ivec3( 10, 12, 11 ) );
        check_bool( "piston head: orphaned head pairs to itself",
                    piston_head_base( world, glm::ivec3( 10, 12, 13 ), head_state ) == glm::ivec3( 10, 12, 13 ) );
    }

    // Teardown phase: breaking the source must unpower the whole glass
    // staircase — a missed diagonal update would leave it stuck on. Blocking
    // the corner above s4 must cut the stone staircase's downward feed.
    place( glm::ivec3( 20, 11, 11 ), BLOCK_STATE_AIR );
    place( glm::ivec3( 25, 12, 10 ), stone );
    place( glm::ivec3( 28, 11, 19 ), BLOCK_STATE_AIR );
    test_run_redstone_ticks( gs, 20 );
    failures += check_power( world, "s1 after source removed", glm::ivec3( 20, 11, 10 ), 0 );
    failures += check_power( world, "s2 after source removed", glm::ivec3( 21, 12, 10 ), 0 );
    failures += check_power( world, "s3 after source removed", glm::ivec3( 22, 13, 10 ), 0 );
    failures += check_power( world, "s4 after corner blocked", glm::ivec3( 25, 11, 10 ), 0 );
    failures += check_power( world, "M1 after source removed (no latch)", glm::ivec3( 28, 11, 18 ), 0 );
    failures += check_power( world, "M2 after source removed (no latch)", glm::ivec3( 29, 11, 18 ), 0 );

    // Mining a head lands its removal on the base (change_block retargets
    // pos_destroy through piston_head_base): the base write then pops the
    // head through the same survive check an orphaned head uses.
    place( glm::ivec3( 10, 12, 11 ), BLOCK_STATE_AIR );
    test_run_redstone_ticks( gs, 5 );
    failures += check_id( world, "piston base removed", glm::ivec3( 10, 12, 11 ), AIR );
    failures += check_id( world, "piston head popped with base", glm::ivec3( 10, 12, 12 ), AIR );
    return failures;
}

// Doors: the rotation encoding, generated definitions, pair
// placement/breaking, the swinging slab hitbox, right-click toggle, the
// hinge rule for double doors, and MC redstone edge semantics.
int test_doors( ) {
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

    // --- door_rotations / door_facing round-trip ---------------------------
    bool round_trip = true;
    for ( int f = 0; f < 4; f++ ) {
        for ( int open = 0; open < 2; open++ ) {
            for ( int hinge = 0; hinge < 2; hinge++ ) {
                unsigned char lower_rot, upper_rot;
                door_rotations( (unsigned char)f, open != 0, hinge != 0, lower_rot, upper_rot );
                round_trip &= door_facing( lower_rot, upper_rot ) == f;
                round_trip &= ( ( lower_rot & BLOCK_ROTATE_DOOR_FLAG ) != 0 ) == ( open != 0 );
                round_trip &= ( ( upper_rot & BLOCK_ROTATE_DOOR_FLAG ) != 0 ) == ( hinge != 0 );
                round_trip &= ( lower_rot & 3 ) == door_yaw( (unsigned char)f, open != 0, hinge != 0 );
                round_trip &= ( upper_rot & 3 ) == ( lower_rot & 3 );
            }
        }
    }
    check_bool( "door: rotations round-trip all 16 states", round_trip );
    check_bool( "door: F=0 open hinge-left yaws +1", door_yaw( 0, true, false ) == 1 );
    check_bool( "door: F=0 open hinge-right yaws -1", door_yaw( 0, true, true ) == 3 );
    check_bool( "door: block_yaw strips the flag bit", block_yaw( block_definition_get_definition( WOODEN_DOOR ), 5 ) == 1 );

    // --- generated definitions ---------------------------------------------
    const BlockID door_lowers[] = {
        WOODEN_DOOR, IRON_DOOR, SPRUCE_DOOR, BIRCH_DOOR, JUNGLE_DOOR, ACACIA_DOOR, DARK_OAK_DOOR,
        BAMBOO_DOOR, CHERRY_DOOR, COPPER_DOOR, CRIMSON_DOOR, EXPOSED_COPPER_DOOR, MANGROVE_DOOR, OXIDIZED_COPPER_DOOR, PALE_OAK_DOOR,
        POPLAR_DOOR, WARPED_DOOR, WAXED_COPPER_DOOR, WAXED_EXPOSED_COPPER_DOOR, WAXED_OXIDIZED_COPPER_DOOR, WAXED_WEATHERED_COPPER_DOOR,
        WEATHERED_COPPER_DOOR,
    };
    bool defs_ok = true;
    for ( BlockID id : door_lowers ) {
        const Block *b = block_definition_get_definition( id );
        if ( !b->is_door || b->is_door_upper || b->door_partner == LAST_BLOCK_ID ) {
            defs_ok = false;
            continue;
        }
        const Block *partner = block_definition_get_definition( b->door_partner );
        defs_ok &= partner->is_door && partner->is_door_upper && partner->door_partner == id && !partner->is_pickable;
        defs_ok &= b->collides_with_player && b->is_redstone_mechanism && b->scale.z == 3 && b->offset.z == 13;
    }
    check_bool( "def: all 22 lowers pair with a non-pickable upper", defs_ok );
    check_bool( "def: iron door is redstone-only",
                block_definition_get_definition( IRON_DOOR )->door_redstone_only &&
                    block_definition_get_definition( IRON_DOOR_UPPER )->door_redstone_only &&
                    !block_definition_get_definition( WOODEN_DOOR )->door_redstone_only );
    check_bool( "def: block_item_id maps upper to lower", block_item_id( WOODEN_DOOR_UPPER ) == WOODEN_DOOR );

    // --- world ---------------------------------------------------------------
    RepGameState &gs = *new RepGameState( ); // leaked on purpose — see test_tnt
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;
    const BlockState stone = { STONE, 0, 0, STONE, 0 };
    const BlockState oak_door = { WOODEN_DOOR, 0, 0, WOODEN_DOOR, 0 };
    const BlockState redstone_block = { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 };
    // Floor at y=10 with a hole at (15,10,15) and a blocked upper cell at
    // (18,12,15).
    for ( int x = 4; x <= 24; x++ ) {
        for ( int z = 4; z <= 24; z++ ) {
            world.set_loaded_block( glm::ivec3( x, 10, z ), stone );
        }
    }
    world.set_loaded_block( glm::ivec3( 15, 10, 15 ), BLOCK_STATE_AIR );
    world.set_loaded_block( glm::ivec3( 18, 12, 15 ), stone );

    auto place = [ & ]( const glm::ivec3 &pos, const BlockState &block_state ) {
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos, block_state, false );
    };
    auto run = [ & ]( const int ticks ) {
        test_run_redstone_ticks( gs, ticks );
    };
    auto toggle = [ & ]( const glm::ivec3 &pos ) {
        gs.blockUpdateQueue.addBlockUpdate<DoorEvent>( gs.tick_number, pos, DoorEvent::TOGGLE );
    };
    auto is_open = [ & ]( const glm::ivec3 &pos ) {
        return ( world.get_loaded_block( pos ).rotation & BLOCK_ROTATE_DOOR_FLAG ) != 0;
    };

    // A lower on a solid floor writes both halves; a missing floor or a
    // blocked upper cell places nothing.
    place( glm::ivec3( 10, 11, 10 ), oak_door );
    place( glm::ivec3( 15, 11, 15 ), oak_door );
    place( glm::ivec3( 18, 11, 15 ), oak_door );
    run( 2 );
    failures += check_id( world, "placed: lower written", glm::ivec3( 10, 11, 10 ), WOODEN_DOOR );
    failures += check_id( world, "placed: upper written", glm::ivec3( 10, 12, 10 ), WOODEN_DOOR_UPPER );
    failures += check_id( world, "no floor: nothing placed", glm::ivec3( 15, 11, 15 ), AIR );
    failures += check_id( world, "blocked upper: nothing placed", glm::ivec3( 18, 11, 15 ), AIR );

    // Uppers stay is_pickable=false (creative exclusion) but must still be
    // targetable: a horizontal pick ray through the upper slab hits it.
    glm::ivec3 pick_out( -1, -1, -1 );
    int pick_face = -1;
    RayTraversal::find_block_from_to( world, glm::dvec3( 10.5, 12.5, 9.5 ), glm::dvec3( 10.5, 12.5, 11.5 ), pick_out, &pick_face );
    check_bool( "pick: ray hits the upper half", pick_out == glm::ivec3( 10, 12, 10 ) );

    // A second door on the first's right becomes the pair's hinge-right
    // member (matching facing required).
    place( glm::ivec3( 11, 11, 10 ), oak_door );
    run( 2 );
    check_bool( "double door: right member gets hinge right", ( world.get_loaded_block( glm::ivec3( 11, 12, 10 ) ).rotation & BLOCK_ROTATE_DOOR_FLAG ) != 0 );
    check_bool( "double door: left member stays hinge left", ( world.get_loaded_block( glm::ivec3( 10, 12, 10 ) ).rotation & BLOCK_ROTATE_DOOR_FLAG ) == 0 );

    // The closed F=0 slab sits at the cell's +z edge (z .8125..1); opened
    // (hinge-left) it swings to the x 0..0.1875 strip.
    const double eye_y = 11.0 + PLAYER_EYE_HEIGHT;
    check_bool( "collision: closed door blocks +z edge", Collision::collides_at( world, glm::dvec3( 10.5, eye_y, 10.9 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
    check_bool( "collision: closed door leaves -z side free", !Collision::collides_at( world, glm::dvec3( 10.5, eye_y, 10.2 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
    toggle( glm::ivec3( 10, 11, 10 ) );
    run( 2 );
    check_bool( "toggle: lower open bit set", is_open( glm::ivec3( 10, 11, 10 ) ) );
    check_bool( "toggle: upper yaw follows", ( world.get_loaded_block( glm::ivec3( 10, 12, 10 ) ).rotation & 3 ) == door_yaw( 0, true, false ) );
    check_bool( "collision: open door blocks the x 0..3 strip", Collision::collides_at( world, glm::dvec3( 10.05, eye_y, 10.5 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
    check_bool( "collision: open door frees the +z edge", !Collision::collides_at( world, glm::dvec3( 10.5, eye_y, 10.9 ), PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) );
    toggle( glm::ivec3( 10, 12, 10 ) ); // clicking the upper toggles too
    run( 2 );
    check_bool( "toggle: closes again", !is_open( glm::ivec3( 10, 11, 10 ) ) );

    // Breaking either half pops the other through the survive check.
    place( glm::ivec3( 11, 12, 10 ), BLOCK_STATE_AIR );
    run( 2 );
    failures += check_id( world, "breaking upper removes lower", glm::ivec3( 11, 11, 10 ), AIR );
    place( glm::ivec3( 10, 11, 10 ), BLOCK_STATE_AIR );
    run( 2 );
    failures += check_id( world, "breaking lower removes upper", glm::ivec3( 10, 12, 10 ), AIR );

    // Redstone edge semantics: a source next to the lower opens the door.
    place( glm::ivec3( 20, 11, 20 ), oak_door );
    place( glm::ivec3( 21, 11, 20 ), redstone_block );
    run( 10 );
    check_bool( "redstone: rising edge opens", is_open( glm::ivec3( 20, 11, 20 ) ) );

    // A hand toggle while powered survives — no edge, no re-open.
    toggle( glm::ivec3( 20, 11, 20 ) );
    run( 10 );
    check_bool( "redstone: hand-close while powered stays closed", !is_open( glm::ivec3( 20, 11, 20 ) ) );

    // Falling then rising edges close and re-open it.
    place( glm::ivec3( 21, 11, 20 ), BLOCK_STATE_AIR );
    run( 10 );
    check_bool( "redstone: stays closed after power removed", !is_open( glm::ivec3( 20, 11, 20 ) ) );
    place( glm::ivec3( 21, 11, 20 ), redstone_block );
    run( 10 );
    check_bool( "redstone: rising edge re-opens", is_open( glm::ivec3( 20, 11, 20 ) ) );
    place( glm::ivec3( 21, 11, 20 ), BLOCK_STATE_AIR );
    run( 10 );
    check_bool( "redstone: falling edge closes", !is_open( glm::ivec3( 20, 11, 20 ) ) );

    // Powering only the upper half also opens the door.
    place( glm::ivec3( 20, 13, 20 ), redstone_block );
    run( 10 );
    check_bool( "redstone: powering the upper opens", is_open( glm::ivec3( 20, 11, 20 ) ) );

    // --- tall plants (TALL_GRASS / TALL_GRASS_UPPER) ----------------------
    const Block *tg = block_definition_get_definition( TALL_GRASS );
    const Block *tgu = block_definition_get_definition( TALL_GRASS_UPPER );
    check_bool( "tall plant: partners point at each other",
                tg->tall_plant_partner == TALL_GRASS_UPPER && tgu->tall_plant_partner == TALL_GRASS && block_is_tall_plant( tg ) && block_is_tall_plant( tgu ) );
    check_bool( "tall plant: only the upper is flagged", !tg->is_tall_plant_upper && tgu->is_tall_plant_upper );
    check_bool( "tall plant: upper hidden (not pickable)", !tgu->is_pickable && tg->is_pickable );
    check_bool( "tall plant: upper maps to TALL_GRASS item", block_item_id( TALL_GRASS_UPPER ) == TALL_GRASS );

    // Grass floor at y=10 (collides -> satisfies needs_place_on_any_solid
    // top), a blocked upper cell above (33,12,30), and a spot with no floor.
    const BlockState grass = { GRASS, 0, 0, GRASS, 0 };
    for ( int x = 30; x <= 36; x++ ) {
        for ( int z = 30; z <= 36; z++ ) {
            world.set_loaded_block( glm::ivec3( x, 10, z ), grass );
        }
    }
    world.set_loaded_block( glm::ivec3( 33, 12, 30 ), stone );
    const BlockState tall_grass = { TALL_GRASS, 0, 0, TALL_GRASS, 0 };
    place( glm::ivec3( 30, 11, 30 ), tall_grass );
    place( glm::ivec3( 33, 11, 30 ), tall_grass ); // blocked upper cell
    place( glm::ivec3( 38, 11, 38 ), tall_grass ); // no floor
    run( 2 );
    failures += check_id( world, "tall plant: lower written", glm::ivec3( 30, 11, 30 ), TALL_GRASS );
    failures += check_id( world, "tall plant: upper written", glm::ivec3( 30, 12, 30 ), TALL_GRASS_UPPER );
    failures += check_id( world, "tall plant: blocked upper places nothing", glm::ivec3( 33, 11, 30 ), AIR );
    failures += check_id( world, "tall plant: no floor places nothing", glm::ivec3( 38, 11, 38 ), AIR );

    // The upper is !is_pickable (creative exclusion) but must still be
    // targetable: a pick ray through the upper cross-quads hits it.
    pick_out = glm::ivec3( -1, -1, -1 );
    pick_face = -1;
    RayTraversal::find_block_from_to( world, glm::dvec3( 29.5, 12.5, 29.5 ), glm::dvec3( 31.5, 12.5, 31.5 ), pick_out, &pick_face );
    check_bool( "tall plant: pick ray hits the upper half", pick_out == glm::ivec3( 30, 12, 30 ) );

    // Breaking either half pops the other through the survive check.
    place( glm::ivec3( 30, 12, 30 ), BLOCK_STATE_AIR );
    run( 2 );
    failures += check_id( world, "tall plant: breaking upper removes lower", glm::ivec3( 30, 11, 30 ), AIR );
    place( glm::ivec3( 30, 11, 30 ), tall_grass );
    run( 2 );
    failures += check_id( world, "tall plant: replanted", glm::ivec3( 30, 12, 30 ), TALL_GRASS_UPPER );
    place( glm::ivec3( 30, 11, 30 ), BLOCK_STATE_AIR );
    run( 2 );
    failures += check_id( world, "tall plant: breaking lower removes upper", glm::ivec3( 30, 12, 30 ), AIR );
    place( glm::ivec3( 30, 11, 30 ), tall_grass );
    run( 2 );
    place( glm::ivec3( 30, 10, 30 ), BLOCK_STATE_AIR ); // knock the ground out
    run( 2 );
    failures += check_id( world, "tall plant: ground gone pops lower", glm::ivec3( 30, 11, 30 ), AIR );
    failures += check_id( world, "tall plant: ground gone pops upper", glm::ivec3( 30, 12, 30 ), AIR );

    // Legacy gen (the overworld band): every TALL_GRASS in a generated chunk
    // pairs with its upper and vice versa.
    {
        bool pairs_ok = true;
        int lowers = 0, uppers = 0;
        for ( const glm::ivec3 cp : { glm::ivec3( 0, 0, 0 ), glm::ivec3( -1, 0, -1 ), glm::ivec3( 0, 0, -1 ) } ) {
            Chunk chunk;
            chunk.chunk_pos = cp;
            chunk.cells = chunk_alloc_cells( );
            chunk.extras = nullptr;
            chunk.light.air_mask = nullptr;
            chunk.light.shade_mask = nullptr;
            MapGen::load_block_c( &chunk );
            StructureGen::place( chunk );
            for ( int x = 0; x < CHUNK_SIZE_X; x++ ) {
                for ( int y = 0; y < CHUNK_SIZE_Y; y++ ) {
                    for ( int z = 0; z < CHUNK_SIZE_Z; z++ ) {
                        const BlockID id = chunk.get_block( glm::ivec3( x, y, z ) ).id;
                        if ( id == TALL_GRASS ) {
                            lowers++;
                            
                            if ( chunk.get_block( glm::ivec3( x, y + 1, z ) ).id != TALL_GRASS_UPPER ) {
                                pairs_ok = false;
                            }
                        }
                        if ( id == TALL_GRASS_UPPER ) {
                            uppers++;
                            if ( y == 0 || chunk.get_block( glm::ivec3( x, y - 1, z ) ).id != TALL_GRASS ) {
                                pairs_ok = false;
                            }
                        }
                    }
                }
            }
            chunk_free_cells( chunk.cells );
        }
        check_bool( "mapgen: tall-grass halves always paired", pairs_ok );
        check_bool( "mapgen: tall grass actually generates", lowers > 0 && lowers == uppers );
    }
    return failures;
}


// Repeaters: the facing/delay encoding, the one-way power pass through
// RepeaterEvent, per-delay timing and MC's pulse extension, hard power into
// the front block (mechanism cap included), repeater-to-repeater chains,
// dust connections along the facing axis only, and the floor-support kill.
int test_repeaters( ) {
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

    // --- encoding helpers ----------------------------------------------------
    check_bool( "repeater: rot 0 outputs -z", repeater_output_dir( 0 ) == glm::ivec3( 0, 0, -1 ) );
    check_bool( "repeater: rot 1 outputs +x", repeater_output_dir( 1 ) == glm::ivec3( 1, 0, 0 ) );
    check_bool( "repeater: rot 2 outputs +z", repeater_output_dir( 2 ) == glm::ivec3( 0, 0, 1 ) );
    check_bool( "repeater: rot 3 outputs -x", repeater_output_dir( 3 ) == glm::ivec3( -1, 0, 0 ) );
    bool delay_ok = true;
    const BlockID delay_ids[ 4 ] = { REPEATER, REPEATER_DELAY_2, REPEATER_DELAY_3, REPEATER_DELAY_4 };
    for ( int d = 1; d <= 4; d++ ) {
        const BlockState s = repeater_with_delay( { REPEATER, 0, 0, REPEATER, 0 }, d );
        delay_ok &= repeater_delay( s ) == d && s.display_id == delay_ids[ d - 1 ];
    }
    check_bool( "repeater: delay/display_id round-trips 1-4", delay_ok );
    check_bool( "repeater: cycle wraps 4 back to 1",
                repeater_delay( repeater_cycle_delay( repeater_with_delay( { REPEATER, 0, 0, REPEATER, 0 }, 4 ) ) ) == 1 );
    check_bool( "repeater: delay scales by REDSTONE_REPEATER_STEP_GT",
                repeater_delay_gt( repeater_with_delay( { REPEATER, 0, 0, REPEATER, 0 }, 3 ) ) == 3 * REDSTONE_REPEATER_STEP_GT );

    RepGameState &gs = *new RepGameState( ); // leaked on purpose — see test_redstone
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;
    const BlockState stone = { STONE, 0, 0, STONE, 0 };
    // Repeaters need a solid support: a stone floor under the test area.
    for ( int x = 0; x < 32; x++ ) {
        for ( int z = 0; z < 32; z++ ) {
            world.set_loaded_block( glm::ivec3( x, 10, z ), stone );
        }
    }
    auto place = [ & ]( const glm::ivec3 &pos, const BlockState &block_state ) {
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos, block_state, false );
    };
    auto run = [ & ]( const int ticks ) {
        test_run_redstone_ticks( gs, ticks );
    };
    const BlockState rep_x = { REPEATER, 1, 0, REPEATER, 0 }; // facing +x

    // --- power pass ----------------------------------------------------------
    // block -- dust -- repeater(+x) -- dust, plus dust beside the repeater's
    // sides that must stay dark.
    place( glm::ivec3( 4, 11, 4 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
    place( glm::ivec3( 5, 11, 4 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } );
    place( glm::ivec3( 6, 11, 4 ), rep_x );
    place( glm::ivec3( 7, 11, 4 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } );
    place( glm::ivec3( 6, 11, 3 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } );
    place( glm::ivec3( 6, 11, 5 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } );

    // Direction: a source at the repeater's front drives neither the output
    // nor the dust behind it.
    place( glm::ivec3( 9, 11, 4 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } );
    place( glm::ivec3( 10, 11, 4 ), rep_x );
    place( glm::ivec3( 11, 11, 4 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );

    run( 10 );
    failures += check_power( world, "repeater powered through dust", glm::ivec3( 6, 11, 4 ), 15 );
    failures += check_power( world, "dust in front of powered repeater", glm::ivec3( 7, 11, 4 ), 14 );
    failures += check_power( world, "dust beside repeater (-z) stays dark", glm::ivec3( 6, 11, 3 ), 0 );
    failures += check_power( world, "dust beside repeater (+z) stays dark", glm::ivec3( 6, 11, 5 ), 0 );
    failures += check_power( world, "repeater ignores a source at its front", glm::ivec3( 10, 11, 4 ), 0 );
    failures += check_power( world, "dust behind front-fed repeater stays dark", glm::ivec3( 9, 11, 4 ), 0 );

    // --- delay timing --------------------------------------------------------
    // One repeater per delay: the gap between the game tick the input first
    // reads on and the game tick the output reaches 15 is 2 * delay gt.
    long input_on[ 5 ] = { -1, -1, -1, -1, -1 };
    long power_on[ 5 ] = { -1, -1, -1, -1, -1 };
    for ( int d = 1; d <= 4; d++ ) {
        place( glm::ivec3( 19, 11, 8 + d ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
        place( glm::ivec3( 20, 11, 8 + d ), repeater_with_delay( rep_x, d ) );
    }
    for ( int i = 0; i < 100; i++ ) {
        gs.tick_number++;
        repgame_drain_block_updates( gs );
        const long now = redstone_tick_now( gs );
        for ( int d = 1; d <= 4; d++ ) {
            const glm::ivec3 p( 20, 11, 8 + d );
            const BlockState s = world.get_loaded_block( p );
            if ( input_on[ d ] < 0 && repeater_input_powered( world, p, s ) ) {
                input_on[ d ] = now;
            }
            if ( power_on[ d ] < 0 && s.current_redstone_power == 15 ) {
                power_on[ d ] = now;
            }
        }
    }
    for ( int d = 1; d <= 4; d++ ) {
        const long gap = ( input_on[ d ] >= 0 && power_on[ d ] >= 0 ) ? power_on[ d ] - input_on[ d ] : -1;
        check_bool( d == 1   ? "repeater delay 1: on within [2,3] gt" :
                    d == 2   ? "repeater delay 2: on within [4,5] gt" :
                    d == 3   ? "repeater delay 3: on within [6,7] gt" :
                               "repeater delay 4: on within [8,9] gt",
                    gap >= 2 * d && gap <= 2 * d + 1 );
    }

    // --- pulse extension -----------------------------------------------------
    // A 1-gt input pulse on a delay-4 repeater still produces a full-delay
    // output pulse (the event re-arms when the input is already gone).
    const glm::ivec3 pulse_rep( 24, 11, 16 );
    place( glm::ivec3( 23, 11, 16 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
    place( pulse_rep, repeater_with_delay( rep_x, 4 ) );
    test_run_game_ticks( gs, 8 ); // input on and the tick scheduled, but the delay hasn't elapsed
    place( glm::ivec3( 23, 11, 16 ), BLOCK_STATE_AIR );
    long pulse_on = -1;
    long pulse_off = -1;
    for ( int i = 0; i < 200; i++ ) {
        gs.tick_number++;
        repgame_drain_block_updates( gs );
        const long now = redstone_tick_now( gs );
        const int p = world.get_loaded_block( pulse_rep ).current_redstone_power;
        if ( pulse_on < 0 && p == 15 ) {
            pulse_on = now;
        }
        if ( pulse_on >= 0 && p == 0 ) {
            pulse_off = now;
            break;
        }
    }
    check_bool( "pulse: delay-4 repeater still turns on", pulse_on >= 0 );
    check_bool( "pulse: stays on about the full delay",
                pulse_on >= 0 && pulse_off > pulse_on && pulse_off - pulse_on >= 4 * REDSTONE_REPEATER_STEP_GT - 1 &&
                    pulse_off - pulse_on <= 4 * REDSTONE_REPEATER_STEP_GT + 2 );
    check_bool( "pulse: no repeater tick left pending", gs.pending_repeater_ticks.empty( ) );

    // --- hard power out the front ---------------------------------------------
    // repeater -> stone: the stone is hard 15, dust on its far side reads 14,
    // and a torch on the stone turns off. A lamp in front of a second
    // repeater is capped to "activated" (1).
    place( glm::ivec3( 3, 11, 20 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
    place( glm::ivec3( 4, 11, 20 ), rep_x );
    place( glm::ivec3( 5, 11, 20 ), stone );
    place( glm::ivec3( 6, 11, 20 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } );
    place( glm::ivec3( 5, 12, 20 ), { REDSTONE_TORCH, 0, 0, REDSTONE_TORCH, 0 } );
    place( glm::ivec3( 8, 11, 20 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
    place( glm::ivec3( 9, 11, 20 ), rep_x );
    place( glm::ivec3( 10, 11, 20 ), { REDSTONE_LAMP, 0, 0, REDSTONE_LAMP, 0 } );

    // --- chain ---------------------------------------------------------------
    // rep1 -> rep2: the second fires only after both delays.
    place( glm::ivec3( 14, 11, 24 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
    place( glm::ivec3( 15, 11, 24 ), rep_x );
    place( glm::ivec3( 16, 11, 24 ), repeater_with_delay( rep_x, 2 ) );

    // --- dust shape ----------------------------------------------------------
    // Lone dust behind the repeater becomes a LINE along its axis; lone dust
    // at its side stays a CROSS (no connection off-axis).
    place( glm::ivec3( 20, 11, 28 ), rep_x );
    place( glm::ivec3( 19, 11, 28 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } );
    place( glm::ivec3( 20, 11, 29 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } );

    run( 5 );
    failures += check_power( world, "repeater hard-powers the front block", glm::ivec3( 5, 11, 20 ), 15 );
    failures += check_power( world, "dust past hard-powered block", glm::ivec3( 6, 11, 20 ), 14 );
    failures += check_power( world, "torch on powered stone turns off", glm::ivec3( 5, 12, 20 ), 0 );
    failures += check_power( world, "lamp in front of repeater caps at 1", glm::ivec3( 10, 11, 20 ), 1 );
    failures += check_power( world, "chain: rep1 on", glm::ivec3( 15, 11, 24 ), 15 );
    failures += check_power( world, "chain: rep2 still off inside delay 2", glm::ivec3( 16, 11, 24 ), 0 );
    check_bool( "dust behind repeater is a LINE", world.get_loaded_block( glm::ivec3( 19, 11, 28 ) ).display_id == REDSTONE_WIRE_LINE_1 );
    check_bool( "dust beside repeater stays a CROSS", world.get_loaded_block( glm::ivec3( 20, 11, 29 ) ).display_id == REDSTONE_WIRE_CROSS );

    run( 10 );
    failures += check_power( world, "chain: rep2 on after both delays", glm::ivec3( 16, 11, 24 ), 15 );

    // --- support -------------------------------------------------------------
    // Removing the block under a repeater pops it like a torch.
    place( glm::ivec3( 26, 11, 28 ), rep_x );
    run( 4 );
    place( glm::ivec3( 26, 10, 28 ), BLOCK_STATE_AIR );
    run( 10 );
    failures += check_id( world, "repeater pops without its support", glm::ivec3( 26, 11, 28 ), AIR );

    // A piston head is a moving part, not a floor: dust and repeaters placed
    // on top of an extended head are rejected.
    place( glm::ivec3( 28, 11, 24 ), { PISTON, 4, 0, PISTON, 0 } ); // facing up
    place( glm::ivec3( 28, 11, 23 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
    run( 6 );
    failures += check_id( world, "piston head extended upward", glm::ivec3( 28, 12, 24 ), PISTON_ARM_COLLISION );
    place( glm::ivec3( 28, 13, 24 ), rep_x );
    run( 4 );
    failures += check_id( world, "repeater can't rest on a piston head", glm::ivec3( 28, 13, 24 ), AIR );
    place( glm::ivec3( 28, 13, 24 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } );
    run( 4 );
    failures += check_id( world, "dust can't rest on a piston head", glm::ivec3( 28, 13, 24 ), AIR );

    // A repeater isn't a solid floor either: nothing redstone rests on one.
    place( glm::ivec3( 30, 11, 28 ), rep_x );
    run( 4 );
    failures += check_id( world, "repeater support placed", glm::ivec3( 30, 11, 28 ), REPEATER );
    place( glm::ivec3( 30, 12, 28 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } );
    run( 4 );
    failures += check_id( world, "dust can't rest on a repeater", glm::ivec3( 30, 12, 28 ), AIR );
    place( glm::ivec3( 30, 12, 28 ), rep_x );
    run( 4 );
    failures += check_id( world, "repeater can't rest on a repeater", glm::ivec3( 30, 12, 28 ), AIR );

    // Piston bases aren't floors either, whatever their facing.
    place( glm::ivec3( 24, 11, 30 ), { PISTON, 0, 0, PISTON, 0 } );       // sideways (+z)
    place( glm::ivec3( 26, 11, 30 ), { PISTON, 4, 0, PISTON, 0 } );       // upward
    place( glm::ivec3( 27, 11, 30 ), { STICKY_PISTON, 0, 0, STICKY_PISTON, 0 } );
    run( 4 );
    failures += check_id( world, "sideways piston placed", glm::ivec3( 24, 11, 30 ), PISTON );
    failures += check_id( world, "upward piston placed", glm::ivec3( 26, 11, 30 ), PISTON );
    failures += check_id( world, "sticky piston placed", glm::ivec3( 27, 11, 30 ), STICKY_PISTON );
    place( glm::ivec3( 24, 12, 30 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } );
    place( glm::ivec3( 26, 12, 30 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } );
    place( glm::ivec3( 27, 12, 30 ), rep_x );
    run( 4 );
    failures += check_id( world, "dust can't rest on a sideways piston", glm::ivec3( 24, 12, 30 ), AIR );
    failures += check_id( world, "dust can't rest on an upward piston", glm::ivec3( 26, 12, 30 ), AIR );
    failures += check_id( world, "repeater can't rest on a sticky piston", glm::ivec3( 27, 12, 30 ), AIR );

    // A downward piston's flat back face points up: dust rests on it fine.
    place( glm::ivec3( 29, 11, 30 ), { PISTON, 5, 0, PISTON, 0 } );
    run( 4 );
    failures += check_id( world, "downward piston placed", glm::ivec3( 29, 11, 30 ), PISTON );
    place( glm::ivec3( 29, 12, 30 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } );
    run( 4 );
    check_bool( "dust rests on a downward piston", world.get_loaded_block( glm::ivec3( 29, 12, 30 ) ).id != AIR );

    check_bool( "no repeater ticks left pending", gs.pending_repeater_ticks.empty( ) );
    return failures;
}

// A redstone-queue probe for the batch-semantics check: counts its fires
// and, when `chain` is set, queues another copy of itself at delay 0 —
// which must wait for the next drain, not run in the same batch.
static int clock_probe_hits = 0;
class ClockProbeEvent : public BlockUpdateEvent {
  public:
    ClockProbeEvent( long tick_number, bool chain ) : BlockUpdateEvent( tick_number ), chain( chain ) {
    }
    void performAction( RepGameState &state ) override {
        clock_probe_hits++;
        if ( this->chain ) {
            schedule_redstone_update<ClockProbeEvent>( state, 0, false );
        }
    }
    bool sim_allowed( const RepGameState & ) const override {
        return true; // test probe: always runs
    }
    void on_sim_dropped( RepGameState & ) override {
        // No dedupe slot.
    }
    bool capture_timer( TimerFileRecord & ) const override {
        return false; // not a persisted timer: test-only probe
    }

  private:
    bool chain;
};

// The redstone clock itself: the tick_number -> game-tick mapping, delay-0
// and delay-n firing semantics, dust staying fast, and the MC delays of
// torches, pistons, buttons and pressure plates.
int test_redstone_clock( ) {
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
    RepGameState &gs = *new RepGameState( ); // leaked on purpose — see test_redstone
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;
    const BlockState stone = { STONE, 0, 0, STONE, 0 };
    for ( int x = 0; x < 32; x++ ) {
        for ( int z = 0; z < 32; z++ ) {
            world.set_loaded_block( glm::ivec3( x, 10, z ), stone );
        }
    }
    auto place = [ & ]( const glm::ivec3 &pos, const BlockState &block_state ) {
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos, block_state, false );
    };

    // --- clock mapping --------------------------------------------------------
    {
        bool monotonic = true, gaps78 = true;
        long prev = -1, last_change = 0;
        for ( long t = 0; t <= 200; t++ ) {
            gs.tick_number = t;
            const long now = redstone_tick_now( gs );
            if ( now < prev ) {
                monotonic = false;
            }
            if ( now != prev ) {
                if ( prev >= 0 && t - last_change != 7 && t - last_change != 8 ) {
                    gaps78 = false;
                }
                last_change = t;
            }
            prev = now;
        }
        gs.tick_number = 0;
        check_bool( "clock: 0 at tick 0", redstone_tick_now( gs ) == 0 );
        gs.tick_number = 144;
        check_bool( "clock: 20 at tick 144", redstone_tick_now( gs ) == 20 );
        check_bool( "clock: monotonic, advances every 7-8 ticks", monotonic && gaps78 );
        gs.tick_number = 0;
    }

    // --- delay 0 --------------------------------------------------------------
    // Fires in the next drain — no redstone-tick boundary needed — and a
    // delay-0 event it queues does not run in the same drain.
    clock_probe_hits = 0;
    schedule_redstone_update<ClockProbeEvent>( gs, 0, true );
    gs.tick_number++;
    repgame_drain_block_updates( gs );
    check_bool( "clock: delay-0 event fired on the next drain", clock_probe_hits == 1 );
    gs.tick_number++;
    repgame_drain_block_updates( gs );
    check_bool( "clock: delay-0 child waited for the next drain", clock_probe_hits == 2 );

    // --- delay n --------------------------------------------------------------
    // A STONE write at delay 3 stays unapplied while the clock is behind and
    // lands on the first drain reaching start + 3.
    const glm::ivec3 p3( 5, 11, 5 );
    const long start = redstone_tick_now( gs );
    schedule_redstone_update<PlayerBlockPlacedEvent>( gs, 3, p3, BlockState{ STONE, 0, 0, STONE, 0 }, false );
    bool early = false;
    while ( redstone_tick_now( gs ) < start + 3 ) {
        early |= world.get_loaded_block( p3 ).id == STONE;
        gs.tick_number++;
        repgame_drain_block_updates( gs );
    }
    check_bool( "clock: delay-3 write waits for the clock", !early );
    if ( world.get_loaded_block( p3 ).id != STONE ) {
        gs.tick_number++;
        repgame_drain_block_updates( gs );
    }
    check_bool( "clock: delay-3 write applied at the boundary", world.get_loaded_block( p3 ).id == STONE );

    // --- dust is instant ------------------------------------------------------
    // A 10-dust line from a redstone block: the settle converges the wire in
    // the source write's own drain, so the far end is lit before a single
    // redstone tick elapses — and at exactly source-9 power, proving the
    // per-hop decay is unchanged. The source goes down last so its settle
    // recomputes the already-placed wire; the line avoids x=0, a chunk
    // border where test-world writes are dropped.
    for ( int x = 11; x <= 19; x++ ) {
        place( glm::ivec3( x, 11, 20 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } );
    }
    test_run_game_ticks( gs, 10 );
    place( glm::ivec3( 10, 11, 20 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
    test_run_game_ticks( gs, 1 );
    failures += check_power( world, "clock: 10-dust far end lit in its write's drain", glm::ivec3( 19, 11, 20 ), 6 );

    // --- torch: 2 gt ----------------------------------------------------------
    // Powering the stone under a torch turns it off 2 gt later. The rig sits
    // on the y=11 layer so the power source lands on an empty cell.
    place( glm::ivec3( 14, 11, 8 ), stone );
    test_run_game_ticks( gs, 1 ); // the torch validates against a landed attachment — same-batch pop order is heap order
    place( glm::ivec3( 14, 12, 8 ), { REDSTONE_TORCH, 0, 0, REDSTONE_TORCH, 0 } );
    test_run_redstone_ticks( gs, 3 );
    failures += check_power( world, "clock: torch on before the edge", glm::ivec3( 14, 12, 8 ), 15 );
    place( glm::ivec3( 15, 11, 8 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
    long attach_on = -1, torch_off = -1;
    for ( int i = 0; i < 80; i++ ) {
        gs.tick_number++;
        repgame_drain_block_updates( gs );
        const long now = redstone_tick_now( gs );
        if ( attach_on < 0 && world.get_loaded_block( glm::ivec3( 14, 11, 8 ) ).current_redstone_power > 0 ) {
            attach_on = now;
        }
        if ( torch_off < 0 && world.get_loaded_block( glm::ivec3( 14, 12, 8 ) ).current_redstone_power == 0 ) {
            torch_off = now;
        }
    }
    check_bool( "clock: torch reads 15 until 2 gt", attach_on >= 0 && torch_off - attach_on >= 2 );
    check_bool( "clock: torch off by 3 gt", attach_on >= 0 && torch_off - attach_on <= 3 );

    // --- piston: move starts on the edge, lands 2 gt later ----------------------
    // The delay-0 PistonEvent writes MOVING_PISTON cells on its drain; the
    // landed head appears PISTON_MOVE_GT after that.
    place( glm::ivec3( 18, 11, 12 ), { PISTON, 0, 0, PISTON, 0 } ); // faces +z
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 18, 11, 11 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
    long edge = -1, head_on = -1;
    for ( int i = 0; i < 40; i++ ) {
        gs.tick_number++;
        repgame_drain_block_updates( gs );
        const long now = redstone_tick_now( gs );
        if ( edge < 0 && world.get_loaded_block( glm::ivec3( 18, 11, 12 ) ).current_redstone_power > 0 ) {
            edge = now;
        }
        if ( head_on < 0 && world.get_loaded_block( glm::ivec3( 18, 11, 13 ) ).id == PISTON_ARM_COLLISION ) {
            head_on = now;
        }
    }
    check_bool( "clock: piston lands 2+ gt after its edge", edge >= 0 && head_on - edge >= 2 );
    check_bool( "clock: piston extended", head_on >= 0 && head_on - edge <= 4 );

    // --- buttons: 20/30 gt -----------------------------------------------------
    // rot-0 buttons mount on the -z side, so each gets a stone behind it.
    auto button_release_gt = [ & ]( const glm::ivec3 &pos, const BlockState &button ) {
        place( pos + glm::ivec3( 0, 0, -1 ), stone );
        test_run_game_ticks( gs, 1 ); // the button validates against a landed mount — same-batch pop order is heap order
        place( pos, button );
        test_run_redstone_ticks( gs, 2 );
        repgame_press_button( gs, pos );
        test_run_game_ticks( gs, 2 ); // the instant press write applies
        const long t0 = redstone_tick_now( gs );
        long rel = -1;
        for ( int i = 0; i < 300; i++ ) {
            gs.tick_number++;
            repgame_drain_block_updates( gs );
            if ( world.get_loaded_block( pos ).current_redstone_power == 0 ) {
                rel = redstone_tick_now( gs ) - t0;
                break;
            }
        }
        return rel;
    };
    const long stone_rel = button_release_gt( glm::ivec3( 22, 11, 16 ), { STONE_BUTTON, 0, 0, STONE_BUTTON, 0 } );
    check_bool( "clock: stone button released in [19,21] gt", stone_rel >= 19 && stone_rel <= 21 );
    const long wood_rel = button_release_gt( glm::ivec3( 24, 11, 16 ), { WOODEN_BUTTON, 0, 0, WOODEN_BUTTON, 0 } );
    check_bool( "clock: wood button released in [29,31] gt", wood_rel >= 29 && wood_rel <= 31 );

    // Floor/ceiling buttons strongly power the block they mount, not a side
    // neighbor, using the same vertical mount space as levers.
    const glm::ivec3 floor_button( 28, 11, 16 );
    const glm::ivec3 ceil_button( 30, 11, 16 );
    place( floor_button + glm::ivec3( 0, -1, 0 ), stone );
    place( ceil_button + glm::ivec3( 0, 1, 0 ), stone );
    test_run_game_ticks( gs, 1 ); // supports land before the buttons validate
    place( floor_button, { STONE_BUTTON, BUTTON_ROT_FLOOR, 0, STONE_BUTTON, 0 } );
    place( ceil_button, { STONE_BUTTON, BUTTON_ROT_CEILING, 0, STONE_BUTTON, 0 } );
    test_run_redstone_ticks( gs, 2 );
    repgame_press_button( gs, floor_button );
    repgame_press_button( gs, ceil_button );
    test_run_redstone_ticks( gs, 3 );
    failures += check_power( world, "floor button owns 15", floor_button, 15 );
    failures += check_power( world, "floor button hard-powers its mount", floor_button + glm::ivec3( 0, -1, 0 ), 15 );
    failures += check_power( world, "ceiling button owns 15", ceil_button, 15 );
    failures += check_power( world, "ceiling button hard-powers its mount", ceil_button + glm::ivec3( 0, 1, 0 ), 15 );

    // --- pressure plate: 20 gt recheck -----------------------------------------
    // A pressed plate with nobody on it releases at its next recheck.
    const glm::ivec3 plate( 26, 11, 24 );
    place( plate, { STONE_PRESSURE_PLATE, 0, 0, STONE_PRESSURE_PLATE, 0 } );
    test_run_redstone_ticks( gs, 2 );
    gs.camera.pos = glm::dvec3( 26.5, 11.0 + PLAYER_EYE_HEIGHT, 24.5 );
    gs.watched_pressure_plates.insert( plate );
    schedule_redstone_update<PressurePlateEvent>( gs, 0, plate );
    test_run_redstone_ticks( gs, 2 );
    check_bool( "clock: plate pressed while stood on", world.get_loaded_block( plate ).current_redstone_power == 15 );
    gs.camera.pos.y += 10.0;
    const long t0 = redstone_tick_now( gs );
    long plate_rel = -1;
    for ( int i = 0; i < 300; i++ ) {
        gs.tick_number++;
        repgame_drain_block_updates( gs );
        if ( world.get_loaded_block( plate ).current_redstone_power == 0 ) {
            plate_rel = redstone_tick_now( gs ) - t0;
            break;
        }
    }
    check_bool( "clock: plate releases within 21 gt", plate_rel >= 1 && plate_rel <= 21 );

    return failures;
}

// Lever power semantics: a thrown lever owns its power (never times out,
// never recomputed by neighbor writes), hard-powers the block it mounts —
// floor, wall or ceiling — and weakly feeds adjacent dust and mechanisms.
// Toggling back decays everything; breaking the mount pops the lever.
int test_lever( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    RepGameState &gs = *new RepGameState( ); // leaked on purpose — see test_redstone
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
    const BlockState stone = { STONE, 0, 0, STONE, 0 };

    // Static terrain: a floor under the floor lever, a -z wall for the
    // rot-0 lever, a ceiling over the rot-5 lever, blocks under the dust.
    const glm::ivec3 floor_lever( 4, 11, 20 );
    const glm::ivec3 wall_lever( 8, 11, 20 );
    const glm::ivec3 ceil_lever( 12, 11, 20 );
    world.set_loaded_block( floor_lever + glm::ivec3( 0, -1, 0 ), stone );
    world.set_loaded_block( wall_lever + glm::ivec3( 0, 0, -1 ), stone );
    world.set_loaded_block( ceil_lever + glm::ivec3( 0, 1, 0 ), stone );
    world.set_loaded_block( glm::ivec3( 5, 10, 20 ), stone );
    world.set_loaded_block( glm::ivec3( 8, 10, 21 ), stone );
    world.set_loaded_block( glm::ivec3( 16, 10, 21 ), stone );

    auto place = [ & ]( const glm::ivec3 &pos, const BlockState &block_state ) {
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos, block_state, false );
    };
    place( floor_lever, { LEVER, LEVER_ROT_FLOOR, 0, LEVER, 0 } );
    place( wall_lever, { LEVER, 0, 0, LEVER, 0 } );                        // wall mount, support at -z
    place( ceil_lever, { LEVER, LEVER_ROT_CEILING, 0, LEVER, 0 } );
    place( glm::ivec3( 5, 11, 20 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } ); // dust beside the floor lever
    place( glm::ivec3( 8, 11, 21 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } ); // dust beside the wall lever
    place( glm::ivec3( 4, 11, 19 ), { REDSTONE_LAMP, 0, 0, REDSTONE_LAMP, 0 } );             // mechanism beside the floor lever
    test_run_redstone_ticks( gs, 2 );

    failures += check_power( world, "unpowered lever starts at 0", floor_lever, 0 );

    // Toggle on: the lever stores 15, hard-powers its mount, weakly feeds
    // adjacent dust and mechanisms.
    repgame_toggle_lever( gs, floor_lever );
    test_run_redstone_ticks( gs, 3 );
    failures += check_power( world, "thrown lever owns 15", floor_lever, 15 );
    failures += check_power( world, "floor mount block hard-powered", floor_lever + glm::ivec3( 0, -1, 0 ), 15 );
    failures += check_power( world, "dust beside lever", glm::ivec3( 5, 11, 20 ), 14 );
    failures += check_power( world, "lamp beside lever activated", glm::ivec3( 4, 11, 19 ), 1 );

    // Latched: an unrelated neighbor write doesn't recompute the lever.
    place( glm::ivec3( 4, 11, 22 ), stone );
    test_run_redstone_ticks( gs, 2 );
    failures += check_power( world, "lever stays powered across neighbor writes", floor_lever, 15 );

    // Wall mount: the wall block is the attachment.
    repgame_toggle_lever( gs, wall_lever );
    test_run_redstone_ticks( gs, 3 );
    failures += check_power( world, "wall lever owns 15", wall_lever, 15 );
    failures += check_power( world, "wall mount block hard-powered", wall_lever + glm::ivec3( 0, 0, -1 ), 15 );
    failures += check_power( world, "dust beside wall lever", glm::ivec3( 8, 11, 21 ), 14 );

    // Ceiling mount: the block above is the attachment.
    repgame_toggle_lever( gs, ceil_lever );
    test_run_redstone_ticks( gs, 3 );
    failures += check_power( world, "ceiling lever owns 15", ceil_lever, 15 );
    failures += check_power( world, "ceiling mount block hard-powered", ceil_lever + glm::ivec3( 0, 1, 0 ), 15 );

    // Toggle off: everything decays.
    repgame_toggle_lever( gs, floor_lever );
    test_run_redstone_ticks( gs, 3 );
    failures += check_power( world, "lever toggled back to 0", floor_lever, 0 );
    failures += check_power( world, "mount block depowers", floor_lever + glm::ivec3( 0, -1, 0 ), 0 );
    failures += check_power( world, "dust beside lever off", glm::ivec3( 5, 11, 20 ), 0 );
    failures += check_power( world, "lamp beside lever off", glm::ivec3( 4, 11, 19 ), 0 );

    // Repeater reads a powered lever on its back cell (rot-0 output -z →
    // the back cell is +z).
    const glm::ivec3 rep_pos( 16, 11, 20 );
    place( glm::ivec3( 16, 11, 21 ), { LEVER, LEVER_ROT_FLOOR, 0, LEVER, 0 } );
    place( rep_pos, { REPEATER, 0, 0, REPEATER, 0 } );
    test_run_redstone_ticks( gs, 3 );
    repgame_toggle_lever( gs, glm::ivec3( 16, 11, 21 ) );
    test_run_redstone_ticks( gs, 3 );
    check_bool( "repeater reads lever on its back cell",
                repeater_input_powered( world, rep_pos, world.get_loaded_block( rep_pos ) ) );

    // Support loss pops the lever through the neighbor-update kill path.
    place( wall_lever + glm::ivec3( 0, 0, -1 ), BLOCK_STATE_AIR );
    test_run_game_ticks( gs, 4 );
    failures += check_id( world, "breaking the mount pops the wall lever", wall_lever, AIR );

    return failures;
}

// Piston slide animation: a power edge writes MOVING_PISTON cells locally and
// spawns one kinematic BODY_PISTON per mover; per-cell PistonLandEvents land
// the carried states PISTON_MOVE_GT (2 gt) later, relay then.
int test_piston( ) {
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
    RepGameState &gs = *new RepGameState( ); // leaked on purpose — see test_redstone
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;
    const BlockState stone = { STONE, 0, 0, STONE, 0 };
    for ( int x = 0; x < 32; x++ ) {
        for ( int z = 0; z < 32; z++ ) {
            world.set_loaded_block( glm::ivec3( x, 10, z ), stone );
        }
    }
    auto place = [ & ]( const glm::ivec3 &pos, const BlockState &block_state ) {
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos, block_state, false );
    };
    auto piston_body_count = [ & ]( ) {
        int n = 0;
        for ( const auto &b : world.bodies.debug_bodies( ) ) {
            n += b.kind == BlockBodies::BODY_PISTON;
        }
        return n;
    };
    auto moving_count = [ & ]( ) {
        int n = 0;
        for ( int x = 0; x < 32; x++ ) {
            for ( int y = 0; y < 32; y++ ) {
                for ( int z = 0; z < 32; z++ ) {
                    n += world.get_loaded_block( glm::ivec3( x, y, z ) ).id == MOVING_PISTON;
                }
            }
        }
        return n;
    };

    // --- extension: MOVING_PISTON mid-state, lands after 2 gt -----------------
    // Piston at (5,11,5) faces +z, pushes the stone at (5,11,6) into (5,11,7).
    place( glm::ivec3( 5, 11, 5 ), { PISTON, 0, 0, PISTON, 0 } );
    place( glm::ivec3( 5, 11, 6 ), stone );
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 5, 11, 4 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
    test_run_game_ticks( gs, 3 ); // the edge + the delay-0 PistonEvent both ran
    const BlockState mid_head = world.get_loaded_block( glm::ivec3( 5, 11, 6 ) );
    const BlockState mid_dest = world.get_loaded_block( glm::ivec3( 5, 11, 7 ) );
    check_bool( "piston: head cell is MOVING_PISTON mid-slide", mid_head.id == MOVING_PISTON );
    check_bool( "piston: head cell carries the head id", mid_head.display_id == PISTON_ARM_COLLISION );
    check_bool( "piston: pushed cell is MOVING_PISTON mid-slide", mid_dest.id == MOVING_PISTON );
    check_bool( "piston: pushed cell carries the stone", mid_dest.display_id == STONE );
    check_bool( "piston: side table holds both movers", gs.piston_moves.size( ) == 2 );
    check_bool( "piston: one BODY_PISTON per mover", piston_body_count( ) == 2 );
    test_run_redstone_ticks( gs, 3 );
    failures += check_id( world, "piston: head landed", glm::ivec3( 5, 11, 6 ), PISTON_ARM_COLLISION );
    failures += check_id( world, "piston: pushed stone landed", glm::ivec3( 5, 11, 7 ), STONE );
    // Physical extension is tracked separately from activation power: the
    // landed base carries piston_extended=1 (round-tripped through the hot
    // cell bit), which is what rendering/collision key on.
    {
        const BlockState ext_base = world.get_loaded_block( glm::ivec3( 5, 11, 5 ) );
        check_bool( "piston: extended base carries piston_extended", ext_base.id == PISTON && ext_base.piston_extended != 0 && ext_base.current_redstone_power > 0 );
    }
    check_bool( "piston: no movers after landing", piston_body_count( ) == 0 );
    check_bool( "piston: side table drained", gs.piston_moves.empty( ) );
    check_bool( "piston: no orphan MOVING_PISTON cells", moving_count( ) == 0 );

    // --- plain retract: base stays MOVING_PISTON for the slide ----------------
    // Cutting the power on the extended piston at (5,11,5) makes the base a
    // moving cell too, so it keeps drawing the extended model until landing.
    place( glm::ivec3( 5, 11, 4 ), BLOCK_STATE_AIR );
    // The power-0 write and the MOVING_PISTON swap happen in the same drain:
    // drain-by-drain the base must never appear as an unpowered piston.
    bool saw_moving = false;
    bool saw_unpowered_base = false;
    for ( int i = 0; i < 16 && !saw_moving; i++ ) {
        gs.tick_number++;
        repgame_drain_block_updates( gs );
        const BlockState s = world.get_loaded_block( glm::ivec3( 5, 11, 5 ) );
        saw_moving = s.id == MOVING_PISTON;
        saw_unpowered_base = saw_unpowered_base || ( s.id == PISTON && s.current_redstone_power == 0 );
    }
    check_bool( "piston: base never flashes the retracted model", saw_moving && !saw_unpowered_base );
    const BlockState mid_base = world.get_loaded_block( glm::ivec3( 5, 11, 5 ) );
    check_bool( "piston: base is MOVING_PISTON mid-retract", mid_base.id == MOVING_PISTON && mid_base.display_id == PISTON );
    check_bool( "piston: base mover + head mover mid-retract", piston_body_count( ) == 2 );
    test_run_redstone_ticks( gs, 3 );
    const BlockState landed_base = world.get_loaded_block( glm::ivec3( 5, 11, 5 ) );
    check_bool( "piston: base landed as unpowered piston", landed_base.id == PISTON && landed_base.current_redstone_power == 0 );
    check_bool( "piston: retracted base cleared piston_extended", landed_base.piston_extended == 0 );
    failures += check_id( world, "piston: retracted head cell is AIR", glm::ivec3( 5, 11, 6 ), AIR );
    check_bool( "piston: plain retract left no orphans", moving_count( ) == 0 && gs.piston_moves.empty( ) );
    // Head-slide movers have no table entry and only expire in bodies.tick —
    // drain them so later body counts aren't polluted.
    world.bodies.tick( gs );
    check_bool( "piston: retract movers expired", piston_body_count( ) == 0 );

    // --- sticky retract: pull cell AIRs now, pulled block lands at 2 gt ------
    // Sticky piston at (8,11,5) faces +z; its head takes (8,11,6) and pulls
    // the stone at (8,11,7) back to (8,11,6) on release.
    place( glm::ivec3( 8, 11, 5 ), { STICKY_PISTON, 0, 0, STICKY_PISTON, 0 } );
    place( glm::ivec3( 8, 11, 7 ), stone );
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 8, 11, 4 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
    test_run_redstone_ticks( gs, 4 ); // extended: head at (8,11,6)
    failures += check_id( world, "piston: sticky head extended", glm::ivec3( 8, 11, 6 ), STICKY_PISTON_ARM_COLLISION );
    place( glm::ivec3( 8, 11, 4 ), BLOCK_STATE_AIR );
    test_run_game_ticks( gs, 3 );
    failures += check_id( world, "piston: pull cell vacated at once", glm::ivec3( 8, 11, 7 ), AIR );
    const BlockState mid_pull = world.get_loaded_block( glm::ivec3( 8, 11, 6 ) );
    check_bool( "piston: pulled block slides as MOVING_PISTON", mid_pull.id == MOVING_PISTON && mid_pull.display_id == STONE );
    const BlockState mid_sbase = world.get_loaded_block( glm::ivec3( 8, 11, 5 ) );
    check_bool( "piston: sticky base is MOVING_PISTON mid-retract", mid_sbase.id == MOVING_PISTON && mid_sbase.display_id == STICKY_PISTON );
    check_bool( "piston: base + head + pull movers mid-retract", piston_body_count( ) == 3 );
    test_run_redstone_ticks( gs, 3 );
    const BlockState landed_sbase = world.get_loaded_block( glm::ivec3( 8, 11, 5 ) );
    check_bool( "piston: sticky base landed unpowered", landed_sbase.id == STICKY_PISTON && landed_sbase.current_redstone_power == 0 );
    failures += check_id( world, "piston: pulled stone landed at head cell", glm::ivec3( 8, 11, 6 ), STONE );
    check_bool( "piston: retract left no orphans", moving_count( ) == 0 && gs.piston_moves.empty( ) );

    // --- power drop mid-extension: finish-on-reverse ---------------------------
    // Piston at (11,11,5) starts pushing the stone to (11,11,7); cutting the
    // power before 2 gt lands the in-flight move, then retracts the head.
    place( glm::ivec3( 11, 11, 5 ), { PISTON, 0, 0, PISTON, 0 } );
    place( glm::ivec3( 11, 11, 6 ), stone );
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 11, 11, 4 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
    test_run_game_ticks( gs, 3 ); // mid-slide: MOVING_PISTON at (11,11,6)+(11,11,7)
    check_bool( "piston: reverse setup is mid-slide", world.get_loaded_block( glm::ivec3( 11, 11, 7 ) ).id == MOVING_PISTON );
    place( glm::ivec3( 11, 11, 4 ), BLOCK_STATE_AIR );
    test_run_redstone_ticks( gs, 4 );
    failures += check_id( world, "piston: reverse finished the push", glm::ivec3( 11, 11, 7 ), STONE );
    failures += check_id( world, "piston: reverse removed the head", glm::ivec3( 11, 11, 6 ), AIR );
    check_bool( "piston: reverse left no orphans", moving_count( ) == 0 && gs.piston_moves.empty( ) );

    // --- re-power mid-retraction: base lands powered, extends again -----------
    // Piston at (20,11,5) faces +z. The retracting base cell is MOVING_PISTON
    // and ignores redstone, so the recompute on landing picks the power up.
    place( glm::ivec3( 20, 11, 5 ), { PISTON, 0, 0, PISTON, 0 } );
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 20, 11, 4 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
    test_run_redstone_ticks( gs, 4 ); // extended: head at (20,11,6)
    failures += check_id( world, "piston: repower head extended", glm::ivec3( 20, 11, 6 ), PISTON_ARM_COLLISION );
    place( glm::ivec3( 20, 11, 4 ), BLOCK_STATE_AIR );
    test_run_game_ticks( gs, 3 ); // mid-retract: base is MOVING_PISTON
    check_bool( "piston: repower setup mid-retract", world.get_loaded_block( glm::ivec3( 20, 11, 5 ) ).id == MOVING_PISTON );
    place( glm::ivec3( 20, 11, 4 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
    test_run_redstone_ticks( gs, 6 ); // base lands powered, re-extends, lands
    failures += check_id( world, "piston: repowered base landed", glm::ivec3( 20, 11, 5 ), PISTON );
    failures += check_id( world, "piston: repowered head back out", glm::ivec3( 20, 11, 6 ), PISTON_ARM_COLLISION );
    check_bool( "piston: repower left no orphans", moving_count( ) == 0 && gs.piston_moves.empty( ) );
    place( glm::ivec3( 20, 11, 4 ), BLOCK_STATE_AIR ); // settle: retract finishes
    test_run_redstone_ticks( gs, 4 );

    // --- attachment: a button mounted on the base survives a retraction -------
    // A rot-3 button's required solid face maps to its -x neighbour
    // (FACE_ROTATE_90^3[RIGHT] = FRONT), so the button at (26,11,5) mounts on
    // the +x face of the base at (25,11,5).
    place( glm::ivec3( 25, 11, 5 ), { PISTON, 0, 0, PISTON, 0 } );
    place( glm::ivec3( 26, 11, 5 ), { STONE_BUTTON, 3, 0, STONE_BUTTON, 0 } );
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 25, 11, 4 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
    test_run_redstone_ticks( gs, 4 ); // extended
    place( glm::ivec3( 25, 11, 4 ), BLOCK_STATE_AIR );
    test_run_game_ticks( gs, 3 ); // mid-retract
    failures += check_id( world, "piston: button survives mid-retract", glm::ivec3( 26, 11, 5 ), STONE_BUTTON );
    test_run_redstone_ticks( gs, 3 );
    failures += check_id( world, "piston: button survives the landing", glm::ivec3( 26, 11, 5 ), STONE_BUTTON );
    check_bool( "piston: button case left no orphans", moving_count( ) == 0 && gs.piston_moves.empty( ) );

    // --- repeater delay survives the push -------------------------------------
    // A delay-3 repeater (delay lives in display_id) keeps its full state
    // through the side table, not just the fallback encoding.
    place( glm::ivec3( 14, 11, 5 ), { PISTON, 0, 0, PISTON, 0 } );
    place( glm::ivec3( 14, 11, 6 ), { REPEATER, 0, 0, REPEATER_DELAY_3, 0 } );
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 14, 11, 4 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
    test_run_redstone_ticks( gs, 4 );
    const BlockState landed_rep = world.get_loaded_block( glm::ivec3( 14, 11, 7 ) );
    check_bool( "piston: repeater landed at destination", landed_rep.id == REPEATER );
    check_bool( "piston: repeater kept delay 3", landed_rep.display_id == REPEATER_DELAY_3 );

    // --- rescue: a MOVING_PISTON without an entry lands on its encoding -------
    world.set_loaded_block( glm::ivec3( 17, 11, 5 ), { MOVING_PISTON, 0, 0, GOLD_BLOCK, 0 } );
    piston_land_cell( gs, glm::ivec3( 17, 11, 5 ) );
    failures += check_id( world, "piston: orphan MOVING_PISTON landed via fallback", glm::ivec3( 17, 11, 5 ), GOLD_BLOCK );

    // --- push limit: a refused push never flips the base into the extended ----
    // model. Piston at (28,11,5) faces +z with 13 movable stones ahead — one
    // more than PISTON_PUSH_LIMIT. Powering it stores activation power=1 but
    // must neither create a head nor set piston_extended, and the base must
    // keep the retracted body model/collision (the reported bug: the body
    // used to convert to the extended head texture on power alone).
    // Retract-head movers from the scenarios above only expire in bodies.tick
    // — drain them so the refused-push body count starts clean.
    world.bodies.tick( gs );
    place( glm::ivec3( 28, 11, 5 ), { PISTON, 0, 0, PISTON, 0 } );
    for ( int i = 1; i <= 13; i++ ) {
        world.set_loaded_block( glm::ivec3( 28, 11, 5 + i ), stone );
    }
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 28, 11, 4 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
    test_run_redstone_ticks( gs, 4 );
    const BlockState blocked_base = world.get_loaded_block( glm::ivec3( 28, 11, 5 ) );
    check_bool( "piston: push-limited base still stores activation power", blocked_base.id == PISTON && blocked_base.current_redstone_power > 0 );
    check_bool( "piston: push-limited base never extended", blocked_base.piston_extended == 0 );
    failures += check_id( world, "piston: push-limited front cell untouched", glm::ivec3( 28, 11, 6 ), STONE );
    check_bool( "piston: push limit spawned no mover bodies", piston_body_count( ) == 0 );
    check_bool( "piston: push limit left no side-table entries", gs.piston_moves.empty( ) );

    // The mesh-powered bit is extension for pistons, not activation: this is
    // what every meshing backend sees in the hot cell.
    BlockState ext_copy = blocked_base;
    ext_copy.piston_extended = 1;
    check_bool( "piston: mesh bit is extension not activation", block_state_mesh_powered( blocked_base ) == 0 && block_state_mesh_powered( ext_copy ) == 1 );
    // The same powered-but-unextended state keeps the retracted full-size
    // body texture; the extended variant only appears once the flag is set.
    {
        const Block *piston_def = block_definition_get_definition( PISTON );
        auto adjusted = [ & ]( const BlockState &s ) {
            BlockCoords coords = {};
            coords.scale_x = piston_def->scale.x;
            coords.scale_y = piston_def->scale.y;
            coords.scale_z = piston_def->scale.z;
            for ( int f = 0; f < NUM_FACES_IN_CUBE; f++ ) {
                coords.face[ f ] = piston_def->textures[ f ];
            }
            block_adjust_coord_based_on_state( piston_def, &s, &coords );
            return coords;
        };
        const BlockCoords retracted = adjusted( blocked_base );
        check_bool( "piston: powered+blocked keeps retracted front texture", retracted.face[ FACE_FRONT ] == TEX_PISTON_TOP_NORMAL && retracted.scale_z == 16 );
        const BlockCoords extended = adjusted( ext_copy );
        check_bool( "piston: extended flag swaps to recessed model", extended.face[ FACE_FRONT ] == TEX_PISTON_FRONT_EXTENDED && extended.scale_z == 12 );
    }

    // --- interaction: moving bases/heads pick and break as the logical piston ---
    // A free-standing piston at (2,11,5) faces +z. Its moving head placeholder
    // is voxel-pickable as a head, its retracting base placeholder as a base,
    // and the kinematic body raycast canonicalizes both to the base cell.
    const glm::ivec3 interaction_base( 2, 11, 5 );
    const glm::ivec3 interaction_head( 2, 11, 6 );
    const glm::ivec3 interaction_power( 2, 11, 4 );
    place( interaction_base, { PISTON, 0, 0, PISTON, 0 } );
    test_run_redstone_ticks( gs, 2 );
    place( interaction_power, { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
    test_run_game_ticks( gs, 3 ); // mid-extension
    const BlockState moving_head = world.get_loaded_block( interaction_head );
    check_bool( "piston interaction: extension setup has moving head", moving_head.id == MOVING_PISTON && moving_head.display_id == PISTON_ARM_COLLISION );
    glm::ivec3 pick_out( -1, -1, -1 );
    int pick_face = -1;
    check_bool( "piston interaction: moving head cell raycasts as head",
                RayTraversal::find_block_from_to( world, glm::dvec3( 2.5, 11.5, 8.5 ), glm::dvec3( 2.5, 11.5, 4.5 ), pick_out, &pick_face ) &&
                    pick_out == interaction_head );
    check_bool( "piston interaction: moving head normalizes to head id",
                block_state_piston_interaction( moving_head ).id == PISTON_ARM_COLLISION );
    check_bool( "piston interaction: moving head break target is base", piston_break_target( gs, interaction_head ) == interaction_base );

    world.bodies.tick( gs ); // advance the kinematic slide to its clock position
    bool extending_body_hit = false;
    glm::ivec3 extending_body_target( -1, -1, -1 );
    for ( const BlockBodies::Body &body : world.bodies.debug_bodies( ) ) {
        if ( body.kind != BlockBodies::BODY_PISTON || body.state.id >= LAST_BLOCK_ID ||
             !block_definition_get_definition( body.state.id )->is_piston_head ) {
            continue;
        }
        const double plate_z = body.min.z + 0.9;
        const glm::dvec3 ray_from( 2.5, 11.5, plate_z + 1.25 );
        const glm::dvec3 ray_dir = glm::normalize( glm::dvec3( 0.0, 0.0, -1.0 ) );
        BlockBodies::PistonPick body_pick;
        extending_body_hit = world.bodies.raycast_piston_pick( world, ray_from, ray_dir, 3.0, &body_pick );
        extending_body_target = body_pick.pos;
        break;
    }
    check_bool( "piston interaction: extending head body raycasts", extending_body_hit );
    check_bool( "piston interaction: extending head body targets base", extending_body_target == interaction_base );

    test_run_redstone_ticks( gs, 3 ); // extension lands
    failures += check_id( world, "piston interaction: extension head landed", interaction_head, PISTON_ARM_COLLISION );
    place( interaction_power, BLOCK_STATE_AIR );
    test_run_game_ticks( gs, 3 ); // mid-retraction
    const BlockState moving_base = world.get_loaded_block( interaction_base );
    check_bool( "piston interaction: retraction setup has moving base", moving_base.id == MOVING_PISTON && moving_base.display_id == PISTON );
    check_bool( "piston interaction: moving base normalizes to piston id", block_state_piston_interaction( moving_base ).id == PISTON );
    pick_out = glm::ivec3( -1, -1, -1 );
    check_bool( "piston interaction: retracting base cell raycasts",
                RayTraversal::find_block_from_to( world, glm::dvec3( 2.5, 11.5, 3.5 ), glm::dvec3( 2.5, 11.5, 7.5 ), pick_out, &pick_face ) &&
                    pick_out == interaction_base );
    check_bool( "piston interaction: moving base break target is itself", piston_break_target( gs, interaction_base ) == interaction_base );

    world.bodies.tick( gs );
    bool retracting_body_hit = false;
    glm::ivec3 retracting_body_target( -1, -1, -1 );
    for ( const BlockBodies::Body &body : world.bodies.debug_bodies( ) ) {
        if ( body.kind != BlockBodies::BODY_PISTON || body.state.id >= LAST_BLOCK_ID ||
             !block_definition_get_definition( body.state.id )->is_piston_head ) {
            continue;
        }
        const double plate_z = body.min.z + 0.9;
        const glm::dvec3 ray_from( 2.5, 11.5, plate_z + 1.25 );
        BlockBodies::PistonPick body_pick;
        retracting_body_hit = world.bodies.raycast_piston_pick( world, ray_from, glm::dvec3( 0.0, 0.0, -1.0 ), 3.0, &body_pick );
        retracting_body_target = body_pick.pos;
        break;
    }
    check_bool( "piston interaction: retracting head body raycasts", retracting_body_hit );
    check_bool( "piston interaction: retracting head body targets base", retracting_body_target == interaction_base );

    // Breaking the base mid-retraction first lands the in-flight move, so the
    // landing write can't resurrect the piston after the player's AIR write.
    place( interaction_base, BLOCK_STATE_AIR );
    test_run_game_ticks( gs, 1 );
    failures += check_id( world, "piston interaction: moving base break applies", interaction_base, AIR );
    test_run_redstone_ticks( gs, 4 );
    failures += check_id( world, "piston interaction: broken base is not resurrected", interaction_base, AIR );
    check_bool( "piston interaction: break left no move state", moving_count( ) == 0 && gs.piston_moves.empty( ) );
    return failures;
}

// Direct-contact piston pushing: shaped movers are dynamic colliders and a
// post-integration positional pass pushes only locally simulated entities.
int test_piston_entities( ) {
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
    RepGameState &gs = *new RepGameState( ); // leaked on purpose — see test_redstone
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;
    const BlockState stone = { STONE, 0, 0, STONE, 0 };
    for ( int x = 0; x < 32; x++ ) {
        for ( int z = 0; z < 32; z++ ) {
            world.set_loaded_block( glm::ivec3( x, 10, z ), stone );
        }
    }
    auto spawn_mover = [ & ]( const BlockState &state, const glm::ivec3 &from, const glm::ivec3 &to ) {
        return world.bodies.spawn_piston_mover( state, from, to, redstone_tick_now( gs ), 2, BlockBodies::world_snapshot( world, from ) );
    };
    auto run_ticks = [ & ]( int n ) {
        for ( int i = 0; i < n; i++ ) {
            gs.tick_number++;
            repgame_drain_block_updates( gs );
            world.bodies.tick( gs );
            repgame_piston_push_entities( gs );
        }
    };

    // --- shaped collision generation from the mover snapshot ------------------
    {
        BlockEmitNeighbors nb;
        for ( int i = 0; i < 27; i++ ) {
            nb.cells[ i ] = BLOCK_STATE_AIR;
        }
        glm::dvec3 mins[ CHORUS_MAX_BOXES ], maxs[ CHORUS_MAX_BOXES ];
        const BlockState bottom_slab = { OAK_SLAB, 0, 0, OAK_SLAB, 0 };
        nb.at( 0, 0, 0 ) = bottom_slab;
        const glm::dvec3 origin( 1.25, 2.5, 3.75 );
        int n = Collision::shaped_boxes_for_state( origin, glm::ivec3( 1, 2, 3 ), bottom_slab, nb, mins, maxs );
        check_bool( "piston push: bottom slab emits one half-height box",
                    n == 1 && fabs( ( maxs[ 0 ].y - mins[ 0 ].y ) - 0.5 ) < 1e-6 && fabs( mins[ 0 ].y - origin.y ) < 1e-6 );
        const BlockState fence_state = { FENCE, 0, 0, FENCE, 0 };
        nb.at( 0, 0, 0 ) = fence_state;
        nb.at( 1, 0, 0 ) = stone;
        n = Collision::shaped_boxes_for_state( origin, glm::ivec3( 1, 2, 3 ), fence_state, nb, mins, maxs );
        double top = 0.0;
        for ( int i = 0; i < n; i++ ) {
            top = fmax( top, maxs[ i ].y - origin.y );
        }
        check_bool( "piston push: fence snapshot emits connected true shape", n >= 2 && fabs( top - 1.5 ) < 1e-6 );
    }

    // --- active MOVING_PISTON cells suppress static collision -----------------
    {
        const glm::ivec3 moving_cell( 5, 11, 7 );
        world.set_loaded_block( moving_cell, { MOVING_PISTON, 0, 0, STONE, 0 } );
        spawn_mover( stone, glm::ivec3( 5, 11, 6 ), moving_cell );
        const glm::dvec3 probe_min = glm::dvec3( moving_cell ) + glm::dvec3( 0.2 );
        const glm::dvec3 probe_max = glm::dvec3( moving_cell ) + glm::dvec3( 0.8 );
        check_bool( "piston push: represented moving cell has no static cube", !Collision::box_collides( world, probe_min, probe_max ) );
        world.bodies.cleanup( );
        check_bool( "piston push: orphaned moving cell keeps fallback collision", Collision::box_collides( world, probe_min, probe_max ) );
        world.set_loaded_block( moving_cell, BLOCK_STATE_AIR );
    }

    // --- dynamic collision clamps ordinary player movement --------------------
    {
        spawn_mover( stone, glm::ivec3( 5, 11, 6 ), glm::ivec3( 5, 11, 7 ) );
        glm::dvec3 eye( 5.5, 11.0 + PLAYER_EYE_HEIGHT, 7.4 );
        glm::dvec3 vec( 0.0, 0.0, -0.5 );
        int standing = 0;
        Collision::check_move( world, vec, eye, &standing, PLAYER_HEIGHT, PLAYER_EYE_HEIGHT, false, PLAYER_WIDTH / 2.0,
                               &world.bodies.piston_collision_boxes( ) );
        eye += vec;
        check_bool( "piston push: mover collides during player movement", eye.z > 7.25 );
        world.bodies.cleanup( );
    }

    // --- horizontal player push ------------------------------------------------
    {
        gs.camera.pos = glm::dvec3( 5.5, 11.0 + PLAYER_EYE_HEIGHT, 7.4 );
        const double start_z = gs.camera.pos.z;
        spawn_mover( stone, glm::ivec3( 5, 11, 6 ), glm::ivec3( 5, 11, 7 ) );
        run_ticks( 8 );
        check_bool( "piston push: horizontal mover pushes player", gs.camera.pos.z - start_z > 0.25 );
        world.bodies.cleanup( );
    }

    // --- vertical player lift --------------------------------------------------
    {
        gs.camera.pos = glm::dvec3( 8.5, 12.0 + PLAYER_EYE_HEIGHT, 8.5 );
        const double start_y = gs.camera.pos.y;
        spawn_mover( stone, glm::ivec3( 8, 11, 8 ), glm::ivec3( 8, 12, 8 ) );
        run_ticks( 8 );
        check_bool( "piston push: upward mover lifts player", gs.camera.pos.y - start_y > 0.25 );
        world.bodies.cleanup( );
    }

    // --- wedged against terrain: constrained, no tunneling ---------------------
    {
        world.set_loaded_block( glm::ivec3( 11, 11, 8 ), stone );
        world.set_loaded_block( glm::ivec3( 11, 12, 8 ), stone );
        gs.camera.pos = glm::dvec3( 11.5, 11.0 + PLAYER_EYE_HEIGHT, 7.4 );
        const double start_z = gs.camera.pos.z;
        spawn_mover( stone, glm::ivec3( 11, 11, 6 ), glm::ivec3( 11, 11, 7 ) );
        run_ticks( 12 );
        check_bool( "piston push: wedged player is still pushed", gs.camera.pos.z - start_z > 0.1 );
        check_bool( "piston push: wedged player does not tunnel", gs.camera.pos.z + PLAYER_WIDTH * 0.5 < 8.01 );
        world.set_loaded_block( glm::ivec3( 11, 11, 8 ), BLOCK_STATE_AIR );
        world.set_loaded_block( glm::ivec3( 11, 12, 8 ), BLOCK_STATE_AIR );
        world.bodies.cleanup( );
    }

    // --- true shape: bottom slab moving below the player doesn't push ---------
    {
        gs.camera.pos = glm::dvec3( 14.5, 11.55 + PLAYER_EYE_HEIGHT, 7.4 );
        const double start_z = gs.camera.pos.z;
        spawn_mover( { OAK_SLAB, 0, 0, OAK_SLAB, 0 }, glm::ivec3( 14, 11, 6 ), glm::ivec3( 14, 11, 7 ) );
        run_ticks( 8 );
        check_bool( "piston push: bottom slab uses true shape", fabs( gs.camera.pos.z - start_z ) < 1e-9 );
        world.bodies.cleanup( );
    }

    // --- trailing-side overlap doesn't become sticky pulling -------------------
    {
        gs.camera.pos = glm::dvec3( 17.5, 11.0 + PLAYER_EYE_HEIGHT, 7.6 );
        const double start_z = gs.camera.pos.z;
        spawn_mover( stone, glm::ivec3( 17, 11, 7 ), glm::ivec3( 17, 11, 6 ) );
        run_ticks( 8 );
        check_bool( "piston push: retraction does not pull trailing overlap", fabs( gs.camera.pos.z - start_z ) < 1e-9 );
        world.bodies.cleanup( );
    }

    // --- final fractional landing push applies once ----------------------------
    {
        gs.camera.pos = glm::dvec3( 20.5, 11.0 + PLAYER_EYE_HEIGHT, 7.4 );
        const uint32_t mover = spawn_mover( stone, glm::ivec3( 20, 11, 6 ), glm::ivec3( 20, 11, 7 ) );
        run_ticks( 6 );
        const double before_take = gs.camera.pos.z;
        glm::dvec3 center;
        check_bool( "piston push: final mover take succeeds", world.bodies.take( mover, &center ) );
        run_ticks( 1 );
        const double after_final = gs.camera.pos.z;
        check_bool( "piston push: final fractional slide pushes", after_final - before_take > 0.01 );
        run_ticks( 1 );
        check_bool( "piston push: final fractional slide applies once", fabs( gs.camera.pos.z - after_final ) < 1e-9 );
        world.bodies.cleanup( );
    }

    // --- mob ownership and no-ai rules -----------------------------------------
    {
        gs.camera.pos = glm::dvec3( 0.0, 30.0, 0.0 );
        check_bool( "piston push: pig spawn succeeds", world.mobs.spawn( MOB_PIG, glm::dvec3( 5.5, 11.0, 17.4 ), 0.0f ) );
        MobManager::Mob &mob = world.mobs.mobs.back( );
        const double start_z = mob.pos.z;
        spawn_mover( stone, glm::ivec3( 5, 11, 16 ), glm::ivec3( 5, 11, 17 ) );
        run_ticks( 8 );
        check_bool( "piston push: owned pig is pushed", mob.pos.z - start_z > 0.2 );
        world.bodies.cleanup( );

        mob.pos = glm::dvec3( 8.5, 11.0, 17.4 );
        mob.net.mirror = true;
        spawn_mover( stone, glm::ivec3( 8, 11, 16 ), glm::ivec3( 8, 11, 17 ) );
        run_ticks( 8 );
        check_bool( "piston push: mirror pig is not locally pushed", fabs( mob.pos.z - 17.4 ) < 1e-9 );
        world.bodies.cleanup( );

        mob.net.mirror = false;
        mob.no_ai = true;
        spawn_mover( stone, glm::ivec3( 8, 11, 16 ), glm::ivec3( 8, 11, 17 ) );
        run_ticks( 8 );
        check_bool( "piston push: no-ai pig is not pushed", fabs( mob.pos.z - 17.4 ) < 1e-9 );
        world.bodies.cleanup( );
        world.mobs.mobs.clear( );
    }

    // --- item ownership ---------------------------------------------------------
    {
        const uint32_t item_id = world.items.spawn( STONE, 1, glm::dvec3( 11.5, 11.0, 17.4 ), glm::dvec3( 0.0 ), 0 );
        ItemEntities::ItemEntity &item = world.items.test_items( ).back( );
        const double start_z = item.pos.z;
        spawn_mover( stone, glm::ivec3( 11, 11, 16 ), glm::ivec3( 11, 11, 17 ) );
        run_ticks( 8 );
        check_bool( "piston push: owned item is pushed", item.pos.z - start_z > 0.2 );
        world.bodies.cleanup( );

        item.pos = glm::dvec3( 14.5, 11.0, 17.4 );
        item.net.mirror = true;
        spawn_mover( stone, glm::ivec3( 14, 11, 16 ), glm::ivec3( 14, 11, 17 ) );
        run_ticks( 8 );
        check_bool( "piston push: mirror item is not locally pushed", fabs( item.pos.z - 17.4 ) < 1e-9 );
        world.bodies.cleanup( );
        ( void ) item_id;
        world.items.test_items( ).clear( );
    }

    // --- non-piston block bodies -------------------------------------------------
    {
        const uint32_t body_id = world.bodies.spawn_falling( glm::ivec3( 17, 11, 17 ), stone, glm::dvec3( 0.0 ) );
        double start_z = 0.0;
        double end_z = 0.0;
        bool found_start = false;
        bool found_end = false;
        for ( const auto &b : world.bodies.debug_bodies( ) ) {
            if ( b.id == body_id ) {
                start_z = b.min.z;
                found_start = true;
            }
        }
        spawn_mover( stone, glm::ivec3( 17, 11, 16 ), glm::ivec3( 17, 11, 17 ) );
        run_ticks( 8 );
        for ( const auto &b : world.bodies.debug_bodies( ) ) {
            if ( b.id == body_id ) {
                end_z = b.min.z;
                found_end = true;
            }
        }
        check_bool( "piston push: falling body survives fixture", found_start && found_end );
        check_bool( "piston push: falling block body is pushed", found_start && found_end && end_z - start_z > 0.2 );
        world.bodies.cleanup( );
    }

    return failures;
}

// Dust propagation speed: characterization invariants that must hold under
// BOTH the ripple and the instant engine (linear decay, the 15-hop range
// limit, dark-after-source-removal, ring stability), followed by the
// instant-propagation semantics themselves — wire power, weak power, shape
// and piston extension all settle in the SAME drain as the write, while
// torches keep their 2 gt gate delay.
int test_dust_instant( ) {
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
    RepGameState &gs = *new RepGameState( ); // leaked on purpose — see test_redstone
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;
    const BlockState stone = { STONE, 0, 0, STONE, 0 };
    const BlockState dust = { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 };
    const BlockState source = { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 };
    // Stone floor across the whole test area (y=10); rigs sit on y=11+.
    for ( int x = 0; x < 32; x++ ) {
        for ( int z = 0; z < 32; z++ ) {
            world.set_loaded_block( glm::ivec3( x, 10, z ), stone );
        }
    }
    auto place = [ & ]( const glm::ivec3 &pos, const BlockState &block_state ) {
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos, block_state, false );
    };
    auto power_at = [ & ]( const glm::ivec3 &pos ) {
        return world.get_loaded_block( pos ).current_redstone_power;
    };

    // === Characterization: pass under ripple AND instant =====================
    // A 15-cell wire at z=28, source at its x=5 end. After a generous settle
    // the power decays linearly hop by hop and dies at range.
    for ( int x = 6; x <= 20; x++ ) {
        place( glm::ivec3( x, 11, 28 ), dust );
    }
    place( glm::ivec3( 5, 11, 28 ), source );
    test_run_game_ticks( gs, 300 );
    bool decay_ok = true;
    for ( int x = 6; x <= 19; x++ ) {
        decay_ok &= power_at( glm::ivec3( x, 11, 28 ) ) == 14 - ( x - 6 );
    }
    check_bool( "char: wire decays linearly 14..1 hop by hop", decay_ok );
    check_bool( "char: power dead at hop 15", power_at( glm::ivec3( 20, 11, 28 ) ) == 0 );

    // Source removal: the whole line settles dark — nothing latches.
    place( glm::ivec3( 5, 11, 28 ), BLOCK_STATE_AIR );
    test_run_game_ticks( gs, 300 );
    bool dark_ok = true;
    for ( int x = 6; x <= 20; x++ ) {
        dark_ok &= power_at( glm::ivec3( x, 11, 28 ) ) == 0;
    }
    check_bool( "char: source removal settles the whole line dark", dark_ok );

    // A closed dust ring with no source never lights; powered then unpowered
    // it settles dark everywhere (loops can't hold themselves on).
    const glm::ivec3 ring_cells[ 8 ] = {
        glm::ivec3( 24, 11, 24 ), glm::ivec3( 25, 11, 24 ), glm::ivec3( 26, 11, 24 ), //
        glm::ivec3( 24, 11, 25 ), glm::ivec3( 26, 11, 25 ),                           //
        glm::ivec3( 24, 11, 26 ), glm::ivec3( 25, 11, 26 ), glm::ivec3( 26, 11, 26 ), //
    };
    for ( const glm::ivec3 &c : ring_cells ) {
        place( c, dust );
    }
    test_run_game_ticks( gs, 60 );
    bool ring_dark = true;
    for ( const glm::ivec3 &c : ring_cells ) {
        ring_dark &= power_at( c ) == 0;
    }
    check_bool( "char: sourceless ring never lights", ring_dark );
    place( glm::ivec3( 24, 11, 23 ), source );
    test_run_game_ticks( gs, 300 );
    check_bool( "char: ring lights from a corner source", power_at( glm::ivec3( 26, 11, 26 ) ) > 0 );
    place( glm::ivec3( 24, 11, 23 ), BLOCK_STATE_AIR );
    test_run_game_ticks( gs, 300 );
    ring_dark = true;
    for ( const glm::ivec3 &c : ring_cells ) {
        ring_dark &= power_at( c ) == 0;
    }
    check_bool( "char: ring settles dark, no latch", ring_dark );

    // === Instant behavior: fails under the ripple engine =====================
    // A fresh 15-cell wire at z=20. The wire is fully placed and settled
    // first; then the source write lands and EVERYTHING must be settled
    // after exactly one more drain — hop levels included.
    for ( int x = 6; x <= 20; x++ ) {
        place( glm::ivec3( x, 11, 20 ), dust );
    }
    test_run_game_ticks( gs, 10 );
    place( glm::ivec3( 5, 11, 20 ), source );
    test_run_game_ticks( gs, 1 );
    bool instant_ok = power_at( glm::ivec3( 6, 11, 20 ) ) == 14 && power_at( glm::ivec3( 10, 11, 20 ) ) == 10 && power_at( glm::ivec3( 19, 11, 20 ) ) == 1;
    check_bool( "instant: wire lit end-to-end after 1 drain", instant_ok );
    check_bool( "instant: hop 15 dark after 1 drain", power_at( glm::ivec3( 20, 11, 20 ) ) == 0 );

    // Un-powering is instant too: one drain after the AIR write the whole
    // line is dark.
    place( glm::ivec3( 5, 11, 20 ), BLOCK_STATE_AIR );
    test_run_game_ticks( gs, 1 );
    bool instant_dark = true;
    for ( int x = 6; x <= 20; x++ ) {
        instant_dark &= power_at( glm::ivec3( x, 11, 20 ) ) == 0;
    }
    check_bool( "instant: source removal darkens in 1 drain", instant_dark );

    // Weak power chain: source -> 3 dust -> stone -> lamp. One drain after
    // the source write, the stone is weakly powered and the lamp activated.
    place( glm::ivec3( 6, 11, 8 ), dust );
    place( glm::ivec3( 7, 11, 8 ), dust );
    place( glm::ivec3( 8, 11, 8 ), dust );
    place( glm::ivec3( 9, 11, 8 ), stone );
    place( glm::ivec3( 9, 12, 8 ), { REDSTONE_LAMP, 0, 0, REDSTONE_LAMP, 0 } );
    test_run_game_ticks( gs, 10 );
    place( glm::ivec3( 5, 11, 8 ), source );
    test_run_game_ticks( gs, 1 );
    check_bool( "instant: dust chain powered in 1 drain", power_at( glm::ivec3( 8, 11, 8 ) ) == 12 );
    check_bool( "instant: stone weakly powered in 1 drain", power_at( glm::ivec3( 9, 11, 8 ) ) == 1 );
    check_bool( "instant: lamp activated in 1 drain", power_at( glm::ivec3( 9, 12, 8 ) ) == 1 );

    // Piston edge: a piston facing +z beside the chain's end starts its move
    // in the same drain — the destination cell shows MOVING_PISTON at once.
    place( glm::ivec3( 10, 11, 8 ), { PISTON, 0, 0, PISTON, 0 } ); // faces +z
    test_run_game_ticks( gs, 4 );
    place( glm::ivec3( 5, 11, 8 ), BLOCK_STATE_AIR );
    test_run_game_ticks( gs, 20 ); // retract + settle from the prior rig
    place( glm::ivec3( 5, 11, 8 ), source );
    test_run_game_ticks( gs, 1 );
    check_bool( "instant: piston powered in 1 drain", power_at( glm::ivec3( 10, 11, 8 ) ) == 1 );
    check_bool( "instant: piston move starts in 1 drain", world.get_loaded_block( glm::ivec3( 10, 11, 9 ) ).id == MOVING_PISTON );

    // Torch gate: even with instant wire, the torch mounted on the weakly
    // powered stone stays on until its 2 gt delay elapses. The torch is
    // placed while the stone is dark so its pre-edge state is on.
    place( glm::ivec3( 5, 11, 8 ), BLOCK_STATE_AIR );
    test_run_game_ticks( gs, 20 ); // wire dark, piston retracted
    place( glm::ivec3( 9, 12, 8 ), BLOCK_STATE_AIR ); // drop the lamp for a clean read
    test_run_game_ticks( gs, 2 );                    // the AIR write lands before the torch placement validates
    place( glm::ivec3( 9, 12, 8 ), { REDSTONE_TORCH, 0, 0, REDSTONE_TORCH, 0 } );
    test_run_redstone_ticks( gs, 4 );
    check_bool( "instant: torch on before the wire edge", power_at( glm::ivec3( 9, 12, 8 ) ) == 15 );
    place( glm::ivec3( 5, 11, 8 ), source );
    test_run_game_ticks( gs, 1 );
    check_bool( "instant: wire powered but torch still on", power_at( glm::ivec3( 9, 11, 8 ) ) == 1 && power_at( glm::ivec3( 9, 12, 8 ) ) == 15 );
    test_run_redstone_ticks( gs, 3 );
    check_bool( "instant: torch off after its 2 gt delay", power_at( glm::ivec3( 9, 12, 8 ) ) == 0 );

    // Isolated torch gate: same check but with no piston or other machinery
    // anywhere near the wire's end — the torch's re-evaluation must be
    // driven by the cascade write's own wake fanout, or it never turns off.
    // (A rig with a piston beside it can pass vacuously: the piston's move
    // writes wake the torch cell through an unrelated path.)
    place( glm::ivec3( 6, 11, 4 ), dust );
    place( glm::ivec3( 7, 11, 4 ), dust );
    place( glm::ivec3( 8, 11, 4 ), dust );
    place( glm::ivec3( 9, 11, 4 ), dust );
    place( glm::ivec3( 10, 11, 4 ), dust );
    place( glm::ivec3( 11, 11, 4 ), stone );
    place( glm::ivec3( 11, 12, 4 ), { REDSTONE_TORCH, 0, 0, REDSTONE_TORCH, 0 } );
    test_run_redstone_ticks( gs, 4 );
    check_bool( "instant: isolated torch on before the edge", power_at( glm::ivec3( 11, 12, 4 ) ) == 15 );
    place( glm::ivec3( 5, 11, 4 ), source );
    test_run_game_ticks( gs, 1 );
    check_bool( "instant: isolated stone weakly powered in 1 drain", power_at( glm::ivec3( 11, 11, 4 ) ) == 1 );
    check_bool( "instant: isolated torch still on in 1 drain", power_at( glm::ivec3( 11, 12, 4 ) ) == 15 );
    test_run_redstone_ticks( gs, 3 );
    check_bool( "instant: isolated torch off after its 2 gt delay", power_at( glm::ivec3( 11, 12, 4 ) ) == 0 );

    // A 20x20 dust plane terminates instantly: source at the corner, the
    // cell 9 manhattan hops in is powered after a single drain.
    for ( int x = 4; x <= 23; x++ ) {
        for ( int z = 12; z <= 15; z++ ) {
            place( glm::ivec3( x, 11, z ), dust );
        }
    }
    for ( int x = 4; x <= 23; x++ ) {
        for ( int z = 16; z <= 31; z++ ) {
            place( glm::ivec3( x, 11, z ), dust );
        }
    }
    test_run_game_ticks( gs, 10 );
    place( glm::ivec3( 4, 11, 11 ), source );
    test_run_game_ticks( gs, 1 );
    check_bool( "instant: plane powered 9 hops in after 1 drain", power_at( glm::ivec3( 9, 11, 16 ) ) == 5 );
    check_bool( "instant: plane corner lit after 1 drain", power_at( glm::ivec3( 4, 11, 12 ) ) == 14 );

    // Slime conducts like a solid block (JSON is_solid overrides the
    // seethrough exclusion): it holds hard power that dust reads, weak
    // power that kills an attached torch and activates mechanisms — and
    // still feeds nothing onward when only weakly powered.
    const BlockState slime = { SLIME, 0, 0, SLIME, 0 };
    check_bool( "def: slime is solid for redstone",
                block_definition_get_definition( SLIME )->is_solid &&
                    block_definition_get_definition( SLIME )->affected_by_redstone_power );

    // Hard rig at z=2: torch under the slime gives it 15, feeding the dust
    // beside and on top; the wall torch mounted on the slime dies. The
    // slime goes in directly (support for the queued placements): same-tick
    // events don't fire in insertion order, so a queued slime could land
    // after the blocks resting on it.
    world.set_loaded_block( glm::ivec3( 11, 11, 2 ), stone ); // dust support
    world.set_loaded_block( glm::ivec3( 10, 12, 2 ), slime );
    place( glm::ivec3( 10, 11, 2 ), { REDSTONE_TORCH, 0, 0, REDSTONE_TORCH, 0 } );
    place( glm::ivec3( 9, 12, 2 ), { REDSTONE_TORCH, 6, 0, REDSTONE_TORCH, 0 } ); // attached to slime's -x face
    place( glm::ivec3( 11, 12, 2 ), dust );
    place( glm::ivec3( 10, 13, 2 ), dust );
    test_run_redstone_ticks( gs, 6 );
    failures += check_power( world, "slime: hard powered by torch below", glm::ivec3( 10, 12, 2 ), 15 );
    failures += check_power( world, "slime: dust beside powered slime", glm::ivec3( 11, 12, 2 ), 14 );
    failures += check_id( world, "slime: dust placed on slime", glm::ivec3( 10, 13, 2 ), REDSTONE_WIRE_CROSS );
    failures += check_power( world, "slime: dust on powered slime", glm::ivec3( 10, 13, 2 ), 14 );
    failures += check_id( world, "slime: mounted torch placed", glm::ivec3( 9, 12, 2 ), REDSTONE_TORCH );
    failures += check_power( world, "slime: attached torch off", glm::ivec3( 9, 12, 2 ), 0 );

    // Weak rig at z=6: source -> 3 dust -> slime -> lamp. The slime holds
    // weak power (1): the lamp lights, the mounted torch dies, but the dust
    // past the slime reads nothing.
    world.set_loaded_block( glm::ivec3( 9, 11, 6 ), slime );
    place( glm::ivec3( 6, 11, 6 ), dust );
    place( glm::ivec3( 7, 11, 6 ), dust );
    place( glm::ivec3( 8, 11, 6 ), dust );
    place( glm::ivec3( 9, 12, 6 ), { REDSTONE_LAMP, 0, 0, REDSTONE_LAMP, 0 } );
    place( glm::ivec3( 9, 11, 7 ), { REDSTONE_TORCH, 5, 0, REDSTONE_TORCH, 0 } ); // attached to slime's +z face
    place( glm::ivec3( 10, 11, 6 ), dust );
    test_run_game_ticks( gs, 10 );
    place( glm::ivec3( 5, 11, 6 ), source );
    test_run_redstone_ticks( gs, 4 );
    failures += check_power( world, "slime: dust chain lit", glm::ivec3( 8, 11, 6 ), 12 );
    failures += check_power( world, "slime: weakly powered by pointing dust", glm::ivec3( 9, 11, 6 ), 1 );
    failures += check_power( world, "slime: lamp activated off weak power", glm::ivec3( 9, 12, 6 ), 1 );
    failures += check_id( world, "slime: side-mounted torch placed", glm::ivec3( 9, 11, 7 ), REDSTONE_TORCH );
    failures += check_power( world, "slime: mounted torch off on weak power", glm::ivec3( 9, 11, 7 ), 0 );
    failures += check_power( world, "slime: weak power not read by dust", glm::ivec3( 10, 11, 6 ), 0 );

    return failures;
}

// Slime/honey piston attachment: MC PistonStructureResolver semantics. All
// structures float at y=12+ (the y=10 floor would otherwise stick to slime
// from below). Pistons face +z (rotation 0), powered by a REDSTONE_BLOCK at
// z-1 beside the base.
int test_piston_sticky( ) {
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
    RepGameState &gs = *new RepGameState( ); // leaked on purpose — see test_redstone
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;
    const BlockState stone = { STONE, 0, 0, STONE, 0 };
    for ( int x = 0; x < 32; x++ ) {
        for ( int z = 0; z < 32; z++ ) {
            world.set_loaded_block( glm::ivec3( x, 10, z ), stone );
        }
    }
    auto place = [ & ]( const glm::ivec3 &pos, const BlockState &block_state ) {
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos, block_state, false );
    };
    auto piston_body_count = [ & ]( ) {
        int n = 0;
        for ( const auto &b : world.bodies.debug_bodies( ) ) {
            n += b.kind == BlockBodies::BODY_PISTON;
        }
        return n;
    };
    auto moving_count = [ & ]( ) {
        int n = 0;
        for ( int x = 0; x < 32; x++ ) {
            for ( int y = 0; y < 32; y++ ) {
                for ( int z = 0; z < 32; z++ ) {
                    n += world.get_loaded_block( glm::ivec3( x, y, z ) ).id == MOVING_PISTON;
                }
            }
        }
        return n;
    };
    const BlockState slime = { SLIME, 0, 0, SLIME, 0 };
    const BlockState honey = { HONEY_BLOCK, 0, 0, HONEY_BLOCK, 0 };
    const BlockState piston = { PISTON, 0, 0, PISTON, 0 };
    const BlockState sticky = { STICKY_PISTON, 0, 0, STICKY_PISTON, 0 };
    const BlockState power = { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 };
    const BlockState bedrock = { BEDROCK, 0, 0, BEDROCK, 0 };

    // --- case 1: slime carries stone above and beside it ----------------------
    // Piston at (1,12,20) pushes slime (1,12,21) with stone above (1,13,21)
    // and stone beside (2,12,21). All three end at z+1.
    place( glm::ivec3( 1, 12, 20 ), piston );
    place( glm::ivec3( 1, 12, 21 ), slime );
    place( glm::ivec3( 1, 13, 21 ), stone );
    place( glm::ivec3( 2, 12, 21 ), stone );
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 1, 12, 19 ), power );
    test_run_game_ticks( gs, 3 ); // mid-slide
    // case 11: mid-slide assertions on this shape.
    failures += check_id( world, "sticky: mid head cell MOVING_PISTON", glm::ivec3( 1, 12, 21 ), MOVING_PISTON );
    failures += check_id( world, "sticky: mid slime dst MOVING_PISTON", glm::ivec3( 1, 12, 22 ), MOVING_PISTON );
    failures += check_id( world, "sticky: mid above dst MOVING_PISTON", glm::ivec3( 1, 13, 22 ), MOVING_PISTON );
    failures += check_id( world, "sticky: mid beside dst MOVING_PISTON", glm::ivec3( 2, 12, 22 ), MOVING_PISTON );
    check_bool( "sticky: mid mover count is 3 blocks + head", piston_body_count( ) == 4 );
    test_run_redstone_ticks( gs, 3 );
    failures += check_id( world, "sticky: slime moved +z", glm::ivec3( 1, 12, 22 ), SLIME );
    failures += check_id( world, "sticky: stone above moved +z", glm::ivec3( 1, 13, 22 ), STONE );
    failures += check_id( world, "sticky: stone beside moved +z", glm::ivec3( 2, 12, 22 ), STONE );
    failures += check_id( world, "sticky: slime source is the head", glm::ivec3( 1, 12, 21 ), PISTON_ARM_COLLISION );
    failures += check_id( world, "sticky: above source AIR", glm::ivec3( 1, 13, 21 ), AIR );
    failures += check_id( world, "sticky: beside source AIR", glm::ivec3( 2, 12, 21 ), AIR );
    check_bool( "sticky: slime push settled clean", moving_count( ) == 0 && gs.piston_moves.empty( ) );
    world.bodies.tick( gs );

    // --- case 2: honey carries stone above and beside it ----------------------
    place( glm::ivec3( 4, 12, 20 ), piston );
    place( glm::ivec3( 4, 12, 21 ), honey );
    place( glm::ivec3( 4, 13, 21 ), stone );
    place( glm::ivec3( 5, 12, 21 ), stone );
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 4, 12, 19 ), power );
    test_run_redstone_ticks( gs, 6 );
    failures += check_id( world, "sticky: honey moved +z", glm::ivec3( 4, 12, 22 ), HONEY_BLOCK );
    failures += check_id( world, "sticky: honey above stone moved +z", glm::ivec3( 4, 13, 22 ), STONE );
    failures += check_id( world, "sticky: honey beside stone moved +z", glm::ivec3( 5, 12, 22 ), STONE );
    check_bool( "sticky: honey push settled clean", moving_count( ) == 0 && gs.piston_moves.empty( ) );
    world.bodies.tick( gs );

    // --- case 3: slime and honey never stick to each other --------------------
    place( glm::ivec3( 7, 12, 20 ), piston );
    place( glm::ivec3( 7, 12, 21 ), slime );
    place( glm::ivec3( 8, 12, 21 ), honey ); // beside the slime
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 7, 12, 19 ), power );
    test_run_redstone_ticks( gs, 6 );
    failures += check_id( world, "sticky: slime moved off honey", glm::ivec3( 7, 12, 22 ), SLIME );
    failures += check_id( world, "sticky: honey did not follow slime", glm::ivec3( 8, 12, 21 ), HONEY_BLOCK );
    world.bodies.tick( gs );
    place( glm::ivec3( 10, 12, 20 ), piston );
    place( glm::ivec3( 10, 12, 21 ), honey );
    place( glm::ivec3( 11, 12, 21 ), slime ); // beside the honey
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 10, 12, 19 ), power );
    test_run_redstone_ticks( gs, 6 );
    failures += check_id( world, "sticky: honey moved off slime", glm::ivec3( 10, 12, 22 ), HONEY_BLOCK );
    failures += check_id( world, "sticky: slime did not follow honey", glm::ivec3( 11, 12, 21 ), SLIME );
    check_bool( "sticky: no-stick cases settled clean", moving_count( ) == 0 && gs.piston_moves.empty( ) );
    world.bodies.tick( gs );

    // --- case 4: plain stone does not stick sideways (regression) -------------
    place( glm::ivec3( 13, 12, 20 ), piston );
    place( glm::ivec3( 13, 12, 21 ), stone );
    place( glm::ivec3( 14, 12, 21 ), stone );
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 13, 12, 19 ), power );
    test_run_redstone_ticks( gs, 6 );
    failures += check_id( world, "sticky: plain stone pushed", glm::ivec3( 13, 12, 22 ), STONE );
    failures += check_id( world, "sticky: plain stone neighbour unmoved", glm::ivec3( 14, 12, 21 ), STONE );
    world.bodies.tick( gs );

    // --- case 5: sticky piston pulls slime plus the stone on top --------------
    // Sticky piston at (16,12,20) extends its head into (16,12,21); slime at
    // (16,12,22) with stone above (16,13,22) get pulled back -z on release.
    place( glm::ivec3( 16, 12, 20 ), sticky );
    place( glm::ivec3( 16, 12, 22 ), slime );
    place( glm::ivec3( 16, 13, 22 ), stone );
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 16, 12, 19 ), power );
    test_run_redstone_ticks( gs, 6 );
    failures += check_id( world, "sticky: pull setup head extended", glm::ivec3( 16, 12, 21 ), STICKY_PISTON_ARM_COLLISION );
    place( glm::ivec3( 16, 12, 19 ), BLOCK_STATE_AIR );
    test_run_redstone_ticks( gs, 8 );
    failures += check_id( world, "sticky: head cell ends as slime", glm::ivec3( 16, 12, 21 ), SLIME );
    failures += check_id( world, "sticky: stone above pulled -z", glm::ivec3( 16, 13, 21 ), STONE );
    failures += check_id( world, "sticky: slime pull cell vacated", glm::ivec3( 16, 12, 22 ), AIR );
    failures += check_id( world, "sticky: stone pull cell vacated", glm::ivec3( 16, 13, 22 ), AIR );
    check_bool( "sticky: pull settled clean", moving_count( ) == 0 && gs.piston_moves.empty( ) );
    world.bodies.tick( gs );

    // --- case 6: bedrock stuck to slime's side is ignored, not fatal ----------
    place( glm::ivec3( 19, 12, 20 ), piston );
    place( glm::ivec3( 19, 12, 21 ), slime );
    place( glm::ivec3( 20, 12, 21 ), bedrock );
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 19, 12, 19 ), power );
    test_run_redstone_ticks( gs, 6 );
    failures += check_id( world, "sticky: slime moved past bedrock", glm::ivec3( 19, 12, 22 ), SLIME );
    failures += check_id( world, "sticky: bedrock unmoved", glm::ivec3( 20, 12, 21 ), BEDROCK );
    world.bodies.tick( gs );

    // --- case 7: side-attached line blocked by bedrock refuses the push -------
    // Slime at (22,12,21) sticks to stone (23,12,21) whose forward cell
    // (23,12,22) is bedrock — the whole move is impossible.
    place( glm::ivec3( 22, 12, 20 ), piston );
    place( glm::ivec3( 22, 12, 21 ), slime );
    place( glm::ivec3( 23, 12, 21 ), stone );
    place( glm::ivec3( 23, 12, 22 ), bedrock );
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 22, 12, 19 ), power );
    test_run_redstone_ticks( gs, 6 );
    {
        const BlockState b = world.get_loaded_block( glm::ivec3( 22, 12, 20 ) );
        check_bool( "sticky: blocked side-line base powered but unextended", b.id == PISTON && b.current_redstone_power > 0 && b.piston_extended == 0 );
    }
    failures += check_id( world, "sticky: blocked side-line slime unmoved", glm::ivec3( 22, 12, 21 ), SLIME );
    failures += check_id( world, "sticky: blocked side-line stone unmoved", glm::ivec3( 23, 12, 21 ), STONE );
    check_bool( "sticky: blocked side-line spawned no bodies", piston_body_count( ) == 0 );
    check_bool( "sticky: blocked side-line left no table entries", gs.piston_moves.empty( ) );

    // --- case 8: a 13-long slime chain exceeds the push limit -----------------
    place( glm::ivec3( 25, 12, 18 ), piston );
    for ( int i = 1; i <= 13; i++ ) {
        world.set_loaded_block( glm::ivec3( 25, 12, 18 + i ), slime );
    }
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 25, 12, 17 ), power );
    test_run_redstone_ticks( gs, 6 );
    {
        const BlockState b = world.get_loaded_block( glm::ivec3( 25, 12, 18 ) );
        check_bool( "sticky: 13-slime chain never extended", b.id == PISTON && b.piston_extended == 0 );
    }
    failures += check_id( world, "sticky: 13-slime chain front unmoved", glm::ivec3( 25, 12, 19 ), SLIME );
    check_bool( "sticky: 13-slime chain spawned no bodies", piston_body_count( ) == 0 );
    check_bool( "sticky: 13-slime chain left no table entries", gs.piston_moves.empty( ) );

    // --- case 9: attached line ending in a flower destroys it ------------------
    // Piston at (28,12,20) pushes slime (28,12,21) + stone (28,12,22) into a
    // dandelion at (28,12,23) (supported by stone at (28,11,23)).
    place( glm::ivec3( 28, 12, 20 ), piston );
    place( glm::ivec3( 28, 12, 21 ), slime );
    place( glm::ivec3( 28, 12, 22 ), stone );
    world.set_loaded_block( glm::ivec3( 28, 11, 23 ), stone );
    place( glm::ivec3( 28, 12, 23 ), { DANDELION, 0, 0, DANDELION, 0 } );
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 28, 12, 19 ), power );
    test_run_redstone_ticks( gs, 6 );
    failures += check_id( world, "sticky: slime moved into stone cell", glm::ivec3( 28, 12, 22 ), SLIME );
    failures += check_id( world, "sticky: stone moved into flower cell", glm::ivec3( 28, 12, 23 ), STONE );
    check_bool( "sticky: flower-destroy push settled clean", moving_count( ) == 0 && gs.piston_moves.empty( ) );
    world.bodies.tick( gs );

    // --- case 10: slime beside the piston base never moves the base ------------
    place( glm::ivec3( 30, 12, 20 ), piston );
    place( glm::ivec3( 31, 12, 20 ), slime ); // perpendicular to the base
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 30, 12, 19 ), power );
    test_run_redstone_ticks( gs, 6 );
    failures += check_id( world, "sticky: piston base stayed put", glm::ivec3( 30, 12, 20 ), PISTON );
    failures += check_id( world, "sticky: slime beside base unmoved", glm::ivec3( 31, 12, 20 ), SLIME );
    failures += check_id( world, "sticky: base-adjacent head extended", glm::ivec3( 30, 12, 21 ), PISTON_ARM_COLLISION );
    check_bool( "sticky: base-adjacent settled clean", moving_count( ) == 0 && gs.piston_moves.empty( ) );

    // --- case 11: diagonal slime behind a pushed block stays put --------------
    // Piston at (2,12,25) pushes slime (2,12,26) +z; stone (1,12,26) sticks to
    // the slime's side and joins the push. Slime (1,12,25) sits behind the
    // stone — MC's addBlockLine only back-walks through sticky blocks, so a
    // non-sticky stone never drags the slime stuck to its back face.
    place( glm::ivec3( 2, 12, 25 ), piston );
    place( glm::ivec3( 2, 12, 26 ), slime );
    place( glm::ivec3( 1, 12, 25 ), slime );
    place( glm::ivec3( 1, 12, 26 ), stone );
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 2, 12, 24 ), power );
    test_run_redstone_ticks( gs, 6 );
    failures += check_id( world, "sticky: diagonal slime moved +z", glm::ivec3( 2, 12, 27 ), SLIME );
    failures += check_id( world, "sticky: stone carried +z", glm::ivec3( 1, 12, 27 ), STONE );
    failures += check_id( world, "sticky: slime behind stone unmoved", glm::ivec3( 1, 12, 25 ), SLIME );
    failures += check_id( world, "sticky: vacated stone cell stays air", glm::ivec3( 1, 12, 26 ), AIR );
    check_bool( "sticky: diagonal drag settled clean", moving_count( ) == 0 && gs.piston_moves.empty( ) );

    return failures;
}

// Java-fidelity piston behaviours: quasi-connectivity (power through the cell
// above the base) held latched as a BUD until a face-neighbour update
// discharges it, the facing cell never powering the piston, a powered but
// obstructed piston re-firing when the way clears and still being movable
// (movability tracks EXTENDED, not power), the sticky block-drop when power
// dies mid-extension, and PUSH_ONLY glazed terracotta.
int test_piston_qc( ) {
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
    RepGameState &gs = *new RepGameState( ); // leaked on purpose — see test_redstone
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;
    const BlockState stone = { STONE, 0, 0, STONE, 0 };
    for ( int x = 0; x < 32; x++ ) {
        for ( int z = 0; z < 32; z++ ) {
            world.set_loaded_block( glm::ivec3( x, 10, z ), stone );
        }
    }
    auto place = [ & ]( const glm::ivec3 &pos, const BlockState &block_state ) {
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos, block_state, false );
    };
    auto moving_count = [ & ]( ) {
        int n = 0;
        for ( int x = 0; x < 32; x++ ) {
            for ( int y = 0; y < 32; y++ ) {
                for ( int z = 0; z < 32; z++ ) {
                    n += world.get_loaded_block( glm::ivec3( x, y, z ) ).id == MOVING_PISTON;
                }
            }
        }
        return n;
    };
    const BlockState piston = { PISTON, 0, 0, PISTON, 0 };
    const BlockState sticky = { STICKY_PISTON, 0, 0, STICKY_PISTON, 0 };
    const BlockState power = { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 };
    const BlockState bedrock = { BEDROCK, 0, 0, BEDROCK, 0 };
    const BlockState slime = { SLIME, 0, 0, SLIME, 0 };
    const BlockState terracotta = { WHITE_GLAZED_TERRACOTTA, 0, 0, WHITE_GLAZED_TERRACOTTA, 0 };

    // --- case 1: quasi-connectivity latched as a BUD --------------------------
    // The redstone block two cells above only powers the piston through the
    // cell above it — it must not fire until a face-neighbour update.
    place( glm::ivec3( 4, 12, 4 ), piston ); // faces +z, head cell (4,12,5)
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 4, 14, 4 ), power );
    test_run_redstone_ticks( gs, 4 );
    failures += check_id( world, "qc: latent QC power does not fire", glm::ivec3( 4, 12, 5 ), AIR );
    place( glm::ivec3( 4, 12, 3 ), stone ); // a face-neighbour update discharges it
    test_run_redstone_ticks( gs, 4 );
    failures += check_id( world, "qc: bud fires on a neighbour update", glm::ivec3( 4, 12, 5 ), PISTON_ARM_COLLISION );
    place( glm::ivec3( 4, 14, 4 ), BLOCK_STATE_AIR ); // source gone, still latched
    test_run_redstone_ticks( gs, 4 );
    failures += check_id( world, "qc: QC loss stays latched", glm::ivec3( 4, 12, 5 ), PISTON_ARM_COLLISION );
    place( glm::ivec3( 4, 12, 3 ), BLOCK_STATE_AIR ); // the next update retracts
    test_run_redstone_ticks( gs, 4 );
    failures += check_id( world, "qc: bud retracts on the next update", glm::ivec3( 4, 12, 5 ), AIR );

    // --- case 2: the facing cell never powers the piston ----------------------
    place( glm::ivec3( 8, 12, 4 ), piston );
    place( glm::ivec3( 8, 12, 5 ), power ); // a redstone block in the head cell
    test_run_redstone_ticks( gs, 4 );
    {
        const BlockState b = world.get_loaded_block( glm::ivec3( 8, 12, 4 ) );
        check_bool( "qc: front-face power never activates", b.id == PISTON && b.piston_extended == 0 && b.current_redstone_power == 0 );
    }
    failures += check_id( world, "qc: front block never pushed", glm::ivec3( 8, 12, 5 ), REDSTONE_BLOCK );
    place( glm::ivec3( 8, 12, 5 ), BLOCK_STATE_AIR );
    place( glm::ivec3( 8, 12, 4 ), BLOCK_STATE_AIR );
    test_run_redstone_ticks( gs, 4 );

    // --- case 3: powered but obstructed re-fires when the way clears ----------
    place( glm::ivec3( 12, 12, 4 ), piston );
    place( glm::ivec3( 12, 12, 5 ), bedrock ); // immovable in the head cell
    place( glm::ivec3( 12, 12, 3 ), power );
    test_run_redstone_ticks( gs, 4 );
    {
        const BlockState b = world.get_loaded_block( glm::ivec3( 12, 12, 4 ) );
        check_bool( "qc: blocked piston powered, unextended", b.id == PISTON && b.current_redstone_power > 0 && b.piston_extended == 0 );
    }
    place( glm::ivec3( 12, 12, 5 ), BLOCK_STATE_AIR );
    test_run_redstone_ticks( gs, 4 );
    failures += check_id( world, "qc: cleared way re-fires", glm::ivec3( 12, 12, 5 ), PISTON_ARM_COLLISION );
    place( glm::ivec3( 12, 12, 3 ), BLOCK_STATE_AIR );
    test_run_redstone_ticks( gs, 4 );
    failures += check_id( world, "qc: power off retracts", glm::ivec3( 12, 12, 5 ), AIR );

    // --- case 4: sticky block-drop on a pulse shorter than the slide ----------
    place( glm::ivec3( 16, 12, 4 ), sticky );
    place( glm::ivec3( 16, 12, 5 ), stone );
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 16, 12, 3 ), power );
    test_run_redstone_ticks( gs, 1 ); // mid-slide
    check_bool( "qc: drop setup mid-slide", world.get_loaded_block( glm::ivec3( 16, 12, 6 ) ).id == MOVING_PISTON );
    place( glm::ivec3( 16, 12, 3 ), BLOCK_STATE_AIR );
    test_run_redstone_ticks( gs, 5 );
    failures += check_id( world, "qc: dropped stone stays at destination", glm::ivec3( 16, 12, 6 ), STONE );
    failures += check_id( world, "qc: head cell clear after drop", glm::ivec3( 16, 12, 5 ), AIR );
    check_bool( "qc: drop settled clean", moving_count( ) == 0 && gs.piston_moves.empty( ) );

    // --- case 5: a powered-but-blocked piston is still pushable ---------------
    // B faces +z, powered from below but blocked by bedrock. The plain piston
    // at x=20 pushes slime into it — EXTENDED (not power) gates movability —
    // and B lands powered, where its landing re-check extends it.
    place( glm::ivec3( 20, 12, 4 ), { PISTON, 3, 0, PISTON, 0 } ); // faces +x
    place( glm::ivec3( 21, 12, 4 ), slime );
    place( glm::ivec3( 22, 12, 4 ), piston ); // faces +z
    place( glm::ivec3( 22, 11, 4 ), power );
    place( glm::ivec3( 22, 12, 5 ), bedrock );
    place( glm::ivec3( 23, 11, 4 ), power ); // keeps B powered at its landing cell
    test_run_redstone_ticks( gs, 4 );
    {
        const BlockState b = world.get_loaded_block( glm::ivec3( 22, 12, 4 ) );
        check_bool( "qc: powered blocked piston setup", b.id == PISTON && b.current_redstone_power > 0 && b.piston_extended == 0 );
    }
    place( glm::ivec3( 20, 12, 3 ), power );
    test_run_redstone_ticks( gs, 6 );
    failures += check_id( world, "qc: powered blocked piston was pushed", glm::ivec3( 23, 12, 4 ), PISTON );
    test_run_redstone_ticks( gs, 4 );
    failures += check_id( world, "qc: moved piston re-extends powered", glm::ivec3( 23, 12, 5 ), PISTON_ARM_COLLISION );

    // --- case 6: glazed terracotta — pushable, never sticks, never pulled -----
    place( glm::ivec3( 26, 12, 4 ), piston );
    place( glm::ivec3( 26, 12, 5 ), terracotta );
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 26, 12, 3 ), power );
    test_run_redstone_ticks( gs, 5 );
    failures += check_id( world, "qc: terracotta pushed", glm::ivec3( 26, 12, 6 ), WHITE_GLAZED_TERRACOTTA );
    place( glm::ivec3( 26, 12, 3 ), BLOCK_STATE_AIR );
    test_run_redstone_ticks( gs, 4 );
    failures += check_id( world, "qc: plain piston retracted clean", glm::ivec3( 26, 12, 5 ), AIR );
    // A sticky piston retracting next to it must not pull it.
    place( glm::ivec3( 29, 12, 4 ), sticky );
    place( glm::ivec3( 29, 12, 6 ), terracotta );
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 29, 12, 3 ), power );
    test_run_redstone_ticks( gs, 5 );
    failures += check_id( world, "qc: sticky head reached terracotta", glm::ivec3( 29, 12, 5 ), STICKY_PISTON_ARM_COLLISION );
    place( glm::ivec3( 29, 12, 3 ), BLOCK_STATE_AIR );
    test_run_redstone_ticks( gs, 5 );
    failures += check_id( world, "qc: terracotta never pulled", glm::ivec3( 29, 12, 6 ), WHITE_GLAZED_TERRACOTTA );
    failures += check_id( world, "qc: pull head retracted", glm::ivec3( 29, 12, 5 ), AIR );
    check_bool( "qc: all cases settled clean", moving_count( ) == 0 && gs.piston_moves.empty( ) );

    return failures;
}

// The canonical 6-block slimestone engine — 2 sticky pistons, 2 slime blocks,
// 2 observers both watching up. Launching the back observer keeps the whole
// assembly leapfrogging along x; it only works when quasi-connectivity, the
// block-drop and EXTENDED-based movability all behave like Java.
int test_flying_machine( ) {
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
    RepGameState &gs = *new RepGameState( ); // leaked on purpose — see test_redstone
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;
    const BlockState stone = { STONE, 0, 0, STONE, 0 };
    for ( int x = 0; x < 32; x++ ) {
        for ( int z = 0; z < 32; z++ ) {
            world.set_loaded_block( glm::ivec3( x, 10, z ), stone );
        }
    }
    auto place = [ & ]( const glm::ivec3 &pos, const BlockState &block_state ) {
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos, block_state, false );
    };
    auto moving_count = [ & ]( ) {
        int n = 0;
        for ( int x = 0; x < 32; x++ ) {
            for ( int y = 0; y < 32; y++ ) {
                for ( int z = 0; z < 32; z++ ) {
                    n += world.get_loaded_block( glm::ivec3( x, y, z ) ).id == MOVING_PISTON;
                }
            }
        }
        return n;
    };
    const BlockState slime = { SLIME, 0, 0, SLIME, 0 };

    // The engine hovers at y=12+ — the floor at y=10 would otherwise stick to
    // the slime (branching scans the axes perpendicular to the push), just
    // like building one on the ground in MC.
    place( glm::ivec3( 15, 12, 15 ), { STICKY_PISTON, 3, 0, STICKY_PISTON, 0 } );  // SP1, pushes +x
    place( glm::ivec3( 15, 12, 16 ), slime );                                    // back slime
    place( glm::ivec3( 16, 12, 15 ), slime );                                    // front slime
    place( glm::ivec3( 16, 12, 16 ), { STICKY_PISTON, 1, 0, STICKY_PISTON, 0 } ); // SP2, pushes -x
    place( glm::ivec3( 15, 13, 16 ), { OBSERVER, PISTON_ROTATE_DOWN, 0, OBSERVER, 0 } ); // back, watches +y
    place( glm::ivec3( 16, 13, 15 ), { OBSERVER, PISTON_ROTATE_DOWN, 0, OBSERVER, 0 } ); // front, watches +y
    test_run_redstone_ticks( gs, 4 );
    // Launch: a place+remove in the cell the back observer watches — a drain
    // separates them so the observer sees a real change.
    place( glm::ivec3( 15, 14, 16 ), stone );
    test_run_redstone_ticks( gs, 1 );
    place( glm::ivec3( 15, 14, 16 ), BLOCK_STATE_AIR );
    test_run_redstone_ticks( gs, 40 );

    int count = 0, min_x = 32, max_x = -1;
    for ( int x = 0; x < 32; x++ ) {
        for ( int y = 0; y < 32; y++ ) {
            for ( int z = 13; z < 19; z++ ) {
                const BlockState b = world.get_loaded_block( glm::ivec3( x, y, z ) );
                if ( b.id == SLIME || b.id == STICKY_PISTON || b.id == OBSERVER ) {
                    count++;
                    min_x = x < min_x ? x : min_x;
                    max_x = x > max_x ? x : max_x;
                }
            }
        }
    }
    check_bool( "flying machine: all 6 blocks accounted for", count == 6 );
    check_bool( "flying machine: translated clear of the launch cells", min_x > 16 || max_x < 15 );
    check_bool( "flying machine: no orphaned movers", moving_count( ) == 0 && gs.piston_moves.empty( ) );

    return failures;
}

// Observer (id 829): the piston rotation encoding, the 2 gt on / 2 gt off
// pulse out the back, the directional output (only the back cell is fed),
// watched-cell change detection — including the settle-driven writes and
// the natural writes that skip the neighbour queue — the two-observer
// clock, vertical facings, and the powered-observer piston landing.
int test_observer( ) {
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

    // --- encoding ---------------------------------------------------------
    bool dirs_ok = true;
    for ( int r = 0; r < 6; r++ ) {
        dirs_ok &= observer_output_dir( r ) == piston_facing_dir( r );
    }
    check_bool( "output dir == piston facing for rots 0-5", dirs_ok );
    check_bool( "watched cell is opposite the output",
                observer_front_pos( glm::ivec3( 1, 2, 3 ), { OBSERVER, 0, 0, OBSERVER, 0 } ) == glm::ivec3( 1, 2, 2 ) &&
                    observer_front_pos( glm::ivec3( 1, 2, 3 ), { OBSERVER, PISTON_ROTATE_UP, 0, OBSERVER, 0 } ) == glm::ivec3( 1, 1, 3 ) );

    RepGameState &gs = *new RepGameState( ); // leaked on purpose — see test_redstone
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;
    const BlockState stone = { STONE, 0, 0, STONE, 0 };
    for ( int x = 0; x < 62; x++ ) {
        for ( int z = 0; z < 62; z++ ) {
            world.set_loaded_block( glm::ivec3( x, 10, z ), stone );
        }
    }
    auto place = [ & ]( const glm::ivec3 &pos, const BlockState &block_state ) {
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos, block_state, false );
    };
    const BlockState obs_z = { OBSERVER, 0, 0, OBSERVER, 0 }; // outputs +z, watches z-1

    // --- pulse timing -----------------------------------------------------
    // [watched stone] observer dust lamp; breaking the stone pulses the
    // observer for [T+2, T+4) out the +z back.
    const glm::ivec3 watched( 4, 11, 4 ), obs( 4, 11, 5 ), out_dust( 4, 11, 6 ), out_lamp( 4, 11, 7 );
    place( watched, stone );
    place( obs, obs_z );
    place( out_dust, { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } );
    place( out_lamp, { REDSTONE_LAMP, 0, 0, REDSTONE_LAMP, 0 } );
    place( glm::ivec3( 5, 11, 5 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } ); // dust beside
    place( glm::ivec3( 4, 11, 3 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } ); // dust in front
    test_run_redstone_ticks( gs, 4 );
    check_bool( "placing an observer doesn't pulse it", world.get_loaded_block( obs ).current_redstone_power == 0 );
    check_bool( "dust behind an unpowered observer is dark", world.get_loaded_block( out_dust ).current_redstone_power == 0 );

    place( watched, BLOCK_STATE_AIR );
    test_run_redstone_ticks( gs, 0 );
    const long change_gt = redstone_tick_now( gs );
    long on_gt = -1, off_gt = -1;
    int dust_max = 0, lamp_max = 0;
    bool side_powered = false;
    for ( int i = 0; i < 10 && off_gt < 0; i++ ) {
        test_run_redstone_ticks( gs, 1 );
        const long now = redstone_tick_now( gs );
        const int p = world.get_loaded_block( obs ).current_redstone_power;
        dust_max = std::max( dust_max, world.get_loaded_block( out_dust ).current_redstone_power );
        lamp_max = std::max( lamp_max, world.get_loaded_block( out_lamp ).current_redstone_power );
        if ( on_gt < 0 && p > 0 ) {
            on_gt = now;
        }
        if ( p > 0 ) {
            side_powered |= world.get_loaded_block( glm::ivec3( 5, 11, 5 ) ).current_redstone_power > 0 ||
                            world.get_loaded_block( glm::ivec3( 4, 11, 3 ) ).current_redstone_power > 0;
        }
        if ( on_gt >= 0 && p == 0 ) {
            off_gt = now;
        }
    }
    check_bool( "observer turns on ~2 gt after the change", on_gt >= change_gt + OBSERVER_DELAY_GT && on_gt <= change_gt + OBSERVER_DELAY_GT + 1 );
    check_bool( "observer turns off ~2 gt later", off_gt >= on_gt + OBSERVER_DELAY_GT && off_gt <= on_gt + OBSERVER_DELAY_GT + 1 );
    check_bool( "dust at the back reads 14 while pulsing", dust_max == 14 );
    check_bool( "lamp behind the observer activates", lamp_max == 1 );
    check_bool( "dust beside and in front stay dark", !side_powered );
    check_bool( "back dust dark again after the pulse", world.get_loaded_block( out_dust ).current_redstone_power == 0 );
    check_bool( "no observer tick left pending", gs.pending_observer_ticks.empty( ) );
    check_bool( "dust at the back draws a z line", world.get_loaded_block( out_dust ).display_id == REDSTONE_WIRE_LINE_2 );
    check_bool( "dust beside stays a cross", world.get_loaded_block( glm::ivec3( 5, 11, 5 ) ).display_id == REDSTONE_WIRE_CROSS );

    // --- torches on the faces ----------------------------------------------
    // obs2 outputs -x (rot 1); a torch on that back face goes out during the
    // pulse while a torch mounted on the watched (front) face stays lit —
    // its own placement into the watched cell is the trigger.
    const glm::ivec3 obs2( 14, 11, 20 ), front_torch( 15, 11, 20 ), back_torch( 13, 11, 20 );
    place( obs2, { OBSERVER, 1, 0, OBSERVER, 0 } );
    test_run_redstone_ticks( gs, 2 );
    place( back_torch, { REDSTONE_TORCH, 6, 0, REDSTONE_TORCH, 0 } ); // mounted on obs2's -x (output) face
    test_run_redstone_ticks( gs, 2 );
    place( front_torch, { REDSTONE_TORCH, 4, 0, REDSTONE_TORCH, 0 } ); // mounted on obs2's +x (watched) face
    int front_torch_min = 15, back_torch_min = 15;
    bool front_lit = false;
    for ( int i = 0; i < 8; i++ ) {
        test_run_redstone_ticks( gs, 1 );
        const int fp = world.get_loaded_block( front_torch ).current_redstone_power;
        front_lit |= fp > 0; // skip the placement drain: the write lands dark, the settle lights it
        if ( front_lit ) {
            front_torch_min = std::min( front_torch_min, fp );
        }
        back_torch_min = std::min( back_torch_min, world.get_loaded_block( back_torch ).current_redstone_power );
    }
    check_bool( "torch on the back face goes out during the pulse", back_torch_min == 0 );
    check_bool( "torch on the front face stays lit", front_torch_min > 0 );

    // --- foreign changes don't trigger --------------------------------------
    const glm::ivec3 obs3( 20, 11, 18 );
    place( obs3, obs_z ); // watches (20,11,17)
    test_run_redstone_ticks( gs, 4 );
    place( glm::ivec3( 21, 11, 18 ), stone ); // a side cell, not the watched one
    test_run_redstone_ticks( gs, 4 );
    check_bool( "a change at a side cell doesn't pulse", world.get_loaded_block( obs3 ).current_redstone_power == 0 );
    check_bool( "no observer tick pending for the side change", gs.pending_observer_ticks.empty( ) );

    // --- a change mid-pulse is ignored, not stacked ---------------------------
    const glm::ivec3 obs4( 24, 11, 18 );
    place( obs4, obs_z ); // watches (24,11,17)
    place( glm::ivec3( 24, 11, 17 ), stone );
    test_run_redstone_ticks( gs, 4 );
    place( glm::ivec3( 24, 11, 17 ), BLOCK_STATE_AIR );
    test_run_redstone_ticks( gs, 1 );
    place( glm::ivec3( 24, 11, 17 ), stone ); // second change inside the pending window
    int on_edges = 0;
    bool was_on = false;
    for ( int i = 0; i < 10; i++ ) {
        test_run_redstone_ticks( gs, 1 );
        const bool on = world.get_loaded_block( obs4 ).current_redstone_power > 0;
        if ( on && !was_on ) {
            on_edges++;
        }
        was_on = on;
    }
    check_bool( "two changes 1 gt apart give exactly one pulse", on_edges == 1 );

    // --- a settle-written change is seen ---------------------------------------
    // Observer watches a dust cell; a redstone block placed next to the dust
    // powers it through the settle — that write is a change too.
    const glm::ivec3 obs5( 28, 11, 18 ), sdust( 28, 11, 17 );
    place( obs5, obs_z );
    place( sdust, { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } );
    test_run_redstone_ticks( gs, 4 );
    place( glm::ivec3( 28, 11, 16 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
    bool settle_pulsed = false;
    for ( int i = 0; i < 8; i++ ) {
        test_run_redstone_ticks( gs, 1 );
        settle_pulsed |= world.get_loaded_block( obs5 ).current_redstone_power > 0;
    }
    check_bool( "a settle-written change pulses the watcher", settle_pulsed );

    // --- the two-observer clock --------------------------------------------------
    const glm::ivec3 c1( 34, 11, 24 ), c2( 34, 11, 25 );
    place( c1, { OBSERVER, 2, 0, OBSERVER, 0 } ); // outputs -z, watches +z = c2
    place( c2, obs_z );                          // outputs +z, watches -z = c1
    int clock_edges = 0;
    was_on = false;
    const long clock_t0 = redstone_tick_now( gs );
    while ( redstone_tick_now( gs ) < clock_t0 + 40 ) {
        test_run_redstone_ticks( gs, 1 );
        const bool on = world.get_loaded_block( c1 ).current_redstone_power > 0;
        if ( on && !was_on ) {
            clock_edges++;
        }
        was_on = on;
    }
    check_bool( "observer pair clocks (>=5 on-edges in 40 gt)", clock_edges >= 5 );

    // --- vertical facing -----------------------------------------------------------
    const glm::ivec3 vobs( 40, 11, 28 ), vlamp( 40, 12, 28 ), vbelow( 40, 10, 28 );
    place( vobs, { OBSERVER, PISTON_ROTATE_UP, 0, OBSERVER, 0 } ); // output up, watches the floor
    place( vlamp, { REDSTONE_LAMP, 0, 0, REDSTONE_LAMP, 0 } );
    test_run_redstone_ticks( gs, 4 );
    place( vbelow, BLOCK_STATE_AIR ); // knock the floor out
    bool vpulse = false;
    int vlamp_max = 0;
    for ( int i = 0; i < 8; i++ ) {
        test_run_redstone_ticks( gs, 1 );
        vpulse |= world.get_loaded_block( vobs ).current_redstone_power > 0;
        vlamp_max = std::max( vlamp_max, world.get_loaded_block( vlamp ).current_redstone_power );
    }
    check_bool( "down-watching observer pulses on the change below", vpulse );
    check_bool( "power emits upward into the lamp", vlamp_max == 1 );

    // --- natural write: crop growth ---------------------------------------------------
    const glm::ivec3 cfarm( 46, 10, 28 ), ccrop( 46, 11, 28 ), cobs( 46, 11, 27 );
    world.set_loaded_block( cfarm, { FARMLAND, 0, 0, FARMLAND, 0 } );
    world.set_loaded_block( ccrop, { WHEAT_0, 0, 0, WHEAT_0, 0 } );
    place( cobs, { OBSERVER, 2, 0, OBSERVER, 0 } ); // outputs -z, watches +z = ccrop
    test_run_redstone_ticks( gs, 4 );
    world.crop_random_tick( gs, ccrop, world.get_loaded_block( ccrop ) );
    check_bool( "crop grew a stage", world.get_loaded_block( ccrop ).id == WHEAT_1 );
    bool cpulse = false;
    for ( int i = 0; i < 8; i++ ) {
        test_run_redstone_ticks( gs, 1 );
        cpulse |= world.get_loaded_block( cobs ).current_redstone_power > 0;
    }
    check_bool( "crop growth pulses the watching observer", cpulse );

    // --- render state ------------------------------------------------------------------
    {
        const Block *obs_def = block_definition_get_definition( OBSERVER );
        BlockCoords coords = {};
        const auto bake = [ & ]( const BlockState &s ) {
            for ( int i = 0; i < NUM_FACES_IN_CUBE; i++ ) {
                coords.face[ i ] = obs_def->textures[ i ];
            }
            block_adjust_coord_based_on_state( obs_def, &s, &coords );
        };
        bake( { OBSERVER, 0, 0, OBSERVER, 0 } );
        check_bool( "render: rot 0 unpowered shows the dark back", coords.face[ FACE_FRONT ] == TEX_OBSERVER_BACK );
        bake( { OBSERVER, 0, REDSTONE_SOURCE_POWER, OBSERVER, 0 } );
        check_bool( "render: rot 0 powered shows the lit back", coords.face[ FACE_FRONT ] == TEX_OBSERVER_BACK_LIT );
        bake( { OBSERVER, PISTON_ROTATE_UP, 0, OBSERVER, 0 } );
        check_bool( "render: rot UP puts back on top, front on the bottom",
                    coords.face[ FACE_TOP ] == TEX_OBSERVER_BACK && coords.face[ FACE_BOTTOM ] == TEX_OBSERVER_FRONT );
        bake( { OBSERVER, PISTON_ROTATE_UP, REDSTONE_SOURCE_POWER, OBSERVER, 0 } );
        check_bool( "render: rot UP powered shows lit on top", coords.face[ FACE_TOP ] == TEX_OBSERVER_BACK_LIT );
    }

    // --- pushed observers (MC Java): an unpowered one fires one 2 gt pulse ----------------
    // after landing; a powered one (stranded, no tick pending) just turns off.
    // Returns the landed / on / off redstone ticks (-1 = never seen).
    struct PushTrace {
        long landed_at = -1, on_at = -1, off_at = -1;
        bool landed_unpowered = false, head_out = false;
    };
    auto push_observer = [ & ]( int x, unsigned char initial_power ) {
        const glm::ivec3 pblock( x, 11, 29 ), pist( x, 11, 30 ), pobs( x, 11, 31 ), pland( x, 11, 32 );
        // Rotation 1 watches an empty side cell, so placing the piston
        // behind it can't trigger a pulse before the push.
        place( pobs, { OBSERVER, 1, initial_power, OBSERVER, 0 } );
        place( pblock, { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
        place( pist, { PISTON, 0, 0, PISTON, 0 } );
        PushTrace t;
        for ( int i = 0; i < 20; i++ ) {
            test_run_redstone_ticks( gs, 1 );
            const BlockState s = world.get_loaded_block( pland );
            const long now = redstone_tick_now( gs );
            if ( s.id != OBSERVER ) {
                continue;
            }
            if ( t.landed_at < 0 ) {
                t.landed_at = now;
                t.landed_unpowered = s.current_redstone_power == 0;
            } else if ( t.on_at < 0 && s.current_redstone_power > 0 ) {
                t.on_at = now;
            } else if ( t.on_at >= 0 && t.off_at < 0 && s.current_redstone_power == 0 ) {
                t.off_at = now;
            }
        }
        t.head_out = world.get_loaded_block( pobs ).id == PISTON_ARM_COLLISION;
        check_bool( "pushed observer left nothing pending", world.get_loaded_block( pland ).current_redstone_power == 0 &&
                                                                gs.pending_observer_ticks.find( pland ) == gs.pending_observer_ticks.end( ) );
        return t;
    };
    {
        const PushTrace t = push_observer( 52, 0 );
        check_bool( "piston pushed the unpowered observer", t.head_out && t.landed_at >= 0 );
        check_bool( "unpowered pushed observer landed unpowered", t.landed_unpowered );
        check_bool( "unpowered pushed observer pulses 2 gt after landing", t.on_at >= 0 && t.on_at - t.landed_at == OBSERVER_DELAY_GT );
        check_bool( "unpowered pushed observer pulse lasts 2 gt", t.off_at >= 0 && t.off_at - t.on_at == OBSERVER_DELAY_GT );
    }
    {
        const PushTrace t = push_observer( 56, REDSTONE_SOURCE_POWER );
        check_bool( "piston pushed the powered observer", t.head_out && t.landed_at >= 0 );
        check_bool( "powered pushed observer landed unpowered", t.landed_unpowered );
        check_bool( "powered pushed observer fires no fresh pulse", t.on_at < 0 );
    }

    return failures;
}
