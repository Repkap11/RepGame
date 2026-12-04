// test_sim_authority — the multiplayer "chunk OWNER simulates" gate
// (sim_authority.hpp). Singleplayer owns everything; in multiplayer a
// queued event whose target cell sits in a chunk this client doesn't
// own is dropped at drain time (releasing its dedupe slot), player-intent
// writes still apply on foreign chunks, scheduling helpers no-op on
// foreign cells, and the settle never writes foreign cells.
#include "common/game/game_state.hpp"
#include "common/multiplayer.hpp"
#include "common/net_entities.hpp"
#include "common/sim_authority.hpp"
#include "common/BlockUpdateQueue.hpp"
#include "common/block_update_events/PlayerBlockPlacedEvent.hpp"
#include "common/block_update_events/RepeaterEvent.hpp"
#include "common/block_update_events/FluidUpdateEvent.hpp"
#include "common/block_update_events/BlockNextToChangeEvent.hpp"
#include "common/block_update_events/DoorEvent.hpp"
#include "common/block_update_events/FallingBlockEvent.hpp"
#include "common/block_update_events/LeafDecayEvent.hpp"
#include "common/block_update_events/PistonEvent.hpp"
#include "common/block_update_events/PressurePlateEvent.hpp"
#include "common/block_update_events/TntExplodeEvent.hpp"
#include "common/block_update_events/ObserverEvent.hpp"
#include "common/observer.hpp"
#include "common/block.hpp"
#include "common/block_update_events/redstone_settle.hpp"
#include "common/block_update_events/redstone_persist.hpp"
#include "common/block_update_events/schedule.hpp"
#include "common/constants_player.hpp"
#include "common/constants_redstone.hpp"
#include "test_util.hpp"
#include <glm/glm.hpp>
#include <vector>

int test_sim_authority( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    int failures = 0;
    // Pretend the session is connected (multiplayer_mode latches on
    // ever_connected) so role grants drive sim_owns_cell.
    const auto fake_multiplayer = []( RepGameState &gs ) {
        gs.multiplayer.hostname = "simauthority.test";
        gs.multiplayer.ever_connected = true;
    };
    const auto check_bool = [ &failures ]( const char *name, bool cond ) {
        pr_test( "  %-55s %s", name, cond ? "PASS" : "FAIL" );
        if ( !cond ) {
            failures++;
        }
    };
    const glm::ivec3 owned_chunk( 0, 0, 0 );
    const glm::ivec3 foreign_chunk( 1, 0, 0 );
    const glm::ivec3 owned_pos( 10, 10, 10 );   // x in [0,62) -> chunk 0
    const glm::ivec3 foreign_pos( 70, 10, 10 ); // x in [62,124) -> chunk 1
    const BlockState stone = { STONE, 0, 0, STONE, 0 };

    // --- sim_owns_cell predicate ---
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 0, 0, 0 );
        test_setup_world( gs.world );
        test_setup_chunk( gs.world, foreign_chunk );
        check_bool( "SP: owns every cell", sim_owns_cell( gs, owned_pos ) && sim_owns_cell( gs, foreign_pos ) );
        fake_multiplayer( gs );
        check_bool( "MP: no roles -> owns nothing",
                    !sim_owns_cell( gs, owned_pos ) && !sim_owns_cell( gs, foreign_pos ) );
        gs.multiplayer.entities.test_set_role( owned_chunk, NET_ROLE_OWNER );
        check_bool( "MP: owns only the granted chunk",
                    sim_owns_cell( gs, owned_pos ) && !sim_owns_cell( gs, foreign_pos ) );
        gs.multiplayer.entities.test_set_role( foreign_chunk, NET_ROLE_VIEWER );
        check_bool( "MP: VIEWER does not own", !sim_owns_cell( gs, foreign_pos ) );
        delete &gs;
    }

    // --- drain gate: non-owned events drop, intent runs ---
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 0, 0, 0 );
        test_setup_world( gs.world );
        test_setup_chunk( gs.world, foreign_chunk );
        fake_multiplayer( gs );
        gs.multiplayer.entities.test_set_role( owned_chunk, NET_ROLE_OWNER );

        const glm::ivec3 intent_pos = foreign_pos + glm::ivec3( 0, 1, 0 );
        const glm::ivec3 plain_pos = foreign_pos + glm::ivec3( 0, 2, 0 );
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, intent_pos, stone, false,
                                                                    BreakDrops::None, BreakDebris::None, true );
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, plain_pos, stone, false );
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, owned_pos, stone, false );
        test_run_game_ticks( gs, 2 );
        check_bool( "PlayerBlockPlacedEvent: intent applies on a foreign chunk",
                    gs.world.get_loaded_block( intent_pos ).id == STONE );
        check_bool( "PlayerBlockPlacedEvent: non-intent dropped on a foreign chunk",
                    gs.world.get_loaded_block( plain_pos ).id == AIR );
        check_bool( "PlayerBlockPlacedEvent: owned write applies", gs.world.get_loaded_block( owned_pos ).id == STONE );
        check_bool( "PlayerBlockPlacedEvent: foreign drop counted", gs.sim_events_dropped >= 1 );
        delete &gs;
    }

    // --- drop releases the dedupe slot ---
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 0, 0, 0 );
        test_setup_world( gs.world );
        fake_multiplayer( gs );
        // Foreign (role NONE): queue a RepeaterEvent by hand — scheduling
        // helpers won't insert foreign cells, but a queued event can
        // outlive an ownership flip, which is what the drain gate covers.
        gs.blockUpdateQueue.addBlockUpdate<RepeaterEvent>( gs.tick_number, owned_pos );
        gs.pending_repeater_ticks.insert( owned_pos );
        test_run_game_ticks( gs, 2 );
        check_bool( "RepeaterEvent: drop releases the dedupe slot", gs.pending_repeater_ticks.empty( ) );
        check_bool( "RepeaterEvent: foreign drop counted", gs.sim_events_dropped >= 1 );
        delete &gs;
    }

    // --- ObserverEvent: drop releases the dedupe slot ---
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 0, 0, 0 );
        test_setup_world( gs.world );
        fake_multiplayer( gs );
        gs.redstoneQueue.addBlockUpdate<ObserverEvent>( redstone_tick_now( gs ), owned_pos );
        gs.pending_observer_ticks.insert( owned_pos );
        test_run_game_ticks( gs, 2 );
        check_bool( "ObserverEvent: drop releases the dedupe slot", gs.pending_observer_ticks.empty( ) );
        check_bool( "ObserverEvent: foreign drop counted", gs.sim_events_dropped >= 1 );
        delete &gs;
    }

    // --- scheduling helpers no-op on foreign cells ---
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 0, 0, 0 );
        test_setup_world( gs.world );
        test_setup_chunk( gs.world, foreign_chunk );
        fake_multiplayer( gs );
        gs.multiplayer.entities.test_set_role( owned_chunk, NET_ROLE_OWNER );

        const BlockState water = { WATER, 0, 0, WATER, 0 };
        gs.world.set_loaded_block( owned_pos, water );
        gs.world.set_loaded_block( foreign_pos, water );
        fluid_schedule_update( gs, owned_pos );
        fluid_schedule_update( gs, foreign_pos );
        check_bool( "fluid schedule: owned queued, foreign skipped",
                    gs.pending_fluid_updates.count( owned_pos ) == 1 &&
                        gs.pending_fluid_updates.count( foreign_pos ) == 0 );
        repeater_schedule_update( gs, foreign_pos );
        check_bool( "repeater schedule: foreign skipped", gs.pending_repeater_ticks.empty( ) );
        observer_schedule_pulse( gs, foreign_pos );
        check_bool( "observer schedule: foreign skipped", gs.pending_observer_ticks.empty( ) );
        delete &gs;
    }

    // --- settle never writes foreign cells ---
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 0, 0, 0 );
        test_setup_world( gs.world );
        test_setup_chunk( gs.world, foreign_chunk );
        fake_multiplayer( gs );
        gs.multiplayer.entities.test_set_role( owned_chunk, NET_ROLE_OWNER );
        World &world = gs.world;

        // Powered dust line in each chunk: source + 2 dust cells. In the
        // owned chunk the settle lights the wire; in the foreign chunk the
        // seed is skipped, so the dust stays dark even though power reaches
        // it topologically.
        const glm::ivec3 o_src( 4, 11, 4 ), o_d1( 5, 11, 4 ), o_d2( 6, 11, 4 );
        const glm::ivec3 f_src( 70, 11, 4 ), f_d1( 71, 11, 4 ), f_d2( 72, 11, 4 );
        for ( const glm::ivec3 p : { o_src, o_d1, o_d2, f_src, f_d1, f_d2 } ) {
            world.set_loaded_block( p + glm::ivec3( 0, -1, 0 ), stone );
        }
        const BlockState rblock = { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 };
        const BlockState dust = { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 };
        world.set_loaded_block( o_src, rblock );
        world.set_loaded_block( o_d1, dust );
        world.set_loaded_block( o_d2, dust );
        world.set_loaded_block( f_src, rblock );
        world.set_loaded_block( f_d1, dust );
        world.set_loaded_block( f_d2, dust );
        redstone_note_write( gs, o_src );
        redstone_note_write( gs, f_src );
        redstone_settle( gs );
        check_bool( "settle powered the owned wire",
                    world.get_loaded_block( o_d1 ).current_redstone_power > 0 );
        check_bool( "settle skipped the foreign wire",
                    world.get_loaded_block( f_d1 ).current_redstone_power == 0 );
        check_bool( "foreign source kept its stored state",
                    world.get_loaded_block( f_src ).id == REDSTONE_BLOCK );
        delete &gs;
    }

    // A connected-session state with chunk (0,0,0) OWNER and (1,0,0)
    // VIEWER — the standard owned/foreign pair for the checks below.
    const auto fresh_mp = [ & ]( ) -> RepGameState & {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 0, 0, 0 );
        test_setup_world( gs.world );
        test_setup_chunk( gs.world, foreign_chunk );
        fake_multiplayer( gs );
        gs.multiplayer.entities.test_set_role( owned_chunk, NET_ROLE_OWNER );
        gs.multiplayer.entities.test_set_role( foreign_chunk, NET_ROLE_VIEWER );
        return gs;
    };
    // Snapshot of block ids in the r-cube around center, for "nothing in
    // the foreign chunk changed" assertions.
    const auto snapshot_box = [ ]( World &world, const glm::ivec3 &center, const int r ) {
        std::vector<BlockID> ids;
        for ( int dx = -r; dx <= r; dx++ ) {
            for ( int dy = -r; dy <= r; dy++ ) {
                for ( int dz = -r; dz <= r; dz++ ) {
                    ids.push_back( world.get_loaded_block( center + glm::ivec3( dx, dy, dz ) ).id );
                }
            }
        }
        return ids;
    };

    // --- sim_write_block: the write+relay helper states its authority ---
    {
        // Singleplayer owns every cell — every authority writes.
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        gs.camera.pos = glm::dvec3( 0, 0, 0 );
        test_setup_world( gs.world );
        test_setup_chunk( gs.world, foreign_chunk );
        const glm::ivec3 p( 4, 12, 4 );
        bool sp_ok = true;
        for ( int a = 0; a < 4; a++ ) {
            const glm::ivec3 cell = p + glm::ivec3( a, 0, 0 );
            sp_ok &= sim_write_block( gs, cell, stone, static_cast<SimWrite>( a ), 0 ) && gs.world.get_loaded_block( cell ).id == STONE;
        }
        check_bool( "sim_write_block: SP writes under every authority", sp_ok );
        fake_multiplayer( gs );
        gs.multiplayer.entities.test_set_role( owned_chunk, NET_ROLE_OWNER );
        gs.multiplayer.entities.test_set_role( foreign_chunk, NET_ROLE_VIEWER );
        check_bool( "sim_write_block: MP Owner writes an owned cell",
                    sim_write_block( gs, owned_pos, stone, SimWrite::Owner, 0 ) && gs.world.get_loaded_block( owned_pos ).id == STONE );
        check_bool( "sim_write_block: MP Owner refuses a foreign cell",
                    !sim_write_block( gs, foreign_pos, stone, SimWrite::Owner, 0 ) && gs.world.get_loaded_block( foreign_pos ).id == AIR );
        bool foreign_ok = true;
        for ( const SimWrite a : { SimWrite::Intent, SimWrite::BodySim, SimWrite::Structure } ) {
            const glm::ivec3 cell = foreign_pos + glm::ivec3( 0, a == SimWrite::Intent ? 1 : a == SimWrite::BodySim ? 2 : 3, 0 );
            foreign_ok &= sim_write_block( gs, cell, stone, a, 0 ) && gs.world.get_loaded_block( cell ).id == STONE;
        }
        check_bool( "sim_write_block: Intent/BodySim/Structure write foreign cells", foreign_ok );
        delete &gs;
    }

    // --- per-event matrix: RepeaterEvent (owner) ---
    {
        RepGameState &gs = fresh_mp( );
        World &world = gs.world;
        // Lone unpowered repeaters — an RepeaterEvent on one pulses it ON
        // even without input (MC DiodeBlock.tick).
        const glm::ivec3 o_rep( 10, 11, 20 ), f_rep( 70, 11, 20 );
        const BlockState rep = { REPEATER, 0, 0, REPEATER, 0 };
        world.set_loaded_block( o_rep, rep );
        world.set_loaded_block( f_rep, rep );
        gs.blockUpdateQueue.addBlockUpdate<RepeaterEvent>( gs.tick_number, o_rep );
        const std::vector<BlockID> f_before = snapshot_box( world, f_rep, 2 );
        const long dropped0 = gs.sim_events_dropped;
        gs.blockUpdateQueue.addBlockUpdate<RepeaterEvent>( gs.tick_number, f_rep );
        test_run_redstone_ticks( gs, 4 );
        // The event visibly acted: the cell changed (the re-armed off pulse
        // may already have landed — either way it's no longer the seed).
        check_bool( "RepeaterEvent: owned control acted on the cell", !BlockStates_equal( world.get_loaded_block( o_rep ), rep ) );
        check_bool( "RepeaterEvent: foreign target untouched", snapshot_box( world, f_rep, 2 ) == f_before );
        check_bool( "RepeaterEvent: foreign drop counted", gs.sim_events_dropped > dropped0 );
        delete &gs;
    }

    // --- per-event matrix: PressurePlateEvent (presser-simulated intent) ---
    {
        RepGameState &gs = fresh_mp( );
        World &world = gs.world;
        const glm::ivec3 plate( 70, 11, 10 );
        world.set_loaded_block( plate + glm::ivec3( 0, -1, 0 ), stone );
        world.set_loaded_block( plate, { STONE_PRESSURE_PLATE, 0, 0, STONE_PRESSURE_PLATE, 0 } );
        gs.camera.pos = glm::dvec3( 70.5, 11.0 + PLAYER_EYE_HEIGHT, 10.5 );
        gs.camera.eye_height = PLAYER_EYE_HEIGHT;
        gs.camera.player_height = PLAYER_HEIGHT;
        gs.watched_pressure_plates.insert( plate );
        gs.blockUpdateQueue.addBlockUpdate<PressurePlateEvent>( gs.tick_number, plate );
        test_run_redstone_ticks( gs, 2 );
        check_bool( "PressurePlateEvent: intent presses on a foreign chunk",
                    world.get_loaded_block( plate ).current_redstone_power == 15 );
        // Step off: the recheck chain releases the plate and unwatches it.
        gs.camera.pos.y += 10.0;
        test_run_redstone_ticks( gs, PRESSURE_PLATE_RECHECK_GT + 4 );
        check_bool( "PressurePlateEvent: foreign release applies", world.get_loaded_block( plate ).current_redstone_power == 0 );
        check_bool( "PressurePlateEvent: watch slot released", gs.watched_pressure_plates.empty( ) );
        delete &gs;
    }

    // --- per-event matrix: PistonEvent (owner) ---
    {
        RepGameState &gs = fresh_mp( );
        World &world = gs.world;
        // Pistons (rot 0 faces +z) carrying stored power and backed by a
        // redstone block: the event reads the stored power and extends, then
        // the settle converges to the same power so nothing retracts.
        const glm::ivec3 o_pist( 10, 11, 10 ), f_pist( 70, 11, 10 );
        const BlockState powered_piston = { PISTON, 0, REDSTONE_SOURCE_POWER, PISTON, 0 };
        const BlockState rblock = { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 };
        world.set_loaded_block( o_pist, powered_piston );
        world.set_loaded_block( o_pist + glm::ivec3( 0, 0, -1 ), rblock );
        world.set_loaded_block( f_pist, powered_piston );
        world.set_loaded_block( f_pist + glm::ivec3( 0, 0, -1 ), rblock );
        redstone_note_write( gs, o_pist );
        redstone_note_write( gs, f_pist );
        const glm::ivec3 head_pos = o_pist + piston_facing_dir( world.get_loaded_block( o_pist ).rotation );
        const glm::ivec3 f_head = f_pist + piston_facing_dir( world.get_loaded_block( f_pist ).rotation );
        gs.blockUpdateQueue.addBlockUpdate<PistonEvent>( gs.tick_number, o_pist );
        const std::vector<BlockID> f_before = snapshot_box( world, f_pist, 3 );
        const long dropped0 = gs.sim_events_dropped;
        gs.blockUpdateQueue.addBlockUpdate<PistonEvent>( gs.tick_number, f_pist );
        test_run_game_ticks( gs, 2 );
        check_bool( "PistonEvent: owned control starts the move",
                    world.get_loaded_block( head_pos ).id == MOVING_PISTON && gs.piston_moves.count( head_pos ) == 1 );
        check_bool( "PistonEvent: foreign piston untouched",
                    snapshot_box( world, f_pist, 3 ) == f_before && gs.piston_moves.count( f_head ) == 0 );
        check_bool( "PistonEvent: foreign drop counted", gs.sim_events_dropped > dropped0 );
        delete &gs;
    }

    // --- per-event matrix: PistonLandEvent (owner) ---
    {
        RepGameState &gs = fresh_mp( );
        World &world = gs.world;
        // MOVING_PISTON cells with no side-table entry land on the spot via
        // the {display_id, rotation} fallback encoding.
        const glm::ivec3 o_cell( 10, 11, 10 ), f_cell( 70, 11, 10 );
        const BlockState moving = { MOVING_PISTON, 0, 0, STONE, 0 };
        world.set_loaded_block( o_cell, moving );
        world.set_loaded_block( f_cell, moving );
        gs.blockUpdateQueue.addBlockUpdate<PistonLandEvent>( gs.tick_number, o_cell );
        const std::vector<BlockID> f_before = snapshot_box( world, f_cell, 2 );
        const long dropped0 = gs.sim_events_dropped;
        // A stale side-table entry a dropped landing must release.
        RepGameState::PistonMove mv;
        mv.carried = stone;
        mv.base = f_cell;
        mv.body_id = 0;
        gs.piston_moves[ f_cell ] = mv;
        gs.blockUpdateQueue.addBlockUpdate<PistonLandEvent>( gs.tick_number, f_cell );
        test_run_game_ticks( gs, 2 );
        check_bool( "PistonLandEvent: owned control lands the carried block", world.get_loaded_block( o_cell ).id == STONE );
        check_bool( "PistonLandEvent: foreign cell stays MOVING_PISTON",
                    world.get_loaded_block( f_cell ).id == MOVING_PISTON && snapshot_box( world, f_cell, 2 ) == f_before );
        check_bool( "PistonLandEvent: drop releases the side-table entry", gs.piston_moves.empty( ) );
        check_bool( "PistonLandEvent: foreign drop counted", gs.sim_events_dropped > dropped0 );
        delete &gs;
    }

    // --- per-event matrix: LeafDecayEvent (owner) ---
    {
        RepGameState &gs = fresh_mp( );
        World &world = gs.world;
        // Natural leaves with no log support decay to air.
        const glm::ivec3 o_leaf( 10, 11, 10 ), f_leaf( 70, 11, 10 );
        const BlockState leaf = { OAK_LEAVES, 0, 0, OAK_LEAVES, 0 };
        world.set_loaded_block( o_leaf, leaf );
        world.set_loaded_block( f_leaf, leaf );
        gs.blockUpdateQueue.addBlockUpdate<LeafDecayEvent>( gs.tick_number, o_leaf );
        const std::vector<BlockID> f_before = snapshot_box( world, f_leaf, 2 );
        const long dropped0 = gs.sim_events_dropped;
        gs.pending_leaf_decay.insert( f_leaf );
        gs.blockUpdateQueue.addBlockUpdate<LeafDecayEvent>( gs.tick_number, f_leaf );
        test_run_game_ticks( gs, 3 );
        check_bool( "LeafDecayEvent: owned control pops the leaf", world.get_loaded_block( o_leaf ).id == AIR );
        check_bool( "LeafDecayEvent: foreign leaf untouched", snapshot_box( world, f_leaf, 2 ) == f_before );
        check_bool( "LeafDecayEvent: drop releases the dedupe slot", gs.pending_leaf_decay.empty( ) );
        check_bool( "LeafDecayEvent: foreign drop counted", gs.sim_events_dropped > dropped0 );
        delete &gs;
    }

    // --- per-event matrix: FluidUpdateEvent (owner) ---
    {
        RepGameState &gs = fresh_mp( );
        World &world = gs.world;
        // A water source with air below spills down on its update.
        const glm::ivec3 o_w( 10, 11, 10 ), f_w( 70, 11, 10 );
        const BlockState water = { WATER, 0, 0, WATER, 0 };
        world.set_loaded_block( o_w, water );
        world.set_loaded_block( f_w, water );
        gs.blockUpdateQueue.addBlockUpdate<FluidUpdateEvent>( gs.tick_number, o_w );
        const std::vector<BlockID> f_before = snapshot_box( world, f_w, 2 );
        const long dropped0 = gs.sim_events_dropped;
        gs.pending_fluid_updates.insert( f_w );
        gs.blockUpdateQueue.addBlockUpdate<FluidUpdateEvent>( gs.tick_number, f_w );
        test_run_game_ticks( gs, 3 );
        check_bool( "FluidUpdateEvent: owned control spreads down",
                    world.get_loaded_block( o_w + glm::ivec3( 0, -1, 0 ) ).id == WATER );
        check_bool( "FluidUpdateEvent: foreign water untouched", snapshot_box( world, f_w, 2 ) == f_before );
        // The dropped event's slot is gone (other entries are legit — the
        // owned flow's wakes re-arm their own cells).
        check_bool( "FluidUpdateEvent: drop releases the dedupe slot", !gs.pending_fluid_updates.count( f_w ) );
        check_bool( "FluidUpdateEvent: foreign drop counted", gs.sim_events_dropped > dropped0 );
        delete &gs;
    }

    // --- per-event matrix: FallingBlockEvent (owner) ---
    {
        RepGameState &gs = fresh_mp( );
        World &world = gs.world;
        // Sand over air releases as a falling body.
        const glm::ivec3 o_sand( 10, 11, 10 ), f_sand( 70, 11, 10 );
        const BlockState sand = { SAND, 0, 0, SAND, 0 };
        world.set_loaded_block( o_sand, sand );
        world.set_loaded_block( f_sand, sand );
        gs.blockUpdateQueue.addBlockUpdate<FallingBlockEvent>( gs.tick_number, o_sand );
        const std::vector<BlockID> f_before = snapshot_box( world, f_sand, 2 );
        const long dropped0 = gs.sim_events_dropped;
        gs.blockUpdateQueue.addBlockUpdate<FallingBlockEvent>( gs.tick_number, f_sand );
        test_run_game_ticks( gs, 2 );
        check_bool( "FallingBlockEvent: owned control releases the block", world.get_loaded_block( o_sand ).id == AIR );
        check_bool( "FallingBlockEvent: foreign sand untouched", snapshot_box( world, f_sand, 2 ) == f_before );
        check_bool( "FallingBlockEvent: foreign drop counted", gs.sim_events_dropped > dropped0 );
        delete &gs;
    }

    // --- per-event matrix: DoorEvent (TOGGLE intent / SYNC_POWER owner) ---
    {
        RepGameState &gs = fresh_mp( );
        World &world = gs.world;
        const BlockState floor_stone = stone;
        auto build_door = [ & ]( const glm::ivec3 &lower_pos ) {
            unsigned char lr, ur;
            door_rotations( 0, false, false, lr, ur );
            world.set_loaded_block( lower_pos + glm::ivec3( 0, -1, 0 ), floor_stone );
            world.set_loaded_block( lower_pos, { WOODEN_DOOR_LOWER, lr, 0, WOODEN_DOOR_LOWER, 0 } );
            world.set_loaded_block( lower_pos + glm::ivec3( 0, 1, 0 ), { WOODEN_DOOR_UPPER, ur, 0, WOODEN_DOOR_UPPER, 0 } );
        };
        // TOGGLE is the right-click path — intent, applies anywhere.
        const glm::ivec3 f_door( 70, 11, 10 );
        build_door( f_door );
        const unsigned char closed_rot = world.get_loaded_block( f_door ).rotation;
        gs.blockUpdateQueue.addBlockUpdate<DoorEvent>( gs.tick_number, f_door, DoorEvent::TOGGLE );
        test_run_game_ticks( gs, 2 );
        check_bool( "DoorEvent: TOGGLE intent applies on a foreign chunk",
                    world.get_loaded_block( f_door ).rotation != closed_rot );
        // SYNC_POWER follows redstone — owner work. Both doors powered:
        // the owner opens, the foreign event is dropped before it can.
        const glm::ivec3 o_door( 10, 11, 10 ), f_door2( 70, 20, 10 );
        build_door( o_door );
        build_door( f_door2 );
        for ( const glm::ivec3 p : { o_door, f_door2 } ) {
            BlockState ds = world.get_loaded_block( p );
            ds.current_redstone_power = REDSTONE_SOURCE_POWER;
            world.set_loaded_block( p, ds );
        }
        const unsigned char f2_closed = world.get_loaded_block( f_door2 ).rotation;
        const std::vector<BlockID> f2_before = snapshot_box( world, f_door2, 2 );
        const long dropped0 = gs.sim_events_dropped;
        gs.blockUpdateQueue.addBlockUpdate<DoorEvent>( gs.tick_number, o_door, DoorEvent::SYNC_POWER );
        gs.blockUpdateQueue.addBlockUpdate<DoorEvent>( gs.tick_number, f_door2, DoorEvent::SYNC_POWER );
        test_run_game_ticks( gs, 2 );
        check_bool( "DoorEvent: SYNC_POWER owned control rewrites the pair",
                    world.get_loaded_block( o_door ).rotation != closed_rot );
        check_bool( "DoorEvent: SYNC_POWER foreign untouched",
                    world.get_loaded_block( f_door2 ).rotation == f2_closed && snapshot_box( world, f_door2, 2 ) == f2_before );
        check_bool( "DoorEvent: foreign drop counted", gs.sim_events_dropped > dropped0 );
        delete &gs;
    }

    // --- per-event matrix: TntExplodeEvent (body-simulated) ---
    {
        RepGameState &gs = fresh_mp( );
        World &world = gs.world;
        const glm::ivec3 o_tnt( 10, 11, 10 ), f_tnt( 70, 11, 10 );
        const BlockState tnt = { TNT, 0, 0, TNT, 0 };
        for ( const glm::ivec3 p : { o_tnt, f_tnt } ) {
            world.set_loaded_block( p + glm::ivec3( 0, -1, 0 ), stone );
            world.set_loaded_block( p, tnt );
        }
        gs.blockUpdateQueue.addBlockUpdate<TntExplodeEvent>( gs.tick_number, o_tnt, 0, false );
        gs.blockUpdateQueue.addBlockUpdate<TntExplodeEvent>( gs.tick_number, f_tnt, 0, false );
        test_run_game_ticks( gs, 2 );
        check_bool( "TntExplodeEvent: owned control blasts", world.get_loaded_block( o_tnt ).id == AIR );
        // sim_allowed is the body-sim exemption: the blast runs on the
        // simulating client even when the cell is foreign.
        check_bool( "TntExplodeEvent: foreign blast still runs (body sim)", world.get_loaded_block( f_tnt ).id == AIR );
        delete &gs;
    }

    // --- per-event matrix: BlockNextToChangeEvent split (one cell owned) ---
    {
        RepGameState &gs = fresh_mp( );
        World &world = gs.world;
        // Unsupported torches either side of the x=62 border in one wake:
        // the owned cell's support check breaks it, the foreign cell's is
        // gated. BNTCE(pos,offset) -> block_pos=pos+offset, affecting=pos.
        const glm::ivec3 o_torch( 61, 11, 10 ), f_torch( 62, 11, 10 );
        const BlockState torch = { REDSTONE_TORCH, 0, 0, REDSTONE_TORCH, 0 };
        world.set_loaded_block( o_torch, torch ); // nothing below: can't survive
        world.set_loaded_block( f_torch, torch );
        gs.blockUpdateQueue.addBlockUpdate<BlockNextToChangeEvent>( gs.tick_number, f_torch, glm::ivec3( -1, 0, 0 ) );
        test_run_game_ticks( gs, 3 );
        check_bool( "BlockNextToChangeEvent: owned unsupported cell breaks", world.get_loaded_block( o_torch ).id == AIR );
        check_bool( "BlockNextToChangeEvent: foreign unsupported cell stays", world.get_loaded_block( f_torch ).id == REDSTONE_TORCH );

        // Torch power rewrite is scheduled only when the affecting cell is
        // owned: a torch atop a powered solid turns off. Owned rig and
        // foreign rig, woken so each torch is the affecting cell.
        const glm::ivec3 o_stone( 10, 10, 20 ), o_t2( 10, 11, 20 );
        const glm::ivec3 f_stone( 70, 10, 20 ), f_t2( 70, 11, 20 );
        const BlockState rblock = { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 };
        const BlockState lit_torch = { REDSTONE_TORCH, 0, REDSTONE_SOURCE_POWER, REDSTONE_TORCH, 0 };
        world.set_loaded_block( o_stone, stone );
        world.set_loaded_block( o_t2, lit_torch );
        world.set_loaded_block( o_stone + glm::ivec3( 1, 0, 0 ), rblock ); // hard-powers o_stone -> torch dies
        world.set_loaded_block( f_stone, stone );
        world.set_loaded_block( f_t2, lit_torch );
        world.set_loaded_block( f_stone + glm::ivec3( 1, 0, 0 ), rblock );
        // Seed the settle so the owned mount cell is actually powered — the
        // foreign mount stays dark (its owner would seed from the wake).
        redstone_note_write( gs, o_stone );
        redstone_note_write( gs, f_stone );
        test_run_game_ticks( gs, 1 );
        check_bool( "BlockNextToChangeEvent: owned mount powered", world.get_loaded_block( o_stone ).current_redstone_power > 0 );
        // affecting = the torch cell. The foreign wake is still admitted
        // (its block_pos o_t2 is owned) so the withheld rewrite exercises
        // the per-effect gate, not just the event gate.
        gs.blockUpdateQueue.addBlockUpdate<BlockNextToChangeEvent>( gs.tick_number, o_t2, glm::ivec3( 1, 0, 0 ) );
        gs.blockUpdateQueue.addBlockUpdate<BlockNextToChangeEvent>( gs.tick_number, f_t2, o_t2 - f_t2 );
        test_run_redstone_ticks( gs, REDSTONE_TORCH_DELAY_GT + 4 );
        check_bool( "BlockNextToChangeEvent: owned torch rewrite scheduled", world.get_loaded_block( o_t2 ).current_redstone_power == 0 );
        check_bool( "BlockNextToChangeEvent: foreign torch rewrite withheld", world.get_loaded_block( f_t2 ).current_redstone_power == 15 );
        delete &gs;
    }

    // --- grass spread never writes a foreign chunk -------------------------
    {
        RepGameState &gs = fresh_mp( );
        World &world = gs.world;
        // Grass on the owned side of the x=62 border; its only spread
        // candidates are dirt in the foreign chunk (spread reaches +-1 xz,
        // -3..+1 y) plus one owned control candidate.
        const glm::ivec3 grass_cell( 61, 11, 10 );
        world.set_loaded_block( grass_cell, { GRASS, 0, 0, GRASS, 0 } );
        const glm::ivec3 f_dirt( 62, 11, 10 ), o_dirt( 60, 11, 10 );
        world.set_loaded_block( f_dirt, { DIRT, 0, 0, DIRT, 0 } );
        world.set_loaded_block( o_dirt, { DIRT, 0, 0, DIRT, 0 } );
        const BlockState cell = world.get_loaded_block( grass_cell );
        for ( int i = 0; i < 20000; i++ ) {
            world.grass_random_tick( gs, grass_cell, cell );
        }
        check_bool( "grass spread: foreign dirt untouched", world.get_loaded_block( f_dirt ).id == DIRT );
        check_bool( "grass spread: owned dirt converted (control)", world.get_loaded_block( o_dirt ).id == GRASS );
        delete &gs;
    }
    return failures;
}
