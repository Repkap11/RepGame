// Mob simulation tests — split out of rep_tests.cpp.
#include "test_util.hpp"
#include "common/light_internal.hpp"

#include <filesystem>
#include <string>
#include "common/constants_sim.hpp"
#include "common/chunk_dimensions.hpp"
#include "common/constants_inventory.hpp"
#include "common/constants_player.hpp"
#include "common/weather.hpp"
// Passive-mob checks on the phase-1 rig plus phase-2 hitting/persistence:
// physics (drop settle, auto-jump, slab step-up), the mob raycast, damage /
// knockback / drops, the mobs-file record format, the face-rect unwrap and
// the generated pig geometry.
int test_mobs( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    RepGameState &gs = *new RepGameState( );
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;
    const glm::dvec3 player_pos( 1.5, 50.0, 1.5 ); // far away: no look-at/sounds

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
    // Stone floor at y=10 (top surface 11) over a generous area.
    for ( int x = 5; x <= 30; x++ ) {
        for ( int z = 5; z <= 15; z++ ) {
            world.set_loaded_block( glm::ivec3( x, 10, z ), stone );
        }
    }

    // --- 1: a pig dropped over stone settles standing at floor+1 -----------
    {
        MobManager mobs;
        check_bool( "spawn pig", mobs.spawn( MOB_PIG, glm::dvec3( 10.5, 14.0, 10.5 ), 0.0f, 1 ) );
        for ( int i = 0; i < 150 && !mobs.mobs[ 0 ].standing; i++ ) {
            mobs.tick( world, player_pos );
        }
        check_bool( "dropped pig: standing", mobs.mobs[ 0 ].standing == 1 );
        check_near( "dropped pig: settled at floor+1", mobs.mobs[ 0 ].pos.y, 11.0, 0.01 );
    }

    // --- 2: 1-high wall auto-jumps; 2-high wall stops ----------------------
    {
        MobManager mobs;
        mobs.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 90.0f, 1 );
        MobManager::Mob &mob = mobs.mobs[ 0 ];
        // Walk east toward a wall at x=14 (cells 14, z 9..11).
        for ( int z = 9; z <= 11; z++ ) {
            world.set_loaded_block( glm::ivec3( 14, 11, z ), stone );
        }
        mob.ai_state = 1;
        mob.ai_ticks = 100000;
        mob.target = glm::dvec3( 20.0, 11.0, 10.5 );
        for ( int i = 0; i < 1200 && mob.pos.x < 14.6; i++ ) {
            mobs.tick( world, player_pos );
        }
        check_bool( "1-high wall: auto-jumped past", mob.pos.x > 14.6 );

        // Second pig against a 2-high wall at x=14: the hop can't clear it.
        mobs.mobs.clear( );
        world.set_loaded_block( glm::ivec3( 14, 12, 9 ), stone );
        world.set_loaded_block( glm::ivec3( 14, 12, 10 ), stone );
        world.set_loaded_block( glm::ivec3( 14, 12, 11 ), stone );
        mobs.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 90.0f, 1 );
        MobManager::Mob &mob2 = mobs.mobs[ 0 ];
        mob2.ai_state = 1;
        mob2.ai_ticks = 100000;
        mob2.target = glm::dvec3( 20.0, 11.0, 10.5 );
        for ( int i = 0; i < 1200; i++ ) {
            mobs.tick( world, player_pos );
        }
        check_bool( "2-high wall: stopped", mob2.pos.x < 14.0 && mob2.pos.y < 12.0 );
        for ( int z = 9; z <= 11; z++ ) {
            world.set_loaded_block( glm::ivec3( 14, 11, z ), BLOCK_STATE_AIR );
            world.set_loaded_block( glm::ivec3( 14, 12, z ), BLOCK_STATE_AIR );
        }
    }

    // --- 2b: fences/closed gates read un-jumpable (collision top 1.5) ------
    {
        // The auto-jump must key off the wall's real collision top, not cell
        // occupancy: a one-cell fence collides 1.5 high, past the ~1.2 a hop
        // clears, so a mob pressing against it must never leave the ground.
        const BlockState fence = { FENCE, 0, 0, FENCE, 0 };
        const BlockState gate = { FENCE_GATE, 0, 0, FENCE_GATE, 0 }; // rot 0 = closed
        for ( int part = 0; part < 2; part++ ) {
            const BlockState wall = part == 0 ? fence : gate;
            const char *tag = part == 0 ? "fence" : "closed gate";
            for ( int z = 9; z <= 11; z++ ) {
                world.set_loaded_block( glm::ivec3( 14, 11, z ), wall );
            }
            MobManager mobs;
            mobs.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 90.0f, 1 );
            MobManager::Mob &mob = mobs.mobs[ 0 ];
            mob.ai_state = 1;
            mob.ai_ticks = 100000;
            mob.target = glm::dvec3( 20.0, 11.0, 10.5 );
            int airborne = 0;
            for ( int i = 0; i < 600; i++ ) {
                mobs.tick( world, player_pos );
                airborne += mob.standing ? 0 : 1;
            }
            char name[ 64 ];
            snprintf( name, sizeof( name ), "%s: no doomed hopping", tag );
            check_bool( name, airborne == 0 );
            snprintf( name, sizeof( name ), "%s: held behind", tag );
            check_bool( name, mob.pos.x < 14.0 && mob.pos.y < 12.0 );
            for ( int z = 9; z <= 11; z++ ) {
                world.set_loaded_block( glm::ivec3( 14, 11, z ), BLOCK_STATE_AIR );
            }
        }

        // The check is a height check, not a fence blacklist: from a half
        // slab the wall top is only ~1.0 above the feet, inside hop reach.
        const BlockState slab = { STONE_BRICK_SLAB, 0, 0, STONE_BRICK_SLAB, 0 };
        for ( int x = 8; x <= 13; x++ ) {
            for ( int z = 8; z <= 12; z++ ) {
                world.set_loaded_block( glm::ivec3( x, 11, z ), slab );
            }
        }
        for ( int z = 9; z <= 11; z++ ) {
            world.set_loaded_block( glm::ivec3( 14, 11, z ), fence );
        }
        MobManager mobs;
        mobs.spawn( MOB_PIG, glm::dvec3( 10.5, 11.5, 10.5 ), 90.0f, 1 );
        MobManager::Mob &mob = mobs.mobs[ 0 ];
        mob.ai_state = 1;
        mob.ai_ticks = 100000;
        mob.target = glm::dvec3( 20.0, 11.0, 10.5 );
        for ( int i = 0; i < 1200 && mob.pos.x < 14.6; i++ ) {
            mobs.tick( world, player_pos );
        }
        check_bool( "fence: slab boost hops it", mob.pos.x > 14.6 );
        for ( int x = 8; x <= 13; x++ ) {
            for ( int z = 8; z <= 12; z++ ) {
                world.set_loaded_block( glm::ivec3( x, 11, z ), BLOCK_STATE_AIR );
            }
        }
        for ( int z = 9; z <= 11; z++ ) {
            world.set_loaded_block( glm::ivec3( 14, 11, z ), BLOCK_STATE_AIR );
        }
    }

    // --- 2c: a baby grown against a wall/fence is pushed back, not through --
    {
        // Babies collide at half width: pressed flush against a wall, the
        // adult hitbox overlaps the block the instant age_ticks hits 0, and
        // check_move's face-crossing clamps can't see that overlap — the mob
        // would tunnel straight through. The grow-up unstick must push it
        // back to its own side.
        const BlockState fence = { FENCE, 0, 0, FENCE, 0 };
        for ( int part = 0; part < 2; part++ ) {
            const BlockState wall = part == 0 ? stone : fence;
            const char *tag = part == 0 ? "wall" : "fence";
            for ( int y = 11; y <= 12; y++ ) {
                for ( int z = 9; z <= 11; z++ ) {
                    world.set_loaded_block( glm::ivec3( 14, y, z ), wall );
                }
            }
            // Baby pig face flush on the wall: baby half-width is 0.225; the
            // fence's side face sits at 14.375 inside the cell.
            const double face = part == 0 ? 14.0 : 14.375;
            MobManager mobs;
            mobs.spawn( MOB_PIG, glm::dvec3( face - 0.225 - 1e-4, 11.0, 10.5 ), 0.0f, 1 );
            MobManager::Mob &mob = mobs.mobs[ 0 ];
            mob.ai_state = 0;
            mob.ai_ticks = 100000;
            mob.age_ticks = -1;
            mobs.tick( world, player_pos );
            char name[ 64 ];
            snprintf( name, sizeof( name ), "%s: grow-up pushed back to own side", tag );
            check_bool( name, mob.age_ticks == 0 && mob.pos.x + 0.45 <= face + 0.01 );
            // Keep walking into it: the mob must never reach the far side.
            mob.ai_state = 1;
            mob.ai_ticks = 100000;
            mob.target = glm::dvec3( 20.0, 11.0, 10.5 );
            for ( int i = 0; i < 600; i++ ) {
                mobs.tick( world, player_pos );
            }
            snprintf( name, sizeof( name ), "%s: grown mob never tunnels through", tag );
            check_bool( name, mob.pos.x < 14.0 );
            for ( int y = 11; y <= 12; y++ ) {
                for ( int z = 9; z <= 11; z++ ) {
                    world.set_loaded_block( glm::ivec3( 14, y, z ), BLOCK_STATE_AIR );
                }
            }
        }
    }

    // --- 2d: a wander leg commits to a constant-velocity heading ----------
    {
        // Dead reckoning only pays off if a walking leg never re-steers:
        // once leg_locked latches, vel.x/z must stay bit-identical for the
        // whole leg so receivers can extrapolate without corrections.
        MobManager mobs;
        mobs.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
        MobManager::Mob &mob = mobs.mobs[ 0 ];
        mob.ai_state = 1;
        mob.ai_ticks = 100000;
        mob.target = glm::dvec3( 20.0, 11.0, 14.5 ); // off-axis: turns first
        double last_vx = 0.0, last_vz = 0.0;
        int locked_ticks = 0, vel_changes = 0;
        for ( int i = 0; i < 600; i++ ) {
            mobs.tick( world, player_pos );
            if ( mob.leg_locked ) {
                locked_ticks++;
                if ( mob.vel.x != last_vx || mob.vel.z != last_vz ) {
                    vel_changes++;
                }
            }
            last_vx = mob.vel.x;
            last_vz = mob.vel.z;
        }
        check_bool( "wander leg: heading locks", locked_ticks > 100 );
        check_bool( "wander leg: locked vel stays constant", vel_changes <= 1 );
        check_bool( "wander leg: moved toward target", mob.pos.x > 12.0 && mob.pos.z > 11.0 );
    }

    // --- 2e: a pinned leg stands it out instead of grinding the wall ------
    {
        // Pushing on a wall for a whole leg both looks dumb and streams a
        // dead-reckon correction every batch (vel says move, pos says
        // stopped). Past ~0.5 s pinned the leg must go quiet: speed 0,
        // frozen vel, until the leg's own end.
        MobManager mobs;
        for ( int y = 11; y <= 13; y++ ) {
            for ( int z = 9; z <= 11; z++ ) {
                world.set_loaded_block( glm::ivec3( 14, y, z ), stone );
            }
        }
        mobs.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 90.0f, 1 );
        MobManager::Mob &mob = mobs.mobs[ 0 ];
        mob.ai_state = 1;
        mob.ai_ticks = 100000;
        mob.target = glm::dvec3( 20.0, 11.0, 10.5 );
        for ( int i = 0; i < 5 * UPS_RATE; i++ ) {
            mobs.tick( world, player_pos );
        }
        check_bool( "pinned leg: stand latched", mob.blocked_ticks > UPS_RATE / 2 );
        check_bool( "pinned leg: vel goes quiet", mob.vel.x == 0.0 && mob.vel.z == 0.0 );
        check_bool( "pinned leg: still held behind", mob.pos.x < 14.0 );
        for ( int y = 11; y <= 13; y++ ) {
            for ( int z = 9; z <= 11; z++ ) {
                world.set_loaded_block( glm::ivec3( 14, y, z ), BLOCK_STATE_AIR );
            }
        }
    }

    // --- 2f: wander picks stay in the reachable band (no uphill ratchet) --
    {
        // A 10-high solid hill filling the eastern half of the pick area:
        // picks into the slope used to read the hillside interior as
        // "ground" at feet+2 and were always accepted, while downhill picks
        // past the probe bottom were rejected — a random walk biased
        // uphill that strands mobs on summits. Now every pick must land on
        // a surface within one hop up or a 3-block drop of the feet.
        for ( int x = 18; x <= 30; x++ ) {
            for ( int z = 5; z <= 15; z++ ) {
                for ( int y = 11; y <= 20; y++ ) {
                    world.set_loaded_block( glm::ivec3( x, y, z ), stone );
                }
            }
        }
        MobManager mobs;
        mobs.spawn( MOB_PIG, glm::dvec3( 14.5, 11.0, 10.5 ), 0.0f, 1 );
        MobManager::Mob &mob = mobs.mobs[ 0 ];
        mob.ai_ticks = 1; // first tick picks
        int legs = 0, was_wandering = 0, band_ok = 1;
        for ( int i = 0; i < 60 * UPS_RATE; i++ ) {
            mobs.tick( world, player_pos );
            if ( mob.ai_state == 1 && !was_wandering ) {
                legs++;
                // Fresh pick: floor is 11, the band allows 8..12.
                if ( mob.target.y < 8.0 || mob.target.y > 12.0 ) {
                    band_ok = 0;
                }
            }
            was_wandering = mob.ai_state == 1;
        }
        check_bool( "wander pick: several legs ran", legs >= 3 );
        check_bool( "wander pick: targets stay in the reachable band", band_ok );
        check_bool( "wander pick: never climbed the hill", mob.pos.y < 12.0 );
        for ( int x = 18; x <= 30; x++ ) {
            for ( int z = 5; z <= 15; z++ ) {
                for ( int y = 11; y <= 20; y++ ) {
                    world.set_loaded_block( glm::ivec3( x, y, z ), BLOCK_STATE_AIR );
                }
            }
        }
    }

    // --- 2g: a 3-block mesa is descendable; the bee probes deep ground ---
    {
        // A 3-high mesa over the floor: the old probe bottom stopped one
        // short of the drop limit, so every off-mesa pick read "no ground"
        // and the pig was stranded on top forever. Now the floor below is
        // a valid pick and the pig walks off the edge.
        for ( int x = 13; x <= 15; x++ ) {
            for ( int z = 9; z <= 11; z++ ) {
                for ( int y = 11; y <= 13; y++ ) {
                    world.set_loaded_block( glm::ivec3( x, y, z ), stone );
                }
            }
        }
        MobManager mobs;
        mobs.spawn( MOB_PIG, glm::dvec3( 14.5, 14.0, 10.5 ), 0.0f, 1 );
        mobs.mobs[ 0 ].ai_ticks = 1;
        for ( int i = 0; i < 60 * UPS_RATE && mobs.mobs[ 0 ].pos.y > 12.0; i++ ) {
            mobs.tick( world, player_pos );
        }
        check_bool( "3-mesa: wandered down to the floor", mobs.mobs[ 0 ].pos.y < 12.0 );
        for ( int x = 13; x <= 15; x++ ) {
            for ( int z = 9; z <= 11; z++ ) {
                for ( int y = 11; y <= 13; y++ ) {
                    world.set_loaded_block( glm::ivec3( x, y, z ), BLOCK_STATE_AIR );
                }
            }
        }

        // A bee perched on a tall pillar: its flyer probe reads ground far
        // below its feet, so a lowland pick is legal and it glides down —
        // the shallow walker probe stranded it at altitude.
        for ( int x = 13; x <= 14; x++ ) {
            for ( int z = 9; z <= 10; z++ ) {
                for ( int y = 11; y <= 19; y++ ) {
                    world.set_loaded_block( glm::ivec3( x, y, z ), stone );
                }
            }
        }
        MobManager bees;
        bees.spawn( MOB_BEE, glm::dvec3( 14.0, 21.0, 10.0 ), 0.0f, 1 );
        bees.mobs[ 0 ].ai_ticks = 1;
        for ( int i = 0; i < 60 * UPS_RATE && bees.mobs[ 0 ].pos.y > 14.0; i++ ) {
            bees.tick( world, player_pos );
        }
        check_bool( "bee: picked lowland and glided down", bees.mobs[ 0 ].pos.y < 14.0 );
        for ( int x = 13; x <= 14; x++ ) {
            for ( int z = 9; z <= 10; z++ ) {
                for ( int y = 11; y <= 19; y++ ) {
                    world.set_loaded_block( glm::ivec3( x, y, z ), BLOCK_STATE_AIR );
                }
            }
        }
    }

    // --- 2h: crowd collision separates mobs/players without wall tunneling --
    {
        // Two overlapped idle pigs: positional crowd correction closes almost
        // all of the .9-wide hitbox separation without changing their height.
        {
            MobManager mobs;
            mobs.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
            mobs.spawn( MOB_PIG, glm::dvec3( 10.9, 11.0, 10.5 ), 0.0f, 1 );
            for ( int i = 0; i < 2; i++ ) {
                mobs.mobs[ i ].ai_state = 0;
                mobs.mobs[ i ].ai_ticks = 100000;
            }
            for ( int i = 0; i < 240; i++ ) {
                mobs.tick( world, player_pos );
            }
            const double dist = std::hypot( mobs.mobs[ 1 ].pos.x - mobs.mobs[ 0 ].pos.x, mobs.mobs[ 1 ].pos.z - mobs.mobs[ 0 ].pos.z );
            check_bool( "crowd: overlapped pigs separate", dist > 0.85 );
            check_near( "crowd: separated pigs stay on floor", mobs.mobs[ 0 ].pos.y, 11.0, 0.01 );
            check_near( "crowd: other pig stays on floor", mobs.mobs[ 1 ].pos.y, 11.0, 0.01 );
        }

        // The same correction is terrain-resolved: pressure toward a stone
        // wall clamps at the wall instead of tunneling the pig through it.
        {
            for ( int y = 11; y <= 13; y++ ) {
                for ( int z = 9; z <= 11; z++ ) {
                    world.set_loaded_block( glm::ivec3( 14, y, z ), stone );
                }
            }
            MobManager mobs;
            mobs.spawn( MOB_PIG, glm::dvec3( 13.0, 11.0, 10.5 ), 0.0f, 1 );
            mobs.spawn( MOB_PIG, glm::dvec3( 13.4, 11.0, 10.5 ), 0.0f, 1 );
            for ( int i = 0; i < 2; i++ ) {
                mobs.mobs[ i ].ai_state = 0;
                mobs.mobs[ i ].ai_ticks = 100000;
            }
            const double start_dist = mobs.mobs[ 1 ].pos.x - mobs.mobs[ 0 ].pos.x;
            for ( int i = 0; i < 120; i++ ) {
                mobs.tick( world, player_pos );
            }
            const glm::dvec3 &p = mobs.mobs[ 1 ].pos;
            const glm::dvec3 bmin( p.x - 0.45, p.y, p.z - 0.45 );
            const glm::dvec3 bmax( p.x + 0.45, p.y + 0.9, p.z + 0.45 );
            check_bool( "crowd: wall still separates pigs", mobs.mobs[ 1 ].pos.x - mobs.mobs[ 0 ].pos.x > start_dist );
            check_bool( "crowd: wall pressure does not embed pig", !Collision::box_collides( world, bmin, bmax ) );
            check_bool( "crowd: pig never tunnels through wall", p.x + 0.45 < 14.0 );
            for ( int y = 11; y <= 13; y++ ) {
                for ( int z = 9; z <= 11; z++ ) {
                    world.set_loaded_block( glm::ivec3( 14, y, z ), BLOCK_STATE_AIR );
                }
            }
        }

        // The local player is a symmetric crowd participant: the pig moves
        // west, the returned player displacement points east, and applying it
        // each tick opens the .75-wide pig/player separation.
        {
            MobManager mobs;
            mobs.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
            mobs.mobs[ 0 ].ai_state = 0;
            mobs.mobs[ 0 ].ai_ticks = 100000;
            glm::dvec3 player_eye( 10.7, 11.0 + PLAYER_EYE_HEIGHT, 10.5 );
            MobTickInput in = { false, DAY_LENGTH_TICKS / 4, PLAYER_EYE_HEIGHT };
            in.player_pushable = true;
            const double start_dist = std::fabs( player_eye.x - mobs.mobs[ 0 ].pos.x );
            glm::dvec3 first_push( 0.0 );
            for ( int i = 0; i < 120; i++ ) {
                MobTickOutput out;
                mobs.tick( world, player_eye, &in, &out );
                if ( i == 0 ) {
                    first_push = out.player_push;
                }
                player_eye += out.player_push;
            }
            const double end_dist = std::fabs( player_eye.x - mobs.mobs[ 0 ].pos.x );
            check_bool( "crowd: pig moves away from player", mobs.mobs[ 0 ].pos.x < 10.5 );
            check_bool( "crowd: player push points away from pig", first_push.x > 0.0 );
            check_bool( "crowd: player/pig separation opens", end_dist > 0.65 && end_dist > start_dist );
        }

        // Mirrors belong to another client: they constrain the owned mob but
        // are never repositioned by the local crowding pass.
        {
            MobManager mobs;
            mobs.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
            mobs.spawn( MOB_PIG, glm::dvec3( 10.8, 11.0, 10.5 ), 0.0f, 1 );
            for ( int i = 0; i < 2; i++ ) {
                mobs.mobs[ i ].ai_state = 0;
                mobs.mobs[ i ].ai_ticks = 100000;
            }
            mobs.mobs[ 1 ].net.mirror = true;
            const glm::dvec3 mirror_pos = mobs.mobs[ 1 ].pos;
            mobs.tick( world, player_pos );
            check_bool( "crowd: owned mob moves off mirror", mobs.mobs[ 0 ].pos.x < 10.5 );
            check_bool( "crowd: mirror is not locally mutated", mobs.mobs[ 1 ].pos == mirror_pos );
        }

        // Remote player avatars are external constraints like mirrors. A
        // no-clipping/dead sender clears crowd_collides and the avatar stops
        // constraining owned mobs at all.
        {
            MobManager mobs;
            mobs.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
            mobs.mobs[ 0 ].ai_state = 0;
            mobs.mobs[ 0 ].ai_ticks = 100000;
            const uint32_t uid = mobs.spawn_remote( MOB_PLAYER );
            mobs.set_remote_pose( uid, glm::dvec3( 10.8, 11.0 + PLAYER_EYE_HEIGHT, 10.5 ), 0.0f, 0.0f );
            mobs.tick( world, player_pos );
            check_bool( "crowd: owned mob moves off remote avatar", mobs.mobs[ 0 ].pos.x < 10.5 );
            check_near( "crowd: remote avatar is not locally mutated", mobs.mobs[ 1 ].pos.x, 10.8, 1e-9 );

            MobManager ghosts;
            ghosts.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
            ghosts.mobs[ 0 ].ai_state = 0;
            ghosts.mobs[ 0 ].ai_ticks = 100000;
            const uint32_t ghost_uid = ghosts.spawn_remote( MOB_PLAYER );
            ghosts.set_remote_pose( ghost_uid, glm::dvec3( 10.8, 11.0 + PLAYER_EYE_HEIGHT, 10.5 ), 0.0f, 0.0f );
            ghosts.set_remote_crowd_collides( ghost_uid, false );
            ghosts.tick( world, player_pos );
            check_bool( "crowd: non-colliding avatar is ignored", ghosts.mobs[ 0 ].pos.x == 10.5 );
        }

        // no_ai showcase mobs stay exactly fixed, but live mobs treat them as
        // immovable crowd constraints rather than overlapping them.
        {
            MobManager mobs;
            mobs.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
            mobs.spawn( MOB_PIG, glm::dvec3( 10.8, 11.0, 10.5 ), 0.0f, 1 );
            mobs.mobs[ 0 ].no_ai = 1;
            mobs.mobs[ 1 ].ai_state = 0;
            mobs.mobs[ 1 ].ai_ticks = 100000;
            const glm::dvec3 fixed_pos = mobs.mobs[ 0 ].pos;
            mobs.tick( world, player_pos );
            check_bool( "crowd: no_ai mob stays fixed", mobs.mobs[ 0 ].pos == fixed_pos );
            check_bool( "crowd: live mob moves off no_ai mob", mobs.mobs[ 1 ].pos.x > 10.8 );
        }
    }

    // --- 3: half slab step-up ----------------------------------------------
    {
        MobManager mobs;
        const BlockState slab = { STONE_BRICK_SLAB, 0, 0, STONE_BRICK_SLAB, 0 };
        for ( int x = 15; x <= 20; x++ ) {
            for ( int z = 8; z <= 12; z++ ) {
                world.set_loaded_block( glm::ivec3( x, 11, z ), slab );
            }
        }
        mobs.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 90.0f, 1 );
        MobManager::Mob &mob = mobs.mobs[ 0 ];
        mob.ai_state = 1;
        mob.ai_ticks = 100000;
        mob.target = glm::dvec3( 24.0, 11.5, 10.5 );
        for ( int i = 0; i < 1200 && mob.pos.x < 15.6; i++ ) {
            mobs.tick( world, player_pos );
        }
        check_bool( "0.5 slab: stepped up onto it", mob.pos.x > 15.6 );
        check_near( "0.5 slab: standing at 11.5", mob.pos.y, 11.5, 0.05 );
    }

    // --- 4: raycast hits nearer mob; block-nearer wins the click -----------
    {
        MobManager mobs;
        mobs.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
        // Pin the mob (no AI walk) so the AABB is exactly at spawn.
        mobs.mobs[ 0 ].ai_state = 0;
        mobs.mobs[ 0 ].ai_ticks = 100000;
        const glm::dvec3 origin( 8.5, 11.4, 10.5 );
        const glm::dvec3 dir( 1.0, 0.0, 0.0 );
        double dist = 0.0;
        const int hit = mobs.raycast( origin, dir, 6.0, &dist );
        // hitbox_w 0.9 -> front face at 10.5 - 0.45 = 10.05 -> dist 1.55
        check_bool( "raycast: hit mob", hit == 0 );
        check_near( "raycast: entry distance", dist, 10.05 - 8.5, 0.01 );
        // A block hit nearer than the mob takes the click: the stone cell
        // x=9 is entered at t=0.5, ahead of the mob's 1.55.
        world.set_loaded_block( glm::ivec3( 9, 11, 10 ), stone );
        check_bool( "nearer block beats the mob", mobs.resolve_target( origin, dir, 6.0, 0.5, &dist ) < 0 );
        world.set_loaded_block( glm::ivec3( 9, 11, 10 ), BLOCK_STATE_AIR );
        // Outside reach the ray misses entirely.
        check_bool( "raycast: miss beyond reach", mobs.raycast( origin, dir, 1.0, &dist ) < 0 );
        // A mob farther along the same ray loses to the near one.
        mobs.spawn( MOB_PIG, glm::dvec3( 14.5, 11.0, 10.5 ), 0.0f, 1 );
        check_bool( "raycast: nearer mob wins", mobs.raycast( origin, dir, 6.0, &dist ) == 0 );
    }

    // --- 4b: a mob under the crosshair suppresses the block selection ------
    {
        MobManager &mobs = gs.world.mobs;
        mobs.mobs.clear( );
        mobs.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
        mobs.mobs[ 0 ].ai_state = 0;
        mobs.mobs[ 0 ].ai_ticks = 100000;
        const glm::dvec3 origin( 8.5, 11.4, 10.5 );
        gs.block_selection.ray_origin = origin;
        gs.block_selection.ray_dir = glm::dvec3( 1.0, 0.0, 0.0 );

        // (a) Pig between the camera and a wall: mob wins, selection clears.
        // The wall's face is entered at 14 - 8.5 = 5.5, behind the pig's 1.55.
        world.set_loaded_block( glm::ivec3( 14, 11, 10 ), stone );
        gs.block_selection.selectionInBounds = 1;
        gs.block_selection.floatSelectionInBounds = 1;
        gs.block_selection.pos_destroy = glm::ivec3( 14, 11, 10 );
        gs.block_selection.block_hit_dist = 5.5;
        RepGame::resolve_target_mob( gs, origin );
        check_bool( "target mob: pig before wall wins", gs.block_selection.target_mob == 0 );
        check_bool( "target mob: selection cleared", gs.block_selection.selectionInBounds == 0 && gs.block_selection.floatSelectionInBounds == 0 );

        // (b) Pig behind a nearer block: the block keeps the selection.
        world.set_loaded_block( glm::ivec3( 9, 11, 10 ), stone );
        gs.block_selection.selectionInBounds = 1;
        gs.block_selection.pos_destroy = glm::ivec3( 9, 11, 10 );
        gs.block_selection.block_hit_dist = 0.5;
        RepGame::resolve_target_mob( gs, origin );
        check_bool( "target mob: nearer block wins", gs.block_selection.target_mob < 0 );
        check_bool( "target mob: selection kept", gs.block_selection.selectionInBounds == 1 );
        world.set_loaded_block( glm::ivec3( 9, 11, 10 ), BLOCK_STATE_AIR );
        world.set_loaded_block( glm::ivec3( 14, 11, 10 ), BLOCK_STATE_AIR );

        // (c) Pig standing on the selected block, looked down on from above:
        // the ray enters the pig's hitbox (~1.1) before the cell's top face
        // (2.0), so the slab test gives it to the pig.
        const glm::dvec3 above( 10.5, 13.0, 10.5 );
        gs.block_selection.ray_origin = above;
        gs.block_selection.ray_dir = glm::dvec3( 0.0, -1.0, 0.0 );
        gs.block_selection.selectionInBounds = 1;
        gs.block_selection.pos_destroy = glm::ivec3( 10, 10, 10 );
        gs.block_selection.block_hit_dist = 2.0;
        RepGame::resolve_target_mob( gs, above );
        check_bool( "target mob: pig on selected block wins", gs.block_selection.target_mob == 0 );
        check_bool( "target mob: ground selection cleared", gs.block_selection.selectionInBounds == 0 );

        // (d) No pig: the selection is unchanged.
        mobs.mobs.clear( );
        gs.block_selection.selectionInBounds = 1;
        gs.block_selection.pos_destroy = glm::ivec3( 10, 10, 10 );
        gs.block_selection.block_hit_dist = 2.0;
        RepGame::resolve_target_mob( gs, above );
        check_bool( "target mob: none without pig", gs.block_selection.target_mob < 0 );
        check_bool( "target mob: selection unchanged", gs.block_selection.selectionInBounds == 1 );
    }

    // --- 5: damage, knockback, death, drops --------------------------------
    {
        // Headless hotbar: init() does GL work via the renderer, so the test
        // fills the plain fields directly (friend access).
        gs.hotbar.width = HOTBAR_WIDTH;
        gs.hotbar.height = HOTBAR_HEIGHT;
        gs.hotbar.num_blocks_max = HOTBAR_WIDTH * HOTBAR_HEIGHT;
        gs.hotbar.slots = static_cast<InventorySlot *>( calloc( gs.hotbar.num_blocks_max, sizeof( InventorySlot ) ) );
        for ( int i = 0; i < gs.hotbar.num_blocks_max; i++ ) {
            gs.hotbar.slots[ i ].item_id = LAST_BLOCK_ID;
            gs.hotbar.slots[ i ].quantity = 0;
        }
        gs.hotbar.selected_slot = 0;
        // InventoryRenderer::init's GL work is skipped too; only the fields
        // singleItemRender touches are filled.
        InventoryRenderer &ir = gs.hotbar.inventory_renderer;
        ir.width = HOTBAR_WIDTH;
        ir.height = HOTBAR_HEIGHT;
        ir.num_blocks_max = HOTBAR_WIDTH * HOTBAR_HEIGHT;
        ir.screen_width = 800;
        ir.screen_height = 600;
        ir.inv_items_x = 0;
        ir.inv_items_y = 0;
        ir.inv_cell_stride = 1.0f;
        ir.inv_block_size = 1;
        ir.inv_block_offset = 0;
        ir.slots_entities = static_cast<entt::entity *>( calloc( ir.num_blocks_max * ICON_MAX_BOXES, sizeof( entt::entity ) ) );
        for ( int i = 0; i < ir.num_blocks_max * ICON_MAX_BOXES; i++ ) {
            ir.slots_entities[ i ] = entt::null;
        }
        MobManager mobs;
        mobs.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
        const glm::dvec3 attacker( 8.5, 11.5, 10.5 );
        check_bool( "hit 1: survives", !mobs.hurt( 0, 4.0f, attacker, attacker ) );
        check_bool( "hit: red flash set", mobs.mobs[ 0 ].hurt_ticks > 0 );
        check_bool( "hit: panic set", mobs.mobs[ 0 ].panic_ticks > 0 );
        check_bool( "hit: knockback away", mobs.mobs[ 0 ].kb.x > 0.0 );
        check_bool( "hit 2: survives", !mobs.hurt( 0, 4.0f, attacker, attacker ) );
        check_bool( "hit 3: kills (survival)", mobs.hurt( 0, 4.0f, attacker, attacker ) );
        check_bool( "death: tip-over started", mobs.mobs[ 0 ].death_ticks > 0 );
        // A corpse freezes where it stood — streamed vel must be zero or
        // dead-reckoning mirrors ride it between corrections.
        check_bool( "death: vel zeroed for the stream", glm::length( mobs.mobs[ 0 ].vel ) == 0.0 );
        check_bool( "death: kb zeroed", glm::length( mobs.mobs[ 0 ].kb ) == 0.0 );
        // Survival drop path: the killed pig's drops go to the player.
        const MobTypeDef &pig_def = mob_types[ MOB_PIG ];
        check_bool( "pig drops: PORKCHOP 1-3", pig_def.drops[ 0 ].item == PORKCHOP && pig_def.drops[ 0 ].min == 1 && pig_def.drops[ 0 ].max == 3 );
        RepGame::give_item_to_player( gs, pig_def.drops[ 0 ].item, pig_def.drops[ 0 ].min );
        check_bool( "drop: PORKCHOP in inventory", gs.hotbar.findSlotWithItem( PORKCHOP, false ) >= 0 );
        // Creative: one hit kills; the caller simply doesn't run the drop.
        MobManager mobs2;
        mobs2.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
        mobs2.mobs[ 0 ].vel = glm::dvec3( 0.01, 0.02, 0.01 ); // mid-stride vel
        check_bool( "creative hit: kills in 1", mobs2.hurt( 0, 1000.0f, attacker, attacker ) );
        check_bool( "creative kill: stale walk vel zeroed", glm::length( mobs2.mobs[ 0 ].vel ) == 0.0 );
    }

    // --- 6: mobs file round trip, net_id + removed, empty removes file -----
    {
        // Point the map root at a throwaway dir under /tmp (getRepGamePath
        // reads $HOME): no writes land in a real world.
        std::filesystem::remove_all( "/tmp/repgame/test_mobs_home" );
        ScopedTempHome temp_home( "/tmp/repgame/test_mobs_home" );
        MapStorage storage;
        storage.init( "TestMobs" );
        const glm::ivec3 chunk_pos( 0, 0, 0 );
        std::vector<MobFileRecord> in;
        MobFileRecord r = { 0, 0, 0.0, 0.0, 0.0, 0.0f, 0.0f, 0u, 0u, 0 };
        r.type = MOB_PIG;
        r.variant = 1;
        r.x = 10.5;
        r.y = 11.0;
        r.z = 10.25;
        r.yaw = 45.0f;
        r.health = 7.5f;
        r.net_id = net_natural_mob_id( chunk_pos, 3 );
        in.push_back( r );
        storage.persist_mobs( chunk_pos, in, { 3, 7 } );
        std::vector<MobFileRecord> out;
        std::vector<uint8_t> removed;
        check_bool( "mob file: present", storage.load_mobs( chunk_pos, out, &removed ) == 1 );
        check_bool( "mob file: one record", out.size( ) == 1 );
        if ( out.size( ) == 1 ) {
            const MobFileRecord &o = out[ 0 ];
            check_bool( "mob file: fields + net_id round trip",
                        o.type == MOB_PIG && o.variant == 1 && o.x == 10.5 && o.y == 11.0 && o.z == 10.25 && o.yaw == 45.0f &&
                            o.health == 7.5f && o.net_id == r.net_id );
        }
        check_bool( "mob file: removed round trip", removed.size( ) == 2 && removed[ 0 ] == 3 && removed[ 1 ] == 7 );
        // Empty records + empty removed deletes the file (no populated
        // marker semantics anymore).
        storage.persist_mobs( chunk_pos, { }, { } );
        out.clear( );
        check_bool( "mob file: empty+empty removes", storage.load_mobs( chunk_pos, out ) == 0 );
        // A pre-net_id record (record_size without net_id, no removed
        // section) still loads with net_id == 0.
        {
            const uint32_t old_size = static_cast<uint32_t>( offsetof( MobFileRecord, net_id ) );
            test_write_blob( storage, MAP_FILE_MOBS, glm::ivec3( 0, 0, 3 ), [ & ]( std::vector<unsigned char> &blob ) {
                const uint32_t one = 1;
                blob_put( blob, old_size );
                blob_put( blob, one );
                blob_put( blob, &r, old_size );
            } );
            out.clear( );
            removed.clear( );
            check_bool( "mob file: old record loads", storage.load_mobs( glm::ivec3( 0, 0, 3 ), out, &removed ) == 1 && out.size( ) == 1 );
            check_bool( "mob file: old record has net_id 0", out.size( ) == 1 && out[ 0 ].net_id == 0 && removed.empty( ) );
        }
        // Unknown mob types are skipped on load.
        MobFileRecord bad = r;
        bad.type = MOB_TYPE_COUNT + 3;
        storage.persist_mobs( glm::ivec3( 0, 0, 2 ), std::vector<MobFileRecord>( 1, bad ) );
        out.clear( );
        check_bool( "mob file: unknown type skipped", storage.load_mobs( glm::ivec3( 0, 0, 2 ), out ) == 1 && out.empty( ) );
    }

    // --- 6a: natural mob ids pack/unpack -----------------------------------
    {
        const glm::ivec3 homes[] = { glm::ivec3( 0, 0, 0 ), glm::ivec3( -12, 1, 40 ), glm::ivec3( 1048575, -128, -1048576 ), glm::ivec3( -7, 3, -9 ) };
        bool ok = true;
        for ( const glm::ivec3 &h : homes ) {
            for ( const int idx : { 0, 1, 17, 63 } ) {
                const NetEntityId id = net_natural_mob_id( h, idx );
                ok &= net_is_natural_mob_id( id ) && net_natural_mob_home( id ) == h && net_natural_mob_index( id ) == idx;
            }
        }
        check_bool( "natural id: pack/unpack round trip", ok );
        check_bool( "natural id: client session id is not natural", !net_is_natural_mob_id( ( static_cast<NetEntityId>( 7 ) << 32 ) | 5 ) );
        check_bool( "natural id: session-0 id is not natural", !net_is_natural_mob_id( 42 ) );
    }

    // --- 6b: pristine naturals leave no file; hurt -> record + tombstone ---
    {
        std::filesystem::remove_all( "/tmp/repgame/test_mobs_home" );
        ScopedTempHome temp_home( "/tmp/repgame/test_mobs_home" );
        MapStorage storage;
        storage.init( "TestMobs" );
        // A chunk outside every section's reach (x 310..371).
        const glm::ivec3 home( 5, 0, 0 );
        MobManager mobs;
        mobs.init_storage( &storage );
        mobs.owned_chunks.push_back( { home, 0, {} } );
        mobs.spawn( MOB_PIG, glm::dvec3( 320.5, 11.0, 10.5 ), 0.0f, 1 );
        mobs.mobs[ 0 ].natural_id = net_natural_mob_id( home, 0 );
        mobs.mobs[ 0 ].net_natural = true;
        mobs.spawn( MOB_COW, glm::dvec3( 322.5, 11.0, 10.5 ), 0.0f, 1 );
        mobs.mobs[ 1 ].natural_id = net_natural_mob_id( home, 1 );
        mobs.mobs[ 1 ].net_natural = true;
        mobs.persist_all( );
        std::vector<MobFileRecord> out;
        std::vector<uint8_t> removed;
        check_bool( "pristine naturals: no file written", storage.load_mobs( home, out, &removed ) == 0 );
        // A player hit makes the mob touched: its record persists (net_id +
        // provenance flags) and its roll index is tombstoned.
        mobs.hurt( 0, 1.0f, glm::dvec3( 318.5, 11.5, 10.5 ), glm::dvec3( 318.5, 11.5, 10.5 ) );
        mobs.persist_all( );
        check_bool( "touched natural: file written", storage.load_mobs( home, out, &removed ) == 1 && out.size( ) == 1 );
        if ( out.size( ) == 1 ) {
            check_bool( "touched natural: net_id + flags persist",
                        out[ 0 ].net_id == net_natural_mob_id( home, 0 ) &&
                            ( out[ 0 ].flags & NET_MOB_FLAG_NATURAL ) != 0 && ( out[ 0 ].flags & NET_MOB_FLAG_TOUCHED ) != 0 );
        }
        check_bool( "touched natural: index tombstoned", removed.size( ) == 1 && removed[ 0 ] == 0 );
    }

    // --- 6c: roll -> tombstone -> reload skips the index --------------------
    {
        // Find a chunk pos whose deterministic roll emits a herd: a fresh
        // chunk full of grass floor rolls the same way every time.
        Chunk roll_chunk;
        glm::ivec3 found_pos( -1 );
        const int floor_y = 10;
        for ( int x = 0; x < 64 && found_pos.x < 0; x++ ) {
            roll_chunk.chunk_pos = glm::ivec3( x, 0, 0 );
            roll_chunk.cells = chunk_alloc_cells( );
            for ( int cx = 0; cx < CHUNK_SIZE_X; cx++ ) {
                for ( int cz = 0; cz < CHUNK_SIZE_Z; cz++ ) {
                    roll_chunk.cells[ Chunk::get_index_from_coords( glm::ivec3( cx, floor_y, cz ) ) ] = block_cell_pack( GRASS, 0, 0, 0 );
                }
            }
            roll_chunk.sidecars.mobs.clear( );
            if ( roll_chunk.spawn_mobs( ) && roll_chunk.sidecars.mobs.size( ) >= 2 ) {
                found_pos = glm::ivec3( x, 0, 0 );
            } else {
                chunk_free_cells( roll_chunk.cells );
                roll_chunk.cells = nullptr;
            }
        }
        check_bool( "natural roll: found a chunk with a herd", found_pos.x >= 0 );
        if ( found_pos.x >= 0 ) {
            const std::vector<MobFileRecord> rolled = roll_chunk.sidecars.mobs;
            const size_t n = rolled.size( );
            const int dead_idx = net_natural_mob_index( rolled[ 0 ].net_id );
            check_bool( "roll: records carry natural ids",
                        net_is_natural_mob_id( rolled[ 0 ].net_id ) && net_natural_mob_home( rolled[ 0 ].net_id ) == found_pos &&
                            ( rolled[ 0 ].flags & NET_MOB_FLAG_NATURAL ) != 0 );
            std::filesystem::remove_all( "/tmp/repgame/test_mobs_home" );
            ScopedTempHome temp_home( "/tmp/repgame/test_mobs_home" );
            MapStorage storage;
            storage.init( "TestMobs" );
            // Record 0 is the (touched) survivor; its index is tombstoned.
            MobFileRecord survivor = rolled[ 0 ];
            survivor.flags |= NET_MOB_FLAG_TOUCHED;
            storage.persist_mobs( found_pos, std::vector<MobFileRecord>( 1, survivor ), { static_cast<uint8_t>( dead_idx ) } );
            // Reload like the worker: records first, then re-roll skipping
            // tombstoned indices and ids already among the records.
            std::vector<MobFileRecord> file_recs;
            std::vector<uint8_t> file_removed;
            check_bool( "reload: file present", storage.load_mobs( found_pos, file_recs, &file_removed ) == 1 );
            std::set<uint8_t> skip( file_removed.begin( ), file_removed.end( ) );
            for ( const MobFileRecord &rec : file_recs ) {
                if ( net_is_natural_mob_id( rec.net_id ) && net_natural_mob_home( rec.net_id ) == found_pos ) {
                    skip.insert( static_cast<uint8_t>( net_natural_mob_index( rec.net_id ) ) );
                }
            }
            roll_chunk.sidecars.mobs.clear( );
            roll_chunk.spawn_mobs( &skip );
            int dup = 0;
            for ( const MobFileRecord &rec : roll_chunk.sidecars.mobs ) {
                if ( net_natural_mob_index( rec.net_id ) == dead_idx ) {
                    dup++;
                }
            }
            check_bool( "reload: roll skips tombstoned index", roll_chunk.sidecars.mobs.size( ) + 1 == n && dup == 0 );
            check_bool( "reload: restored + rolled == original count", file_recs.size( ) + roll_chunk.sidecars.mobs.size( ) == n );
            chunk_free_cells( roll_chunk.cells );
            roll_chunk.cells = nullptr;
        }
    }

    // --- 6d: pen rule: a natural mob in a player-edited chunk is touched ----
    {
        Chunk *c0 = world.chunkLoader.get_chunk( glm::ivec3( 0, 0, 0 ) );
        c0->sidecars.player_edited = 1;
        MobManager mobs;
        mobs.owned_chunks.push_back( { glm::ivec3( 0, 0, 0 ), 0, {} } );
        mobs.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
        mobs.mobs[ 0 ].natural_id = net_natural_mob_id( glm::ivec3( 0, 0, 0 ), 2 );
        mobs.mobs[ 0 ].net_natural = true;
        mobs.mobs[ 0 ].ai_state = 0;
        mobs.mobs[ 0 ].ai_ticks = 100000;
        mobs.tick( world, player_pos );
        check_bool( "pen: edited chunk touches the natural", mobs.mobs[ 0 ].touched );
        check_bool( "pen: index tombstoned in owned chunk", mobs.owned_chunks[ 0 ].removed.count( 2 ) == 1 );

        c0->sidecars.player_edited = 0;
        MobManager mobs2;
        mobs2.owned_chunks.push_back( { glm::ivec3( 0, 0, 0 ), 0, {} } );
        mobs2.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
        mobs2.mobs[ 0 ].natural_id = net_natural_mob_id( glm::ivec3( 0, 0, 0 ), 2 );
        mobs2.mobs[ 0 ].ai_state = 0;
        mobs2.mobs[ 0 ].ai_ticks = 100000;
        mobs2.tick( world, player_pos );
        check_bool( "pen: unedited chunk leaves it pristine", !mobs2.mobs[ 0 ].touched );
        c0->sidecars.player_edited = 1;
    }

    // --- 7: face-rect unwrap for the pig head and body ---------------------
    {
        auto rect_ok = [ & ]( const char *name, unsigned int face, float u, float v, float w, float h, float d, bool mirror, const glm::vec4 &want ) {
            const glm::vec4 got = mob_face_rect( face, u, v, w, h, d, mirror );
            check_bool( name, got == want );
        };
        // Pig head cube: uv (0,0), size (8,8,8).
        rect_ok( "head FACE_BACK (front) rect", FACE_BACK, 0, 0, 8, 8, 8, false, glm::vec4( 8, 8, 8, 8 ) );
        rect_ok( "head FACE_TOP rect", FACE_TOP, 0, 0, 8, 8, 8, false, glm::vec4( 8, 0, 8, 8 ) );
        rect_ok( "head FACE_FRONT (back) rect", FACE_FRONT, 0, 0, 8, 8, 8, false, glm::vec4( 24, 8, 8, 8 ) );
        rect_ok( "head FACE_RIGHT rect", FACE_RIGHT, 0, 0, 8, 8, 8, false, glm::vec4( 0, 8, 8, 8 ) );
        rect_ok( "head FACE_RIGHT mirrored", FACE_RIGHT, 0, 0, 8, 8, 8, true, glm::vec4( 16, 8, 8, 8 ) );
        rect_ok( "head FACE_LEFT mirrored", FACE_LEFT, 0, 0, 8, 8, 8, true, glm::vec4( 0, 8, 8, 8 ) );
        // Pig body cube: uv (28,8), size (10,16,8) — legs mirror the same rect.
        rect_ok( "body FACE_BACK (front) rect", FACE_BACK, 28, 8, 10, 16, 8, false, glm::vec4( 36, 16, 10, 16 ) );
        rect_ok( "body FACE_TOP rect", FACE_TOP, 28, 8, 10, 16, 8, false, glm::vec4( 36, 8, 10, 8 ) );
        rect_ok( "body FACE_LEFT rect", FACE_LEFT, 28, 8, 10, 16, 8, false, glm::vec4( 46, 16, 8, 16 ) );
    }

    // --- 8: generated pig model shape --------------------------------------
    {
        const MobModelDef &model = mob_models[ MOB_MODEL_PIG ];
        check_bool( "pig: 6 bones", model.bone_count == 6 );
        check_bool( "pig: 7 cubes", model.cube_count == 7 );
        // The snout is the second cube on the head bone (4x3x1 at uv 16,16).
        const MobBoneDef *head = nullptr;
        for ( int i = 0; i < model.bone_count; i++ ) {
            if ( strcmp( model.bones[ i ].name, "head" ) == 0 ) {
                head = &model.bones[ i ];
            }
        }
        check_bool( "pig: head bone found", head != nullptr );
        if ( head != nullptr ) {
            check_bool( "pig: snout on head", head->cube_count == 2 &&
                                                model.cubes[ head->cube_start + 1 ].size[ 0 ] == 4.0f &&
                                                model.cubes[ head->cube_start + 1 ].size[ 1 ] == 3.0f &&
                                                model.cubes[ head->cube_start + 1 ].size[ 2 ] == 1.0f );
        }
    }

    // --- 9: generated player model shape -----------------------------------
    {
        const MobModelDef &model = mob_models[ MOB_MODEL_PLAYER ];
        check_bool( "player: 12 cubes", model.cube_count == 12 );
        bool ordered = true;
        bool found[ 6 ] = { false };
        const char *want[ 6 ] = { "head", "body", "leftArm", "rightArm", "leftLeg", "rightLeg" };
        int overlays = 0;
        for ( int i = 0; i < model.bone_count; i++ ) {
            const MobBoneDef &b = model.bones[ i ];
            if ( b.parent >= i ) {
                ordered = false;
            }
            for ( int w = 0; w < 6; w++ ) {
                found[ w ] = found[ w ] || strcmp( b.name, want[ w ] ) == 0;
            }
            if ( strstr( b.name, "Sleeve" ) != nullptr || strstr( b.name, "Pants" ) != nullptr || strcmp( b.name, "hat" ) == 0 || strcmp( b.name, "jacket" ) == 0 ) {
                overlays++;
            }
        }
        bool all_found = true;
        for ( int w = 0; w < 6; w++ ) {
            all_found = all_found && found[ w ];
        }
        check_bool( "player: parents precede children", ordered );
        check_bool( "player: head/body/arms/legs present", all_found );
        check_bool( "player: 6 overlay bones", overlays == 6 );
    }

    // --- 10: camera-rotation -> (yaw, pitch) round trip ---------------------
    {
        const float Hs[ 6 ] = { 0.0f, 45.0f, 90.0f, 180.0f, 270.0f, 359.0f };
        const float Vs[ 4 ] = { -60.0f, 0.0f, 30.0f, 89.0f };
        bool ok = true;
        for ( float H : Hs ) {
            for ( float V : Vs ) {
                // RepGame::build_camera_view's rotation (replicated: it's a
                // private const member).
                glm::mat4 rot = glm::rotate( glm::mat4( 1.0f ), glm::radians( -H + 180.0f ), glm::vec3( 0.0f, 1.0f, 0.0f ) );
                rot = glm::rotate( rot, glm::radians( V ), glm::vec3( 1.0f, 0.0f, 0.0f ) );
                float yaw = -1.0f, pitch = -999.0f;
                mob_look_from_camera_rotation( rot, &yaw, &pitch );
                float dyaw = fabsf( yaw - H );
                if ( dyaw > 180.0f ) {
                    dyaw = 360.0f - dyaw;
                }
                if ( dyaw > 1e-3f || fabsf( pitch - V ) > 1e-3f ) {
                    pr_test( "    rot round-trip H=%g V=%g -> yaw=%g pitch=%g", H, V, yaw, pitch );
                    ok = false;
                }
            }
        }
        check_bool( "camera rotation: yaw/pitch round trip", ok );
    }

    // --- 10b: head-look forward direction ------------------------------------
    // Replicates update_render's math: the head's world rotation is
    // RY(-body_yaw) * RX(anim.x) * RY(anim.y) (bone_local_matrix multiplies
    // Rx*Ry*Rz, so anim.y hits the model -Z first, then anim.x), and the
    // model's face is -Z.
    {
        const auto head_forward = []( float body_yaw, float head_yaw, float head_pitch ) {
            const glm::vec3 anim = mob_head_anim( head_yaw, head_pitch );
            glm::mat4 m = glm::rotate( glm::mat4( 1.0f ), glm::radians( -body_yaw ), glm::vec3( 0.0f, 1.0f, 0.0f ) );
            m = glm::rotate( m, glm::radians( anim.x ), glm::vec3( 1.0f, 0.0f, 0.0f ) );
            m = glm::rotate( m, glm::radians( anim.y ), glm::vec3( 0.0f, 1.0f, 0.0f ) );
            return glm::vec3( m * glm::vec4( 0.0f, 0.0f, -1.0f, 0.0f ) );
        };
        const glm::vec3 up = head_forward( 0.0f, 0.0f, 30.0f );
        check_bool( "head look: +pitch looks up", up.y > 0.4f );
        const glm::vec3 turned = head_forward( 0.0f, 40.0f, 0.0f );
        // +yaw forward is (sin yaw, 0, -cos yaw): +40 turns toward +X.
        check_bool( "head look: +yaw turns toward +yaw", turned.x > 0.6f );
        const glm::vec3 body_turned = head_forward( 90.0f, -40.0f, 0.0f );
        check_near( "head look: net yaw tracks body", body_turned.z, -cosf( glm::radians( 50.0f ) ), 1e-3f );
    }

    // --- 11: remote (network-driven) mobs -----------------------------------
    {
        MobManager mobs;
        const uint32_t uid = mobs.spawn_remote( MOB_PLAYER );
        check_bool( "remote: spawn_remote gives uid", uid != 0 && mobs.mobs.size( ) == 1 );
        // First pose is a teleport-sized jump -> snaps to eye - eye_h.
        mobs.set_remote_pose( uid, glm::dvec3( 10.5, 11.0 + PLAYER_EYE_HEIGHT, 10.5 ), 0.0f, 0.0f );
        for ( int i = 0; i < 30; i++ ) {
            mobs.tick( world, player_pos );
        }
        check_near( "remote: feet converge to eye - 1.62", mobs.mobs[ 0 ].pos.y, 11.0, 1e-3 );

        // Walking 0.2 blocks/tick: leg_amp rises, walk_dist accumulates, and
        // stopping decays the swing back to ~0.
        for ( int i = 0; i < 40; i++ ) {
            const double tx = mobs.mobs[ 0 ].target.x + 0.2;
            mobs.set_remote_pose( uid, glm::dvec3( tx, mobs.mobs[ 0 ].target.y + PLAYER_EYE_HEIGHT, 10.5 ), 90.0f, 0.0f );
            mobs.tick( world, player_pos );
        }
        check_bool( "remote: walk amp rises", mobs.mobs[ 0 ].leg_amp > 0.5f );
        check_bool( "remote: walk dist accumulates", mobs.mobs[ 0 ].walk_dist > 0.0f );
        for ( int i = 0; i < 60; i++ ) {
            mobs.tick( world, player_pos );
        }
        check_bool( "remote: amp decays when stopped", mobs.mobs[ 0 ].leg_amp < 0.05f );

        // NET_PLAYER_FLAG_FLYING: flying at the same speed neither advances
        // the gait nor raises the swing amplitude; landing resumes it at
        // REMOTE_PLAYER_GAIT_RATE of the distance covered.
        mobs.set_remote_flying( uid, true );
        const float fly_walk_start = mobs.mobs[ 0 ].walk_dist;
        for ( int i = 0; i < 40; i++ ) {
            const double tx = mobs.mobs[ 0 ].target.x + 0.2;
            mobs.set_remote_pose( uid, glm::dvec3( tx, mobs.mobs[ 0 ].target.y + PLAYER_EYE_HEIGHT, 10.5 ), 90.0f, 0.0f );
            mobs.tick( world, player_pos );
        }
        check_bool( "remote: flying freezes walk dist", mobs.mobs[ 0 ].walk_dist == fly_walk_start );
        check_bool( "remote: flying keeps amp at rest", mobs.mobs[ 0 ].leg_amp < 0.05f );
        mobs.set_remote_flying( uid, false );
        for ( int i = 0; i < 60; i++ ) {
            mobs.tick( world, player_pos );
        }
        {
            const float walk_start = mobs.mobs[ 0 ].walk_dist;
            const double x_start = mobs.mobs[ 0 ].pos.x;
            for ( int i = 0; i < 40; i++ ) {
                const double tx = mobs.mobs[ 0 ].target.x + 0.2;
                mobs.set_remote_pose( uid, glm::dvec3( tx, mobs.mobs[ 0 ].target.y + PLAYER_EYE_HEIGHT, 10.5 ), 90.0f, 0.0f );
                mobs.tick( world, player_pos );
            }
            const double covered = mobs.mobs[ 0 ].pos.x - x_start;
            check_near( "remote: gait advances at half the distance", mobs.mobs[ 0 ].walk_dist - walk_start, covered * 0.5, 1e-3 );
        }
        for ( int i = 0; i < 60; i++ ) {
            mobs.tick( world, player_pos );
        }

        // Stationary body, look 120° off: the body drags so the head stays
        // within 50°.
        mobs.set_remote_pose( uid, glm::dvec3( mobs.mobs[ 0 ].pos.x, mobs.mobs[ 0 ].pos.y + PLAYER_EYE_HEIGHT, mobs.mobs[ 0 ].pos.z ), mobs.mobs[ 0 ].yaw + 120.0f, 0.0f );
        mobs.tick( world, player_pos );
        check_bool( "remote: head yaw clamped to 50", fabsf( mobs.mobs[ 0 ].head_yaw ) <= 50.01f );

        // Remote mobs are invisible to the crosshair raycast...
        const glm::dvec3 origin( mobs.mobs[ 0 ].pos.x - 3.0, mobs.mobs[ 0 ].pos.y + 0.9, mobs.mobs[ 0 ].pos.z );
        double dist = 0.0;
        check_bool( "remote: raycast misses", mobs.raycast( origin, glm::dvec3( 1.0, 0.0, 0.0 ), 6.0, &dist ) < 0 );

        // ...and remote_head_pos gives the nametag anchor: eased feet +
        // hitbox top, false for a uid that isn't a live remote mob.
        {
            glm::dvec3 head;
            float sneak_out = -1.0f;
            check_bool( "remote: head anchor found", mobs.remote_head_pos( uid, 1.0f, head, sneak_out ) );
            check_near( "remote: anchor at hitbox top", head.y, mobs.mobs[ 0 ].pos.y + mob_types[ MOB_PLAYER ].hitbox_h, 1e-6 );
            check_near( "remote: anchor above feet xz", head.x, mobs.mobs[ 0 ].pos.x, 1e-6 );
            check_bool( "remote: unknown uid misses", !mobs.remote_head_pos( 9999, 1.0f, head, sneak_out ) );
        }

        // ...never persisted...
        {
            ScopedTempHome temp_home( "/tmp/repgame/test_mobs_home" );
            MapStorage storage;
            storage.init( "TestMobs" );
            mobs.init_storage( &storage );
            mobs.owned_chunks.push_back( { glm::ivec3( 0, 0, 0 ), 0, {} } );
            mobs.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
            mobs.persist_all( );
            std::vector<MobFileRecord> out;
            check_bool( "remote: no mobs record",
                        storage.load_mobs( glm::ivec3( 0, 0, 0 ), out ) == 1 && out.size( ) == 1 && out[ 0 ].type == MOB_PIG );
        }

        // ...and spawn_remote works with REPGAME_MOBS=0 semantics.
        MobManager off;
        off.enabled = false;
        check_bool( "remote: spawn works when disabled", off.spawn_remote( MOB_PLAYER ) != 0 );
    }

    // --- 11b: remote sneak (eye_height) --------------------------------------
    {
        // Wire round-trip: eye_height survives the player payload.
        NetPlayerPayload out;
        memset( &out, 0, sizeof( out ) );
        out.x = 1.0f;
        out.eye_height = PLAYER_SNEAK_EYE_HEIGHT;
        PacketWriter w;
        net_serialize_player( w, out );
        std::vector<uint8_t> buf = w.take_buf( );
        PacketReader r( buf.data( ), buf.size( ) );
        NetPlayerPayload in;
        memset( &in, 0, sizeof( in ) );
        check_bool( "remote: payload round trips", net_deserialize_player( r, in ) );
        check_near( "remote: payload carries eye_height", in.eye_height, PLAYER_SNEAK_EYE_HEIGHT, 1e-6f );

        // Sneaking eye height: feet land on the ground, not 0.35 under it.
        MobManager mobs;
        const uint32_t uid = mobs.spawn_remote( MOB_PLAYER );
        const double ground = 11.0;
        mobs.set_remote_pose( uid, glm::dvec3( 10.5, ground + PLAYER_SNEAK_EYE_HEIGHT, 10.5 ), 0.0f, 0.0f, PLAYER_SNEAK_EYE_HEIGHT );
        for ( int i = 0; i < 30; i++ ) {
            mobs.tick( world, player_pos );
        }
        check_near( "remote sneak: feet on ground", mobs.mobs[ 0 ].pos.y, ground, 1e-3 );
        check_bool( "remote sneak: sneak converges to 1", mobs.mobs[ 0 ].sneak > 0.95f );
        {
            glm::dvec3 head;
            float sneak_out = -1.0f;
            check_bool( "remote sneak: head anchor reports sneak", mobs.remote_head_pos( uid, 1.0f, head, sneak_out ) && sneak_out > 0.95f );
        }

        // Sneaking must not tilt the head: the sneak pose is a model-space
        // pre-multiply (head/arms don't inherit body's lean), so the head
        // bone's rotation is identical standing vs crouched — only its
        // model-space y drops by the 2.5px sneak offset.
        {
            MobManager::Mob stand_mob = mobs.mobs[ 0 ];
            stand_mob.head_yaw = 40.0f;
            stand_mob.head_pitch = 30.0f;
            MobManager::Mob sneak_mob = stand_mob;
            stand_mob.sneak = stand_mob.prev_sneak = 0.0f;
            sneak_mob.sneak = sneak_mob.prev_sneak = 1.0f;
            const MobTypeDef &pdef = mob_types[ MOB_PLAYER ];
            const MobModelDef &pmodel = mob_models[ pdef.model ];
            int head_i = -1;
            for ( int i = 0; i < pmodel.bone_count; i++ ) {
                if ( strcmp( pmodel.bones[ i ].name, pdef.bone_head ) == 0 ) {
                    head_i = i;
                }
            }
            check_bool( "remote sneak: head bone found", head_i >= 0 );
            if ( head_i >= 0 ) {
                glm::mat4 w0[ 32 ], w1[ 32 ];
                MobManager::bone_worlds( stand_mob, pdef, 1.0f, w0 );
                MobManager::bone_worlds( sneak_mob, pdef, 1.0f, w1 );
                float rot_diff = 0.0f;
                for ( int c = 0; c < 3; c++ ) {
                    for ( int row = 0; row < 3; row++ ) {
                        rot_diff = fmaxf( rot_diff, fabsf( w1[ head_i ][ c ][ row ] - w0[ head_i ][ c ][ row ] ) );
                    }
                }
                check_near( "remote sneak: head orientation unchanged", rot_diff, 0.0f, 1e-5f );
                const glm::vec3 dt = glm::vec3( w1[ head_i ][ 3 ] - w0[ head_i ][ 3 ] );
                check_bool( "remote sneak: head drops 2.5px", fabsf( dt.x ) < 1e-4f && fabsf( dt.z ) < 1e-4f && fabsf( dt.y + 2.5f ) < 1e-4f );
            }
        }

        // Standing again: sneak eases back to 0 and feet stay put.
        mobs.set_remote_pose( uid, glm::dvec3( 10.5, ground + PLAYER_EYE_HEIGHT, 10.5 ), 0.0f, 0.0f, PLAYER_EYE_HEIGHT );
        for ( int i = 0; i < 60; i++ ) {
            mobs.tick( world, player_pos );
        }
        check_bool( "remote sneak: sneak converges to 0", mobs.mobs[ 0 ].sneak < 0.05f );
        check_near( "remote sneak: feet stay on ground", mobs.mobs[ 0 ].pos.y, ground, 1e-3 );

        // Garbage eye heights can't produce NaN feet.
        mobs.set_remote_pose( uid, glm::dvec3( 10.5, ground + 1.0, 10.5 ), 0.0f, 0.0f, NAN );
        mobs.tick( world, player_pos );
        check_bool( "remote sneak: NaN eye height falls back", std::isfinite( mobs.mobs[ 0 ].pos.y ) && mobs.mobs[ 0 ].sneak_target == 0.0f );
        mobs.set_remote_pose( uid, glm::dvec3( 10.5, ground + 9.0, 10.5 ), 0.0f, 0.0f, 9.0f );
        mobs.tick( world, player_pos );
        check_bool( "remote sneak: out-of-range eye height falls back", std::isfinite( mobs.mobs[ 0 ].pos.y ) && mobs.mobs[ 0 ].sneak_target == 0.0f );
    }

    // --- 11c: remote arm swing (NET_PLAYER_FLAG_SWINGING) --------------------
    {
        MobManager mobs;
        const uint32_t uid = mobs.spawn_remote( MOB_PLAYER );
        mobs.set_remote_pose( uid, glm::dvec3( 10.5, 11.0 + PLAYER_EYE_HEIGHT, 10.5 ), 0.0f, 0.0f );
        mobs.set_remote_swinging( uid, true );
        for ( int i = 0; i < 4; i++ ) {
            mobs.tick( world, player_pos );
        }
        check_bool( "remote swing: flag runs the chop", mobs.mobs[ 0 ].swing.held && mobs.mobs[ 0 ].swing.phase > 0.0f );
        // Held past the wrap: the loop keeps going like HeldSwing does.
        for ( int i = 0; i < 2 * ( int ) HeldSwing::PERIOD_TICKS; i++ ) {
            mobs.tick( world, player_pos );
        }
        check_bool( "remote swing: held loops", mobs.mobs[ 0 ].swing.phase > 0.0f && mobs.mobs[ 0 ].swing.phase < 1.0f );
        // Released: the in-flight chop finishes out, then parks at rest.
        mobs.set_remote_swinging( uid, false );
        while ( mobs.mobs[ 0 ].swing.phase > 0.0f ) {
            mobs.tick( world, player_pos );
        }
        check_bool( "remote swing: release finishes and parks", mobs.mobs[ 0 ].swing.phase == 0.0f && mobs.mobs[ 0 ].swing.prev_phase > 0.0f );

        // The chop poses the held arm bone (bone_arms[1] — the character's
        // right hand); the free arm stays at its walk pose.
        {
            MobManager::Mob &mob = mobs.mobs[ 0 ];
            const MobTypeDef &pdef = mob_types[ MOB_PLAYER ];
            const MobModelDef &pmodel = mob_models[ pdef.model ];
            int arm_i[ 2 ] = { -1, -1 };
            for ( int i = 0; i < pmodel.bone_count; i++ ) {
                for ( int k = 0; k < 2; k++ ) {
                    if ( pdef.bone_arms[ k ] != NULL && strcmp( pmodel.bones[ i ].name, pdef.bone_arms[ k ] ) == 0 ) {
                        arm_i[ k ] = i;
                    }
                }
            }
            check_bool( "remote swing: both arm bones found", arm_i[ 0 ] >= 0 && arm_i[ 1 ] >= 0 );
            if ( arm_i[ 0 ] >= 0 && arm_i[ 1 ] >= 0 ) {
                glm::mat4 w0[ 32 ], w1[ 32 ];
                mob.swing.phase = mob.swing.prev_phase = 0.0f;
                MobManager::bone_worlds( mob, pdef, 1.0f, w0 );
                mob.swing.phase = mob.swing.prev_phase = 0.5f;
                MobManager::bone_worlds( mob, pdef, 1.0f, w1 );
                float held_diff = 0.0f, free_diff = 0.0f;
                for ( int c = 0; c < 4; c++ ) {
                    for ( int row = 0; row < 4; row++ ) {
                        held_diff = fmaxf( held_diff, fabsf( w1[ arm_i[ 1 ] ][ c ][ row ] - w0[ arm_i[ 1 ] ][ c ][ row ] ) );
                        free_diff = fmaxf( free_diff, fabsf( w1[ arm_i[ 0 ] ][ c ][ row ] - w0[ arm_i[ 0 ] ][ c ][ row ] ) );
                    }
                }
                check_bool( "remote swing: held arm bone moves", held_diff > 1e-5f );
                check_bool( "remote swing: free arm bone still", free_diff < 1e-5f );
                // Direction: a point 8px below the shoulder pivot (the fist)
                // swings forward toward the model's -Z front and up.
                const glm::vec3 fist0 = glm::vec3( w0[ arm_i[ 1 ] ] * glm::vec4( 0.0f, -8.0f, 0.0f, 1.0f ) );
                const glm::vec3 fist1 = glm::vec3( w1[ arm_i[ 1 ] ] * glm::vec4( 0.0f, -8.0f, 0.0f, 1.0f ) );
                check_bool( "remote swing: fist chops forward", fist1.z < fist0.z - 1.0f && fist1.y > fist0.y + 1.0f );
            }
        }
    }

    // --- 12: every named bone in every MobTypeDef exists in its model -------
    {
        bool all_ok = true;
        for ( int t = 0; t < MOB_TYPE_COUNT; t++ ) {
            const MobTypeDef &def = mob_types[ t ];
            const MobModelDef &model = mob_models[ def.model ];
            auto has_bone = [ & ]( const char *name ) {
                for ( int i = 0; i < model.bone_count; i++ ) {
                    if ( strcmp( model.bones[ i ].name, name ) == 0 ) {
                        return true;
                    }
                }
                return false;
            };
            auto check_one = [ & ]( const char *kind, const char *name ) {
                if ( name != NULL && !has_bone( name ) ) {
                    pr_test( "    %s: %s bone '%s' missing", def.name, kind, name );
                    all_ok = false;
                }
            };
            check_one( "head", def.bone_head );
            check_one( "body", def.bone_body );
            for ( int i = 0; i < 4; i++ ) {
                check_one( "leg", def.bone_legs[ i ] );
            }
            for ( int i = 0; i < 2; i++ ) {
                check_one( "arm", def.bone_arms[ i ] );
                check_one( "wing", def.bone_wings[ i ] );
            }
        }
        check_bool( "types: all def bone names exist in models", all_ok );
    }

    // --- 12b: mob_bone_local_matrix matches the glm translate/rotate ref ---
    {
        // The pre-optimization implementation, kept here as the oracle.
        auto ref_local = []( const MobBoneDef &bone, const glm::vec3 &anim_rot, const glm::vec3 &anim_offset ) {
            const glm::vec3 pivot( bone.pivot[ 0 ], bone.pivot[ 1 ], bone.pivot[ 2 ] );
            const glm::vec3 rot( bone.rest_rot[ 0 ] + anim_rot.x, bone.rest_rot[ 1 ] + anim_rot.y, bone.rest_rot[ 2 ] + anim_rot.z );
            glm::mat4 m = glm::translate( glm::mat4( 1.0f ), pivot );
            m = glm::rotate( m, glm::radians( rot.x ), glm::vec3( 1.0f, 0.0f, 0.0f ) );
            m = glm::rotate( m, glm::radians( rot.y ), glm::vec3( 0.0f, 1.0f, 0.0f ) );
            m = glm::rotate( m, glm::radians( rot.z ), glm::vec3( 0.0f, 0.0f, 1.0f ) );
            m = glm::translate( m, -pivot );
            return glm::translate( glm::mat4( 1.0f ), anim_offset ) * m;
        };
        const glm::vec3 rots[] = { glm::vec3( 0.0f ),
                                   glm::vec3( 170.0f, -95.0f, 370.0f ),
                                   glm::vec3( -45.0f, 30.0f, 12.5f ),
                                   glm::vec3( 720.0f, -180.0f, 400.0f ) };
        const glm::vec3 offs[] = { glm::vec3( 0.0f ), glm::vec3( 3.5f, -2.0f, 7.25f ) };
        float max_diff = 0.0f;
        for ( int m = 0; m < MOB_MODEL_COUNT; m++ ) {
            const MobModelDef &model = mob_models[ m ];
            const int bc = model.bone_count < 32 ? model.bone_count : 32;
            for ( int b = 0; b < bc; b++ ) {
                for ( const glm::vec3 &rot : rots ) {
                    for ( const glm::vec3 &off : offs ) {
                        const glm::mat4 got = mob_bone_local_matrix( model.bones[ b ], rot, off );
                        const glm::mat4 want = ref_local( model.bones[ b ], rot, off );
                        for ( int c = 0; c < 4; c++ ) {
                            for ( int r = 0; r < 4; r++ ) {
                                max_diff = fmaxf( max_diff, fabsf( got[ c ][ r ] - want[ c ][ r ] ) );
                            }
                        }
                    }
                }
            }
        }
        check_bool( "bone local: matches glm reference", max_diff < 1e-4f );
    }

    // --- 12c: the binding table matches a brute strcmp over def names ------
    {
        bool all_ok = true;
        int multi_leg = 0, multi_arm = 0, multi_wing = 0;
        for ( int t = 0; t < MOB_TYPE_COUNT; t++ ) {
            const MobTypeDef &def = mob_types[ t ];
            for ( int slot = 0; slot < 2; slot++ ) {
                const MobModel model_i =
                    slot == 1 && def.sheared_model != MOB_MODEL_COUNT ? def.sheared_model : def.model;
                const MobModelDef &model = mob_models[ model_i ];
                const MobTypeBindings &tb = mob_bone_bindings( static_cast<MobType>( t ), slot == 1 );
                const int bc = model.bone_count < 32 ? model.bone_count : 32;
                int held = -1;
                for ( int i = 0; i < bc; i++ ) {
                    const char *name = model.bones[ i ].name;
                    int leg = -1, arm = -1, wing = -1;
                    for ( int k = 0; k < 4; k++ ) {
                        if ( def.bone_legs[ k ] != NULL && strcmp( name, def.bone_legs[ k ] ) == 0 ) {
                            multi_leg += leg >= 0;
                            leg = k;
                        }
                    }
                    for ( int k = 0; k < 2; k++ ) {
                        if ( def.bone_arms[ k ] != NULL && strcmp( name, def.bone_arms[ k ] ) == 0 ) {
                            multi_arm += arm >= 0;
                            arm = k;
                        }
                        if ( def.bone_wings[ k ] != NULL && strcmp( name, def.bone_wings[ k ] ) == 0 ) {
                            multi_wing += wing >= 0;
                            wing = k;
                        }
                    }
                    const int tentacle = strncmp( name, "tentacles_", 10 ) == 0 ? atoi( name + 10 ) : -1;
                    const int rod = strncmp( name, "upperBodyParts", 14 ) == 0 ? atoi( name + 14 ) : -1;
                    const int head = def.bone_head != NULL && strcmp( name, def.bone_head ) == 0;
                    const int body = def.bone_body != NULL && strcmp( name, def.bone_body ) == 0;
                    const MobBoneBinding &bb = tb.bones[ i ];
                    if ( bb.leg != leg || bb.arm != arm || bb.wing != wing || bb.tentacle != tentacle ||
                         bb.rod != rod || bb.head != head || bb.body != body ) {
                        pr_test( "    %s slot%d bone '%s': binding mismatch", def.name, slot, name );
                        all_ok = false;
                    }
                    if ( held < 0 && def.bone_arms[ 1 ] != NULL && strcmp( name, def.bone_arms[ 1 ] ) == 0 ) {
                        held = i;
                    }
                }
                if ( tb.held_arm_bone != held ) {
                    pr_test( "    %s slot%d: held_arm_bone %d want %d", def.name, slot, tb.held_arm_bone, held );
                    all_ok = false;
                }
            }
        }
        check_bool( "bindings: roles match brute strcmp", all_ok );
        // A bone matching the same role slot twice would animate differently
        // than the old per-match accumulate; none may exist.
        check_bool( "bindings: no double-bound roles", multi_leg == 0 && multi_arm == 0 && multi_wing == 0 );
    }

    // --- 13: every new non-remote type spawns and settles at floor+1 -------
    // (hoverers settle at floor+1+hover_h and never report standing) --------
    {
        const MobType new_types[] = { MOB_COW,     MOB_CHICKEN, MOB_SHEEP,           MOB_ZOMBIE,
                                      MOB_CREEPER, MOB_BEE,     MOB_CAT,             MOB_DOG,
                                      MOB_ZOMBIFIED_PIGLIN, MOB_WITHER_SKELETON, MOB_ENDERMAN };
        for ( MobType t : new_types ) {
            const MobTypeDef &tdef = mob_types[ t ];
            MobManager mobs;
            mobs.spawner_enabled = false;
            char name[ 64 ];
            snprintf( name, sizeof( name ), "%s: settles standing at floor+1", tdef.name );
            check_bool( name, mobs.spawn( t, glm::dvec3( 10.5, 14.0, 10.5 ), 0.0f, 1 ) );
            for ( int i = 0; i < 300 && !mobs.mobs[ 0 ].standing; i++ ) {
                mobs.tick( world, player_pos );
            }
            if ( tdef.hover_h > 0.0f ) {
                snprintf( name, sizeof( name ), "%s: hovering at floor+1+%.1f", tdef.name, tdef.hover_h );
                check_bool( name, mobs.mobs[ 0 ].standing == 0 && fabs( mobs.mobs[ 0 ].pos.y - 11.0 - tdef.hover_h ) < 0.05 );
            } else {
                snprintf( name, sizeof( name ), "%s: standing", tdef.name );
                check_bool( name, mobs.mobs[ 0 ].standing == 1 && fabs( mobs.mobs[ 0 ].pos.y - 11.0 ) < 0.01 );
            }
        }
    }

    // --- 14: the chicken's fall cap glides it down ---------------------------
    {
        MobManager mobs;
        mobs.spawner_enabled = false;
        mobs.spawn( MOB_CHICKEN, glm::dvec3( 10.5, 16.0, 10.5 ), 0.0f, 1 );
        double min_vy = 0.0;
        for ( int i = 0; i < 500 && !mobs.mobs[ 0 ].standing; i++ ) {
            const double y0 = mobs.mobs[ 0 ].pos.y;
            mobs.tick( world, player_pos );
            min_vy = fmin( min_vy, mobs.mobs[ 0 ].pos.y - y0 );
        }
        check_bool( "chicken: never falls faster than fall_cap", min_vy >= -mob_types[ MOB_CHICKEN ].fall_cap - 1e-6 && mobs.mobs[ 0 ].standing == 1 );
    }

    // --- 15: hostile helpers ----------------------------------------------
    {
        check_bool( "burn: noon + open sky", mob_burns_in_daylight( 1.0f, 1.0f ) );
        check_bool( "burn: daylight > 0.8 + sky >= 0.95", mob_burns_in_daylight( 0.81f, 0.95f ) );
        check_bool( "burn: shaded head does not", !mob_burns_in_daylight( 1.0f, 0.94f ) );
        check_bool( "burn: dusk does not", !mob_burns_in_daylight( 0.8f, 1.0f ) );
        check_bool( "burn: night does not", !mob_burns_in_daylight( 0.0f, 1.0f ) );
        // Weather's mob_daylight_scale multiplies the daylight factor (the
        // mobs_ai burn check): rain hides the sun, undead stop burning.
        const float noon_daylight = light_daylight_factor( DAY_LENGTH_TICKS / 4 );
        WeatherState clear_w;
        const WeatherEffects clear_fx = weather_effects( clear_w, DIM_OVERWORLD );
        WeatherState rain_w;
        weather_set( rain_w, WEATHER_RAIN, 1000 );
        rain_w.transition_elapsed = rain_w.transition_ticks;
        const WeatherEffects rain_fx = weather_effects( rain_w, DIM_OVERWORLD );
        check_bool( "burn: clear noon burns", mob_burns_in_daylight( noon_daylight * clear_fx.mob_daylight_scale, 1.0f ) );
        check_bool( "burn: rain noon does not", !mob_burns_in_daylight( noon_daylight * rain_fx.mob_daylight_scale, 1.0f ) );
        // Java 1.18+ gate: block light must be raw 0; overall light
        // max(sky*daylight, block) must floor to a level <= roll.
        check_bool( "spawn light: dark cave ok", hostile_spawn_light_ok( 0, 0, 1.0f, 0 ) );
        check_bool( "spawn light: midnight open sky ok", hostile_spawn_light_ok( 255, 0, 0.0f, 0 ) );
        check_bool( "spawn light: block raw 16 at night ok", hostile_spawn_light_ok( 0, 16, 0.0f, 0 ) );
        check_bool( "spawn light: block level 1 fails", !hostile_spawn_light_ok( 0, 17, 0.0f, 7 ) );
        check_bool( "spawn light: noon open sky fails", !hostile_spawn_light_ok( 255, 0, 1.0f, 7 ) );
        check_bool( "spawn light: sky level 7 passes the roll", hostile_spawn_light_ok( 119, 0, 1.0f, 7 ) );
        check_bool( "spawn light: sky level 7 fails low roll", !hostile_spawn_light_ok( 119, 0, 1.0f, 6 ) );

        check_bool( "spawn floor: STONE ok", block_is_spawn_floor( STONE ) );
        check_bool( "spawn floor: GRASS ok", block_is_spawn_floor( GRASS ) );
        check_bool( "spawn floor: leaf rejected", !block_is_spawn_floor( OAK_LEAVES ) );
        check_bool( "spawn floor: AIR rejected", !block_is_spawn_floor( AIR ) );
        check_bool( "spawn floor: WATER rejected", !block_is_spawn_floor( WATER ) );
    }

    // --- 16: zombie chase + melee hit ---------------------------------------
    {
        const long midnight = 3 * DAY_LENGTH_TICKS / 4; // daylight 0: no burning
        MobManager mobs;
        mobs.spawner_enabled = false;
        mobs.spawn( MOB_ZOMBIE, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
        mobs.mobs[ 0 ].ai_state = 0;
        mobs.mobs[ 0 ].ai_ticks = 100000; // pin the wander fallback
        const glm::dvec3 pfeet( 16.5, 11.0, 10.5 );
        const glm::dvec3 ppos = pfeet + glm::dvec3( 0.0, PLAYER_EYE_HEIGHT, 0.0 );
        MobTickInput in = { true, midnight, PLAYER_EYE_HEIGHT };
        MobTickOutput out;
        double d0 = fabs( mobs.mobs[ 0 ].pos.x - pfeet.x );
        int hit_tick = -1;
        for ( int i = 0; i < 3 * UPS_RATE; i++ ) {
            mobs.tick( world, ppos, &in, &out );
            if ( !out.player_hits.empty( ) && hit_tick < 0 ) {
                hit_tick = i;
                break;
            }
        }
        check_bool( "zombie: targeting acquired", mobs.mobs[ 0 ].targeting == 1 );
        check_bool( "zombie: closed the distance", fabs( mobs.mobs[ 0 ].pos.x - pfeet.x ) < d0 - 1.0 );
        check_bool( "zombie: melee hit within ~3 s", hit_tick >= 0 && !out.player_hits.empty() && out.player_hits[ 0 ].damage == mob_types[ MOB_ZOMBIE ].attack_damage );

        // A non-targetable player: no approach, no hits.
        MobManager mobs2;
        mobs2.spawner_enabled = false;
        mobs2.spawn( MOB_ZOMBIE, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
        mobs2.mobs[ 0 ].ai_state = 0;
        mobs2.mobs[ 0 ].ai_ticks = 100000;
        MobTickInput in2 = { false, midnight, PLAYER_EYE_HEIGHT };
        MobTickOutput out2;
        const double x0 = mobs2.mobs[ 0 ].pos.x;
        for ( int i = 0; i < 3 * UPS_RATE; i++ ) {
            mobs2.tick( world, ppos, &in2, &out2 );
        }
        check_bool( "zombie: untargetable gives no hits", out2.player_hits.empty( ) );
        check_bool( "zombie: untargetable never approaches", fabs( mobs2.mobs[ 0 ].pos.x - x0 ) < 1.0 );
    }

    // --- 17: creeper fuse -> explosion; defuse on retreat --------------------
    {
        const long midnight = 3 * DAY_LENGTH_TICKS / 4;
        MobManager mobs;
        mobs.spawner_enabled = false;
        mobs.spawn( MOB_CREEPER, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
        mobs.mobs[ 0 ].ai_state = 0;
        mobs.mobs[ 0 ].ai_ticks = 100000;
        const glm::dvec3 ppos = glm::dvec3( 12.0, 11.0, 10.5 ) + glm::dvec3( 0.0, PLAYER_EYE_HEIGHT, 0.0 );
        MobTickInput in = { true, midnight, PLAYER_EYE_HEIGHT };
        MobTickOutput out;
        int fuse_seen = -1, boom_tick = -1;
        for ( int i = 0; i < 4 * UPS_RATE; i++ ) {
            mobs.tick( world, ppos, &in, &out );
            if ( !mobs.mobs.empty( ) && mobs.mobs[ 0 ].fuse_ticks > 0 && fuse_seen < 0 ) {
                fuse_seen = i;
            }
            if ( !out.explosions.empty( ) ) {
                boom_tick = i;
                break;
            }
        }
        check_bool( "creeper: fuse lit near the player", fuse_seen >= 0 );
        check_bool( "creeper: explodes after ~1.5 s", boom_tick - fuse_seen >= ( int ) ( 1.5f * UPS_RATE ) - 2 && !out.explosions.empty( ) );
        check_bool( "creeper: removed by the explosion", mobs.mobs.empty( ) );

        // Walking away mid-fuse: the fuse counts back down, no explosion.
        MobManager mobs2;
        mobs2.spawner_enabled = false;
        mobs2.spawn( MOB_CREEPER, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
        mobs2.mobs[ 0 ].ai_state = 0;
        mobs2.mobs[ 0 ].ai_ticks = 100000;
        MobTickOutput out2;
        glm::dvec3 ppos2 = ppos;
        for ( int i = 0; i < 30; i++ ) {
            mobs2.tick( world, ppos2, &in, &out2 );
        }
        check_bool( "creeper: fuse started", !mobs2.mobs.empty( ) && mobs2.mobs[ 0 ].fuse_ticks > 0 );
        ppos2 += glm::dvec3( 10.0, 0.0, 0.0 ); // 10+ blocks away mid-fuse
        for ( int i = 0; i < 300; i++ ) {
            mobs2.tick( world, ppos2, &in, &out2 );
        }
        check_bool( "creeper: defused past 7 blocks", out2.explosions.empty( ) && !mobs2.mobs.empty( ) && mobs2.mobs[ 0 ].fuse_ticks == 0 );
    }

    // --- 17b: skeleton stand-off strafe + bow shots --------------------------
    {
        const long midnight = 3 * DAY_LENGTH_TICKS / 4;
        MobManager mobs;
        mobs.spawner_enabled = false;
        mobs.spawn( MOB_SKELETON, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
        mobs.mobs[ 0 ].ai_state = 0;
        mobs.mobs[ 0 ].ai_ticks = 100000;
        const glm::dvec3 pfeet( 20.5, 11.0, 10.5 ); // 10 blocks: inside the strafe band
        const glm::dvec3 ppos = pfeet + glm::dvec3( 0.0, PLAYER_EYE_HEIGHT, 0.0 );
        MobTickInput in = { true, midnight, PLAYER_EYE_HEIGHT };
        MobTickOutput out;
        int shot_tick = -1;
        for ( int i = 0; i < 4 * UPS_RATE; i++ ) {
            mobs.tick( world, ppos, &in, &out );
            if ( !out.arrow_shots.empty( ) && shot_tick < 0 ) {
                shot_tick = i;
            }
        }
        check_bool( "skeleton: targeting acquired", mobs.mobs[ 0 ].targeting == 1 );
        check_bool( "skeleton: loosed an arrow within ~4 s", shot_tick >= 0 );
        check_bool( "skeleton: held the stand-off", fabs( mobs.mobs[ 0 ].pos.x - pfeet.x ) > 4.0 );
        if ( shot_tick >= 0 ) {
            const MobArrowShot &shot = out.arrow_shots[ 0 ];
            check_near( "skeleton: arrow speed", glm::length( shot.vel ), 0.35, 0.02 );
            check_bool( "skeleton: arrow damage is the type's", shot.damage == mob_types[ MOB_SKELETON ].attack_damage );
            // Sealing the player in a stone box blocks every sight line, so
            // the strafing skeleton can never loose through it.
            for ( int x = 19; x <= 21; x++ ) {
                for ( int z = 9; z <= 11; z++ ) {
                    for ( int y = 11; y <= 14; y++ ) {
                        if ( x == 19 || x == 21 || z == 9 || z == 11 || y == 14 ) {
                            world.set_loaded_block( glm::ivec3( x, y, z ), stone );
                        }
                    }
                }
            }
            out.arrow_shots.clear( );
            for ( int i = 0; i < 4 * UPS_RATE; i++ ) {
                mobs.tick( world, ppos, &in, &out );
            }
            check_bool( "skeleton: no shots into a sealed box", out.arrow_shots.empty( ) );
            for ( int x = 19; x <= 21; x++ ) {
                for ( int z = 9; z <= 11; z++ ) {
                    for ( int y = 11; y <= 14; y++ ) {
                        if ( x == 19 || x == 21 || z == 9 || z == 11 || y == 14 ) {
                            world.set_loaded_block( glm::ivec3( x, y, z ), BLOCK_STATE_AIR );
                        }
                    }
                }
            }
        }
    }

    // --- 18: despawnable mobs are never persisted ----------------------------
    {
        ScopedTempHome temp_home( "/tmp/repgame/test_mobs_home" );
        MapStorage storage;
        storage.init( "TestMobs" );
        MobManager mobs;
        mobs.init_storage( &storage );
        // A fresh chunk (x 186..247) so earlier sections' files can't leak in:
        // the despawnable zombie writes nothing, the persistent pig does.
        mobs.owned_chunks.push_back( { glm::ivec3( 3, 0, 0 ), 0, {} } );
        mobs.spawn( MOB_ZOMBIE, glm::dvec3( 190.5, 11.0, 10.5 ), 0.0f, 1 );
        mobs.mobs[ 0 ].despawnable = 1;
        mobs.spawn( MOB_PIG, glm::dvec3( 190.5, 11.0, 10.5 ), 0.0f, 1 );
        mobs.persist_all( );
        std::vector<MobFileRecord> out;
        check_bool( "despawnable: only the persistent mob is written",
                    storage.load_mobs( glm::ivec3( 3, 0, 0 ), out ) == 1 && out.size( ) == 1 && out[ 0 ].type == MOB_PIG );
    }

    // --- 19: MAX_MOBS caps locally created mobs, not storage/rendering -----
    // spawn()/spawner/roll products obey the cap; avatars and network mobs
    // (mirrors, owned transfers) must always fit — dropping them would lose
    // an entity the server thinks we hold.
    {
        MobManager mobs;
        for ( int i = 0; i < MAX_MOBS; i++ ) {
            mobs.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
        }
        check_bool( "cap: MAX_MOBS local spawns all accepted", mobs.mobs.size( ) == MAX_MOBS );
        check_bool( "cap: local spawn refused at MAX_MOBS", !mobs.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 ) );

        NetEntityRecord rec;
        rec.id = 0x10001;
        rec.kind = NetEntityKind::MOB;
        rec.x = 10.5;
        rec.y = 11.0;
        rec.z = 10.5;
        rec.type = MOB_PIG;
        check_bool( "cap: avatar spawn_remote works at cap", mobs.spawn_remote( MOB_PLAYER ) != 0 );
        check_bool( "cap: mirror record accepted at cap", mobs.spawn_record( rec, true ) );
        rec.id = 0x10002;
        check_bool( "cap: owned transfer record accepted at cap", mobs.spawn_record( rec, false ) );
        check_bool( "cap: storage grew past MAX_MOBS", mobs.mobs.size( ) > MAX_MOBS );

        // Mirrors don't count against the cap: a full house of mirrors still
        // takes local spawns.
        MobManager mobs2;
        for ( int i = 0; i < MAX_MOBS; i++ ) {
            rec.id = 0x20000 + i;
            mobs2.spawn_record( rec, true );
        }
        check_bool( "cap: MAX_MOBS mirrors don't block local spawn", mobs2.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 ) );

        check_bool( "cap: capped=false bypasses", mobs.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1, false ) );

        // Seed-derived naturals are exempt: a full window of roll products
        // doesn't count and can't starve emergent spawns.
        MobManager mobs3;
        for ( int i = 0; i < MAX_MOBS; i++ ) {
            mobs3.spawn_any( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
            mobs3.mobs.back( ).natural_id = net_natural_mob_id( glm::ivec3( i, 0, 0 ), 0 );
        }
        check_bool( "cap: naturals don't count toward MAX_MOBS", mobs3.under_mob_cap( ) );
        check_bool( "cap: capped spawn accepted past a full natural window",
                    mobs3.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 ) );
    }

    // --- 20: every non-remote type has a working spawn egg ---------------
    {
        for ( int t = 0; t < MOB_TYPE_COUNT; t++ ) {
            const MobTypeDef &def = mob_types[ t ];
            const std::string label = std::string( "egg: " ) + def.name;
            if ( def.ai == MOB_AI_REMOTE ) {
                check_bool( ( label + " has no egg" ).c_str( ), def.spawn_egg == LAST_BLOCK_ID );
            } else {
                check_bool( ( label + " egg is a valid item" ).c_str( ), item_id_valid( def.spawn_egg ) && !item_is_block( def.spawn_egg ) );
                check_bool( ( label + " egg maps back" ).c_str( ), mob_type_for_spawn_egg( def.spawn_egg ) == t );
            }
        }
        check_bool( "egg: non-egg item maps to none", mob_type_for_spawn_egg( STICK ) == MOB_TYPE_COUNT );
        check_bool( "egg: block item maps to none", mob_type_for_spawn_egg( STONE ) == MOB_TYPE_COUNT );
        check_bool( "egg: empty hand maps to none", mob_type_for_spawn_egg( LAST_BLOCK_ID ) == MOB_TYPE_COUNT );
    }

    // --- 21: breeding: feed -> love -> mate -> baby -------------------------
    {
        // Breed-item tables: pigs eat roots, cow/sheep wheat, chicken seeds,
        // bees any flower (the is_flower flag, off the "flowers" item tag).
        check_bool( "breed: pig takes carrot", mob_def_is_breed_item( mob_types[ MOB_PIG ], CARROT ) );
        check_bool( "breed: pig takes potato + beetroot",
                    mob_def_is_breed_item( mob_types[ MOB_PIG ], POTATO ) && mob_def_is_breed_item( mob_types[ MOB_PIG ], BEETROOT ) );
        check_bool( "breed: pig refuses wheat", !mob_def_is_breed_item( mob_types[ MOB_PIG ], WHEAT ) );
        check_bool( "breed: cow + sheep take wheat",
                    mob_def_is_breed_item( mob_types[ MOB_COW ], WHEAT ) && mob_def_is_breed_item( mob_types[ MOB_SHEEP ], WHEAT ) );
        check_bool( "breed: chicken takes seeds",
                    mob_def_is_breed_item( mob_types[ MOB_CHICKEN ], WHEAT_SEEDS ) && mob_def_is_breed_item( mob_types[ MOB_CHICKEN ], BEETROOT_SEEDS ) );
        check_bool( "breed: bee takes flowers",
                    mob_def_is_breed_item( mob_types[ MOB_BEE ], DANDELION ) && mob_def_is_breed_item( mob_types[ MOB_BEE ], POPPY ) &&
                        mob_def_is_breed_item( mob_types[ MOB_BEE ], OXEYE_DAISY ) );
        check_bool( "breed: bee refuses wheat + stone",
                    !mob_def_is_breed_item( mob_types[ MOB_BEE ], WHEAT ) && !mob_def_is_breed_item( mob_types[ MOB_BEE ], STONE ) );
        check_bool( "breed: zombie has no foods", !mob_def_is_breed_item( mob_types[ MOB_ZOMBIE ], CARROT ) );
        check_bool( "breed: cat takes raw fish",
                    mob_def_is_breed_item( mob_types[ MOB_CAT ], COD ) && mob_def_is_breed_item( mob_types[ MOB_CAT ], SALMON ) );
        check_bool( "breed: cat refuses wheat", !mob_def_is_breed_item( mob_types[ MOB_CAT ], WHEAT ) );
        check_bool( "breed: dog takes raw meat",
                    mob_def_is_breed_item( mob_types[ MOB_DOG ], BEEF ) && mob_def_is_breed_item( mob_types[ MOB_DOG ], PORKCHOP ) &&
                        mob_def_is_breed_item( mob_types[ MOB_DOG ], CHICKEN ) && mob_def_is_breed_item( mob_types[ MOB_DOG ], MUTTON ) );
        check_bool( "breed: dog refuses wheat", !mob_def_is_breed_item( mob_types[ MOB_DOG ], WHEAT ) );

        MobManager mobs;
        mobs.spawner_enabled = false;
        mobs.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
        mobs.spawn( MOB_PIG, glm::dvec3( 12.5, 11.0, 10.5 ), 0.0f, 1 );
        check_bool( "feed: pig accepts carrot", mobs.feedable( 0, CARROT ) );
        check_bool( "feed: pig refuses wheat", !mobs.feedable( 0, WHEAT ) );
        check_bool( "feed: carrot feeds", mobs.feed( 0, CARROT ) );
        check_bool( "feed: enters love mode", mobs.mobs[ 0 ].love_ticks > 0 );
        check_bool( "feed: in-love pig stops eating", !mobs.feedable( 0, CARROT ) );
        mobs.feed( 1, CARROT );
        // Both in love: they approach and mate (love never expires).
        int ticks_to_baby = -1;
        for ( int i = 0; i < 10 * UPS_RATE; i++ ) {
            mobs.tick( world, player_pos );
            if ( mobs.mobs.size( ) == 3 ) {
                ticks_to_baby = i;
                break;
            }
        }
        check_bool( "mate: pair produced a baby", ticks_to_baby >= 0 && mobs.mobs.size( ) == 3 );
        if ( mobs.mobs.size( ) == 3 ) {
            check_bool( "mate: baby is_baby", mobs.is_baby_at( 2 ) );
            check_bool( "mate: baby flagged for the wire", ( MobManager::mob_net_flags( mobs.mobs[ 2 ] ) & NET_MOB_FLAG_BABY ) != 0 );
            check_bool( "mate: parents on cooldown", mobs.mobs[ 0 ].breed_cooldown > 0 && mobs.mobs[ 1 ].breed_cooldown > 0 );
            check_bool( "mate: love consumed", mobs.mobs[ 0 ].love_ticks == 0 && mobs.mobs[ 1 ].love_ticks == 0 );
            check_bool( "mate: cooldown blocks feeding", !mobs.feedable( 0, CARROT ) );
            // Feeding a baby accelerates its growth (each feed ~10%).
            const int age0 = mobs.mobs[ 2 ].age_ticks;
            check_bool( "baby: feedable for growth", mobs.feedable( 2, CARROT ) && mobs.feed( 2, CARROT ) );
            check_bool( "baby: feed shortens growth", mobs.mobs[ 2 ].age_ticks > age0 && mobs.mobs[ 2 ].age_ticks < 0 );
            // Reaching 0 grows up; the BABY flag clears with it.
            mobs.mobs[ 2 ].age_ticks = -1;
            mobs.tick( world, player_pos );
            check_bool( "baby: grows to adult at 0", mobs.mobs[ 2 ].age_ticks == 0 && !mobs.is_baby_at( 2 ) );
            check_bool( "baby: grown mob drops the flag", ( MobManager::mob_net_flags( mobs.mobs[ 2 ] ) & NET_MOB_FLAG_BABY ) == 0 );
            // Babies drop nothing: the caller-side guard is is_baby_at.
            mobs.mobs[ 2 ].age_ticks = -100;
            check_bool( "baby: killable but flagged (no drops by guard)", mobs.is_baby_at( 2 ) );
        }
    }

    // --- 21b: love with no mate keeps tempting and wandering -----------------
    {
        MobManager mobs;
        mobs.spawner_enabled = false;
        mobs.spawn( MOB_PIG, glm::dvec3( 16.5, 11.0, 10.5 ), 90.0f, 1 );
        check_bool( "love solo: feed enters love", mobs.feed( 0, CARROT ) && mobs.mobs[ 0 ].love_ticks > 0 );
        const glm::dvec3 pfeet( 11.5, 11.0, 10.5 );
        const glm::dvec3 ppos = pfeet + glm::dvec3( 0.0, PLAYER_EYE_HEIGHT, 0.0 );
        MobTickInput in = { true, DAY_LENGTH_TICKS / 4, PLAYER_EYE_HEIGHT };
        // With no partner in love, held food still tempts.
        in.held_item = CARROT;
        for ( int i = 0; i < 4 * UPS_RATE; i++ ) {
            mobs.tick( world, ppos, &in );
        }
        check_bool( "love solo: still follows food", mobs.mobs[ 0 ].pos.x < 16.0 );
        // And it still wanders: hand it a walking target, no food held.
        in.held_item = STONE;
        mobs.mobs[ 0 ].pos = glm::dvec3( 16.5, 11.0, 10.5 );
        mobs.mobs[ 0 ].ai_state = 1;
        mobs.mobs[ 0 ].ai_ticks = 100000;
        mobs.mobs[ 0 ].target = glm::dvec3( 20.0, 11.0, 10.5 );
        for ( int i = 0; i < 4 * UPS_RATE; i++ ) {
            mobs.tick( world, ppos, &in );
        }
        check_bool( "love solo: still wanders", mobs.mobs[ 0 ].pos.x > 17.0 );
    }

    // --- 21c: an available mate outranks the tempt ---------------------------
    {
        MobManager mobs;
        mobs.spawner_enabled = false;
        mobs.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
        mobs.spawn( MOB_PIG, glm::dvec3( 14.5, 11.0, 10.5 ), 0.0f, 1 );
        mobs.feed( 0, CARROT );
        mobs.feed( 1, CARROT );
        // The held carrot pulls pig 0 away from its mate (player behind it
        // at -x); mate-seeking must still win and produce the baby.
        const glm::dvec3 pfeet( 5.5, 11.0, 10.5 );
        const glm::dvec3 ppos = pfeet + glm::dvec3( 0.0, PLAYER_EYE_HEIGHT, 0.0 );
        MobTickInput in = { true, DAY_LENGTH_TICKS / 4, PLAYER_EYE_HEIGHT };
        in.held_item = CARROT;
        int ticks_to_baby = -1;
        for ( int i = 0; i < 10 * UPS_RATE; i++ ) {
            mobs.tick( world, ppos, &in );
            if ( mobs.mobs.size( ) == 3 ) {
                ticks_to_baby = i;
                break;
            }
        }
        check_bool( "mate > tempt: pair produced a baby", ticks_to_baby >= 0 );
    }

    // --- 22: temptation: held breed food pulls the mob toward the player -----
    {
        MobManager mobs;
        mobs.spawner_enabled = false;
        mobs.spawn( MOB_PIG, glm::dvec3( 16.5, 11.0, 10.5 ), 0.0f, 1 );
        mobs.mobs[ 0 ].ai_state = 0;
        mobs.mobs[ 0 ].ai_ticks = 100000;
        const glm::dvec3 pfeet( 11.5, 11.0, 10.5 );
        const glm::dvec3 ppos = pfeet + glm::dvec3( 0.0, PLAYER_EYE_HEIGHT, 0.0 );
        MobTickInput in = { true, DAY_LENGTH_TICKS / 4, PLAYER_EYE_HEIGHT };
        in.held_item = CARROT;
        for ( int i = 0; i < 4 * UPS_RATE; i++ ) {
            mobs.tick( world, ppos, &in );
        }
        check_bool( "tempt: pig walks to the carrot holder", mobs.mobs[ 0 ].pos.x < 16.0 );
        // The hostile-mobs toggle doesn't gate tempting — a peaceful
        // player's livestock still follows food.
        mobs.mobs[ 0 ].pos.x = 16.5;
        in.player_targetable = false;
        for ( int i = 0; i < 4 * UPS_RATE; i++ ) {
            mobs.tick( world, ppos, &in );
        }
        check_bool( "tempt: peaceful still tempts", mobs.mobs[ 0 ].pos.x < 16.0 );
        // No-clip does: a spectator-style camera attracts nothing.
        mobs.mobs[ 0 ].pos.x = 16.5;
        mobs.mobs[ 0 ].ai_ticks = 100000;
        in.player_no_clip = true;
        const double x0 = mobs.mobs[ 0 ].pos.x;
        for ( int i = 0; i < 2 * UPS_RATE; i++ ) {
            mobs.tick( world, ppos, &in );
        }
        check_bool( "tempt: no-clip doesn't tempt", fabs( mobs.mobs[ 0 ].pos.x - x0 ) < 1.0 );
        // A non-food item leaves it idling where it stands.
        mobs.mobs[ 0 ].pos.x = 16.5;
        mobs.mobs[ 0 ].ai_ticks = 100000;
        in.player_no_clip = false;
        in.held_item = STONE;
        const double x1 = mobs.mobs[ 0 ].pos.x;
        for ( int i = 0; i < 2 * UPS_RATE; i++ ) {
            mobs.tick( world, ppos, &in );
        }
        check_bool( "tempt: wrong item doesn't tempt", fabs( mobs.mobs[ 0 ].pos.x - x1 ) < 1.0 );
    }

    // --- 23: trample: a landing mob reports the farmland cell ----------------
    {
        MobManager mobs;
        mobs.spawner_enabled = false;
        world.set_loaded_block( glm::ivec3( 25, 10, 10 ), { FARMLAND, 0, 0, FARMLAND, 0 } );
        mobs.spawn( MOB_PIG, glm::dvec3( 25.5, 13.5, 10.5 ), 0.0f, 1 );
        mobs.mobs[ 0 ].ai_state = 0;
        mobs.mobs[ 0 ].ai_ticks = 100000;
        MobTickOutput out;
        bool trampled = false;
        for ( int i = 0; i < 400 && !trampled; i++ ) {
            mobs.tick( world, player_pos, nullptr, &out );
            for ( const glm::ivec3 &p : out.tramples ) {
                trampled |= p == glm::ivec3( 25, 10, 10 );
            }
        }
        check_bool( "trample: landing reports the farmland cell", trampled );
        // A pig just standing/walking on farmland never reports it.
        out.tramples.clear( );
        for ( int i = 0; i < 60; i++ ) {
            mobs.tick( world, player_pos, nullptr, &out );
        }
        check_bool( "trample: standing on farmland is safe", out.tramples.empty( ) );
        world.set_loaded_block( glm::ivec3( 25, 10, 10 ), { STONE, 0, 0, STONE, 0 } );
    }

    // --- 24: grow_ticks persists the baby/cooldown state ---------------------
    {
        std::filesystem::remove_all( "/tmp/repgame/test_mobs_home" );
        ScopedTempHome temp_home( "/tmp/repgame/test_mobs_home" );
        MapStorage storage;
        storage.init( "TestMobs" );
        // Chunk 4 covers x 248..309 (CHUNK_SIZE_X stride).
        MobManager mobs;
        mobs.init_storage( &storage );
        mobs.owned_chunks.push_back( { glm::ivec3( 4, 0, 0 ), 0, {} } );
        mobs.spawn( MOB_PIG, glm::dvec3( 260.5, 11.0, 10.5 ), 0.0f, 1 );
        mobs.mobs[ 0 ].age_ticks = -12345; // a baby mid-growth
        mobs.spawn( MOB_COW, glm::dvec3( 262.5, 11.0, 10.5 ), 0.0f, 1 );
        mobs.mobs[ 1 ].breed_cooldown = 777; // a parent on cooldown
        mobs.persist_all( );
        std::vector<MobFileRecord> out;
        check_bool( "breed persist: both records written",
                    storage.load_mobs( glm::ivec3( 4, 0, 0 ), out ) == 1 && out.size( ) == 2 );
        if ( out.size( ) == 2 ) {
            check_bool( "breed persist: baby grow_ticks negative", out[ 0 ].grow_ticks == -12345 );
            check_bool( "breed persist: cooldown grow_ticks positive", out[ 1 ].grow_ticks == 777 );
        }
        // A pre-grow_ticks record (shorter record) loads with grow_ticks 0.
        {
            const uint32_t old_size = static_cast<uint32_t>( offsetof( MobFileRecord, grow_ticks ) );
            MobFileRecord r = { 0, 0, 0.0, 0.0, 0.0, 0.0f, 0.0f, 0u, 0u, 0 };
            r.type = MOB_PIG;
            test_write_blob( storage, MAP_FILE_MOBS, glm::ivec3( 0, 0, 4 ), [ & ]( std::vector<unsigned char> &blob ) {
                const uint32_t one = 1;
                blob_put( blob, old_size );
                blob_put( blob, one );
                blob_put( blob, &r, old_size );
            } );
            out.clear( );
            check_bool( "breed persist: old record loads with grow_ticks 0",
                        storage.load_mobs( glm::ivec3( 0, 0, 4 ), out ) == 1 && out.size( ) == 1 && out[ 0 ].grow_ticks == 0 );
        }
    }

    // --- 25: shearing: shears strip the wool, grazing regrows it -----------
    {
        MobManager mobs;
        mobs.spawner_enabled = false;
        mobs.spawn( MOB_SHEEP, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
        mobs.spawn( MOB_PIG, glm::dvec3( 12.5, 11.0, 10.5 ), 0.0f, 1 );
        check_bool( "shear: sheep accepts shears", mobs.shearable( 0, SHEARS ) );
        check_bool( "shear: pig isn't shearable", !mobs.shearable( 1, SHEARS ) );
        check_bool( "shear: wool isn't shears", !mobs.shearable( 0, WHITE_WOOL ) );
        check_bool( "shear: shears apply", mobs.shear( 0, SHEARS, player_pos ) );
        check_bool( "shear: sheared flag set", mobs.is_sheared_at( 0 ) && mobs.mobs[ 0 ].sheared );
        check_bool( "shear: SHEARED flag for the wire", ( MobManager::mob_net_flags( mobs.mobs[ 0 ] ) & NET_MOB_FLAG_SHEARED ) != 0 );
        check_bool( "shear: marked touched (persists)", mobs.mobs[ 0 ].touched );
        check_bool( "shear: second shear refuses", !mobs.shearable( 0, SHEARS ) && !mobs.shear( 0, SHEARS, player_pos ) );
        // Babies can't be sheared.
        mobs.mobs[ 0 ].sheared = 0;
        mobs.mobs[ 0 ].age_ticks = -100;
        check_bool( "shear: baby sheep refuses", !mobs.shearable( 0, SHEARS ) );
        mobs.mobs[ 0 ].age_ticks = 0;
        mobs.mobs[ 0 ].sheared = 1;

        // A finished graze clears sheared and reports the grass cell.
        world.set_loaded_block( glm::ivec3( 10, 10, 10 ), { GRASS, 0, 0, GRASS, 0 } );
        MobTickOutput out;
        mobs.mobs[ 0 ].pos = glm::dvec3( 10.5, 11.0, 10.5 );
        mobs.mobs[ 0 ].standing = 1;
        mobs.mobs[ 0 ].graze_ticks = 1;
        mobs.tick( world, player_pos, nullptr, &out );
        check_bool( "graze: finish reports the grass cell",
                    out.grazes.size( ) == 1 && out.grazes[ 0 ] == glm::ivec3( 10, 10, 10 ) );
        check_bool( "graze: wool regrew", !mobs.mobs[ 0 ].sheared && !mobs.is_sheared_at( 0 ) );

        // A sheared sheep idling on grass starts a graze on its own — the
        // manager rng is fixed-seed, so the eager-p start is deterministic.
        mobs.mobs[ 0 ].sheared = 1;
        mobs.mobs[ 0 ].ai_state = 0;
        mobs.mobs[ 0 ].ai_ticks = 100000;
        bool started = false;
        for ( int i = 0; i < 4000 && !started; i++ ) {
            mobs.tick( world, player_pos );
            started = mobs.mobs[ 0 ].graze_ticks > 0;
        }
        check_bool( "graze: sheared sheep starts grazing on grass", started );
        // Wool regrew — a woolly sheep on grass never starts again, so the
        // one graze per shearing is all the grass a sheep ever eats.
        mobs.mobs[ 0 ].sheared = 0;
        mobs.mobs[ 0 ].graze_ticks = 0;
        mobs.mobs[ 0 ].pos = glm::dvec3( 10.5, 11.0, 10.5 );
        mobs.mobs[ 0 ].ai_state = 0;
        mobs.mobs[ 0 ].ai_ticks = 100000;
        for ( int i = 0; i < 500; i++ ) {
            mobs.tick( world, player_pos );
        }
        check_bool( "graze: woolly sheep never grazes", mobs.mobs[ 0 ].graze_ticks == 0 );
        // A shorn sheep on stone never starts either (the floor isn't grass).
        mobs.mobs[ 0 ].sheared = 1;
        mobs.mobs[ 0 ].pos = glm::dvec3( 20.5, 11.0, 10.5 );
        mobs.mobs[ 0 ].ai_state = 0;
        mobs.mobs[ 0 ].ai_ticks = 100000;
        for ( int i = 0; i < 120; i++ ) {
            mobs.tick( world, player_pos );
        }
        check_bool( "graze: stone floor never grazes", mobs.mobs[ 0 ].graze_ticks == 0 );
        world.set_loaded_block( glm::ivec3( 10, 10, 10 ), stone );
    }

    // --- 26: the sheared flag persists through the mobs file ---------------
    {
        std::filesystem::remove_all( "/tmp/repgame/test_mobs_home" );
        ScopedTempHome temp_home( "/tmp/repgame/test_mobs_home" );
        MapStorage storage;
        storage.init( "TestMobs" );
        MobManager mobs;
        mobs.init_storage( &storage );
        mobs.owned_chunks.push_back( { glm::ivec3( 4, 0, 0 ), 0, {} } );
        mobs.spawn( MOB_SHEEP, glm::dvec3( 260.5, 11.0, 10.5 ), 0.0f, 1 );
        mobs.shear( 0, SHEARS, player_pos );
        mobs.persist_all( );
        std::vector<MobFileRecord> out;
        check_bool( "shear persist: record written", storage.load_mobs( glm::ivec3( 4, 0, 0 ), out ) == 1 && out.size( ) == 1 );
        if ( out.size( ) == 1 ) {
            check_bool( "shear persist: SHEARED in file flags", ( out[ 0 ].flags & NET_MOB_FLAG_SHEARED ) != 0 );
            check_bool( "shear persist: live anim bits stay out",
                        ( out[ 0 ].flags & ( NET_MOB_FLAG_HURT | NET_MOB_FLAG_DYING | NET_MOB_FLAG_LOVE ) ) == 0 );
        }
    }

    // --- 27: a hovering bee flies through a doorway, climbs a solid wall ---
    {
        // Wall at x=14 (z 9..11): air cells at y=11,12 under a solid lintel
        // at y>=13 — a 2-high doorway. A flower-tempted bee must fly through
        // the gap (feet floor+1+hover_h = 12, head ~12.6 < 13), not climb
        // over the wall.
        for ( int z = 9; z <= 11; z++ ) {
            for ( int y = 13; y <= 20; y++ ) {
                world.set_loaded_block( glm::ivec3( 14, y, z ), stone );
            }
        }
        const glm::dvec3 pfeet( 18.5, 11.0, 10.5 );
        const glm::dvec3 ppos = pfeet + glm::dvec3( 0.0, PLAYER_EYE_HEIGHT, 0.0 );
        MobTickInput in = { true, DAY_LENGTH_TICKS / 4, PLAYER_EYE_HEIGHT };
        in.held_item = DANDELION;
        {
            MobManager mobs;
            mobs.spawner_enabled = false;
            mobs.spawn( MOB_BEE, glm::dvec3( 10.5, 12.0, 10.5 ), 90.0f, 1 );
            double max_y = 0.0;
            for ( int i = 0; i < 20 * UPS_RATE && mobs.mobs[ 0 ].pos.x < 15.5; i++ ) {
                mobs.tick( world, ppos, &in );
                max_y = fmax( max_y, mobs.mobs[ 0 ].pos.y );
            }
            check_bool( "bee door: tempted through the doorway", mobs.mobs[ 0 ].pos.x > 14.5 );
            check_bool( "bee door: never climbed over the lintel", max_y < 13.0 );
        }

        // A 1-high gap doesn't fit the bee (needs ~hover_h + hitbox + slack):
        // solid lintel at y=12,13, air only at y=11. The bee climbs over.
        // Wander-driven (a tall climb would leave the tempt y-range anyway).
        for ( int z = 9; z <= 11; z++ ) {
            for ( int y = 12; y <= 13; y++ ) {
                world.set_loaded_block( glm::ivec3( 14, y, z ), stone );
            }
        }
        {
            MobManager mobs;
            mobs.spawner_enabled = false;
            mobs.spawn( MOB_BEE, glm::dvec3( 10.5, 12.0, 10.5 ), 90.0f, 1 );
            MobManager::Mob &mob = mobs.mobs[ 0 ];
            mob.ai_state = 1;
            mob.ai_ticks = 100000;
            mob.target = glm::dvec3( 20.0, 11.0, 10.5 );
            double max_y = 0.0;
            for ( int i = 0; i < 20 * UPS_RATE && mob.pos.x < 15.5; i++ ) {
                mobs.tick( world, player_pos );
                max_y = fmax( max_y, mob.pos.y );
            }
            check_bool( "bee 1-high gap: climbs over", mob.pos.x > 14.5 && max_y > 14.0 );
        }
        for ( int z = 9; z <= 11; z++ ) {
            for ( int y = 12; y <= 13; y++ ) {
                world.set_loaded_block( glm::ivec3( 14, y, z ), BLOCK_STATE_AIR );
            }
        }

        // A solid 3-high wall still gets climbed: no opening to fly through.
        for ( int z = 9; z <= 11; z++ ) {
            for ( int y = 11; y <= 13; y++ ) {
                world.set_loaded_block( glm::ivec3( 14, y, z ), stone );
            }
        }
        {
            MobManager mobs;
            mobs.spawner_enabled = false;
            mobs.spawn( MOB_BEE, glm::dvec3( 10.5, 12.0, 10.5 ), 90.0f, 1 );
            MobManager::Mob &mob = mobs.mobs[ 0 ];
            mob.ai_state = 1;
            mob.ai_ticks = 100000;
            mob.target = glm::dvec3( 20.0, 11.0, 10.5 );
            double max_y = 0.0;
            for ( int i = 0; i < 20 * UPS_RATE && mob.pos.x < 15.5; i++ ) {
                mobs.tick( world, player_pos );
                max_y = fmax( max_y, mob.pos.y );
            }
            check_bool( "bee wall: climbs over", mob.pos.x > 14.5 && max_y > 13.5 );
        }
        for ( int z = 9; z <= 11; z++ ) {
            for ( int y = 11; y <= 13; y++ ) {
                world.set_loaded_block( glm::ivec3( 14, y, z ), BLOCK_STATE_AIR );
            }
        }
    }

    // --- 28: no_ai mobs stand still (block-world showcase flag) ------------
    {
        MobManager mobs;
        mobs.spawner_enabled = false;
        mobs.spawn( MOB_ZOMBIE, glm::dvec3( 10.5, 11.0, 10.5 ), 90.0f, 1 );
        mobs.spawn( MOB_PIG, glm::dvec3( 12.5, 11.0, 10.5 ), 45.0f, 1 );
        mobs.mobs[ 0 ].no_ai = 1;
        mobs.mobs[ 1 ].no_ai = 1;
        const glm::dvec3 ppos( 13.0, 11.0, 10.5 ); // eye-level, ~3 blocks away
        MobTickInput in = { true, DAY_LENGTH_TICKS / 4, PLAYER_EYE_HEIGHT };
        in.held_item = CARROT; // tempting must not move the pig either
        MobTickOutput out;
        const glm::dvec3 z0 = mobs.mobs[ 0 ].pos, p0 = mobs.mobs[ 1 ].pos;
        const float zyaw0 = mobs.mobs[ 0 ].yaw, pyaw0 = mobs.mobs[ 1 ].yaw;
        const float zhealth0 = mobs.mobs[ 0 ].health;
        for ( int i = 0; i < 5 * UPS_RATE; i++ ) {
            mobs.tick( world, ppos, &in, &out );
        }
        check_bool( "no_ai: zombie pos unchanged", mobs.mobs[ 0 ].pos == z0 && mobs.mobs[ 0 ].yaw == zyaw0 );
        check_bool( "no_ai: pig pos unchanged", mobs.mobs[ 1 ].pos == p0 && mobs.mobs[ 1 ].yaw == pyaw0 );
        check_bool( "no_ai: zombie never burns or hits", mobs.mobs[ 0 ].health == zhealth0 && out.player_hits.empty( ) );
        check_bool( "no_ai: no arrows/fuses/grazes", out.arrow_shots.empty( ) && out.explosions.empty( ) && out.grazes.empty( ) );
    }

    // --- 28b: no_ai still takes hurt flash + dies; knockback is ignored ----
    {
        MobManager mobs;
        mobs.spawner_enabled = false;
        const glm::dvec3 attacker( 8.5, 11.5, 10.5 );
        // Non-lethal hit: red flash runs, the mob never budges.
        mobs.spawn( MOB_PIG, glm::dvec3( 10.5, 11.0, 10.5 ), 0.0f, 1 );
        mobs.mobs[ 0 ].no_ai = 1;
        check_bool( "no_ai hurt: survives a small hit", !mobs.hurt( 0, 1.0f, attacker, attacker ) );
        check_bool( "no_ai hurt: hurt flash set", mobs.mobs[ 0 ].hurt_ticks > 0 );
        const glm::dvec3 p0 = mobs.mobs[ 0 ].pos;
        for ( int i = 0; i < UPS_RATE; i++ ) {
            mobs.tick( world, player_pos );
        }
        check_bool( "no_ai hurt: knockback ignored, never moved", mobs.mobs.size( ) == 1 && mobs.mobs[ 0 ].pos == p0 );

        // Lethal hit: the tip-over plays and the mob is removed (~0.5 s).
        check_bool( "no_ai kill: lethal hit starts death", mobs.hurt( 0, mob_types[ MOB_PIG ].max_health, attacker, attacker ) );
        const glm::dvec3 d0 = mobs.mobs[ 0 ].pos;
        bool moved_xz = false;
        for ( int i = 0; i < UPS_RATE && !mobs.mobs.empty( ); i++ ) {
            mobs.tick( world, player_pos );
            if ( !mobs.mobs.empty( ) ) {
                moved_xz |= mobs.mobs[ 0 ].pos.x != d0.x || mobs.mobs[ 0 ].pos.z != d0.z;
            }
        }
        check_bool( "no_ai kill: removed after the tip-over", mobs.mobs.empty( ) );
        check_bool( "no_ai kill: never moved horizontally", !moved_xz );
    }

    // --- 28c: block-world showcase spawns one of each type -----------------
    {
        MobManager mobs;
        mobs.spawner_enabled = false;
        mobs.spawn_block_world_showcase( );
        check_bool( "showcase: one mob per type", mobs.mobs.size( ) == MOB_TYPE_COUNT );
        int seen[ MOB_TYPE_COUNT ] = { 0 };
        bool flags_ok = true, cells_ok = true;
        for ( const MobManager::Mob &mob : mobs.mobs ) {
            seen[ mob.type ]++;
            if ( mob.uid != 0 ) {
                // The remote player avatar: spawned at the spawn point, posed
                // via set_remote_pose (converges on its first tick).
                flags_ok &= mob.type == MOB_PLAYER;
                continue;
            }
            flags_ok &= mob.no_ai == 1;
            const glm::ivec3 cell( glm::floor( mob.pos ) );
            cells_ok &= MapGen::block_world_id( cell.x, 1, cell.z ) == AIR &&
                        MapGen::block_world_id( cell.x, 0, cell.z ) == SANDSTONE;
        }
        bool each_once = true;
        for ( int t = 0; t < MOB_TYPE_COUNT; t++ ) {
            each_once &= seen[ t ] == 1;
        }
        check_bool( "showcase: each type exactly once", each_once );
        check_bool( "showcase: no_ai on locals, remote avatar spawned", flags_ok );
        check_bool( "showcase: AIR cells over SANDSTONE floor", cells_ok );
    }

    // --- 28d: mob stress world (REPGAME_MOB_WORLD spec, arena, population)
    {
        const MobStressSpec off = mob_stress_parse( nullptr );
        check_bool( "stress parse: null/empty/zero/garbage is off",
                    !off.enabled( ) && !mob_stress_parse( "" ).enabled( ) && !mob_stress_parse( "0" ).enabled( ) &&
                        !mob_stress_parse( "pig" ).enabled( ) );
        const MobStressSpec s = mob_stress_parse( "20,ai=0,pig,bogus,cow" );
        check_bool( "stress parse: count/ai/types (unknown token skipped)",
                    s.count == 20 && !s.ai && s.types.size( ) == 2 && s.types[ 0 ] == MOB_PIG && s.types[ 1 ] == MOB_COW );
        check_bool( "stress parse: capacity defaults to count, side=ceil(sqrt)",
                    s.capacity == 20 && s.side == 5 && s.extent( ) == 5 * MOB_STRESS_SPACING && s.origin == -s.extent( ) / 2 );
        const MobStressSpec all = mob_stress_parse( "7,max=50" );
        check_bool( "stress parse: default types = every type, max raises capacity",
                    all.ai && all.types.size( ) == MOB_TYPE_COUNT && all.capacity == 50 && all.side == 8 );
        check_bool( "stress parse: count clamped", mob_stress_parse( "999999" ).count == MOB_STRESS_MAX );

        // Arena: sandstone floor, 2-high stone ring just outside the
        // interior, air inside and above the wall.
        const int lo = s.origin - 1, hi = s.origin + s.extent( );
        check_bool( "stress arena: floor sandstone (inside + outside)",
                    block_cell_id( mob_stress_arena_cell( s, 0, 0, 0 ) ) == SANDSTONE &&
                        block_cell_id( mob_stress_arena_cell( s, hi + 40, -3, lo - 40 ) ) == SANDSTONE );
        check_bool( "stress arena: wall ring at y=1..2 on all four sides",
                    block_cell_id( mob_stress_arena_cell( s, lo, 1, 0 ) ) == STONE && block_cell_id( mob_stress_arena_cell( s, hi, 2, 0 ) ) == STONE &&
                        block_cell_id( mob_stress_arena_cell( s, 0, 1, lo ) ) == STONE && block_cell_id( mob_stress_arena_cell( s, 0, 2, hi ) ) == STONE &&
                        block_cell_id( mob_stress_arena_cell( s, lo, 1, hi ) ) == STONE );
        check_bool( "stress arena: air above the wall and outside the ring",
                    block_cell_id( mob_stress_arena_cell( s, lo, 3, 0 ) ) == AIR && block_cell_id( mob_stress_arena_cell( s, lo - 1, 1, 0 ) ) == AIR &&
                        block_cell_id( mob_stress_arena_cell( s, lo, 1, hi + 1 ) ) == AIR );
        bool cells_inside = true;
        for ( int i = 0; i < s.capacity; i++ ) {
            const glm::dvec3 p = mob_stress_cell_pos( s, i );
            const glm::ivec3 c( glm::floor( p ) );
            cells_inside &= c.x > lo && c.x < hi && c.z > lo && c.z < hi && p.y == 1.0 &&
                            block_cell_id( mob_stress_arena_cell( s, c.x, 1, c.z ) ) == AIR;
        }
        check_bool( "stress arena: every grid cell is interior air", cells_inside );

        // Population: types cycle, avatars get uids, AI toggle, target
        // clamp/trim, and the once-a-second refill after a death.
        MobManager mobs;
        mobs.spawner_enabled = false;
        mobs.init_stress( mob_stress_parse( "12,pig,player" ) );
        int pigs = 0, avatars = 0;
        for ( const MobManager::Mob &mob : mobs.mobs ) {
            pigs += mob.type == MOB_PIG && mob.uid == 0 && mob.no_ai == 0;
            avatars += mob.type == MOB_PLAYER && mob.uid != 0;
        }
        check_bool( "stress pop: fills to count, types round-robin", mobs.mobs.size( ) == 12 && pigs == 6 && avatars == 6 );
        mobs.set_stress_ai( false );
        MobPopulation pop = {};
        mobs.population( pop );
        check_bool( "stress pop: AI off freezes every local mob", pop.frozen == 6 && pop.players == 6 && !mobs.stress_ai_enabled( ) );
        mobs.set_stress_target( 4 );
        check_bool( "stress pop: lower target trims", mobs.mobs.size( ) == 4 && mobs.stress_target_count( ) == 4 );
        mobs.set_stress_target( 1000 );
        check_bool( "stress pop: target clamped to capacity", mobs.mobs.size( ) == 12 && mobs.stress_target_count( ) == 12 );
        bool refill_frozen = true;
        mobs.remove_mob( mobs.mobs.begin( ) );
        mobs.remove_mob( mobs.mobs.begin( ) );
        for ( int i = 0; i < UPS_RATE; i++ ) {
            mobs.tick( world, player_pos );
        }
        for ( const MobManager::Mob &mob : mobs.mobs ) {
            refill_frozen &= mob.uid != 0 || mob.no_ai == 1;
        }
        check_bool( "stress pop: deaths refill within a second", mobs.mobs.size( ) == 12 );
        check_bool( "stress pop: refills inherit the AI toggle", refill_frozen );
        mobs.init_stress( MobStressSpec( ) );
        check_bool( "stress pop: disabled spec turns the mode off", !mobs.stress_active( ) );
    }

    // --- 29: nether roll: spawn_dims keeps each table in its dimension -----
    {
        // Fill a chunk with a netherrack floor like the 6c grass roll.
        auto fill_floor = []( Chunk &c, const glm::ivec3 &pos, BlockID floor_id, BlockID above_id ) {
            c.chunk_pos = pos;
            c.cells = chunk_alloc_cells( );
            for ( int cx = 0; cx < CHUNK_SIZE_X; cx++ ) {
                for ( int cz = 0; cz < CHUNK_SIZE_Z; cz++ ) {
                    c.cells[ Chunk::get_index_from_coords( glm::ivec3( cx, 10, cz ) ) ] = block_cell_pack( floor_id, 0, 0, 0 );
                    if ( above_id != AIR ) {
                        c.cells[ Chunk::get_index_from_coords( glm::ivec3( cx, 11, cz ) ) ] = block_cell_pack( above_id, 0, 0, 0 );
                        c.cells[ Chunk::get_index_from_coords( glm::ivec3( cx, 12, cz ) ) ] = block_cell_pack( above_id, 0, 0, 0 );
                    }
                }
            }
            c.sidecars.mobs.clear( );
        };
        // Nether band is chunk y -96..-33 (dimension.hpp). The seeded roll
        // emits ghasts on a netherrack floor — piglins and wither skeletons
        // left the roll for the near-player spawner (spawn_chance 0) and
        // the enderman needs warped nylium.
        check_bool( "nether: band resolves", dimension_of_chunk( glm::ivec3( 0, -40, 0 ) ) == DIM_NETHER );
        Chunk roll_chunk;
        bool saw_ghast = false;
        bool other_type = false;
        for ( int x = 0; x < 64 && !saw_ghast; x++ ) {
            fill_floor( roll_chunk, glm::ivec3( x, -40, 0 ), NETHERRACK, AIR );
            if ( roll_chunk.spawn_mobs( ) ) {
                saw_ghast = true;
                for ( const MobFileRecord &rec : roll_chunk.sidecars.mobs ) {
                    other_type |= rec.type != MOB_GHAST;
                }
            } else {
                chunk_free_cells( roll_chunk.cells );
                roll_chunk.cells = nullptr;
            }
        }
        check_bool( "nether roll: a netherrack chunk emits ghasts", saw_ghast );
        check_bool( "nether roll: netherrack only emits ghasts", saw_ghast && !other_type );
        if ( roll_chunk.cells != nullptr ) {
            chunk_free_cells( roll_chunk.cells );
            roll_chunk.cells = nullptr;
        }
        // Fortress brick still emits nothing — ghasts won't seed on it and
        // the spawner-owned types never roll.
        bool nether_roll = false;
        for ( int x = 0; x < 32 && !nether_roll; x++ ) {
            fill_floor( roll_chunk, glm::ivec3( x, -40, 0 ), NETHER_BRICK, AIR );
            nether_roll |= roll_chunk.spawn_mobs( );
            chunk_free_cells( roll_chunk.cells );
            roll_chunk.cells = nullptr;
        }
        check_bool( "nether roll: fortress brick emits nothing", !nether_roll );
        // A netherrack floor in the overworld band spawns nothing either —
        // overworld types don't take netherrack.
        fill_floor( roll_chunk, glm::ivec3( 0, 0, 0 ), NETHERRACK, AIR );
        check_bool( "netherrack floor: no roll in the overworld", !roll_chunk.spawn_mobs( ) && roll_chunk.sidecars.mobs.empty( ) );
        chunk_free_cells( roll_chunk.cells );
        roll_chunk.cells = nullptr;
        // And grass in a nether chunk rolls nothing either (the overworld
        // table doesn't apply downwards).
        fill_floor( roll_chunk, glm::ivec3( 0, -40, 0 ), GRASS, AIR );
        check_bool( "overworld types: gated out of the nether", !roll_chunk.spawn_mobs( ) && roll_chunk.sidecars.mobs.empty( ) );
        chunk_free_cells( roll_chunk.cells );
        roll_chunk.cells = nullptr;
        // An overworld grass floor under lava produces no spots — headroom
        // cells holding liquid veto the spawn.
        fill_floor( roll_chunk, glm::ivec3( 0, 0, 0 ), GRASS, LAVA );
        check_bool( "roll: no spawning under lava", !roll_chunk.spawn_mobs( ) && roll_chunk.sidecars.mobs.empty( ) );
        chunk_free_cells( roll_chunk.cells );
        roll_chunk.cells = nullptr;
        // The floor whitelist still gates the spawner's picks: wither
        // skeletons take only the three fortress brick variants, piglins
        // only nether soils, and an empty list accepts anything.
        check_bool( "floor: wither takes the brick variants",
                    mob_spawn_floor_ok( mob_types[ MOB_WITHER_SKELETON ], NETHER_BRICK ) &&
                        mob_spawn_floor_ok( mob_types[ MOB_WITHER_SKELETON ], CRACKED_NETHER_BRICKS ) &&
                        mob_spawn_floor_ok( mob_types[ MOB_WITHER_SKELETON ], CHISELED_NETHER_BRICKS ) );
        check_bool( "floor: wither refuses netherrack", !mob_spawn_floor_ok( mob_types[ MOB_WITHER_SKELETON ], NETHERRACK ) );
        check_bool( "floor: piglin takes the whole natural nether floor family",
                    mob_spawn_floor_ok( mob_types[ MOB_ZOMBIFIED_PIGLIN ], NETHERRACK ) &&
                        mob_spawn_floor_ok( mob_types[ MOB_ZOMBIFIED_PIGLIN ], SOUL_SAND ) &&
                        mob_spawn_floor_ok( mob_types[ MOB_ZOMBIFIED_PIGLIN ], SOUL_SOIL ) &&
                        mob_spawn_floor_ok( mob_types[ MOB_ZOMBIFIED_PIGLIN ], BASALT ) &&
                        mob_spawn_floor_ok( mob_types[ MOB_ZOMBIFIED_PIGLIN ], BLACKSTONE ) &&
                        mob_spawn_floor_ok( mob_types[ MOB_ZOMBIFIED_PIGLIN ], CRIMSON_NYLIUM ) &&
                        mob_spawn_floor_ok( mob_types[ MOB_ZOMBIFIED_PIGLIN ], WARPED_NYLIUM ) );
        check_bool( "floor: piglin refuses brick + grass", !mob_spawn_floor_ok( mob_types[ MOB_ZOMBIFIED_PIGLIN ], NETHER_BRICK ) &&
                                                          !mob_spawn_floor_ok( mob_types[ MOB_ZOMBIFIED_PIGLIN ], GRASS ) );
        check_bool( "floor: empty list accepts any block", mob_spawn_floor_ok( mob_types[ MOB_ZOMBIE ], STONE ) );

        // Warped (green) nylium in the nether band rolls only endermen —
        // the other nether types don't take it as a floor.
        bool saw_enderman = false;
        bool saw_other = false;
        for ( int x = 0; x < 64 && !saw_enderman; x++ ) {
            fill_floor( roll_chunk, glm::ivec3( x, -40, 0 ), WARPED_NYLIUM, AIR );
            if ( roll_chunk.spawn_mobs( ) ) {
                saw_enderman = true;
                for ( const MobFileRecord &rec : roll_chunk.sidecars.mobs ) {
                    saw_other |= rec.type != MOB_ENDERMAN;
                }
            } else {
                chunk_free_cells( roll_chunk.cells );
                roll_chunk.cells = nullptr;
            }
        }
        check_bool( "nether roll: a warped-nylium chunk emits endermen", saw_enderman );
        check_bool( "nether roll: warped nylium only emits endermen", saw_enderman && !saw_other );
        if ( roll_chunk.cells != nullptr ) {
            chunk_free_cells( roll_chunk.cells );
            roll_chunk.cells = nullptr;
        }
    }

    // --- 30: adopt drops hostile NATURAL records (legacy nether saves) -----
    {
        MobManager mobs;
        Chunk c;
        c.chunk_pos = glm::ivec3( 30, 0, 0 );
        c.sidecars.mobs.clear( );
        const double bx = 30 * CHUNK_SIZE_X + 8.5;
        MobFileRecord rec = { 0, 0, 0.0, 0.0, 0.0, 0.0f, 0.0f, 0u, 0u, 0 };
        rec.x = bx;
        rec.y = 11.0;
        rec.z = 8.5;
        rec.health = 20.0f;
        rec.flags = NET_MOB_FLAG_NATURAL;
        // A natural piglin/wither record predates hostiles leaving the roll.
        rec.type = MOB_ZOMBIFIED_PIGLIN;
        rec.net_id = net_natural_mob_id( c.chunk_pos, 0 );
        c.sidecars.mobs.push_back( rec );
        rec.type = MOB_WITHER_SKELETON;
        rec.net_id = net_natural_mob_id( c.chunk_pos, 1 );
        c.sidecars.mobs.push_back( rec );
        // A farm-animal natural and a player-caused (non-natural) hostile
        // both still adopt.
        rec.type = MOB_PIG;
        rec.net_id = net_natural_mob_id( c.chunk_pos, 2 );
        c.sidecars.mobs.push_back( rec );
        rec.type = MOB_ZOMBIE;
        rec.flags = 0;
        rec.net_id = 0;
        c.sidecars.mobs.push_back( rec );
        mobs.adopt_chunk( world, c );
        int hostile_naturals = 0;
        int pigs = 0;
        int zombies = 0;
        for ( const auto &m : mobs.mobs ) {
            hostile_naturals += m.type == MOB_ZOMBIFIED_PIGLIN || m.type == MOB_WITHER_SKELETON;
            pigs += m.type == MOB_PIG;
            zombies += m.type == MOB_ZOMBIE;
        }
        check_bool( "adopt: legacy hostile naturals dropped", hostile_naturals == 0 );
        check_bool( "adopt: farm natural + plain record kept", pigs == 1 && zombies == 1 );
    }

    // --- 31: tick_spawner: nether floors, daylight, cap, MP ownership ------
    {
        // A 3x3 live-chunk pad in the nether band (chunk y -40) with a
        // uniform floor at local y=10 — every candidate in the spawner's
        // 24-44 ring lands on it. Hand-built chunks have no light volume, so
        // light_sample reads the uniform 0 (sky=0, block=0): dark — which is
        // also what the real nether reports since it has no sky. The feet
        // cell sits at local y 11 (< LIGHT_MAX_LEVEL), so the spawner's
        // light_settled_at gate also demands the y-1 layer (cells stay
        // nullptr — a live all-air chunk).
        const int pad_floor_y = -40 * CHUNK_SIZE_Y + 10;
        auto make_pad = [&]( BlockID floor_id ) {
            for ( int cx = -1; cx <= 1; cx++ ) {
                for ( int cz = -1; cz <= 1; cz++ ) {
                    const glm::ivec3 cp( cx, -40, cz );
                    Chunk &c = world.chunkLoader.chunkArray[ chunk_slot_from_pos( cp ) ];
                    if ( c.cells != nullptr ) {
                        chunk_free_cells( c.cells );
                    }
                    c.cells = chunk_alloc_cells( );
                    c.chunk_pos = cp;
                    c.chunk_mod = cp;
                    c.load_state = CHUNK_LIVE;
                    c.light.finalized = 1;
                    c.light.stale_clear( );
                    c.light.pending_listed = 0;
                    for ( int x = 0; x < CHUNK_SIZE_X; x++ ) {
                        for ( int z = 0; z < CHUNK_SIZE_Z; z++ ) {
                            c.cells[ Chunk::get_index_from_coords( glm::ivec3( x, 10, z ) ) ] = block_cell_pack( floor_id, 0, 0, 0 );
                        }
                    }
                    const glm::ivec3 below( cx, -41, cz );
                    Chunk &cb = world.chunkLoader.chunkArray[ chunk_slot_from_pos( below ) ];
                    if ( cb.cells != nullptr ) {
                        chunk_free_cells( cb.cells );
                        cb.cells = nullptr;
                    }
                    cb.chunk_pos = below;
                    cb.chunk_mod = below;
                    cb.load_state = CHUNK_LIVE;
                    cb.light.finalized = 1;
                    cb.light.stale_clear( );
                    cb.light.pending_listed = 0;
                }
            }
        };
        const glm::dvec3 feet( 31.5, pad_floor_y + 1.0, 31.5 );
        const glm::dvec3 eye = feet + glm::dvec3( 0.0, PLAYER_EYE_HEIGHT, 0.0 );
        // Push the 2 s countdown over the edge so exactly one spawn cycle
        // (up to 4 attempts) runs per tick.
        auto fire = [&]( MobManager &mobs, const glm::dvec3 &pos, long world_time ) {
            mobs.spawn_ticks = 2 * UPS_RATE;
            MobTickInput in = { true, world_time, PLAYER_EYE_HEIGHT };
            mobs.tick( world, pos, &in );
        };
        auto count_type = []( const MobManager &mobs, MobType t ) {
            int n = 0;
            for ( const MobManager::Mob &m : mobs.mobs ) {
                n += m.type == t;
            }
            return n;
        };
        const long noon = DAY_LENGTH_TICKS / 4;
        const long midnight = DAY_LENGTH_TICKS / 2;

        // Netherrack grows zombified piglins — despawnable and standing on
        // the floor. Nether spawning ignores the overworld clock (the band
        // has no sky): noon and midnight both work.
        make_pad( NETHERRACK );
        {
            MobManager mobs;
            for ( int i = 0; i < 15 && count_type( mobs, MOB_ZOMBIFIED_PIGLIN ) == 0; i++ ) {
                fire( mobs, eye, noon );
            }
            check_bool( "spawner: netherrack grows piglins at noon", count_type( mobs, MOB_ZOMBIFIED_PIGLIN ) > 0 );
            check_bool( "spawner: withers refuse netherrack", count_type( mobs, MOB_WITHER_SKELETON ) == 0 );
            bool flags = true, on_floor = true;
            for ( const MobManager::Mob &m : mobs.mobs ) {
                flags &= m.despawnable == 1 && m.persistent == 0;
                on_floor &= fabs( m.pos.y - ( pad_floor_y + 1.0 ) ) < 0.01;
            }
            check_bool( "spawner: piglins despawnable, on the floor", flags && on_floor );
        }
        {
            MobManager mobs;
            for ( int i = 0; i < 15 && count_type( mobs, MOB_ZOMBIFIED_PIGLIN ) == 0; i++ ) {
                fire( mobs, eye, midnight );
            }
            check_bool( "spawner: netherrack grows piglins at midnight", count_type( mobs, MOB_ZOMBIFIED_PIGLIN ) > 0 );
        }

        // Fortress brick grows wither skeletons only — the piglin's
        // netherrack/nylium list rejects it.
        {
            make_pad( NETHER_BRICK );
            MobManager mobs;
            for ( int i = 0; i < 15 && mobs.mobs.empty( ); i++ ) {
                fire( mobs, eye, midnight );
            }
            check_bool( "spawner: brick grows wither skeletons", count_type( mobs, MOB_WITHER_SKELETON ) > 0 );
            check_bool( "spawner: brick rejects piglins",
                        count_type( mobs, MOB_ZOMBIFIED_PIGLIN ) == 0 && mobs.mobs.size( ) == static_cast<size_t>( count_type( mobs, MOB_WITHER_SKELETON ) ) );
        }

        // Blackstone (basalt delta / basalt plains floors) grows piglins —
        // the field report was zero spawns over a blackstone surface.
        {
            make_pad( BLACKSTONE );
            MobManager mobs;
            for ( int i = 0; i < 15 && count_type( mobs, MOB_ZOMBIFIED_PIGLIN ) == 0; i++ ) {
                fire( mobs, eye, midnight );
            }
            check_bool( "spawner: blackstone grows piglins", count_type( mobs, MOB_ZOMBIFIED_PIGLIN ) > 0 );
        }

        // A floor neither type accepts grows nothing at all.
        {
            make_pad( GRASS );
            MobManager mobs;
            for ( int i = 0; i < 10; i++ ) {
                fire( mobs, eye, midnight );
            }
            check_bool( "spawner: no nether type takes grass", mobs.mobs.empty( ) );
            make_pad( NETHERRACK ); // restore for the tests below
        }

        // The dimension mob_cap (nether: 24) bounds despawnable spawns.
        {
            MobManager mobs;
            for ( int i = 0; i < 24; i++ ) {
                mobs.spawn( MOB_ZOMBIFIED_PIGLIN, feet + glm::dvec3( 1.0, 0.0, 1.0 ), 0.0f, 0 );
                mobs.mobs.back( ).despawnable = 1;
            }
            for ( int i = 0; i < 10; i++ ) {
                fire( mobs, eye, midnight );
            }
            check_bool( "spawner: full mob_cap blocks new spawns", mobs.mobs.size( ) == 24 );
        }

        // The population builds up under the cap over successive cycles.
        {
            MobManager mobs;
            for ( int i = 0; i < 60 && mobs.mobs.size( ) < 24; i++ ) {
                fire( mobs, eye, midnight );
            }
            check_bool( "spawner: population reaches the nether cap", mobs.mobs.size( ) == 24 );
        }

        // Hovering too high: the ring scan only reaches ~63 blocks below the
        // feet — a flyer well above the floor gets no spawns.
        {
            MobManager mobs;
            const glm::dvec3 high_eye = eye + glm::dvec3( 0.0, 90.0, 0.0 );
            for ( int i = 0; i < 10; i++ ) {
                fire( mobs, high_eye, midnight );
            }
            check_bool( "spawner: no floor in the scan window", mobs.mobs.empty( ) );
        }

        // Despawn rules: a despawnable 70 blocks out is removed on the next
        // tick; a non-despawnable at the same range stays.
        {
            MobManager mobs;
            mobs.spawn( MOB_ZOMBIFIED_PIGLIN, feet + glm::dvec3( 70.0, 0.0, 0.0 ), 0.0f, 0 );
            mobs.mobs.back( ).despawnable = 1;
            mobs.spawn( MOB_ZOMBIFIED_PIGLIN, feet + glm::dvec3( 75.0, 0.0, 0.0 ), 0.0f, 0 );
            mobs.tick( world, eye );
            check_bool( "despawnable: removed past 64 blocks",
                        mobs.mobs.size( ) == 1 && mobs.mobs[ 0 ].despawnable == 0 );
        }

        // Multiplayer: the spawner only places into chunks the client owns —
        // a player holding no OWNER roles in the nether sees no spawns.
        {
            Multiplayer mp;
            NetEntities net( &mp );
            MobManager mobs;
            mobs.set_multiplayer_mode( true, &net );
            for ( int i = 0; i < 8; i++ ) {
                fire( mobs, eye, midnight );
            }
            check_bool( "spawner MP: no owner roles -> no spawns", mobs.mobs.empty( ) );
            for ( int cx = -1; cx <= 1; cx++ ) {
                for ( int cz = -1; cz <= 1; cz++ ) {
                    net.test_set_role( glm::ivec3( cx, -40, cz ), NET_ROLE_OWNER );
                }
            }
            for ( int i = 0; i < 15 && mobs.mobs.empty( ); i++ ) {
                fire( mobs, eye, midnight );
            }
            check_bool( "spawner MP: owned chunks accept spawns", !mobs.mobs.empty( ) );
        }
    }

    // --- 32: leaves are never a spawn floor ---------------------------------
    {
        // Fresh-chunk roll: find a chunk pos whose plain grass floor emits a
        // herd, then rebuild it with a leaf canopy over the grass — the scan
        // passes through the leaves and the herd still lands on the grass.
        Chunk roll_chunk;
        glm::ivec3 herd_pos( -1 );
        const int floor_y = 10;
        auto fill = []( Chunk &c, const glm::ivec3 &pos, BlockID floor_id, bool canopy ) {
            c.chunk_pos = pos;
            c.cells = chunk_alloc_cells( );
            for ( int cx = 0; cx < CHUNK_SIZE_X; cx++ ) {
                for ( int cz = 0; cz < CHUNK_SIZE_Z; cz++ ) {
                    c.cells[ Chunk::get_index_from_coords( glm::ivec3( cx, floor_y, cz ) ) ] = block_cell_pack( floor_id, 0, 0, 0 );
                    if ( canopy ) {
                        c.cells[ Chunk::get_index_from_coords( glm::ivec3( cx, floor_y + 4, cz ) ) ] = block_cell_pack( OAK_LEAVES, 0, 0, 0 );
                        c.cells[ Chunk::get_index_from_coords( glm::ivec3( cx, floor_y + 5, cz ) ) ] = block_cell_pack( OAK_LEAVES, 0, 0, 0 );
                    }
                }
            }
            c.sidecars.mobs.clear( );
        };
        for ( int x = 0; x < 64 && herd_pos.x < 0; x++ ) {
            fill( roll_chunk, glm::ivec3( x, 0, 0 ), GRASS, false );
            if ( roll_chunk.spawn_mobs( ) ) {
                herd_pos = glm::ivec3( x, 0, 0 );
            } else {
                chunk_free_cells( roll_chunk.cells );
                roll_chunk.cells = nullptr;
            }
        }
        check_bool( "leaves: found a herd chunk", herd_pos.x >= 0 );
        if ( herd_pos.x >= 0 ) {
            fill( roll_chunk, herd_pos, GRASS, true );
            check_bool( "leaves: canopy over grass still rolls", roll_chunk.spawn_mobs( ) );
            bool under_canopy = !roll_chunk.sidecars.mobs.empty( );
            for ( const MobFileRecord &rec : roll_chunk.sidecars.mobs ) {
                under_canopy &= fabs( rec.y - ( floor_y + 1.0 ) ) < 0.01;
            }
            check_bool( "leaves: herd stands on the grass, not the canopy", under_canopy );
            chunk_free_cells( roll_chunk.cells );
            roll_chunk.cells = nullptr;
            // A pure leaf floor has no spawn floor at all — nothing rolls.
            fill( roll_chunk, herd_pos, OAK_LEAVES, false );
            check_bool( "leaves: leaf floor rolls nothing", !roll_chunk.spawn_mobs( ) && roll_chunk.sidecars.mobs.empty( ) );
            chunk_free_cells( roll_chunk.cells );
            roll_chunk.cells = nullptr;
        }

        // Night spawner: an overworld pad far from the other tests' edits.
        // A leaf slab over air yields no floor anywhere (nothing spawns);
        // leaves over grass spawn on the grass under the canopy.
        const int pad_floor_y = 10; // overworld band: chunk y 0 * CHUNK_SIZE_Y + 10
        auto make_leaf_pad = [&]( BlockID floor_id, bool canopy ) {
            for ( int cx = 9; cx <= 11; cx++ ) {
                for ( int cz = 9; cz <= 11; cz++ ) {
                    const glm::ivec3 cp( cx, 0, cz );
                    Chunk &c = world.chunkLoader.chunkArray[ chunk_slot_from_pos( cp ) ];
                    if ( c.cells != nullptr ) {
                        chunk_free_cells( c.cells );
                    }
                    c.cells = chunk_alloc_cells( );
                    c.chunk_pos = cp;
                    c.chunk_mod = cp;
                    c.load_state = CHUNK_LIVE;
                    c.light.finalized = 1;
                    c.light.stale_clear( );
                    c.light.pending_listed = 0;
                    // light_settled_at demands the y-1 neighbour too (the
                    // feet cell's local y is 11 < LIGHT_MAX_LEVEL): a live
                    // all-air chunk — cells stay nullptr.
                    const glm::ivec3 below( cx, -1, cz );
                    Chunk &cb = world.chunkLoader.chunkArray[ chunk_slot_from_pos( below ) ];
                    if ( cb.cells != nullptr ) {
                        chunk_free_cells( cb.cells );
                        cb.cells = nullptr;
                    }
                    cb.chunk_pos = below;
                    cb.chunk_mod = below;
                    cb.load_state = CHUNK_LIVE;
                    cb.light.finalized = 1;
                    cb.light.stale_clear( );
                    cb.light.pending_listed = 0;
                    for ( int x = 0; x < CHUNK_SIZE_X; x++ ) {
                        for ( int z = 0; z < CHUNK_SIZE_Z; z++ ) {
                            c.cells[ Chunk::get_index_from_coords( glm::ivec3( x, 10, z ) ) ] = block_cell_pack( floor_id, 0, 0, 0 );
                            if ( canopy ) {
                                c.cells[ Chunk::get_index_from_coords( glm::ivec3( x, 14, z ) ) ] = block_cell_pack( OAK_LEAVES, 0, 0, 0 );
                            }
                        }
                    }
                }
            }
        };
        const glm::dvec3 leaf_feet( 651.5, pad_floor_y + 1.0, 651.5 );
        const glm::dvec3 leaf_eye = leaf_feet + glm::dvec3( 0.0, PLAYER_EYE_HEIGHT, 0.0 );
        const long midnight = DAY_LENGTH_TICKS / 2;
        auto fire_leaf = [&]( MobManager &mobs ) {
            mobs.spawn_ticks = 2 * UPS_RATE;
            MobTickInput in = { true, midnight, PLAYER_EYE_HEIGHT };
            mobs.tick( world, leaf_eye, &in );
        };
        {
            make_leaf_pad( OAK_LEAVES, false );
            MobManager mobs;
            for ( int i = 0; i < 10; i++ ) {
                fire_leaf( mobs );
            }
            check_bool( "leaves: no spawns on a leaf floor", mobs.mobs.empty( ) );
        }
        {
            make_leaf_pad( GRASS, true );
            MobManager mobs;
            for ( int i = 0; i < 20 && mobs.mobs.empty( ); i++ ) {
                fire_leaf( mobs );
            }
            bool on_grass = !mobs.mobs.empty( );
            for ( const MobManager::Mob &m : mobs.mobs ) {
                on_grass &= fabs( m.pos.y - ( pad_floor_y + 1.0 ) ) < 0.01;
            }
            check_bool( "leaves: spawns under the canopy land on grass", on_grass );
        }
    }

    // --- 33: light_settled_at predicate + spawner unsettled gate -----------
    {
        // 3x3x3 finalized LIVE pad centered on chunk (20,0,20) — a region no
        // other test touches. Cells stay nullptr (live all-air chunks): the
        // predicate only reads load/light bookkeeping.
        auto settle_chunk = [&]( const glm::ivec3 &cp ) -> Chunk & {
            Chunk &c = world.chunkLoader.chunkArray[ chunk_slot_from_pos( cp ) ];
            if ( c.cells != nullptr ) {
                chunk_free_cells( c.cells );
                c.cells = nullptr;
            }
            c.chunk_pos = cp;
            c.chunk_mod = cp;
            c.load_state = CHUNK_LIVE;
            c.light.finalized = 1;
            c.light.stale_clear( );
            c.light.pending_listed = 0;
            return c;
        };
        for ( int dy = -1; dy <= 1; dy++ ) {
            for ( int dx = -1; dx <= 1; dx++ ) {
                for ( int dz = -1; dz <= 1; dz++ ) {
                    settle_chunk( glm::ivec3( 20 + dx, dy, 20 + dz ) );
                }
            }
        }
        auto clear_cols = [&]( int x0, int x1, int z0, int z1 ) {
            for ( int cx = x0; cx <= x1; cx++ ) {
                for ( int cz = z0; cz <= z1; cz++ ) {
                    const int idx = light_col_lock_index( cx, cz );
                    light_col_incident[ idx ].store( 0, std::memory_order_relaxed );
                    light_col_locks[ idx ].store( 0, std::memory_order_relaxed );
                }
            }
        };
        clear_cols( 19, 21, 19, 21 );

        ChunkLoader &cl = world.chunkLoader;
        Chunk &center = cl.chunkArray[ chunk_slot_from_pos( glm::ivec3( 20, 0, 20 ) ) ];
        Chunk &west = cl.chunkArray[ chunk_slot_from_pos( glm::ivec3( 19, 0, 20 ) ) ];
        // Chunk-interior feet cell: ≥16 from every face, so only the
        // containing chunk can hold a light source that reaches it.
        const glm::ivec3 mid_cell( 20 * CHUNK_SIZE_X + 31, 31, 20 * CHUNK_SIZE_Z + 31 );
        // Edge cell: local x 5 < LIGHT_MAX_LEVEL+1, so the x-1 neighbour is
        // in light reach.
        const glm::ivec3 edge_cell( 20 * CHUNK_SIZE_X + 5, 31, 20 * CHUNK_SIZE_Z + 31 );
        check_bool( "light_settled: converged pad settles", cl.light_settled_at( mid_cell ) );

        center.light.finalized = 0;
        check_bool( "light_settled: unfinalized feet chunk refuses", !cl.light_settled_at( mid_cell ) );
        center.light.finalized = 1;

        west.light.finalized = 0;
        check_bool( "light_settled: in-reach neighbour unfinalized refuses", !cl.light_settled_at( edge_cell ) );
        check_bool( "light_settled: out-of-reach neighbour unfinalized passes", cl.light_settled_at( mid_cell ) );
        west.light.finalized = 1;

        center.light.pending_listed = 1;
        check_bool( "light_settled: pending-diff feet chunk refuses", !cl.light_settled_at( mid_cell ) );
        center.light.pending_listed = 0;

        const int mid_idx = light_col_lock_index( 20, 20 );
        light_col_incident[ mid_idx ].fetch_add( 1, std::memory_order_relaxed );
        check_bool( "light_settled: queued seeds on the column refuse", !cl.light_settled_at( mid_cell ) );
        light_col_incident[ mid_idx ].fetch_sub( 1, std::memory_order_relaxed );

        center.light.stale_set( );
        check_bool( "light_settled: stale feet chunk refuses", !cl.light_settled_at( mid_cell ) );
        center.light.stale_clear( );
        check_bool( "light_settled: settles again after restore", cl.light_settled_at( mid_cell ) );
    }

    // --- 34: spawner refuses unfinalized light, even under open sky ---------
    {
        // The original bug: CHUNK_LIVE publishes before the finalize job
        // runs, so light_raw reads sky=0 and noon meadows spawned hostiles.
        // An open-sky overworld pad (chunks 13..15 x 13..15, grass floor at
        // local y=10, y-1 layer for the settle reach) with every in-reach
        // chunk LIVE but finalized=0 must produce zero spawns and count
        // light_unsettled.
        auto sky_chunk = [&]( const glm::ivec3 &cp ) -> Chunk & {
            Chunk &c = world.chunkLoader.chunkArray[ chunk_slot_from_pos( cp ) ];
            if ( c.cells != nullptr ) {
                chunk_free_cells( c.cells );
                c.cells = nullptr;
            }
            c.chunk_pos = cp;
            c.chunk_mod = cp;
            c.load_state = CHUNK_LIVE;
            c.light.stale_clear( );
            c.light.pending_listed = 0;
            return c;
        };
        for ( int cx = 13; cx <= 15; cx++ ) {
            for ( int cz = 13; cz <= 15; cz++ ) {
                Chunk &c = sky_chunk( glm::ivec3( cx, 0, cz ) );
                c.cells = chunk_alloc_cells( );
                for ( int x = 0; x < CHUNK_SIZE_X; x++ ) {
                    for ( int z = 0; z < CHUNK_SIZE_Z; z++ ) {
                        c.cells[ Chunk::get_index_from_coords( glm::ivec3( x, 10, z ) ) ] = block_cell_pack( GRASS, 0, 0, 0 );
                    }
                }
                sky_chunk( glm::ivec3( cx, -1, cz ) ); // y-1 settle reach
            }
        }
        auto set_pad_finalized = [&]( int v ) {
            for ( int cx = 13; cx <= 15; cx++ ) {
                for ( int cz = 13; cz <= 15; cz++ ) {
                    Chunk &c = world.chunkLoader.chunkArray[ chunk_slot_from_pos( glm::ivec3( cx, 0, cz ) ) ];
                    c.light.finalized = v;
                    // Finalized + open sky: the uniform volume reads full
                    // daylight (v == 0 stands in for an unlit nether field).
                    c.light.uniform = v ? static_cast<unsigned short>( LIGHT_RAW_MAX << 8 ) : 0;
                    world.chunkLoader.chunkArray[ chunk_slot_from_pos( glm::ivec3( cx, -1, cz ) ) ].light.finalized = v;
                }
            }
        };
        set_pad_finalized( 0 );
        const glm::dvec3 sky_eye( 14 * CHUNK_SIZE_X + 31.5, 11.0 + PLAYER_EYE_HEIGHT, 14 * CHUNK_SIZE_Z + 31.5 );
        const long noon = DAY_LENGTH_TICKS / 4;
        MobManager mobs;
        MobTickInput in = { true, noon, PLAYER_EYE_HEIGHT };
        for ( int i = 0; i < 15; i++ ) {
            mobs.spawn_ticks = 2 * UPS_RATE;
            mobs.tick( world, sky_eye, &in );
        }
        check_bool( "spawner: unfinalized light blocks noon spawns",
                    mobs.mobs.empty( ) && mobs.spawner_diag( ).light_unsettled > 0 );
        // Once light is final, the daylight gate — not the settled gate —
        // keeps the meadow mob-free (the uniform volume now reads full
        // sky).
        set_pad_finalized( 1 );
        for ( int i = 0; i < 15; i++ ) {
            mobs.spawn_ticks = 2 * UPS_RATE;
            mobs.tick( world, sky_eye, &in );
        }
        check_bool( "spawner: finalized open sky still refuses at noon",
                    mobs.mobs.empty( ) && mobs.spawner_diag( ).too_bright > 0 );
    }

    return failures;
}

