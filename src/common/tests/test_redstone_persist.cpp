// Load-time redstone convergence (revival scan) and timer-event persistence
// tests — docs/redstone.md. The freeze simulation is exact: save/load drops
// every queued event, which remove_events_if reproduces in place.
#include <filesystem>

#include "test_util.hpp"
#include "common/block_update_events/BlockNextToChangeEvent.hpp"
#include "common/block_update_events/ObserverEvent.hpp"
#include "common/block_update_events/RepeaterEvent.hpp"
#include "common/block_update_events/redstone_persist.hpp"
#include "common/block_update_events/schedule.hpp"
#include "common/chunk_dimensions.hpp"
#include "common/constants_redstone.hpp"
#include "common/repeater.hpp"

// Samples the torch's power over `gt` game ticks, returning a bitmask of the
// values seen (bit 0 = saw 0, bit 15 = saw 15).
static int sample_torch_power( RepGameState &gs, const glm::ivec3 &pos, long gt ) {
    int seen = 0;
    const long target = redstone_tick_now( gs ) + gt;
    while ( redstone_tick_now( gs ) < target ) {
        gs.tick_number++;
        repgame_drain_block_updates( gs );
        const int power = gs.world.get_loaded_block( pos ).current_redstone_power;
        seen |= 1 << ( power & 15 );
    }
    return seen;
}

// Torch inverter loop:
//
//        A   D2       y=13   A = stone above the torch, D2 = dust on top of B
//        T   B        y=12   T attached to B's -x face (rotation 6)
//
// T hard-powers A; D2 reads A sideways and weakly powers B below it; B powered
// switches T off — a ring oscillator with no consistent static state.
int test_redstone_revival( ) {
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
    world.set_loaded_block( glm::ivec3( 11, 12, 10 ), stone ); // B: torch attachment
    world.set_loaded_block( glm::ivec3( 10, 13, 10 ), stone ); // A: above the torch
    auto place = [ & ]( const glm::ivec3 &pos, const BlockState &block_state ) {
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos, block_state, false );
    };
    place( glm::ivec3( 10, 12, 10 ), { REDSTONE_TORCH, 6, 0, REDSTONE_TORCH, 0 } );          // T
    place( glm::ivec3( 11, 13, 10 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } ); // D2

    test_run_redstone_ticks( gs, 4 );
    const glm::ivec3 torch_pos( 10, 12, 10 );
    const int seen_before = sample_torch_power( gs, torch_pos, 12 );
    check_bool( "loop oscillates before the freeze", ( seen_before & 1 ) != 0 && ( seen_before & ~1 ) != 0 );

    // The freeze: exactly what save/load does to in-flight events. Freeze
    // while the torch's stored state disagrees with its inputs — a queued
    // transition was owed but lost — which is the state revival's gate
    // scan must restart (a gate frozen consistent has nothing to restart).
    for ( int i = 0; i < 64; i++ ) {
        const BlockState cell = world.get_loaded_block( torch_pos );
        if ( !BlockStates_equal( recompute_cell_redstone_state( world, torch_pos, cell ), cell ) ) {
            break;
        }
        gs.tick_number++;
        repgame_drain_block_updates( gs );
    }
    {
        const BlockState cell = world.get_loaded_block( torch_pos );
        check_bool( "froze on an inconsistent torch", //
                    !BlockStates_equal( recompute_cell_redstone_state( world, torch_pos, cell ), cell ) );
    }
    gs.blockUpdateQueue.remove_events_if( []( const BlockUpdateEvent * ) {
        return true;
    } );
    gs.redstoneQueue.remove_events_if( []( const BlockUpdateEvent * ) {
        return true;
    } );
    const int frozen_power = world.get_loaded_block( torch_pos ).current_redstone_power;
    const int seen_frozen = sample_torch_power( gs, torch_pos, 12 );
    check_bool( "frozen loop stops oscillating", seen_frozen == ( 1 << ( frozen_power & 15 ) ) );

    // Revival: the load-time gate scan re-evaluates the inconsistent
    // torch and re-queues its owed transition, which restarts the loop.
    Chunk *chunk = world.chunkLoader.get_chunk( glm::ivec3( 0, 0, 0 ) );
    check_bool( "test chunk found", chunk != nullptr );
    redstone_revive_chunk( gs, *chunk );
    const int seen_revived = sample_torch_power( gs, torch_pos, 12 );
    check_bool( "revived loop oscillates again", ( seen_revived & 1 ) != 0 && ( seen_revived & ~1 ) != 0 );
    return failures;
}

// Counts the events currently pending on one queue.
static int count_queued_events( const BlockUpdateQueue &queue ) {
    int n = 0;
    queue.for_each_event( [ & ]( const BlockUpdateEvent * ) {
        n++;
    } );
    return n;
}

// A converged static circuit must survive revival unchanged: revival only
// re-evaluates gates, recompute only re-queues on change, and a converged
// world schedules nothing at all.
int test_redstone_revival_stable( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    int failures = 0;
    RepGameState &gs = *new RepGameState( );
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;
    const BlockState stone = { STONE, 0, 0, STONE, 0 };
    world.set_loaded_block( glm::ivec3( 4, 10, 4 ), stone );
    world.set_loaded_block( glm::ivec3( 5, 10, 4 ), stone );
    world.set_loaded_block( glm::ivec3( 6, 10, 4 ), stone );
    world.set_loaded_block( glm::ivec3( 7, 10, 4 ), stone );
    auto place = [ & ]( const glm::ivec3 &pos, const BlockState &block_state ) {
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos, block_state, false );
    };
    place( glm::ivec3( 4, 11, 4 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
    place( glm::ivec3( 5, 11, 4 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } );
    place( glm::ivec3( 6, 11, 4 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } );
    place( glm::ivec3( 7, 11, 4 ), { REDSTONE_LAMP, 0, 0, REDSTONE_LAMP, 0 } );
    test_run_redstone_ticks( gs, 6 );
    const int dust_before = world.get_loaded_block( glm::ivec3( 6, 11, 4 ) ).current_redstone_power;
    const int lamp_before = world.get_loaded_block( glm::ivec3( 7, 11, 4 ) ).current_redstone_power;

    Chunk *chunk = world.chunkLoader.get_chunk( glm::ivec3( 0, 0, 0 ) );
    const int queued_before = count_queued_events( gs.blockUpdateQueue ) + count_queued_events( gs.redstoneQueue );
    redstone_revive_chunk( gs, *chunk );
    test_run_redstone_ticks( gs, 6 );
    const int dust_after = world.get_loaded_block( glm::ivec3( 6, 11, 4 ) ).current_redstone_power;
    const int lamp_after = world.get_loaded_block( glm::ivec3( 7, 11, 4 ) ).current_redstone_power;
    auto check_bool = [ & ]( const char *name, bool cond ) {
        pr_test( "  %-55s %s", name, cond ? "PASS" : "FAIL" );
        if ( !cond ) {
            failures++;
        }
    };
    check_bool( "static circuit: lamp lit before revival", lamp_before > 0 );
    check_bool( "static circuit: dust power unchanged", dust_before == dust_after );
    check_bool( "static circuit: lamp power unchanged", lamp_before == lamp_after );
    // A converged world owes no work: revival schedules nothing, seeds
    // nothing and changes nothing.
    check_bool( "static circuit: revival scheduled no events",
                count_queued_events( gs.blockUpdateQueue ) + count_queued_events( gs.redstoneQueue ) == queued_before );
    check_bool( "static circuit: no settle seeds", gs.redstone_dirty_seeds.empty( ) );
    check_bool( "static circuit: no gate candidates", gs.redstone_revival_candidates.empty( ) );
    return failures;
}

// Frontier guard: a gate with a face neighbour in an unloaded chunk must
// not be re-evaluated at all — recomputing there would read LAST_BLOCK_ID
// as no power and schedule a spurious transition. Dust, a powered source,
// and an inconsistent torch + repeater all sit on the chunk's +x edge:
// revival schedules zero events and changes zero cells.
int test_redstone_revival_frontier( ) {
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
    RepGameState &gs = *new RepGameState( );
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;
    Chunk *chunk = world.chunkLoader.get_chunk( glm::ivec3( 0, 0, 0 ) );
    check_bool( "test chunk found", chunk != nullptr );
    // Edge cells can't go through set_loaded_block (its neighbour-chunk
    // fixup refuses unloaded borders); Chunk::set_block writes them and
    // marks the same edit bit the scan iterates.
    const BlockState stone = { STONE, 0, 0, STONE, 0 };
    for ( int z = 4; z <= 8; z += 2 ) {
        chunk->set_block( glm::ivec3( 60, 10, z ), stone );
        chunk->set_block( glm::ivec3( 61, 10, z ), stone );
    }
    // Source + dust + torch + repeater, all on the +x edge (x=61) except
    // the sources. Both gates stored inconsistent with their inputs —
    // exactly what an evaluated gate would have revival schedule.
    const glm::ivec3 dust_pos( 61, 11, 4 );
    const glm::ivec3 torch_pos( 61, 11, 6 );
    const glm::ivec3 repeater_pos( 61, 11, 8 );
    chunk->set_block( glm::ivec3( 60, 11, 4 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
    chunk->set_block( dust_pos, { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } );
    // Torch on the stone below, stored unpowered though its attachment
    // is unpowered: recompute would schedule the 2 gt write.
    const BlockState stale_torch = { REDSTONE_TORCH, 0, 0, REDSTONE_TORCH, 0 };
    chunk->set_block( torch_pos, stale_torch );
    // Repeater facing +x with a powered back cell and a stored 0 output:
    // repeater_schedule_update would queue a RepeaterEvent.
    chunk->set_block( glm::ivec3( 60, 11, 8 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
    const BlockState stale_repeater = { REPEATER, 1, 0, REPEATER, 0 };
    chunk->set_block( repeater_pos, stale_repeater );

    check_bool( "edge neighbour is unloaded", world.get_loaded_block( glm::ivec3( 62, 11, 6 ) ).id == LAST_BLOCK_ID );
    check_bool( "torch would re-fire if evaluated",
                !BlockStates_equal( recompute_cell_redstone_state( world, torch_pos, stale_torch ), stale_torch ) );
    check_bool( "repeater input powered", repeater_input_powered( world, repeater_pos, stale_repeater ) );
    const int queued_before = count_queued_events( gs.blockUpdateQueue ) + count_queued_events( gs.redstoneQueue );
    redstone_revive_chunk( gs, *chunk );
    check_bool( "revival scheduled no events",
                count_queued_events( gs.blockUpdateQueue ) + count_queued_events( gs.redstoneQueue ) == queued_before );
    check_bool( "no settle seeds", gs.redstone_dirty_seeds.empty( ) );
    check_bool( "torch cell untouched", BlockStates_equal( world.get_loaded_block( torch_pos ), stale_torch ) );
    check_bool( "repeater cell untouched", BlockStates_equal( world.get_loaded_block( repeater_pos ), stale_repeater ) );
    check_bool( "dust cell untouched", world.get_loaded_block( dust_pos ).display_id == REDSTONE_WIRE_CROSS );

    // The gates are candidates but never evaluate while a face neighbour
    // is unloaded — draining ticks changes nothing.
    check_bool( "torch candidated", gs.redstone_revival_candidates.count( torch_pos ) == 1 );
    check_bool( "repeater candidated", gs.redstone_revival_candidates.count( repeater_pos ) == 1 );
    test_run_redstone_ticks( gs, 6 );
    check_bool( "still nothing scheduled at the frontier",
                count_queued_events( gs.blockUpdateQueue ) + count_queued_events( gs.redstoneQueue ) == queued_before );
    check_bool( "candidates wait on the frontier", gs.redstone_revival_candidates.size( ) == 2 );

    // Frontier resolves: load the +x chunk and the next drain evaluates
    // both gates — the torch queues its owed write, the repeater its tick.
    test_setup_chunk( world, glm::ivec3( 1, 0, 0 ) );
    test_run_redstone_ticks( gs, 8 );
    check_bool( "torch evaluated once loaded", world.get_loaded_block( torch_pos ).current_redstone_power > 0 );
    check_bool( "repeater evaluated once loaded", world.get_loaded_block( repeater_pos ).current_redstone_power > 0 );
    check_bool( "candidates drained", gs.redstone_revival_candidates.empty( ) );

    // A cell that changed since the scan means someone is simulating it:
    // the candidate is dropped without evaluating. Stored powered, then
    // rewritten unpowered — an evaluated gate would queue the 15 write
    // back, a dropped one leaves the cell alone.
    const glm::ivec3 moved_torch_pos( 10, 11, 20 );
    chunk->set_block( glm::ivec3( 10, 10, 20 ), stone );
    const BlockState seen_torch = { REDSTONE_TORCH, 0, REDSTONE_SOURCE_POWER, REDSTONE_TORCH, 0 };
    chunk->set_block( moved_torch_pos, seen_torch );
    redstone_revive_chunk( gs, *chunk );
    check_bool( "second torch candidated", gs.redstone_revival_candidates.count( moved_torch_pos ) == 1 );
    const BlockState changed_torch = { REDSTONE_TORCH, 0, 0, REDSTONE_TORCH, 0 };
    chunk->set_block( moved_torch_pos, changed_torch );
    test_run_redstone_ticks( gs, 8 );
    check_bool( "changed candidate dropped", gs.redstone_revival_candidates.count( moved_torch_pos ) == 0 );
    check_bool( "changed gate got no write", world.get_loaded_block( moved_torch_pos ).current_redstone_power == 0 );
    return failures;
}

// Timer-event round-trip: a repeater pulse caught mid-flight is captured into
// the chunk's timers record when the chunk unloads, and re-scheduled by the
// revival scan — the pulse completes instead of dying with the queue.
int test_timer_sidecar( ) {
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
    std::filesystem::remove_all( "/tmp/repgame/timer_sidecar_home" );
    ScopedTempHome temp_home( "/tmp/repgame/timer_sidecar_home" );
    RepGameState &gs = *new RepGameState( );
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    gs.map_storage.init( "timer_sidecar_test" );
    World &world = gs.world;
    const BlockState stone = { STONE, 0, 0, STONE, 0 };
    for ( int x = 0; x < 16; x++ ) {
        for ( int z = 0; z < 16; z++ ) {
            world.set_loaded_block( glm::ivec3( x, 10, z ), stone );
        }
    }
    auto place = [ & ]( const glm::ivec3 &pos, const BlockState &block_state ) {
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos, block_state, false );
    };
    // block -- dust -- repeater(+x): the input rises, the RepeaterEvent is
    // pending for the output flip.
    place( glm::ivec3( 4, 11, 4 ), { REDSTONE_BLOCK, 0, 0, REDSTONE_BLOCK, 0 } );
    place( glm::ivec3( 5, 11, 4 ), { REDSTONE_WIRE_CROSS, 0, 0, REDSTONE_WIRE_CROSS, 0 } );
    place( glm::ivec3( 6, 11, 4 ), { REPEATER, 1, 0, REPEATER, 0 } );
    const glm::ivec3 repeater_pos( 6, 11, 4 );
    test_run_redstone_ticks( gs, 1 );
    check_bool( "repeater tick pending before unload", !gs.pending_repeater_ticks.empty( ) );

    // Simulate the unload: the slot flipping out of CHUNK_LIVE is exactly the
    // departure state — readers see LAST_BLOCK_ID from here on.
    Chunk *chunk = world.chunkLoader.get_chunk( glm::ivec3( 0, 0, 0 ) );
    check_bool( "test chunk found", chunk != nullptr );
    chunk->set_load_state( CHUNK_LOADING );
    test_run_game_ticks( gs, 1 );

    // The capture scan must have copied every in-flight timer into the chunk's
    // timers record and removed the events from the queue.
    int queued_repeaters = 0;
    gs.redstoneQueue.for_each_event( [ & ]( const BlockUpdateEvent *event ) {
        TimerFileRecord scratch = { };
        if ( event->capture_timer( scratch ) && scratch.type == TIMER_EVENT_REPEATER ) {
            queued_repeaters++;
        }
    } );
    check_bool( "repeater event captured out of the queue", queued_repeaters == 0 );
    std::vector<TimerFileRecord> records;
    check_bool( "timers record written", gs.map_storage.load_timers( glm::ivec3( 0, 0, 0 ), records ) == 1 );
    bool repeater_recorded = false;
    for ( const TimerFileRecord &record : records ) {
        if ( record.type == TIMER_EVENT_REPEATER && record.x == repeater_pos.x && record.y == repeater_pos.y && record.z == repeater_pos.z ) {
            repeater_recorded = true;
        }
    }
    check_bool( "repeater pulse in the record", repeater_recorded );

    // Reload: load_terrain reads the timers record into the chunk's staging
    // (mirrored here — the test never unloads the data), then the revival
    // scan re-schedules the captured events and clears the file.
    chunk->set_load_state( CHUNK_LIVE );
    chunk->sidecars.timers_file_present = gs.map_storage.load_timers( glm::ivec3( 0, 0, 0 ), chunk->sidecars.timers ) ? 1 : 0;
    redstone_revive_chunk( gs, *chunk );
    records.clear( );
    check_bool( "timers record consumed on restore", gs.map_storage.load_timers( glm::ivec3( 0, 0, 0 ), records ) == 0 );
    test_run_redstone_ticks( gs, 8 );
    check_bool( "repeater pulse completes after restore", world.get_loaded_block( repeater_pos ).current_redstone_power > 0 );
    return failures;
}

// The observer pulse timer: a pending ObserverEvent survives chunk
// unload/reload through the timers sidecar, and the revival scan turns off
// a powered observer stranded with no pending tick.
int test_observer_timer_sidecar( ) {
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
    std::filesystem::remove_all( "/tmp/repgame/observer_sidecar_home" );
    ScopedTempHome temp_home( "/tmp/repgame/observer_sidecar_home" );
    RepGameState &gs = *new RepGameState( );
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    gs.map_storage.init( "observer_sidecar_test" );
    World &world = gs.world;
    const BlockState stone = { STONE, 0, 0, STONE, 0 };
    for ( int x = 0; x < 16; x++ ) {
        for ( int z = 0; z < 16; z++ ) {
            world.set_loaded_block( glm::ivec3( x, 10, z ), stone );
        }
    }
    auto place = [ & ]( const glm::ivec3 &pos, const BlockState &block_state ) {
        gs.blockUpdateQueue.addBlockUpdate<PlayerBlockPlacedEvent>( gs.tick_number, pos, block_state, false );
    };
    // watched stone -- observer(rot 0, watches z-1); breaking the stone arms
    // the pulse OBSERVER_DELAY_GT out — pending through the unload.
    const glm::ivec3 obs_pos( 4, 11, 5 );
    place( glm::ivec3( 4, 11, 4 ), stone );
    place( obs_pos, { OBSERVER, 0, 0, OBSERVER, 0 } );
    test_run_redstone_ticks( gs, 2 );
    place( glm::ivec3( 4, 11, 4 ), BLOCK_STATE_AIR );
    test_run_redstone_ticks( gs, 1 );
    check_bool( "observer tick pending before unload", gs.pending_observer_ticks.count( obs_pos ) == 1 );

    Chunk *chunk = world.chunkLoader.get_chunk( glm::ivec3( 0, 0, 0 ) );
    check_bool( "test chunk found", chunk != nullptr );
    chunk->set_load_state( CHUNK_LOADING );
    test_run_game_ticks( gs, 1 );

    int queued_observers = 0;
    gs.redstoneQueue.for_each_event( [ & ]( const BlockUpdateEvent *event ) {
        TimerFileRecord scratch = { };
        if ( event->capture_timer( scratch ) && scratch.type == TIMER_EVENT_OBSERVER ) {
            queued_observers++;
        }
    } );
    check_bool( "observer event captured out of the queue", queued_observers == 0 );
    std::vector<TimerFileRecord> records;
    check_bool( "timers record written", gs.map_storage.load_timers( glm::ivec3( 0, 0, 0 ), records ) == 1 );
    bool observer_recorded = false;
    for ( const TimerFileRecord &record : records ) {
        if ( record.type == TIMER_EVENT_OBSERVER && record.x == obs_pos.x && record.y == obs_pos.y && record.z == obs_pos.z ) {
            observer_recorded = true;
        }
    }
    check_bool( "observer pulse in the record", observer_recorded );

    // Restore: the revived ObserverEvent fires the on half of the pulse.
    chunk->set_load_state( CHUNK_LIVE );
    chunk->sidecars.timers_file_present = gs.map_storage.load_timers( glm::ivec3( 0, 0, 0 ), chunk->sidecars.timers ) ? 1 : 0;
    redstone_revive_chunk( gs, *chunk );
    bool pulse_seen = false;
    for ( int i = 0; i < 8; i++ ) {
        test_run_redstone_ticks( gs, 1 );
        pulse_seen |= world.get_loaded_block( obs_pos ).current_redstone_power == REDSTONE_SOURCE_POWER;
    }
    check_bool( "observer pulse completes after restore", pulse_seen );
    check_bool( "observer back off after the restored pulse", world.get_loaded_block( obs_pos ).current_redstone_power == 0 );

    // Revival: a powered observer with no pending tick gets turned off.
    const glm::ivec3 powered_pos( 8, 11, 5 );
    place( powered_pos, { OBSERVER, 0, REDSTONE_SOURCE_POWER, OBSERVER, 0 } );
    test_run_redstone_ticks( gs, 2 );
    check_bool( "powered observer holds its own power", world.get_loaded_block( powered_pos ).current_redstone_power == REDSTONE_SOURCE_POWER );
    check_bool( "powered observer has no tick pending", gs.pending_observer_ticks.empty( ) );
    // The gate scan walks the chunk's edited bitset — the placed observer
    // is already marked, so revive picks it up as a candidate directly.
    redstone_revive_chunk( gs, *chunk );
    test_run_redstone_ticks( gs, 6 );
    check_bool( "revival turns off the stranded powered observer", world.get_loaded_block( powered_pos ).current_redstone_power == 0 );
    return failures;
}

// Orphaned MOVING_PISTON rescue at load/grant: a move's land event dies with
// an unload or a dropped ownership, and piston_moves is not persisted, so the
// revival scan lands the {display_id, rotation} fallback immediately instead
// of waiting on the random tick. Part one lands two bare MOVING_PISTON cells
// while a third with a live side-table entry is left to its own event; part
// two freezes the flying machine mid-slide (queues dropped, side table and
// movers gone — exactly what an unload leaves behind) and lets the scan
// settle the whole engine.
int test_piston_orphan_rescue( ) {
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
    RepGameState &gs = *new RepGameState( );
    gs.tick_number = 0;
    gs.camera.pos = glm::dvec3( 0, 0, 0 );
    test_setup_world( gs.world );
    World &world = gs.world;
    Chunk *chunk = world.chunkLoader.get_chunk( glm::ivec3( 0, 0, 0 ) );
    check_bool( "test chunk found", chunk != nullptr );

    // --- orphan cells land via the fallback encoding ------------------------
    const glm::ivec3 piston_pos( 10, 12, 10 );
    const glm::ivec3 slime_pos( 11, 12, 10 );
    const glm::ivec3 tracked_pos( 12, 12, 10 );
    world.set_loaded_block( piston_pos, { MOVING_PISTON, 3, 0, STICKY_PISTON, 0 } );
    world.set_loaded_block( slime_pos, { MOVING_PISTON, 0, 0, SLIME, 0 } );
    world.set_loaded_block( tracked_pos, { MOVING_PISTON, 0, 0, STONE, 0 } );
    gs.piston_moves[ tracked_pos ] = RepGameState::PistonMove{ { STONE, 0, 0, STONE, 0 }, glm::ivec3( 12, 11, 10 ), 0 };
    redstone_revive_chunk( gs, *chunk );
    {
        const BlockState landed = world.get_loaded_block( piston_pos );
        check_bool( "orphan piston cell landed", landed.id == STICKY_PISTON && landed.rotation == 3 && landed.piston_extended == 0 );
    }
    check_bool( "orphan slime cell landed", world.get_loaded_block( slime_pos ).id == SLIME );
    check_bool( "tracked cell left to its event", world.get_loaded_block( tracked_pos ).id == MOVING_PISTON );
    check_bool( "tracked entry intact", gs.piston_moves.count( tracked_pos ) == 1 );

    // --- freeze the flying machine mid-slide, then revive -------------------
    gs.piston_moves.clear( );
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
    place( glm::ivec3( 15, 12, 15 ), { STICKY_PISTON, 3, 0, STICKY_PISTON, 0 } );  // SP1, pushes +x
    place( glm::ivec3( 15, 12, 16 ), slime );                                    // back slime
    place( glm::ivec3( 16, 12, 15 ), slime );                                    // front slime
    place( glm::ivec3( 16, 12, 16 ), { STICKY_PISTON, 1, 0, STICKY_PISTON, 0 } ); // SP2, pushes -x
    place( glm::ivec3( 15, 13, 16 ), { OBSERVER, PISTON_ROTATE_DOWN, 0, OBSERVER, 0 } ); // back, watches +y
    place( glm::ivec3( 16, 13, 15 ), { OBSERVER, PISTON_ROTATE_DOWN, 0, OBSERVER, 0 } ); // front, watches +y
    test_run_redstone_ticks( gs, 4 );
    place( glm::ivec3( 15, 14, 16 ), stone );
    test_run_redstone_ticks( gs, 1 );
    place( glm::ivec3( 15, 14, 16 ), BLOCK_STATE_AIR );
    // Tick until a move is in flight.
    for ( int i = 0; i < 40 && moving_count( ) == 0; i++ ) {
        test_run_redstone_ticks( gs, 1 );
    }
    check_bool( "machine frozen mid-slide", moving_count( ) > 0 );
    const int frozen_moving = moving_count( );

    // The unload: in-flight events die with the queue, the side table is not
    // persisted, and the movers go with it — the MOVING_PISTON cells are all
    // that survives.
    gs.blockUpdateQueue.remove_events_if( []( const BlockUpdateEvent * ) {
        return true;
    } );
    gs.redstoneQueue.remove_events_if( []( const BlockUpdateEvent * ) {
        return true;
    } );
    gs.piston_moves.clear( );
    world.bodies.cleanup( );
    check_bool( "freeze left orphans", moving_count( ) == frozen_moving && moving_count( ) > 0 );
    redstone_revive_chunk( gs, *chunk );
    check_bool( "no orphan MOVING_PISTON after revive", moving_count( ) == 0 );
    int count = 0;
    for ( int x = 0; x < 32; x++ ) {
        for ( int y = 0; y < 32; y++ ) {
            for ( int z = 13; z < 19; z++ ) {
                const BlockState b = world.get_loaded_block( glm::ivec3( x, y, z ) );
                count += b.id == SLIME || b.id == STICKY_PISTON || b.id == OBSERVER;
            }
        }
    }
    check_bool( "all 6 machine blocks accounted for", count == 6 );
    return failures;
}
