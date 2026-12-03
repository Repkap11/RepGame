#include <stdlib.h>

#include "common/block_update_events/redstone_settle.hpp"
#include "common/block_update_events/BlockNextToChangeEvent.hpp"
#include "common/block_update_events/PlayerBlockPlacedEvent.hpp"
#include "common/block_update_events/PistonEvent.hpp"
#include "common/block_update_events/DoorEvent.hpp"
#include "common/block_update_events/TntExplodeEvent.hpp"
#include "common/block_update_events/schedule.hpp"
#include "common/constants_redstone.hpp"
#include "common/game/game_state.hpp"
#include "common/multiplayer.hpp"
#include "common/sim_authority.hpp"
#include "common/world.hpp"
#include "common/Logging.hpp"

#include <deque>
#include <unordered_set>

// Pathology backstop: recomputes are change-driven and bounded in practice
// by the power-15 frontier, but a cap guarantees a drain can't hang. The
// 100k scale mirrors the event-queue guard; hitting it means a real bug.
#define REDSTONE_SETTLE_ITERATION_CAP 100000L

static float settle_frand( ) {
    return static_cast<float>( rand( ) ) / static_cast<float>( RAND_MAX );
}

int redstone_wake_offsets( World &world, const glm::ivec3 &pos, glm::ivec3 *out ) {
    int count = 0;
    static const glm::ivec3 neighbor_offsets[ 6 ] = {
        glm::ivec3( 0, 1, 0 ),  //
        glm::ivec3( 0, -1, 0 ), //
        glm::ivec3( 1, 0, 0 ),  //
        glm::ivec3( -1, 0, 0 ), //
        glm::ivec3( 0, 0, 1 ),  //
        glm::ivec3( 0, 0, -1 ), //
    };
    for ( const glm::ivec3 &offset : neighbor_offsets ) {
        out[ count++ ] = offset;
    }

    // Also notify the dust cells diagonally away: dust at pos+horiz+up or
    // pos+horiz+down may feed on pos or render a connection toward it. Each
    // diagonal edge is gated by the corner cell between the two dusts — the
    // cell above pos for the up-and-over edge, the side cell for the
    // down-and-over edge — so only wake a diagonal dust while its corner is
    // open. Missing a wake left dust stuck powered or dark beside glass.
    const BlockState above_state = world.get_loaded_block( pos + glm::ivec3( 0, 1, 0 ) );
    const bool corner_above_open = above_state.id == LAST_BLOCK_ID || !block_definition_get_definition( above_state.id )->is_solid;
    const glm::ivec3 horiz_offsets[ 4 ] = {
        glm::ivec3( 1, 0, 0 ),  //
        glm::ivec3( -1, 0, 0 ), //
        glm::ivec3( 0, 0, 1 ),  //
        glm::ivec3( 0, 0, -1 ), //
    };
    for ( const glm::ivec3 &horiz : horiz_offsets ) {
        const BlockState side_state = world.get_loaded_block( pos + horiz );
        if ( side_state.id == LAST_BLOCK_ID ) {
            continue;
        }
        const Block *side = block_definition_get_definition( side_state.id );
        if ( corner_above_open ) {
            out[ count++ ] = horiz + glm::ivec3( 0, 1, 0 );
        }
        if ( !side->is_solid ) {
            out[ count++ ] = horiz + glm::ivec3( 0, -1, 0 );
        }
    }
    return count;
}

void redstone_note_write( RepGameState &state, const glm::ivec3 &pos ) {
    state.redstone_dirty_seeds.insert( pos );
}

void repgame_redstone_edge_triggers( RepGameState &repGameState, const glm::ivec3 &pos, //
                                     const BlockState &prev_state, const BlockState &written_state, bool state_update ) {
    const Block *new_block = block_definition_get_definition( written_state.id );

    // A door opens/closes on a change to the combined power of both halves —
    // MC edge semantics: rising opens, falling closes, and a hand toggle in
    // between survives until the next edge. Queued 1 game tick out so the
    // new power state is visible; the event re-reads live state, so stale
    // triggers are harmless.
    if ( state_update && new_block->is_door && written_state.id == prev_state.id ) {
        const glm::ivec3 other_pos = pos + ( new_block->is_door_upper ? glm::ivec3( 0, -1, 0 ) : glm::ivec3( 0, 1, 0 ) );
        const int other_power = repGameState.world.get_loaded_block( other_pos ).current_redstone_power;
        const bool powered_before = prev_state.current_redstone_power > 0 || other_power > 0;
        const bool powered_after = written_state.current_redstone_power > 0 || other_power > 0;
        if ( powered_before != powered_after ) {
            const glm::ivec3 lower_pos = new_block->is_door_upper ? other_pos : pos;
            schedule_redstone_update<DoorEvent>( repGameState, DOOR_DELAY_GT, lower_pos, DoorEvent::SYNC_POWER );
        }
    }
    // A piston starts its move on the power edge's game tick — the slide
    // itself takes PISTON_MOVE_GT before the blocks land. Runs inline, right
    // after the new power state was written above: scheduling a delay-0
    // event instead would leave the base showing its unpowered model for a
    // drain on retraction. The event re-reads live state, so stale triggers
    // are harmless.
    if ( new_block->is_piston && ( prev_state.current_redstone_power > 0 ) != ( written_state.current_redstone_power > 0 ) ) {
        piston_update( repGameState, pos );
    }

    // TNT ignites on a rising power edge: tnt_ignite removes the block,
    // spawns the primed (flashing) body with a small hop like MC, and
    // queues the explosion for when its fuse ends.
    if ( new_block->is_tnt && prev_state.current_redstone_power == 0 && written_state.current_redstone_power > 0 ) {
        const glm::vec3 hop( ( settle_frand( ) - 0.5f ) * 0.6f, 1.5f, ( settle_frand( ) - 0.5f ) * 0.6f );
        tnt_ignite( repGameState, glm::vec3( pos ) + 0.5f, hop, TNT_FUSE_TICKS, new_block->is_inverse_tnt );
    }
}

void redstone_settle( RepGameState &state ) {
    if ( state.redstone_dirty_seeds.empty() ) {
        return;
    }
    World &world = state.world;
    long iterations = 0;
    std::deque<glm::ivec3> worklist;
    std::unordered_set<glm::ivec3> queued;

    const auto push = [ &worklist, &queued ]( const glm::ivec3 &p ) {
        if ( queued.insert( p ).second ) {
            worklist.push_back( p );
        }
    };

    // Outer loop absorbs seeds: writes inside the pass (piston moves, TNT
    // ignition, the cascade's own spreading) seed their cells back through
    // queue_neighbor_block_updates, so the pass repeats until both the
    // worklist and the seed set are quiescent.
    while ( true ) {
        for ( const glm::ivec3 &seed : state.redstone_dirty_seeds ) {
            // The written cell itself recomputes too — its own power/shape
            // may be stale (freshly placed dust starts at power 0).
            push( seed );
            glm::ivec3 offsets[ 14 ];
            const int count = redstone_wake_offsets( world, seed, offsets );
            for ( int i = 0; i < count; i++ ) {
                push( seed + offsets[ i ] );
            }
        }
        state.redstone_dirty_seeds.clear( );
        if ( worklist.empty( ) ) {
            break;
        }
        while ( !worklist.empty( ) ) {
            const glm::ivec3 pos = worklist.front( );
            worklist.pop_front( );
            queued.erase( pos );
            if ( ++iterations > REDSTONE_SETTLE_ITERATION_CAP ) {
                pr_debug( "redstone_settle: iteration cap %ld hit, dropping %zu pending seeds", REDSTONE_SETTLE_ITERATION_CAP, state.redstone_dirty_seeds.size( ) );
                state.redstone_dirty_seeds.clear( );
                return;
            }
            const BlockState cur = world.get_loaded_block( pos );
            if ( cur.id == LAST_BLOCK_ID ) {
                continue;
            }
            // Torches keep their 2 gt queued write exclusively: their stored
            // power is the invariant-source input a cascade reads, and an
            // instant write here would let inverter loops oscillate inside
            // one drain.
            if ( cur.id == REDSTONE_TORCH ) {
                continue;
            }
            // Simulation authority: only the cell's owner writes and spreads
            // it — reading foreign cells as inputs is fine, but their
            // recompute/write/edge-trigger is the owner's pass, seeded by
            // the relayed-write wake.
            if ( !sim_owns_cell( state, pos ) ) {
                continue;
            }
            const BlockState merged = recompute_cell_redstone_state( world, pos, cur );
            if ( BlockStates_equal( merged, cur ) ) {
                continue;
            }
            // In-place power/display write, same effective behavior as a
            // state_update event write but recomputed from live state, so
            // no staleness guards are needed: merged starts as a copy of
            // cur, carrying piston_extended/waterlogged along untouched.
            world.set_loaded_block( pos, merged );
            state.multiplayer.set_block( pos, merged, NET_BU_FLAG_NO_DEBRIS );
            repgame_redstone_edge_triggers( state, pos, cur, merged, true );
            // Same fanout as any write: the physics wakes drive everything
            // the settle doesn't own — torch power re-evaluation (their 2 gt
            // write), repeater input scheduling, and the support/gravity/
            // fluid checks. Without them a cascade-powered stone would never
            // turn its torch off. The seed insertion is a redundant no-op
            // for the cascade itself — the worklist spread below covers it
            // within this pass.
            queue_neighbor_block_updates( state, pos );

            glm::ivec3 offsets[ 14 ];
            const int count = redstone_wake_offsets( world, pos, offsets );
            for ( int i = 0; i < count; i++ ) {
                push( pos + offsets[ i ] );
            }
        }
    }
}
