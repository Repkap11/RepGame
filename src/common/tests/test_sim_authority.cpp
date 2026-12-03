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
#include "common/block_update_events/redstone_settle.hpp"
#include "common/block_update_events/redstone_persist.hpp"
#include "common/block_update_events/schedule.hpp"
#include "test_util.hpp"
#include <glm/glm.hpp>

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
        check_bool( "intent write applies on a foreign chunk",
                    gs.world.get_loaded_block( intent_pos ).id == STONE );
        check_bool( "non-intent write dropped on a foreign chunk",
                    gs.world.get_loaded_block( plain_pos ).id == AIR );
        check_bool( "owned write applies", gs.world.get_loaded_block( owned_pos ).id == STONE );
        check_bool( "dropped counter saw the foreign event", gs.sim_events_dropped >= 1 );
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
        check_bool( "dropped repeater released its dedupe slot", gs.pending_repeater_ticks.empty( ) );
        check_bool( "dropped counter saw the repeater", gs.sim_events_dropped >= 1 );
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
    return failures;
}
