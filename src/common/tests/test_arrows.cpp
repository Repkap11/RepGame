// Arrow projectiles: ballistic flight + drag, block sticking, stuck-arrow
// pickup/despawn/anchor-break, mob hits + kill drops, water slowdown,
// capture/chunk freeze, cap eviction, survival ammo draw vs creative fire,
// and the causer-simulated multiplayer path (spawn/state/remove/transfer).

#include "test_util.hpp"

#include "common/harness/run_policy.hpp"
#include "common/constants_inventory.hpp"
#include "common/constants_player.hpp"

int test_arrows( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    RepGameState &gs = *new RepGameState( );
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 1.5, 60.0, 1.5 ); // far away: no pickup
    gs.camera.player_height = PLAYER_HEIGHT;
    gs.camera.eye_height = PLAYER_EYE_HEIGHT;
    test_setup_world( gs.world );
    test_setup_inventories( gs );
    World &world = gs.world;
    // Arrow sim runs only in the live chunk — all positions stay inside
    // [0,32)^3 (the one chunk test_setup_world fills).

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
    const BlockState water = { WATER, 0, 0, WATER, 0 };

    // --- ballistic flight: gravity + drag -----------------------------------
    {
        ArrowEntities arrows;
        arrows.spawn( glm::dvec3( 10.5, 20.0, 10.5 ), glm::dvec3( 0.3, 0.0, 0.0 ), ArrowEntities::ARROW_DAMAGE, 1 );
        ArrowEntities::ArrowTickOutput out;
        gs.tick_number++;
        arrows.tick( gs, &out );
        const ArrowEntities::Arrow a = arrows.debug_arrows( )[ 0 ];
        check_bool( "flight: advances along +x", a.pos.x > 10.5 );
        check_bool( "flight: gravity pulls down", a.vel.y < 0.0 );
        check_bool( "flight: drag slows", a.vel.x < 0.3 );
        check_bool( "flight: no hits reported", out.mob_hits.empty( ) );
    }

    // --- stick into a wall -----------------------------------------------------
    {
        for ( int y = 15; y <= 25; y++ ) {
            for ( int z = 5; z <= 15; z++ ) {
                world.set_loaded_block( glm::ivec3( 15, y, z ), stone );
            }
        }
        ArrowEntities arrows;
        arrows.spawn( glm::dvec3( 10.5, 20.0, 10.5 ), glm::dvec3( ArrowEntities::ARROW_SPEED, 0.0, 0.0 ), ArrowEntities::ARROW_DAMAGE, 1 );
        ArrowEntities::ArrowTickOutput out;
        for ( int i = 0; i < 100 && ( arrows.count( ) == 0 || !arrows.debug_arrows( )[ 0 ].stuck ); i++ ) {
            gs.tick_number++;
            arrows.tick( gs, &out );
        }
        check_bool( "stick: parked in the wall", arrows.count( ) == 1 && arrows.debug_arrows( )[ 0 ].stuck == 1 );
        const ArrowEntities::Arrow a = arrows.debug_arrows( )[ 0 ];
        check_bool( "stick: center just off the face", a.pos.x > 14.0 && a.pos.x < 15.0 );
        check_bool( "stick: tip cell inside the wall", a.stuck_cell.x == 15 );
    }

    // --- point-blank release: a spawn already inside the wall sticks where
    // it sits instead of tunnelling through (move_box only clamps faces the
    // leading edge crosses) ----------------------------------------------
    {
        ArrowEntities arrows;
        arrows.spawn( glm::dvec3( 15.1, 20.0, 10.5 ), glm::dvec3( ArrowEntities::ARROW_SPEED, 0.0, 0.0 ), ArrowEntities::ARROW_DAMAGE, 1 );
        ArrowEntities::ArrowTickOutput out;
        for ( int i = 0; i < 10 && ( arrows.count( ) == 0 || !arrows.debug_arrows( )[ 0 ].stuck ); i++ ) {
            gs.tick_number++;
            arrows.tick( gs, &out );
        }
        check_bool( "embedded: parked instead of tunnelling", arrows.count( ) == 1 && arrows.debug_arrows( )[ 0 ].stuck == 1 );
        const ArrowEntities::Arrow a = arrows.debug_arrows( )[ 0 ];
        check_bool( "embedded: stayed on the near side", a.pos.x < 15.0 );
        check_bool( "embedded: tip cell inside the wall", a.stuck_cell.x == 15 );
    }

    // --- stuck arrow falls free when the anchor block breaks -------------------
    {
        ArrowEntities arrows;
        arrows.spawn( glm::dvec3( 10.5, 20.0, 10.5 ), glm::dvec3( ArrowEntities::ARROW_SPEED, 0.0, 0.0 ), ArrowEntities::ARROW_DAMAGE, 1 );
        ArrowEntities::ArrowTickOutput out;
        for ( int i = 0; i < 100 && !arrows.debug_arrows( )[ 0 ].stuck; i++ ) {
            gs.tick_number++;
            arrows.tick( gs, &out );
        }
        check_bool( "anchor: arrow stuck", arrows.debug_arrows( )[ 0 ].stuck == 1 );
        const glm::ivec3 anchor = arrows.debug_arrows( )[ 0 ].stuck_cell;
        world.set_loaded_block( anchor, BLOCK_STATE_AIR );
        gs.tick_number++;
        arrows.tick( gs, &out );
        check_bool( "anchor: released when the block broke", arrows.debug_arrows( )[ 0 ].stuck == 0 );
        for ( int i = 0; i < 30; i++ ) {
            gs.tick_number++;
            arrows.tick( gs, &out );
        }
        check_bool( "anchor: falls after release", arrows.debug_arrows( )[ 0 ].vel.y < 0.0 );
        // Restore the wall cell for the remaining cases.
        world.set_loaded_block( anchor, stone );
    }

    // --- grazing edge hit: the box rests on the rim of a hole while the tip
    // cell (the anchor guess) hangs over air. Anchoring there made the arrow
    // release and re-land every ~20 ticks forever — the anchor has to be the
    // cell whose face actually stopped the box ------------------------------
    {
        // Floor at y=10 with a 1x1 hole at (11,10,10); the arrow drops
        // straight down at x=11.02: box bottom overlaps the rim cell
        // (10,10,10) by 0.03 while the center column is over the hole.
        for ( int x = 8; x <= 14; x++ ) {
            for ( int z = 8; z <= 12; z++ ) {
                world.set_loaded_block( glm::ivec3( x, 10, z ), stone );
            }
        }
        world.set_loaded_block( glm::ivec3( 11, 10, 10 ), BLOCK_STATE_AIR );
        ArrowEntities arrows;
        arrows.spawn( glm::dvec3( 11.02, 14.0, 10.5 ), glm::dvec3( 0.0, -0.2, 0.0 ), ArrowEntities::ARROW_DAMAGE, 1 );
        ArrowEntities::ArrowTickOutput out;
        int landings = 0;
        bool was_stuck = false;
        for ( int i = 0; i < 300; i++ ) {
            gs.tick_number++;
            arrows.tick( gs, &out );
            const bool s = arrows.debug_arrows( )[ 0 ].stuck == 1;
            if ( s && !was_stuck ) {
                landings++;
            }
            was_stuck = s;
        }
        const ArrowEntities::Arrow a = arrows.debug_arrows( )[ 0 ];
        check_bool( "edge: lands exactly once", landings == 1 );
        check_bool( "edge: stays parked", a.stuck == 1 );
        check_bool( "edge: anchored on the rim cell", a.stuck_cell == glm::ivec3( 10, 10, 10 ) );
        for ( int x = 8; x <= 14; x++ ) {
            for ( int z = 8; z <= 12; z++ ) {
                world.set_loaded_block( glm::ivec3( x, 10, z ), BLOCK_STATE_AIR );
            }
        }
    }

    // --- grazing lateral slide: move_box finishes the substep on every
    // axis, so a face reached mid-substep lets the lateral axes slide to
    // the substep end — arrows then land on a lattice ~0.27 apart along
    // the wall (the "quantized landing" bug). The arrow has to stick
    // where its box first touched the face --------------------------------
    {
        // Wall at x=15 (built above). The box's +x edge starts at 14.95,
        // so at vx=0.25 the face is touched ~0.2 into the tick: contact
        // z ~= 10.58, not the full-step 10.9.
        ArrowEntities arrows;
        arrows.spawn( glm::dvec3( 14.9, 20.0, 10.5 ), glm::dvec3( 0.25, 0.0, 0.4 ), ArrowEntities::ARROW_DAMAGE, 1 );
        ArrowEntities::ArrowTickOutput out;
        for ( int i = 0; i < 20 && ( arrows.count( ) == 0 || !arrows.debug_arrows( )[ 0 ].stuck ); i++ ) {
            gs.tick_number++;
            arrows.tick( gs, &out );
        }
        check_bool( "slide: parked in the wall", arrows.count( ) == 1 && arrows.debug_arrows( )[ 0 ].stuck == 1 );
        const ArrowEntities::Arrow a = arrows.debug_arrows( )[ 0 ];
        check_near( "slide: sticks at first contact, not substep end", a.pos.z, 10.41, 0.08 );
        check_bool( "slide: anchored on the wall", a.stuck_cell.x == 15 );
    }

    // --- stuck pickup ---------------------------------------------------------
    {
        test_setup_inventories( gs );
        ArrowEntities arrows;
        arrows.spawn( glm::dvec3( 10.5, 20.0, 10.5 ), glm::dvec3( ArrowEntities::ARROW_SPEED, 0.0, 0.0 ), ArrowEntities::ARROW_DAMAGE, 1 );
        ArrowEntities::ArrowTickOutput out;
        for ( int i = 0; i < 100 && !arrows.debug_arrows( )[ 0 ].stuck; i++ ) {
            gs.tick_number++;
            arrows.tick( gs, &out );
        }
        // Walk over the shaft: feet just below the arrow center.
        const glm::dvec3 apos = arrows.debug_arrows( )[ 0 ].pos;
        gs.camera.pos = glm::dvec3( apos.x, apos.y + PLAYER_EYE_HEIGHT - 0.5, apos.z );
        gs.tick_number++;
        arrows.tick( gs, &out );
        check_bool( "pickup: fresh landing isn't collectable", arrows.count( ) == 1 );
        for ( int i = 0; i < ArrowEntities::ARROW_PICKUP_DELAY_TICKS - 2 && arrows.count( ) == 1; i++ ) {
            gs.tick_number++;
            arrows.tick( gs, &out );
        }
        check_bool( "pickup: still waiting out the delay", arrows.count( ) == 1 );
        gs.tick_number++;
        arrows.tick( gs, &out );
        check_bool( "pickup: stuck arrow collected", arrows.count( ) == 0 );
        check_bool( "pickup: ARROW lands on the hotbar", gs.hotbar.findSlotWithItem( ARROW, false ) >= 0 );
        gs.camera.pos = glm::dvec3( 1.5, 60.0, 1.5 ); // back out of range
    }

    // --- despawn at 5 minutes --------------------------------------------------
    {
        ArrowEntities arrows;
        arrows.spawn( glm::dvec3( 10.5, 20.0, 10.5 ), glm::dvec3( ArrowEntities::ARROW_SPEED, 0.0, 0.0 ), ArrowEntities::ARROW_DAMAGE, 1 );
        ArrowEntities::ArrowTickOutput out;
        for ( int i = 0; i < 100 && !arrows.debug_arrows( )[ 0 ].stuck; i++ ) {
            gs.tick_number++;
            arrows.tick( gs, &out );
        }
        check_bool( "despawn: arrow stuck", arrows.count( ) == 1 );
        for ( int i = 0; i < ArrowEntities::ARROW_DESPAWN_TICKS + 5; i++ ) {
            gs.tick_number++;
            arrows.tick( gs, &out );
        }
        check_bool( "despawn: gone at 5 minutes", arrows.count( ) == 0 );
    }

    // --- mob hit: damage, then kill + drops ------------------------------------
    {
        MobManager &mobs = world.mobs;
        check_bool( "mob: spawn pig", mobs.spawn( MOB_PIG, glm::dvec3( 14.5, 18.0, 10.5 ), 0.0f, 1 ) );
        ArrowEntities arrows;
        ArrowEntities::ArrowTickOutput out;
        // Two hits at 9 damage against the 10hp pig: first hurts, second kills.
        for ( int shot = 0; shot < 2; shot++ ) {
            out.mob_hits.clear( );
            arrows.spawn( glm::dvec3( 10.5, 18.4, 10.5 ), glm::dvec3( ArrowEntities::ARROW_SPEED, 0.0, 0.0 ), ArrowEntities::ARROW_DAMAGE, 1 );
            for ( int i = 0; i < 100 && out.mob_hits.empty( ); i++ ) {
                gs.tick_number++;
                arrows.tick( gs, &out );
            }
            check_bool( shot == 0 ? "mob: first arrow connects" : "mob: second arrow connects", out.mob_hits.size( ) == 1 );
            check_bool( "mob: arrow consumed by the hit", arrows.count( ) == 0 );
            if ( out.mob_hits.empty( ) ) {
                break;
            }
            const ArrowEntities::ArrowMobHit &hit = out.mob_hits[ 0 ];
            const bool killed = mobs.hurt( hit.mob_index, hit.damage, hit.pos, gs.camera.pos );
            check_bool( shot == 0 ? "mob: 9 damage leaves 10hp pig" : "mob: second arrow kills", killed == ( shot == 1 ) );
            if ( killed ) {
                RepGame::spawn_mob_drops( gs, mobs.def_at( hit.mob_index ), mobs.pos_at( hit.mob_index ) );
                // Drops land as item entities at the corpse — picked up
                // later like any drop.
                bool pork = false;
                for ( const ItemEntities::ItemEntity &it : world.items.debug_items( ) ) {
                    pork = pork || it.item == PORKCHOP;
                }
                check_bool( "mob: kill spawns drops", pork );
            }
        }
    }

    // --- aim solver: the ballistic lob lands on the target under the real sim ---
    {
        ArrowEntities arrows;
        ArrowEntities::ArrowTickOutput out;
        const glm::dvec3 from( 24.5, 26.0, 10.5 );
        const glm::dvec3 to( 24.5, 25.0, 18.5 ); // 8 blocks out, 1 down
        arrows.spawn( from, arrow_aim_vel( from, to, 0.35 ), ArrowEntities::ARROW_DAMAGE, 1 );
        double best = 1e30;
        for ( int i = 0; i < 100 && arrows.count( ) == 1; i++ ) {
            gs.tick_number++;
            arrows.tick( gs, &out );
            best = glm::min( best, glm::distance( arrows.debug_arrows( )[ 0 ].pos, to ) );
        }
        // Ignoring air drag in the solve costs a fraction of a block.
        check_bool( "aim: passes within a block of the target", best < 1.0 );
    }

    // --- mob-fired arrows hit the player, not mobs -----------------------------
    {
        // Player standing at (22.5, ~23.4, 10.5): eye at camera pos.
        gs.camera.pos = glm::dvec3( 22.5, 25.0, 10.5 );
        MobManager &mobs = world.mobs;
        check_bool( "mob-fired: spawn pig on the flight path", mobs.spawn( MOB_PIG, glm::dvec3( 20.5, 24.0, 10.5 ), 0.0f, 1 ) );
        ArrowEntities arrows;
        ArrowEntities::ArrowTickOutput out;
        arrows.spawn( glm::dvec3( 18.5, 24.5, 10.5 ), glm::dvec3( 0.35, 0.0, 0.0 ), 4.0f, 1, /*mob_fired*/ true );
        for ( int i = 0; i < 60 && out.player_hits.empty( ); i++ ) {
            gs.tick_number++;
            arrows.tick( gs, &out );
        }
        check_bool( "mob-fired: hit the player", out.player_hits.size( ) == 1 );
        check_bool( "mob-fired: local player id -1", !out.player_hits.empty( ) && out.player_hits[ 0 ].player_id == -1 );
        check_bool( "mob-fired: ignored the pig on the way", out.mob_hits.empty( ) );
        check_bool( "mob-fired: arrow consumed", arrows.count( ) == 0 );

        // A player-fired arrow on the same line stops on the pig instead —
        // the two shot kinds test disjoint hit sets.
        ArrowEntities arrows2;
        ArrowEntities::ArrowTickOutput out2;
        arrows2.spawn( glm::dvec3( 18.5, 24.5, 10.5 ), glm::dvec3( 0.35, 0.0, 0.0 ), ArrowEntities::ARROW_DAMAGE, 1 );
        for ( int i = 0; i < 60 && out2.mob_hits.empty( ); i++ ) {
            gs.tick_number++;
            arrows2.tick( gs, &out2 );
        }
        check_bool( "player-fired: pig on the path takes the hit", !out2.mob_hits.empty( ) );
        check_bool( "player-fired: no player hit", out2.player_hits.empty( ) );

        // An untargetable player (peaceful) is invisible to mob arrows.
        gs.peaceful = true;
        ArrowEntities arrows3;
        ArrowEntities::ArrowTickOutput out3;
        arrows3.spawn( glm::dvec3( 18.5, 24.5, 10.5 ), glm::dvec3( 0.35, 0.0, 0.0 ), 4.0f, 1, true );
        for ( int i = 0; i < 60; i++ ) {
            gs.tick_number++;
            arrows3.tick( gs, &out3 );
        }
        check_bool( "mob-fired: peaceful player not hit", out3.player_hits.empty( ) );
        gs.peaceful = false;
        gs.camera.pos = glm::dvec3( 1.5, 60.0, 1.5 ); // back out of range
    }

    // --- water slows the arrow -------------------------------------------------
    {
        world.set_loaded_block( glm::ivec3( 10, 20, 10 ), water );
        ArrowEntities arrows;
        arrows.spawn( glm::dvec3( 10.5, 20.0, 10.5 ), glm::dvec3( 0.4, 0.0, 0.0 ), ArrowEntities::ARROW_DAMAGE, 1 );
        ArrowEntities::ArrowTickOutput out;
        gs.tick_number++;
        arrows.tick( gs, &out );
        // Submerged drag (0.93) vs air (0.9986).
        check_near( "water: heavy drag applies", arrows.debug_arrows( )[ 0 ].vel.x, 0.4 * 0.93, 1e-3 );
        world.set_loaded_block( glm::ivec3( 10, 20, 10 ), BLOCK_STATE_AIR );
    }

    // --- capture mode freezes the sim ------------------------------------------
    {
        ArrowEntities arrows;
        arrows.spawn( glm::dvec3( 10.5, 20.0, 10.5 ), glm::dvec3( 0.4, 0.0, 0.0 ), ArrowEntities::ARROW_DAMAGE, 1 );
        ArrowEntities::ArrowTickOutput out;
        run_policy( ).capture.enabled = true;
        for ( int i = 0; i < 20; i++ ) {
            gs.tick_number++;
            arrows.tick( gs, &out );
        }
        run_policy( ).capture.enabled = false;
        const ArrowEntities::Arrow a = arrows.debug_arrows( )[ 0 ];
        check_bool( "capture: arrow frozen", a.pos == glm::dvec3( 10.5, 20.0, 10.5 ) && a.age_ticks == 0 );
    }

    // --- frozen in a non-live chunk ---------------------------------------------
    {
        ArrowEntities arrows;
        arrows.spawn( glm::dvec3( 100.5, 60.0, 100.5 ), glm::dvec3( 0.4, 0.0, 0.0 ), ArrowEntities::ARROW_DAMAGE, 1 );
        ArrowEntities::ArrowTickOutput out;
        for ( int i = 0; i < 20; i++ ) {
            gs.tick_number++;
            arrows.tick( gs, &out );
        }
        const ArrowEntities::Arrow a = arrows.debug_arrows( )[ 0 ];
        check_bool( "chunk: frozen outside the live chunk", a.pos == glm::dvec3( 100.5, 60.0, 100.5 ) && a.age_ticks == 0 );
    }

    // --- cap eviction -------------------------------------------------------------
    {
        ArrowEntities arrows;
        for ( size_t i = 0; i < ArrowEntities::MAX_ARROWS + 2; i++ ) {
            arrows.spawn( glm::dvec3( 10.5, 20.0, 10.5 ), glm::dvec3( 0.0, 0.01, 0.0 ), ArrowEntities::ARROW_DAMAGE, 1 );
        }
        check_bool( "cap: oldest evicted at MAX_ARROWS", arrows.count( ) == ArrowEntities::MAX_ARROWS );
    }

    // --- survival ammo draw vs creative free fire ----------------------------------
    {
        ArrowEntities &arrows = world.arrows;
        arrows.cleanup( );
        gs.camera.pos = glm::dvec3( 10.5, 20.0, 10.5 );
        gs.camera.look = glm::vec3( 1.0f, 0.0f, 0.0f );
        gs.game_mode = GameMode_Survival;

        test_setup_inventories( gs );
        gs.hotbar.addItemWithQuantity( ARROW, 3 );
        check_bool( "fire: survival fires from the hotbar", repgame_fire_arrow( gs ) && arrows.count( ) == 1 );
        const int bar_slot = gs.hotbar.findSlotWithItem( ARROW, false );
        check_bool( "fire: one arrow consumed", bar_slot >= 0 && gs.hotbar.getSlotContents( bar_slot ).quantity == 2 );

        // Empty hotbar: falls back to the survival inventory.
        test_setup_inventories( gs );
        check_bool( "fire: no ammo -> no shot", !repgame_fire_arrow( gs ) && arrows.count( ) == 1 );
        gs.survival_inventory.addItem( ARROW, 1 );
        check_bool( "fire: draws from the inventory", repgame_fire_arrow( gs ) && arrows.count( ) == 2 );
        int arrows_left = 0;
        const InventorySlot *inv_slots = gs.survival_inventory.getSlots( );
        for ( int i = 0; i < SURVIVAL_INVENTORY_WIDTH * SURVIVAL_INVENTORY_HEIGHT; i++ ) {
            if ( inv_slots[ i ].item_id == ARROW ) {
                arrows_left += inv_slots[ i ].quantity;
            }
        }
        check_bool( "fire: inventory stack emptied", arrows_left == 0 );

        // Creative fires without ammo or consumption.
        gs.game_mode = GameMode_Creative;
        check_bool( "fire: creative shoots free", repgame_fire_arrow( gs ) && arrows.count( ) == 3 );
        arrows.cleanup( );
        gs.game_mode = GameMode_Survival;
    }

    // --- ender pearl throw: consumes one, impacts without sticking, teleports ---
    {
        ArrowEntities &arrows = world.arrows;
        arrows.cleanup( );
        test_setup_inventories( gs );
        gs.hotbar.addItemWithQuantity( ENDER_PEARL, 2 );
        gs.game_mode = GameMode_Survival;
        gs.camera.pos = glm::dvec3( 10.5, 20.0, 10.5 );
        gs.camera.look = glm::vec3( 1.0f, 0.0f, 0.0f );
        gs.camera.y_speed = 0.4;
        gs.camera.horizontal_vel = glm::dvec2( 0.2, -0.1 );
        check_bool( "pearl: survival throw spawns", repgame_throw_ender_pearl( gs ) && arrows.count( ) == 1 );
        const int pearl_slot = gs.hotbar.findSlotWithItem( ENDER_PEARL, false );
        check_bool( "pearl: one consumed", pearl_slot >= 0 && gs.hotbar.getSlotContents( pearl_slot ).quantity == 1 );
        check_bool( "pearl: projectile flagged", arrows.debug_arrows( )[ 0 ].ender_pearl == 1 && arrows.debug_arrows( )[ 0 ].teleport_player == 1 );

        ArrowEntities::ArrowTickOutput out;
        for ( int i = 0; i < 100 && out.pearl_lands.empty( ); i++ ) {
            gs.tick_number++;
            arrows.tick( gs, &out );
        }
        check_bool( "pearl: impact reported", out.pearl_lands.size( ) == 1 );
        check_bool( "pearl: consumed on impact", arrows.count( ) == 0 );
        check_bool( "pearl: no arrow damage hit", out.mob_hits.empty( ) && out.player_hits.empty( ) );
        if ( !out.pearl_lands.empty( ) ) {
            const glm::dvec3 feet = out.pearl_lands[ 0 ].pos;
            repgame_ender_pearl_teleport( gs, feet, out.pearl_lands[ 0 ].normal );
            check_near( "pearl: teleports to impact x", gs.camera.pos.x, feet.x, 0.35 );
            check_near( "pearl: feet land at impact y", gs.camera.pos.y, feet.y + PLAYER_EYE_HEIGHT, 0.01 );
            check_near( "pearl: teleports to impact z", gs.camera.pos.z, feet.z, 0.35 );
            check_bool( "pearl: destination depenetrated", !Collision::collides_at( world, gs.camera.pos, gs.camera.player_height, gs.camera.eye_height ) );
            check_bool( "pearl: motion zeroed", gs.camera.y_speed == 0.0 && gs.camera.horizontal_vel == glm::dvec2( 0.0 ) );
        }

        test_setup_inventories( gs );
        check_bool( "pearl: empty hand refuses", !repgame_throw_ender_pearl( gs ) && arrows.count( ) == 0 );
        gs.hotbar.addItemWithQuantity( ENDER_PEARL, 1 );
        gs.game_mode = GameMode_Creative;
        check_bool( "pearl: creative throws free", repgame_throw_ender_pearl( gs ) && gs.hotbar.getSelectedQuantity( ) == 1 );
        arrows.cleanup( );
        gs.game_mode = GameMode_Survival;
    }

    // --- ender pearl teleport dismounts a ridden vehicle -------------------------
    {
        const struct {
            VehicleType type;
            const char *name;
        } cases[] = {
            { VEHICLE_MINECART, "minecart" },
            { VEHICLE_OAK_BOAT, "boat" },
        };
        for ( size_t i = 0; i < sizeof( cases ) / sizeof( cases[ 0 ] ); i++ ) {
            world.vehicles.cleanup( );
            const uint32_t vehicle_id = world.vehicles.spawn( cases[ i ].type, glm::dvec3( 4.5, 20.0, 4.5 ), 0.0f );
            char name[ 96 ];
            snprintf( name, sizeof( name ), "pearl vehicle: %s mount", cases[ i ].name );
            check_bool( name, repgame_vehicle_mount( gs, vehicle_id ) && gs.camera.riding_vehicle == vehicle_id );

            const glm::dvec3 feet_target( 20.5, 21.0, 20.5 );
            repgame_ender_pearl_teleport( gs, feet_target, glm::dvec3( 0.0 ) );
            snprintf( name, sizeof( name ), "pearl vehicle: %s teleport dismounts", cases[ i ].name );
            check_bool( name, gs.camera.riding_vehicle == 0 );
            const glm::dvec3 teleported = gs.camera.pos;
            repgame_vehicle_ride_follow( gs );
            snprintf( name, sizeof( name ), "pearl vehicle: %s follow does not snap back", cases[ i ].name );
            check_bool( name, gs.camera.pos == teleported );
            gs.camera.riding_vehicle = 0; // keep the next case independent when a regression fails
        }
        world.vehicles.cleanup( );
        gs.camera.riding_vehicle = 0;
    }

    // --- ender pearl into a wall: no deadband ledge -----------------------------
    // Depenetration must leave the box clear the way the movement solver sees
    // it: resolve_axis scans the AABB's +side boundary cell with no epsilon
    // margin, so a sliver of residual +side overlap still reads as support —
    // the player stood on a wall block's top mid-wall (a ledge that isn't
    // there) and could then sink nearly a block into the wall before a face
    // clamped them. The -x/-z faces were always strict, which is why only
    // half the throw orientations bugged out.
    {
        // The x=15 wall from the stick test serves both x directions (-x
        // face at 15, +x face at 16); add a z wall for the z pair.
        for ( int y = 15; y <= 25; y++ ) {
            for ( int x = 5; x <= 15; x++ ) {
                world.set_loaded_block( glm::ivec3( x, y, 20 ), stone );
            }
        }
        const struct {
            glm::dvec3 from;
            glm::dvec3 dir;
            int axis;      // travel axis: 0 = x, 2 = z
            double face;   // wall plane the pearl hits on that axis
            double side;   // +1: wall past the AABB's max edge, -1: min edge
            const char *name;
        } wall_cases[] = {
            { glm::dvec3( 10.5, 21.5, 10.5 ), glm::dvec3( 1.0, 0.0, 0.0 ), 0, 15.0, 1.0, "+x" },
            { glm::dvec3( 20.5, 21.5, 10.5 ), glm::dvec3( -1.0, 0.0, 0.0 ), 0, 16.0, -1.0, "-x" },
            { glm::dvec3( 10.5, 21.5, 15.5 ), glm::dvec3( 0.0, 0.0, 1.0 ), 2, 20.0, 1.0, "+z" },
            { glm::dvec3( 10.5, 21.5, 24.5 ), glm::dvec3( 0.0, 0.0, -1.0 ), 2, 21.0, -1.0, "-z" },
        };
        for ( const auto &c : wall_cases ) {
            ArrowEntities arrows;
            arrows.spawn_ender_pearl( c.from, c.dir * ArrowEntities::ENDER_PEARL_SPEED, 0 );
            ArrowEntities::ArrowTickOutput out;
            for ( int i = 0; i < 200 && out.pearl_lands.empty( ); i++ ) {
                gs.tick_number++;
                arrows.tick( gs, &out );
            }
            char name[ 96 ];
            snprintf( name, sizeof( name ), "pearl wall %s: impact reported", c.name );
            check_bool( name, out.pearl_lands.size( ) == 1 );
            if ( out.pearl_lands.empty( ) ) {
                continue;
            }
            repgame_ender_pearl_teleport( gs, out.pearl_lands[ 0 ].pos, out.pearl_lands[ 0 ].normal );
            glm::dvec3 eye = gs.camera.pos;
            // Not even a sliver past the hit face: the box edge toward the
            // wall must end flush with or outside the face plane.
            snprintf( name, sizeof( name ), "pearl wall %s: clear of the face", c.name );
            const double edge = eye[ c.axis ] + c.side * ( PLAYER_WIDTH / 2.0 );
            check_bool( name, c.side > 0.0 ? edge <= c.face + 1e-9 : edge >= c.face - 1e-9 );
            // Falling: a clean teleport slides down the wall to the floor
            // (unloaded cells below the chunk are solid, floor top y=0); a
            // sliver of penetration instead stands on a wall block's top.
            int standing = 0;
            for ( int i = 0; i < 300 && eye.y - PLAYER_EYE_HEIGHT > 0.01; i++ ) {
                glm::dvec3 vec( 0.0, -0.4, 0.0 );
                Collision::check_move( world, vec, eye, &standing, PLAYER_HEIGHT, PLAYER_EYE_HEIGHT, false );
                eye += vec;
            }
            snprintf( name, sizeof( name ), "pearl wall %s: slides down to the floor", c.name );
            check_near( name, eye.y - PLAYER_EYE_HEIGHT, 0.0, 0.01 );
        }
        gs.camera.pos = glm::dvec3( 1.5, 60.0, 1.5 );
    }

    // --- multiplayer: mirror spawn/state/remove, transfer, disconnect -------------
    {
        Multiplayer mp;
        NetEntities net( &mp );
        ArrowEntities arrows;
        arrows.set_multiplayer_mode( true, &net );

        // Mirror arrow: eases toward streamed poses; no local physics.
        NetEntityRecord rec{};
        rec.id = ( static_cast<NetEntityId>( 8 ) << 32 ) | 1;
        rec.kind = NetEntityKind::ARROW;
        rec.x = 10.5;
        rec.y = 25.0;
        rec.z = 10.5;
        rec.vx = 0.4f;
        rec.health = 9.0f;
        rec.flags = NET_ARROW_FLAG_ATTACKER_SURVIVAL;
        arrows.net_apply_spawn( rec, /*mirror*/ true );
        check_bool( "net mirror: spawned", arrows.debug_arrows( ).size( ) == 1 );
        check_bool( "net mirror: flagged mirror", arrows.debug_arrows( )[ 0 ].net.mirror );
        for ( int i = 0; i < 50; i++ ) {
            gs.tick_number++;
            arrows.tick( gs, nullptr );
        }
        check_bool( "net mirror: no physics (floats)", fabs( arrows.debug_arrows( )[ 0 ].pos.y - 25.0 ) < 0.05 );

        // A state stream re-aims the pose and carries the stuck flag.
        NetEntityStateEntry e{};
        e.id = rec.id;
        e.kind = static_cast<uint8_t>( NetEntityKind::ARROW );
        e.present = NET_SE_POS_ABS | NET_SE_VEL | NET_SE_FLAGS;
        e.x = 12.0;
        e.y = 24.0;
        e.z = 10.5;
        e.vx = 0.0f;
        e.vy = -0.1f;
        e.flags = NET_ARROW_FLAG_STUCK;
        arrows.net_apply_state( e );
        for ( int i = 0; i < 60; i++ ) {
            gs.tick_number++;
            arrows.tick( gs, nullptr );
        }
        check_bool( "net mirror: eased toward stream", fabs( arrows.debug_arrows( )[ 0 ].pos.x - 12.0 ) < 0.1 );
        check_bool( "net mirror: stuck flag applied", arrows.debug_arrows( )[ 0 ].stuck == 1 );
        arrows.net_apply_remove( rec.id );
        check_bool( "net mirror: ENTITY_REMOVE removes", arrows.count( ) == 0 );

        // Owned arrow streams ENTITY_STATE (no chunk role needed —
        // causer-simulated kinds ignore roles).
        NetEntityRecord own{};
        own.id = ( static_cast<NetEntityId>( 8 ) << 32 ) | 2;
        own.kind = NetEntityKind::ARROW;
        own.x = 10.5;
        own.y = 25.0;
        own.z = 10.5;
        own.health = 9.0f;
        arrows.net_apply_spawn( own, /*mirror*/ false );
        std::vector<NetEntityStateEntry> sent;
        arrows.collect_net_state( sent, 0 );
        check_bool( "net owned: emits state entry", sent.size( ) == 1 && sent[ 0 ].id == own.id );
        arrows.net_apply_remove( own.id );

        // ENTITY_TRANSFER adopt=1: becomes locally simulated.
        NetEntityRecord rec3{};
        rec3.id = ( static_cast<NetEntityId>( 8 ) << 32 ) | 3;
        rec3.kind = NetEntityKind::ARROW;
        rec3.x = 10.5;
        rec3.y = 25.0;
        rec3.z = 10.5;
        rec3.health = 9.0f;
        arrows.net_apply_transfer( rec3 );
        check_bool( "net transfer: spawned owned", arrows.debug_arrows( ).size( ) == 1 && !arrows.debug_arrows( )[ 0 ].net.mirror );

        // Adopted stuck arrow: the anchor cell derives from pos + entry
        // direction (vel carries it while stuck), so handover keeps the
        // arrow parked on the wall instead of releasing to air.
        NetEntityRecord rec4{};
        rec4.id = ( static_cast<NetEntityId>( 8 ) << 32 ) | 4;
        rec4.kind = NetEntityKind::ARROW;
        rec4.x = 12.5;
        rec4.y = 20.0;
        rec4.z = 10.5;
        rec4.vx = 0.4f;
        arrows.net_apply_spawn( rec4, /*mirror*/ true );
        NetEntityStateEntry es{};
        es.id = rec4.id;
        es.kind = static_cast<uint8_t>( NetEntityKind::ARROW );
        es.present = NET_SE_POS_ABS | NET_SE_VEL | NET_SE_FLAGS;
        es.x = 14.9;
        es.y = 20.0;
        es.z = 10.5;
        es.vx = 0.4f; // stuck arrows stream the entry direction as vel
        es.flags = NET_ARROW_FLAG_STUCK;
        arrows.net_apply_state( es );
        arrows.net_apply_transfer( rec4 );
        const auto by_id = [ &arrows ]( const NetEntityId id ) {
            for ( const ArrowEntities::Arrow &aa : arrows.debug_arrows( ) ) {
                if ( aa.net.id == id ) {
                    return aa;
                }
            }
            return ArrowEntities::Arrow{};
        };
        check_bool( "net adopt: owned after transfer", !by_id( rec4.id ).net.mirror );
        check_bool( "net adopt: anchor cell derived", by_id( rec4.id ).stuck_cell == glm::ivec3( 15, 20, 10 ) );
        for ( int i = 0; i < 10; i++ ) {
            gs.tick_number++;
            arrows.tick( gs, nullptr );
        }
        check_bool( "net adopt: stays parked on the wall", by_id( rec4.id ).stuck == 1 );
        arrows.net_apply_remove( rec4.id );

        // Ender-pearl mirrors carry their kind on the wire, never stick,
        // and never gain the thrower's local teleport right.
        NetEntityRecord pearlrec{};
        pearlrec.id = ( static_cast<NetEntityId>( 8 ) << 32 ) | 5;
        pearlrec.kind = NetEntityKind::ARROW;
        pearlrec.x = 10.5;
        pearlrec.y = 25.0;
        pearlrec.z = 10.5;
        pearlrec.vx = 0.3f;
        pearlrec.flags = NET_ARROW_FLAG_ENDER_PEARL | NET_ARROW_FLAG_STUCK;
        arrows.net_apply_spawn( pearlrec, /*mirror*/ true );
        check_bool( "net pearl: kind flag applied", by_id( pearlrec.id ).ender_pearl == 1 );
        check_bool( "net pearl: never stuck", by_id( pearlrec.id ).stuck == 0 );
        check_bool( "net pearl: no local teleport right", by_id( pearlrec.id ).teleport_player == 0 );
        arrows.net_apply_remove( pearlrec.id );

        // Disconnect: mirrors drop, owned arrows keep flying locally.
        arrows.net_apply_spawn( rec, /*mirror*/ true );
        check_bool( "net disconnect: mirror + owned live", arrows.count( ) == 2 );
        arrows.net_disconnect( );
        check_bool( "net disconnect: mirrors dropped, owned stay", arrows.count( ) == 1 && !arrows.debug_arrows( )[ 0 ].net.mirror );
    }

    // --- projectile heights: arrows/pearls use the VISUAL height of fences,
    // walls and closed gates (1 block), not the 1.5-tall actor boxes ----------
    {
        const BlockState fence = { OAK_FENCE, 0, 0, OAK_FENCE, 0 };
        const BlockState wallblk = { COBBLESTONE_WALL, 0, 0, COBBLESTONE_WALL, 0 };

        // A lone fence at (20,20,14): its visual top is y=21; the old 1.5
        // collision box reached y=21.5 and stopped flat shots.
        world.set_loaded_block( glm::ivec3( 20, 20, 14 ), fence );
        {
            ArrowEntities arrows;
            arrows.spawn( glm::dvec3( 17.5, 21.25, 14.5 ), glm::dvec3( 0.35, 0.0, 0.0 ), ArrowEntities::ARROW_DAMAGE, 1 );
            ArrowEntities::ArrowTickOutput out;
            for ( int i = 0; i < 30; i++ ) {
                gs.tick_number++;
                arrows.tick( gs, &out );
            }
            const ArrowEntities::Arrow a = arrows.debug_arrows( )[ 0 ];
            check_bool( "fence: flat shot at y+1.25 does not stick", a.stuck == 0 );
            check_bool( "fence: shot passed the fence cell", a.pos.x > 20.5 );
        }

        // Same flat shot across a cobblestone wall at (24,20,14).
        world.set_loaded_block( glm::ivec3( 24, 20, 14 ), wallblk );
        {
            ArrowEntities arrows;
            arrows.spawn( glm::dvec3( 21.5, 21.25, 14.5 ), glm::dvec3( 0.35, 0.0, 0.0 ), ArrowEntities::ARROW_DAMAGE, 1 );
            ArrowEntities::ArrowTickOutput out;
            for ( int i = 0; i < 30; i++ ) {
                gs.tick_number++;
                arrows.tick( gs, &out );
            }
            const ArrowEntities::Arrow a = arrows.debug_arrows( )[ 0 ];
            check_bool( "wall: flat shot at y+1.25 does not stick", a.stuck == 0 );
            check_bool( "wall: shot passed the wall cell", a.pos.x > 24.5 );
        }
        world.set_loaded_block( glm::ivec3( 24, 20, 14 ), BLOCK_STATE_AIR );

        // A shot straight down onto the same fence lands on the post top
        // (y+1), not on the phantom 1.5 extension (y+1.5).
        {
            ArrowEntities arrows;
            arrows.spawn( glm::dvec3( 20.5, 25.0, 14.5 ), glm::dvec3( 0.0, -0.3, 0.0 ), ArrowEntities::ARROW_DAMAGE, 1 );
            ArrowEntities::ArrowTickOutput out;
            for ( int i = 0; i < 50 && ( arrows.count( ) == 0 || !arrows.debug_arrows( )[ 0 ].stuck ); i++ ) {
                gs.tick_number++;
                arrows.tick( gs, &out );
            }
            check_bool( "fence: drop shot sticks", arrows.count( ) == 1 && arrows.debug_arrows( )[ 0 ].stuck == 1 );
            const ArrowEntities::Arrow a = arrows.debug_arrows( )[ 0 ];
            // Stuck seating: tip embeds ~0.1 into the face, so the center
            // rests at face_top + ARROW_LEN/2 - 0.1 (the old 1.5 box gave +0.75).
            check_near( "fence: lands at the post top, not +1.5", a.pos.y, 21.25, 0.1 );
            check_bool( "fence: anchored on the fence cell", a.stuck_cell == glm::ivec3( 20, 20, 14 ) );
        }

        // An ender pearl lobbed at fence height +1.25 flies past and reports
        // its landing beyond the fence, not on it.
        {
            ArrowEntities arrows;
            arrows.spawn_ender_pearl( glm::dvec3( 17.5, 21.25, 14.5 ), glm::dvec3( 0.3, 0.0, 0.0 ), 1 );
            ArrowEntities::ArrowTickOutput out;
            for ( int i = 0; i < 200 && out.pearl_lands.empty( ); i++ ) {
                gs.tick_number++;
                arrows.tick( gs, &out );
            }
            check_bool( "pearl: impact reported", out.pearl_lands.size( ) == 1 );
            if ( !out.pearl_lands.empty( ) ) {
                check_bool( "pearl: landed beyond the fence", out.pearl_lands[ 0 ].pos.x > 20.5 );
            }
        }
        world.set_loaded_block( glm::ivec3( 20, 20, 14 ), BLOCK_STATE_AIR );
    }

    // Tidy the wall used across the cases.
    for ( int y = 15; y <= 25; y++ ) {
        for ( int z = 5; z <= 15; z++ ) {
            world.set_loaded_block( glm::ivec3( 15, y, z ), BLOCK_STATE_AIR );
        }
    }
    return failures;
}
