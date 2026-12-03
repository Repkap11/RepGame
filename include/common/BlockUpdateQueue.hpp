#pragma once

#include <new>
#include <queue>
#include <utility>
#include <glm/glm.hpp>
#include "common/block_definitions.hpp" // events' signatures use BlockState/BlockID
class BlockUpdateEvent;
struct RepGameState;
class World;

class BlockUpdateOrderCompare {
  public:
    bool operator( )( const BlockUpdateEvent *a, const BlockUpdateEvent *b ) const;
};

// std::priority_queue keeps its container protected; deriving exposes it
// for the persistence scan, which must iterate (and occasionally extract)
// in-flight events without firing them.
template <typename T, typename Container, typename Compare>
struct IterablePriorityQueue : std::priority_queue<T, Container, Compare> {
    const Container &container( ) const {
        return this->c;
    }
};

class BlockUpdateQueue {
  public:
    BlockUpdateQueue( );
    BlockUpdateQueue( const BlockUpdateQueue & ) = delete;
    BlockUpdateQueue &operator=( const BlockUpdateQueue & ) = delete;
    ~BlockUpdateQueue( );

    // Placement-news an E (a BlockUpdateEvent subclass) into a pooled slot
    // and queues it. The queue owns the event for its whole life — events
    // never outlive it — so slots come from a block pool (seed_fifo_detail's
    // shared 4KB blocks) instead of a heap alloc + shared_ptr per update.
    template <typename E, typename... Args>
    E *addBlockUpdate( Args &&...args ) {
        static_assert( sizeof( E ) <= EVENT_SLOT_BYTES, "BlockUpdateEvent subclass exceeds the event pool slot" );
        E *event = new ( this->slot_alloc( ) ) E( std::forward<Args>( args )... );
        this->pending_events.push( event );
        return event;
    }

    void processAllBlockUpdates( RepGameState &repGameState, long tick_number );
    // The redstone drain: runs every event with tick <= now as one batch.
    void processUpTo( RepGameState &repGameState, long now );

    // Read-only iteration over every in-flight event (unordered — heap
    // layout, not fire order) for the persistence scan. Defined after
    // BlockUpdateEvent below — removal needs the complete type.
    template <typename F>
    void for_each_event( F &&fn ) const;
    // Removes and destroys every event matching pred, rebuilding the heap.
    // For the timer-event capture: extracted events have been copied into
    // a chunk record and must never fire (their target chunk is gone).
    template <typename F>
    int remove_events_if( F &&pred );

    // In-flight events (mp_test `sim.queued` instrumentation).
    size_t event_count( ) const {
        return this->pending_events.size( );
    }

  private:
    static constexpr size_t EVENT_SLOT_BYTES = 128;
    void *slot_alloc( );
    void slot_free( void *p );

    long current_tick;
    IterablePriorityQueue<BlockUpdateEvent *, std::vector<BlockUpdateEvent *>, BlockUpdateOrderCompare> pending_events;
    void *free_slots = nullptr;    // intrusive list through dead slots
    char *block_cursor = nullptr;  // next unallocated slot in the newest block
    char *block_end = nullptr;
    std::vector<void *> pool_blocks; // owned 4KB blocks, returned to the pool at exit
};

struct TimerFileRecord;

class BlockUpdateEvent {
  public:
    BlockUpdateEvent( long tick_number );
    const char *name = "Unnamed BlockUpdateEvent";
    virtual void performAction( RepGameState &repGameState ) = 0;

    long tick_number;
    // Simulation-authority contract (sim_authority.hpp) — deliberately
    // pure virtual so every event type states its choice; a new event must
    // decide all three and add itself to test_sim_authority's per-event
    // matrix.
    // Checked at drain time, just before performAction, so ownership
    // changes between scheduling and firing are honored. Decide who may
    // run the event: the owner of its target cell(s) (sim_owns_cell),
    // player intent (unconditional — it applies locally even on a foreign
    // cell), or the body-simulating client (unconditional, by exemption).
    virtual bool sim_allowed( const RepGameState &state ) const = 0;
    // Runs when sim_allowed dropped the event. Decide whether the event
    // holds a dedupe-set slot performAction would have freed
    // (pending_repeater_ticks, pending_fluid_updates, pending_leaf_decay,
    // watched_pressure_plates, piston_moves, ...) and release it here —
    // an unreleased slot wedges the cell until teardown.
    virtual void on_sim_dropped( RepGameState &state ) = 0;
    // Decide whether the event is a persistable timer type
    // (redstone_persist): fill `record` with everything needed to
    // re-schedule it later and return true, or return false.
    virtual bool capture_timer( TimerFileRecord &record ) const = 0;
    virtual ~BlockUpdateEvent( ) {
    }
};

template <typename F>
void BlockUpdateQueue::for_each_event( F &&fn ) const {
    for ( BlockUpdateEvent *event : this->pending_events.container( ) ) {
        fn( event );
    }
}

template <typename F>
int BlockUpdateQueue::remove_events_if( F &&pred ) {
    std::vector<BlockUpdateEvent *> kept;
    int removed = 0;
    for ( BlockUpdateEvent *event : this->pending_events.container( ) ) {
        if ( pred( event ) ) {
            event->~BlockUpdateEvent( );
            this->slot_free( event );
            removed++;
        } else {
            kept.push_back( event );
        }
    }
    if ( !removed ) {
        return 0;
    }
    this->pending_events = IterablePriorityQueue<BlockUpdateEvent *, std::vector<BlockUpdateEvent *>, BlockUpdateOrderCompare>( );
    for ( BlockUpdateEvent *event : kept ) {
        this->pending_events.push( event );
    }
    return removed;
}
