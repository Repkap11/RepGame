#include <vector>

#include "common/RepGame.hpp"
#include "common/BlockUpdateQueue.hpp"
#include "common/block_update_events/schedule.hpp"
#include "common/block_update_events/redstone_settle.hpp"
#include "common/block_update_events/redstone_persist.hpp"
#include "common/utils/seed_fifo.hpp"

BlockUpdateQueue::BlockUpdateQueue( ) : current_tick( 0 ) {
}

BlockUpdateQueue::~BlockUpdateQueue( ) {
    while ( !this->pending_events.empty( ) ) {
        BlockUpdateEvent *event = this->pending_events.top( );
        this->pending_events.pop( );
        event->~BlockUpdateEvent( );
    }
    for ( void *block : this->pool_blocks ) {
        seed_fifo_detail::block_put( block );
    }
}

void *BlockUpdateQueue::slot_alloc( ) {
    if ( this->free_slots ) {
        void *p = this->free_slots;
        this->free_slots = *static_cast<void **>( p );
        return p;
    }
    if ( this->block_cursor == this->block_end ) {
        char *block = static_cast<char *>( seed_fifo_detail::block_get( ) );
        this->pool_blocks.push_back( block );
        this->block_cursor = block;
        this->block_end = block + seed_fifo_detail::BLOCK_BYTES;
    }
    void *p = this->block_cursor;
    this->block_cursor += EVENT_SLOT_BYTES;
    return p;
}

void BlockUpdateQueue::slot_free( void *p ) {
    *static_cast<void **>( p ) = this->free_slots;
    this->free_slots = p;
}

void BlockUpdateQueue::processAllBlockUpdates( RepGameState &repGameState, const long tick_number ) {
    int num_events = 0;
    this->current_tick = tick_number;
    while ( !this->pending_events.empty( ) ) {
        BlockUpdateEvent *event = this->pending_events.top( );
        if ( event->tick_number >= this->current_tick ) {
            break;
        }
        this->pending_events.pop( );
        // Drain-time ownership gate: a chunk this client doesn't own
        // doesn't simulate — the event is discarded, not deferred
        // (ownership changes re-trigger evaluation via revived gates and
        // received-write wakes).
        if ( !event->sim_allowed( repGameState ) ) {
            event->on_sim_dropped( repGameState );
            repGameState.sim_events_dropped++;
        } else {
            event->performAction( repGameState );
            repGameState.sim_events_run++;
            num_events++;
            if ( num_events > 100000 ) {
                pr_debug( "Error too many events!!!" );
                repgame_fatal( );
            }
        }
        event->~BlockUpdateEvent( );
        this->slot_free( event );
    }
}

void BlockUpdateQueue::processUpTo( RepGameState &repGameState, const long now ) {
    // Batch semantics: pop every due event first, then run the batch.
    // Events queued while it runs — even ones due now — wait for the
    // next drain, so a delay of 0 can't cascade inside one game tick.
    std::vector<BlockUpdateEvent *> batch;
    while ( !this->pending_events.empty( ) && this->pending_events.top( )->tick_number <= now ) {
        batch.push_back( this->pending_events.top( ) );
        this->pending_events.pop( );
    }
    int num_events = 0;
    for ( BlockUpdateEvent *event : batch ) {
        if ( !event->sim_allowed( repGameState ) ) {
            event->on_sim_dropped( repGameState );
            repGameState.sim_events_dropped++;
        } else {
            event->performAction( repGameState );
            repGameState.sim_events_run++;
            num_events++;
            if ( num_events > 100000 ) {
                pr_debug( "Error too many events!!!" );
                repgame_fatal( );
            }
        }
        event->~BlockUpdateEvent( );
        this->slot_free( event );
    }
}

void repgame_drain_block_updates( RepGameState &repGameState ) {
    // Piston landing tombstones live for one redstone tick — they make the
    // block-drop check see moves that landed earlier in this gt.
    if ( repGameState.piston_landed_gt != redstone_tick_now( repGameState ) ) {
        repGameState.piston_landed.clear( );
        repGameState.piston_landed_gt = redstone_tick_now( repGameState );
    }
    // Load-time convergence revival + the timer-event capture scan run
    // before either drain: the scan must copy an event into its chunk
    // record before the drain that would fire it into an unloaded cell.
    redstone_persist_tick( repGameState );
    repGameState.blockUpdateQueue.processAllBlockUpdates( repGameState, repGameState.tick_number );
    repGameState.redstoneQueue.processUpTo( repGameState, redstone_tick_now( repGameState ) );
    // Wire-instant redstone: after both queue drains, settle dust power/
    // shape, solid power and mechanism activation to their fixed point —
    // only gates (torch/repeater/piston/door/button) stay on the queues.
    redstone_settle( repGameState );
}

bool BlockUpdateOrderCompare::operator( )( const BlockUpdateEvent *a, const BlockUpdateEvent *b ) const {
    return a->tick_number > b->tick_number;
}

BlockUpdateEvent::BlockUpdateEvent( const long tick_number ) : tick_number( tick_number ) {};
