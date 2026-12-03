// Slime block bounce: the bounciness block property, the shared collision
// helpers, and each mover's landing behavior — player-style drops, mobs,
// dropped items, falling block bodies, and arrows/ender pearls reflecting
// off slime faces.

#include "test_util.hpp"

#include "common/constants_player.hpp"
#include "common/constants_sim.hpp"

int test_slime( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    RepGameState &gs = *new RepGameState( );
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 1.5, 60.0, 1.5 ); // far away: no pickup/look-at
    gs.camera.player_height = PLAYER_HEIGHT;
    gs.camera.eye_height = PLAYER_EYE_HEIGHT;
    test_setup_world( gs.world );
    test_setup_inventories( gs );
    World &world = gs.world;
    const glm::dvec3 player_pos( 1.5, 50.0, 1.5 );
    // All positions stay inside [0,32)^3 — the one chunk test_setup_world fills.

    int failures = 0;
    auto check_bool = [ & ]( const char *name, bool cond ) {
        pr_test( "  %-55s %s", name, cond ? "PASS" : "FAIL" );
        if ( !cond ) {
            failures++;
        }
    };
    auto check_near = [ & ]( const char *name, double actual, double expected, double tol ) {
        const bool ok = fabs( actual - expected ) <= tol;
        pr_test( "  %-55s value=%-9.4f expected=%-9.4f  %s", name, actual, expected, ok ? "PASS" : "FAIL" );
        if ( !ok ) {
            failures++;
        }
    };

    const BlockState stone = { STONE, 0, 0, STONE, 0 };
    const BlockState slime = { SLIME, 0, 0, SLIME, 0 };
    // Stone floor at y=10 (top surface 11); a 3x3 slime pad at y=11 (top
    // surface 12) centered on (11.5, *, 11.5); a slime wall at x=15
    // (y 12..18, z 10..12) for the sideways arrow test.
    for ( int x = 5; x <= 30; x++ ) {
        for ( int z = 5; z <= 30; z++ ) {
            world.set_loaded_block( glm::ivec3( x, 10, z ), stone );
        }
    }
    for ( int x = 10; x <= 12; x++ ) {
        for ( int z = 10; z <= 12; z++ ) {
            world.set_loaded_block( glm::ivec3( x, 11, z ), slime );
        }
    }
    for ( int y = 12; y <= 18; y++ ) {
        for ( int z = 10; z <= 12; z++ ) {
            world.set_loaded_block( glm::ivec3( 15, y, z ), slime );
        }
    }

    // --- block property --------------------------------------------------
    check_bool( "def: SLIME is bouncy", block_definition_get_definition( SLIME )->bounciness > 0.0f );
    check_bool( "def: STONE is not bouncy", block_definition_get_definition( STONE )->bounciness == 0.0f );

    // --- helpers ----------------------------------------------------------
    check_near( "helper: pad center reads slime", Collision::landing_bounciness( world, glm::dvec3( 11.5, 12.0, 11.5 ), PLAYER_WIDTH / 2.0 ), 0.8, 1e-6 );
    // Center over air (cell x=13), one footprint corner still on the pad.
    check_near( "helper: overhanging edge still reads slime", Collision::landing_bounciness( world, glm::dvec3( 13.1, 12.0, 11.5 ), PLAYER_WIDTH / 2.0 ), 0.8, 1e-6 );
    check_near( "helper: stone reads no bounce", Collision::landing_bounciness( world, glm::dvec3( 20.5, 11.0, 20.5 ), PLAYER_WIDTH / 2.0 ), 0.0, 1e-9 );
    check_bool( "helper: bounce_speed scales", fabs( Collision::bounce_speed( 0.1, 0.8 ) - 0.08 ) < 1e-9 );
    check_bool( "helper: bounce_speed rests below the minimum", Collision::bounce_speed( 0.01, 0.8 ) == 0.0 );

    // --- player-style drop (replicates process_movement's gravity +
    // check_move + bounce rule, the way test_player.cpp replicates it) -----
    auto drop_test = [ & ]( double x, double z, double feet_top, bool expect_bounce ) {
        glm::dvec3 eye( x, 18.0 + PLAYER_EYE_HEIGHT, z );
        double y_speed = 0.0;
        bool bounced = false;
        bool landed_once = false;
        double max_airborne_feet = -1e9;
        for ( int i = 0; i < 6 * UPS_RATE; i++ ) {
            glm::dvec3 mv( 0.0, y_speed - GRAVITY_STRENGTH, 0.0 );
            if ( mv.y > TERMINAL_VELOCITY ) {
                mv.y = TERMINAL_VELOCITY;
            }
            if ( mv.y < -TERMINAL_VELOCITY ) {
                mv.y = -TERMINAL_VELOCITY;
            }
            const double fall_vy = mv.y;
            int standing = 0;
            Collision::check_move( world, mv, eye, &standing, PLAYER_HEIGHT, PLAYER_EYE_HEIGHT, false );
            eye += mv;
            const double feet = eye.y - PLAYER_EYE_HEIGHT;
            if ( standing ) {
                y_speed = 0.0;
                if ( fall_vy < 0.0 ) {
                    const double bounce = Collision::bounce_speed( fall_vy, Collision::landing_bounciness( world, glm::dvec3( eye.x, feet, eye.z ), PLAYER_WIDTH / 2.0 ) );
                    if ( bounce > 0.0 ) {
                        y_speed = bounce;
                        bounced = true;
                    }
                }
                landed_once = true;
            } else {
                y_speed = mv.y;
                if ( landed_once ) {
                    max_airborne_feet = std::max( max_airborne_feet, feet );
                }
            }
        }
        return std::make_tuple( bounced, max_airborne_feet, eye.y - PLAYER_EYE_HEIGHT );
    };
    {
        const auto [ bounced, apex, rest ] = drop_test( 11.5, 11.5, 12.0, true );
        check_bool( "player drop: slime bounces", bounced );
        // 6-block fall: impact ~0.155, first hop apex ~3.8 up.
        check_bool( "player drop: first hop clears a block", apex > 13.0 );
        check_near( "player drop: comes to rest on the pad", rest, 12.0, 0.05 );
    }
    {
        const auto [ bounced, apex, rest ] = drop_test( 20.5, 20.5, 11.0, false );
        check_bool( "player drop: stone never bounces", !bounced );
        check_near( "player drop: rests on stone", rest, 11.0, 0.05 );
    }

    // --- mob: a pig dropped onto the pad bounces; onto stone it doesn't ---
    {
        MobManager mobs;
        check_bool( "spawn pig over slime", mobs.spawn( MOB_PIG, glm::dvec3( 11.5, 13.05, 11.5 ), 0.0f, 1 ) );
        bool bounced = false;
        for ( int i = 0; i < 400 && !bounced; i++ ) {
            mobs.tick( world, player_pos );
            if ( mobs.debug_mobs()[ 0 ].standing && mobs.debug_mobs()[ 0 ].vel.y > 0.01 ) {
                bounced = true;
            }
        }
        check_bool( "mob: pig bounces off slime", bounced );
    }
    {
        MobManager mobs;
        check_bool( "spawn pig over stone", mobs.spawn( MOB_PIG, glm::dvec3( 20.5, 13.05, 20.5 ), 0.0f, 1 ) );
        bool bounced = false;
        for ( int i = 0; i < 400 && !bounced; i++ ) {
            mobs.tick( world, player_pos );
            if ( mobs.debug_mobs()[ 0 ].vel.y > 0.005 ) {
                bounced = true;
            }
        }
        check_bool( "mob: pig never bounces off stone", !bounced );
        check_bool( "mob: stone pig settles standing", mobs.debug_mobs()[ 0 ].standing == 1 );
    }

    // --- dropped item ------------------------------------------------------
    {
        ItemEntities items;
        items.spawn( STICK, 1, glm::dvec3( 11.5, 14.0, 11.5 ), glm::dvec3( 0.0 ), 0 );
        bool bounced = false;
        bool first_grounded_seen = false;
        for ( int i = 0; i < 600; i++ ) {
            gs.tick_number++;
            items.tick( gs );
            const ItemEntities::ItemEntity it = items.debug_items( )[ 0 ];
            if ( it.grounded && !first_grounded_seen ) {
                first_grounded_seen = true;
                bounced = it.vel.y > 0.01;
            }
        }
        const ItemEntities::ItemEntity it = items.debug_items( )[ 0 ];
        check_bool( "item: first contact bounces", bounced );
        check_bool( "item: eventually rests grounded", it.grounded == 1 && fabs( it.vel.y ) < BOUNCE_MIN_SPEED );
        check_near( "item: rests on the pad top", it.pos.y, 12.0, 0.05 );
    }

    // --- falling block body: bounces, then settles as a block on the pad ---
    {
        const BlockState sand = { SAND, 0, 0, SAND, 0 };
        world.bodies.spawn_falling( glm::ivec3( 11, 16, 11 ), sand, glm::dvec3( 0.0 ) );
        bool bounced = false;
        bool settled = false;
        for ( int i = 0; i < 8 * UPS_RATE && !settled; i++ ) {
            gs.tick_number++;
            world.bodies.tick( gs );
            repgame_drain_block_updates( gs );
            if ( !bounced && !world.bodies.debug_bodies( ).empty() && world.bodies.debug_bodies( )[ 0 ].vel.y > 0.01 ) {
                bounced = true;
            }
            settled = world.bodies.count_falling( ) == 0;
        }
        check_bool( "body: falling sand bounces on slime", bounced );
        check_bool( "body: sand settles", settled );
        failures += check_id( world, "body: sand landed on the pad top", glm::ivec3( 11, 12, 11 ), SAND );
        world.set_loaded_block( glm::ivec3( 11, 12, 11 ), BLOCK_STATE_AIR );
    }

    // --- arrows ------------------------------------------------------------
    // Straight down onto the pad: reflects upward instead of sticking.
    {
        ArrowEntities arrows;
        arrows.spawn( glm::dvec3( 11.5, 16.0, 11.5 ), glm::dvec3( 0.0, -ArrowEntities::ARROW_SPEED, 0.0 ), ArrowEntities::ARROW_DAMAGE, 1 );
        ArrowEntities::ArrowTickOutput out;
        bool bounced = false;
        for ( int i = 0; i < 300 && arrows.count( ) > 0; i++ ) {
            gs.tick_number++;
            arrows.tick( gs, &out );
            const ArrowEntities::Arrow a = arrows.debug_arrows( )[ 0 ];
            if ( !a.stuck && a.vel.y > 0.01 ) {
                bounced = true;
                break;
            }
        }
        check_bool( "arrow: reflects off the slime top", bounced );
    }
    // Sideways into the slime wall: reflects back instead of sticking.
    {
        ArrowEntities arrows;
        arrows.spawn( glm::dvec3( 10.5, 15.0, 11.5 ), glm::dvec3( ArrowEntities::ARROW_SPEED, 0.0, 0.0 ), ArrowEntities::ARROW_DAMAGE, 1 );
        ArrowEntities::ArrowTickOutput out;
        bool bounced = false;
        for ( int i = 0; i < 300 && arrows.count( ) > 0; i++ ) {
            gs.tick_number++;
            arrows.tick( gs, &out );
            const ArrowEntities::Arrow a = arrows.debug_arrows( )[ 0 ];
            if ( !a.stuck && a.vel.x < -0.05 ) {
                bounced = true;
                break;
            }
        }
        check_bool( "arrow: reflects off a slime wall", bounced );
    }
    // Same shot into stone sticks as before (the wall test keeps x=15 slime,
    // so use the slab-free floor: fire horizontally low over stone).
    {
        ArrowEntities arrows;
        arrows.spawn( glm::dvec3( 20.5, 12.0, 25.5 ), glm::dvec3( 0.0, -ArrowEntities::ARROW_SPEED, 0.0 ), ArrowEntities::ARROW_DAMAGE, 1 );
        ArrowEntities::ArrowTickOutput out;
        for ( int i = 0; i < 300 && ( arrows.count( ) == 0 || !arrows.debug_arrows( )[ 0 ].stuck ); i++ ) {
            gs.tick_number++;
            arrows.tick( gs, &out );
        }
        check_bool( "arrow: stone still sticks", arrows.count( ) == 1 && arrows.debug_arrows( )[ 0 ].stuck == 1 );
    }

    // --- ender pearl: bounces instead of teleporting on slime --------------
    {
        ArrowEntities arrows;
        // Gentle throw: a full-speed pearl hops for thousands of ticks
        // (hop time scales with speed/ARROW_GRAVITY) before dropping below
        // the rest speed.
        arrows.spawn_ender_pearl( glm::dvec3( 11.5, 14.0, 11.5 ), glm::dvec3( 0.0, -0.15, 0.0 ), 1 );
        ArrowEntities::ArrowTickOutput out;
        bool bounced = false;
        bool landed = false;
        for ( int i = 0; i < 10 * UPS_RATE && arrows.count( ) > 0; i++ ) {
            gs.tick_number++;
            arrows.tick( gs, &out );
            if ( arrows.count( ) == 0 ) {
                break; // landed this tick
            }
            const ArrowEntities::Arrow a = arrows.debug_arrows( )[ 0 ];
            if ( a.vel.y > 0.01 ) {
                bounced = true;
            }
        }
        landed = arrows.count( ) == 0; // eventually slows below the rest speed and lands
        check_bool( "pearl: bounces off slime", bounced );
        check_bool( "pearl: eventually lands", landed );
    }

    return failures;
}
