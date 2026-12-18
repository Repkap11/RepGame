// Load-time convergence + timer-event persistence — see the header.
//
// Capture design notes:
// - The scan runs at the top of every drain. An event's target reads
//   LAST_BLOCK_ID exactly when its chunk is gone (departing slots flip out
//   of CHUNK_LIVE at the persist-enqueue moment, before any write could
//   still land), so "target unloaded" is the exact capture condition.
//   Because the scan precedes the drain in the same call, no event can
//   fire-and-die between the unload and its capture.
// - Captured events are removed from the queue: exact transfer semantics,
//   no double-apply with the restore. Events can't be re-scheduled into
//   an unloaded chunk either — every scheduler re-reads live state and
//   no-ops on LAST_BLOCK_ID — so a chunk's capture set is complete in one
//   scan.
// - The file lifecycle is write-on-capture / delete-on-restore, so a file
//   only exists while its events are genuinely owed to the chunk.
// - In multiplayer the capture lands on the wire instead of the disk:
//   a client losing a chunk's ownership (revoke, unload, clean quit)
//   ships the chunk's captured records to the server as TIMER_HANDOFF;
//   the server holds them (in memory + the timers_* sidecar) and hands
//   them to the next owner via a forwarded handoff or the OWNER grant.
//   remaining_gt stays frozen while records are in transit or stored.
//   Gate revival still runs as the crash fallback (an owner lost without
//   a handoff leaves only the candidate scan): in multiplayer only the
//   chunk's OWNER evaluates a candidate — and only after it survives the
//   REDSTONE_REVIVAL_CONFIRM_GT window unchanged — so two clients can
//   never double-start one clock.

#include <map>
#include <tuple>
#include <unordered_set>
#include <vector>

#include "common/block_update_events/redstone_persist.hpp"
#include "common/block_update_events/BlockNextToChangeEvent.hpp"
#include "common/block_update_events/PlayerBlockPlacedEvent.hpp"
#include "common/block_update_events/RepeaterEvent.hpp"
#include "common/block_update_events/ObserverEvent.hpp"
#include "common/block_update_events/PistonEvent.hpp"
#include "common/block_update_events/DoorEvent.hpp"
#include "common/block_update_events/PressurePlateEvent.hpp"
#include "common/block_update_events/schedule.hpp"
#include "common/constants_redstone.hpp"
#include "common/observer.hpp"
#include "common/game/game_state.hpp"
#include "common/multiplayer.hpp"
#include "common/sim_authority.hpp"
#include "common/chunk.hpp"
#include "common/chunk_loader.hpp"
#include "common/chunk_dimensions.hpp"
#include "common/world.hpp"
#include "common/utils/map_storage.hpp"
#include "common/Logging.hpp"

// Whether a loaded cell is a revival gate. Wire is a fixed point by
// construction (the settle converges it in the drain the write lands),
// so only gates — the cells whose transitions live on the event queue —
// can hold a frozen oscillation worth restarting. Checked without a
// block_definition lookup on unreadable cells.
static bool cell_revival_gate( const BlockState &cell ) {
    if ( cell.id == REDSTONE_TORCH ) {
        return true;
    }
    if ( cell.id == LAST_BLOCK_ID ) {
        return false;
    }
    return block_definition_get_definition( cell.id )->is_repeater || block_definition_get_definition( cell.id )->is_observer;
}

// A gate is only re-evaluated when every input it could read is loaded:
// recomputing against an unloaded neighbour reads LAST_BLOCK_ID as no
// power and would schedule a spurious transition at the load frontier.
static bool neighbors_loaded( World &world, const glm::ivec3 &pos ) {
    static const glm::ivec3 dirs[ 6 ] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    for ( const glm::ivec3 &d : dirs ) {
        if ( world.get_loaded_block( pos + d ).id == LAST_BLOCK_ID ) {
            return false;
        }
    }
    return true;
}

// Re-schedule one restored timer record against the current clock. The
// dedupe sets are re-armed exactly as the original scheduling paths do, so
// the event's own firing erases them symmetrically.
void redstone_restore_timer( RepGameState &state, const TimerFileRecord &record ) {
    const glm::ivec3 pos( record.x, record.y, record.z );
    switch ( record.type ) {
    case TIMER_EVENT_REPEATER:
        state.pending_repeater_ticks.insert( pos );
        schedule_redstone_update<RepeaterEvent>( state, record.remaining_gt, pos );
        break;
    case TIMER_EVENT_DOOR:
        schedule_redstone_update<DoorEvent>( state, record.remaining_gt, pos, static_cast<DoorEvent::Mode>( record.door_mode ) );
        break;
    case TIMER_EVENT_PRESSURE_PLATE:
        state.watched_pressure_plates.insert( pos );
        schedule_redstone_update<PressurePlateEvent>( state, record.remaining_gt, pos );
        break;
    case TIMER_EVENT_BLOCK_WRITE:
        schedule_redstone_update<PlayerBlockPlacedEvent>( state, record.remaining_gt, pos, record.state, record.state_update != 0,
                                                          static_cast<BreakDrops>( record.drops ), static_cast<BreakDebris>( record.debris ) );
        break;
    case TIMER_EVENT_OBSERVER:
        state.pending_observer_ticks.insert( pos );
        schedule_redstone_update<ObserverEvent>( state, record.remaining_gt, pos );
        break;
    }
}

void redstone_revive_chunk( RepGameState &state, Chunk &chunk ) {
    if ( !chunk.is_live( ) ) {
        return;
    }
    // Restored timer events first: they re-arm gates (repeater pulses,
    // torch writes) whose owed timing the gate scan below cannot recover.
    int file_present = 0;
    const std::vector<TimerFileRecord> timers = chunk.take_timer_sidecars( &file_present );
    for ( const TimerFileRecord &record : timers ) {
        redstone_restore_timer( state, record );
    }
    // Consumed: the file only exists while its events are owed — an empty
    // persist removes it. In multiplayer chunk IO is off and persist
    // no-ops, which is correct: nothing was ever written locally.
    if ( file_present ) {
        state.map_storage.persist_timers( chunk.get_chunk_pos( ), std::vector<TimerFileRecord>( ) );
    }
    redstone_revive_gates( state, chunk );
}

void redstone_revive_gates( RepGameState &state, Chunk &chunk ) {
    if ( !chunk.is_live( ) ) {
        return;
    }
    // Only the chunk's owner scans: non-owners never evaluate the
    // candidates anyway (redstone_revival_tick gates on sim_owns_cell),
    // and the CHUNK_ROLE grant path rescans on promotion.
    if ( !sim_owns_chunk( state, chunk.get_chunk_pos( ) ) ) {
        return;
    }
    // The all-air fold drops cells/extras but keeps the edit bits, so an
    // edited chunk can have no cell storage — every cell in it is air,
    // hence never a gate, and state_at would deref null.
    if ( !chunk.has_edits( ) || !chunk.has_cells( ) ) {
        return;
    }
    const glm::ivec3 chunk_size( CHUNK_SIZE_X, CHUNK_SIZE_Y, CHUNK_SIZE_Z );
    const glm::ivec3 origin = chunk.get_chunk_pos( ) * chunk_size;
    const long now_gt = redstone_tick_now( state );
    // Iterate the edit bitset rather than the cell space: edited cells are
    // sparse even in busy chunks, so skipping zero words keeps the scan
    // proportional to redstone density instead of chunk volume.
    std::vector<glm::ivec3> moving_pistons;
    const uint64_t *words = reinterpret_cast<const uint64_t *>( chunk.edited_bits( ) );
    for ( int w = 0; w < CHUNK_BLOCK_SIZE / 64; w++ ) {
        uint64_t word = words[ w ];
        while ( word != 0 ) {
            const int bit = __builtin_ctzll( word );
            word &= word - 1;
            const int index = w * 64 + bit;
            // Halo-inclusive index space: interior cells have each +1
            // coordinate in [1, CHUNK_SIZE_INTERNAL - 1).
            const int z1 = index % CHUNK_SIZE_INTERNAL_Z;
            const int x1 = ( index / CHUNK_SIZE_INTERNAL_Z ) % CHUNK_SIZE_INTERNAL_X;
            const int y1 = index / ( CHUNK_SIZE_INTERNAL_Z * CHUNK_SIZE_INTERNAL_X );
            if ( x1 < 1 || x1 > CHUNK_SIZE_X || y1 < 1 || y1 > CHUNK_SIZE_Y || z1 < 1 || z1 > CHUNK_SIZE_Z ) {
                continue;
            }
            const BlockState cell = chunk.state_at( index );
            const glm::ivec3 pos = origin + glm::ivec3( x1 - 1, y1 - 1, z1 - 1 );
            if ( cell.id == MOVING_PISTON ) {
                moving_pistons.push_back( pos );
            }
            if ( !cell_revival_gate( cell ) ) {
                continue;
            }
            // A queued candidate keeps its original `seen`/timestamps —
            // re-scanning (chunk finalize, then the role grant) must not
            // restart the confirmation window.
            state.redstone_revival_candidates.emplace( pos, RepGameState::RevivalCandidate{ cell, now_gt, -1 } );
        }
    }
    // A move's land event dies with an unload or a dropped ownership, and
    // the piston_moves side table is not persisted — land orphaned
    // MOVING_PISTON cells on their {display_id, rotation} fallback now
    // instead of waiting on the random tick. Collected above so the writes
    // never run mid-iteration.
    for ( const glm::ivec3 &pos : moving_pistons ) {
        if ( state.piston_moves.find( pos ) == state.piston_moves.end( ) && !state.world.bodies.piston_move_pending( pos ) ) {
            piston_land_cell( state, pos );
        }
    }
}

std::vector<TimerFileRecord> redstone_take_chunk_timers( RepGameState &state, const glm::ivec3 &chunk_pos ) {
    const long now_gt = redstone_tick_now( state );
    std::vector<TimerFileRecord> records;
    std::vector<const BlockUpdateEvent *> captured;
    state.redstoneQueue.for_each_event( [ & ]( const BlockUpdateEvent *event ) {
        TimerFileRecord record = { };
        if ( !event->capture_timer( record ) ) {
            return;
        }
        const glm::ivec3 pos( record.x, record.y, record.z );
        if ( chunk_pos_of( pos ) != chunk_pos ) {
            return;
        }
        long remaining = event->tick_number - now_gt;
        if ( remaining < 0 ) {
            remaining = 0;
        }
        record.remaining_gt = static_cast<int32_t>( remaining );
        records.push_back( record );
        captured.push_back( event );
    } );
    if ( !captured.empty( ) ) {
        // Exact transfer: captured events must never fire — the record now
        // owns their future (local sidecar in SP, server in MP).
        std::unordered_set<const BlockUpdateEvent *> captured_set( captured.begin( ), captured.end( ) );
        state.redstoneQueue.remove_events_if( [ &captured_set ]( const BlockUpdateEvent *event ) {
            return captured_set.count( event ) != 0;
        } );
    }
    for ( auto it = state.redstone_revival_candidates.begin( ); it != state.redstone_revival_candidates.end( ); ) {
        if ( chunk_pos_of( it->first ) == chunk_pos ) {
            it = state.redstone_revival_candidates.erase( it );
        } else {
            ++it;
        }
    }
    return records;
}

// One capture pass over the redstone queue. When `only_unloaded` is set,
// just events whose target cell is unreadable are captured (the mid-game
// departure scan); otherwise everything persistable is captured (shutdown —
// the world still reads loaded, but it is about to be torn down). In
// singleplayer each captured set lands in the chunk's timers sidecar; in
// multiplayer it uploads as TIMER_HANDOFF to the server, which holds the
// records for the next owner (see net_entities.cpp).
static void redstone_capture_scan( RepGameState &state, bool only_unloaded ) {
    const bool mp = state.multiplayer.multiplayer_mode( );
    if ( mp && !only_unloaded ) {
        return; // MP shutdown takes the handoff path (redstone_handoff_all).
    }
    // Chunks holding at least one capture-eligible event.
    std::map<std::tuple<int, int, int>, bool> chunks;
    state.redstoneQueue.for_each_event( [ & ]( const BlockUpdateEvent *event ) {
        TimerFileRecord record = { };
        if ( !event->capture_timer( record ) ) {
            return;
        }
        const glm::ivec3 pos( record.x, record.y, record.z );
        if ( only_unloaded && state.world.get_loaded_block( pos ).id != LAST_BLOCK_ID ) {
            return;
        }
        const glm::ivec3 chunk_pos = chunk_pos_of( pos );
        chunks[ std::make_tuple( chunk_pos.x, chunk_pos.y, chunk_pos.z ) ] = true;
    } );
    if ( chunks.empty( ) ) {
        return;
    }
    // The scan catches every in-flight event targeting an unloaded chunk in
    // one pass — nothing new can schedule into it afterwards — so the set
    // taken here is the complete owed set for the chunk.
    for ( const auto &entry : chunks ) {
        const glm::ivec3 chunk_pos( std::get<0>( entry.first ), std::get<1>( entry.first ), std::get<2>( entry.first ) );
        const std::vector<TimerFileRecord> records = redstone_take_chunk_timers( state, chunk_pos );
        if ( records.empty( ) ) {
            continue;
        }
        if ( mp ) {
            state.multiplayer.entities.send_timer_handoff( state, chunk_pos, records );
        } else {
            state.map_storage.persist_timers( chunk_pos, records );
        }
    }
}

void redstone_handoff_all( RepGameState &state ) {
    if ( !state.multiplayer.multiplayer_mode( ) ) {
        return;
    }
    std::map<std::tuple<int, int, int>, bool> chunks;
    state.redstoneQueue.for_each_event( [ & ]( const BlockUpdateEvent *event ) {
        TimerFileRecord record = { };
        if ( !event->capture_timer( record ) ) {
            return;
        }
        const glm::ivec3 chunk_pos = chunk_pos_of( glm::ivec3( record.x, record.y, record.z ) );
        chunks[ std::make_tuple( chunk_pos.x, chunk_pos.y, chunk_pos.z ) ] = true;
    } );
    for ( const auto &entry : chunks ) {
        const glm::ivec3 chunk_pos( std::get<0>( entry.first ), std::get<1>( entry.first ), std::get<2>( entry.first ) );
        const std::vector<TimerFileRecord> records = redstone_take_chunk_timers( state, chunk_pos );
        if ( !records.empty( ) ) {
            state.multiplayer.entities.send_timer_handoff( state, chunk_pos, records );
        }
    }
    // Every held lease's snapshot goes out before cleanup — a clean quit
    // loses no container changes.
    state.multiplayer.containers.release_all( state );
}

void World::redstone_drain_revival( RepGameState &state ) {
    if ( this->redstone_revival_pending.empty( ) ) {
        return;
    }
    for ( const glm::ivec3 &pos : this->redstone_revival_pending ) {
        Chunk *chunk = this->chunkLoader.get_chunk( pos );
        if ( chunk != nullptr && chunk->get_chunk_pos( ) == pos ) {
            redstone_revive_chunk( state, *chunk );
        }
    }
    this->redstone_revival_pending.clear( );
}

// Advance the revival candidates one redstone tick: drop cells that are
// gone, non-gates or already changed (someone is simulating them), wait
// out unloaded frontiers (with a 60 s staleness cap), and let only the
// owning client evaluate — multiplayer after the confirmation window,
// singleplayer immediately.
static void redstone_revival_tick( RepGameState &state ) {
    if ( state.redstone_revival_candidates.empty( ) ) {
        return;
    }
    const long now_gt = redstone_tick_now( state );
    const bool mp = state.multiplayer.multiplayer_mode( );
    for ( auto it = state.redstone_revival_candidates.begin( ); it != state.redstone_revival_candidates.end( ); ) {
        const glm::ivec3 &pos = it->first;
        RepGameState::RevivalCandidate &cand = it->second;
        const BlockState cell = state.world.get_loaded_block( pos );
        if ( cell.id == LAST_BLOCK_ID || !cell_revival_gate( cell ) || !BlockStates_equal( cell, cand.seen ) ) {
            it = state.redstone_revival_candidates.erase( it );
            continue;
        }
        if ( !neighbors_loaded( state.world, pos ) ) {
            if ( cand.unloaded_since_gt < 0 ) {
                cand.unloaded_since_gt = now_gt;
            } else if ( now_gt - cand.unloaded_since_gt > REDSTONE_UPS * 60 ) {
                // The frontier never loaded in a minute — stop waiting.
                it = state.redstone_revival_candidates.erase( it );
                continue;
            }
            // The confirmation window must restart once inputs exist.
            cand.first_seen_gt = now_gt;
            ++it;
            continue;
        }
        cand.unloaded_since_gt = -1;
        if ( !sim_owns_cell( state, pos ) ) {
            // Viewed but not owned: the owner simulates this chunk, so the
            // candidate waits (ownership may still arrive).
            ++it;
            continue;
        }
        const long confirm_gt = mp ? REDSTONE_REVIVAL_CONFIRM_GT : 0;
        if ( now_gt - cand.first_seen_gt < confirm_gt ) {
            ++it;
            continue;
        }
        if ( cell.id == REDSTONE_TORCH ) {
            // Mirrors perform_checks' torch write: re-evaluate the power
            // and queue the 2 gt transition only on change.
            const BlockState next = recompute_cell_redstone_state( state.world, pos, cell );
            if ( !BlockStates_equal( next, cell ) ) {
                schedule_redstone_update<PlayerBlockPlacedEvent>( state, REDSTONE_TORCH_DELAY_GT, pos, next, true );
            }
        } else if ( block_definition_get_definition( cell.id )->is_observer ) {
            // Observer: a powered cell with no pending tick owed its
            // off-half of the pulse — re-arm it. An unpowered observer
            // waits for the next watched change like any fresh cell.
            if ( cell.current_redstone_power > 0 && state.pending_observer_ticks.insert( pos ).second ) {
                schedule_redstone_update<ObserverEvent>( state, OBSERVER_DELAY_GT, pos );
            }
        } else {
            // Repeater: re-check input vs output; the scheduler dedupes
            // and no-ops when the cell is consistent.
            repeater_schedule_update( state, pos );
        }
        it = state.redstone_revival_candidates.erase( it );
    }
}

void redstone_persist_tick( RepGameState &state ) {
    // Revival first: chunks finalized since the last drain get their
    // timers re-scheduled and their gates queued as candidates, then the
    // candidate pass advances the confirmation windows.
    state.world.redstone_drain_revival( state );
    redstone_revival_tick( state );
    redstone_capture_scan( state, true );
    // Leased chunks that left the loaded set upload their container
    // snapshot — same handoff shape as timers.
    state.multiplayer.containers.release_unloaded( state );
}

void redstone_persist_all( RepGameState &state ) {
    redstone_capture_scan( state, false );
}
