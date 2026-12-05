#include "common/block_update_events/PistonEvent.hpp"

#include <algorithm>
#include <climits>
#include <vector>

#include "common/RepGame.hpp"
#include "common/audio.hpp"
#include "common/multiplayer.hpp"
#include "common/block.hpp"
#include "common/block_update_events/PlayerBlockPlacedEvent.hpp"
#include "common/block_update_events/BlockNextToChangeEvent.hpp"
#include "common/block_update_events/schedule.hpp"
#include "common/constants_redstone.hpp"
#include "common/observer.hpp"
#include "common/sim_authority.hpp"

// Max blocks a piston can move in one extension (MC's push limit).
#define PISTON_PUSH_LIMIT 12

PistonEvent::PistonEvent( long tick_number, const glm::ivec3 &pos ) : BlockUpdateEvent( tick_number ), block_pos( pos ) {
    this->name = "PistonEvent";
}
PistonLandEvent::PistonLandEvent( long tick_number, const glm::ivec3 &pos ) : BlockUpdateEvent( tick_number ), block_pos( pos ) {
    this->name = "PistonLandEvent";
}

bool PistonEvent::sim_allowed( const RepGameState &state ) const {
    return sim_owns_cell( state, this->block_pos );
}
bool PistonLandEvent::sim_allowed( const RepGameState &state ) const {
    if ( sim_owns_cell( state, this->block_pos ) ) {
        return true;
    }
    // The move was authorised once at the base as a SimWrite::Structure and
    // must not split at a chunk border: the base's owner still lands cells
    // outside its own chunks — dropping the landing orphans the
    // MOVING_PISTON.
    const auto it = state.piston_moves.find( this->block_pos );
    return it != state.piston_moves.end( ) && sim_owns_cell( state, it->second.base );
}

void PistonEvent::on_sim_dropped( RepGameState & ) {
    // No dedupe slot — piston_moves entries belong to the landing cells.
}

void PistonLandEvent::on_sim_dropped( RepGameState &state ) {
    // Release the move entry piston_land_cell would have consumed; the
    // MOVING_PISTON cell's {display_id, rotation} fallback can still land.
    state.piston_moves.erase( this->block_pos );
}

bool PistonEvent::capture_timer( TimerFileRecord & ) const {
    // Not a persisted timer: a piston's next move re-derives from the
    // cell's stored power on the next edge.
    return false;
}

bool PistonLandEvent::capture_timer( TimerFileRecord & ) const {
    // Not a persisted timer: in-flight MOVING_PISTON cells land via the
    // piston_moves side table or their fallback encoding on the next tick.
    return false;
}

// True if a piston can move this block — `extending` selects push vs pull:
// MC's PUSH_ONLY blocks (glazed terracotta) move when pushed but are never
// part of a pull. Only solid blocks move; non-solids in the push path are
// destroyed and can never be pulled back.
static bool piston_can_move( const BlockState &block_state, bool extending ) {
    if ( block_state.id == AIR || block_state.id == LAST_BLOCK_ID ) {
        return false;
    }
    const Block *block = block_definition_get_definition( block_state.id );
    if ( !block->collides_with_player || block->piston_immovable || block->is_piston_head || block_state.id == MOVING_PISTON ) {
        return false;
    }
    if ( !extending && block->piston_push_only ) {
        return false;
    }
    // An extended piston can't be moved: it would leave its head behind
    // pointing at a cell that no longer contains the base. MC tests the
    // EXTENDED blockstate — a powered piston whose push was refused stayed
    // retracted and moves fine.
    if ( block->is_piston && block_state.piston_extended ) {
        return false;
    }
    return true;
}

// A move's start writes go out with NO_DEBRIS so remote clients see the
// MOVING_PISTON cells (and the retracting base) while the slide animates —
// the movers themselves arrive as BODY_PISTON entity spawns. Neighbour
// updates still queue so redstone and support re-evaluate around every
// moved block.
static void piston_set_block( RepGameState &repGameState, const glm::ivec3 &pos, const BlockState &block_state ) {
    // Structure: the push is authorised once at the (owner-gated) base cell —
    // the MOVING_PISTON run never splits at a chunk border.
    sim_write_block( repGameState, pos, block_state, SimWrite::Structure, NET_BU_FLAG_NO_DEBRIS );
    queue_neighbor_block_updates( repGameState, pos );
}

// Piston heads and bases have no neighbour-dependent shape — an all-AIR
// snapshot with the centre filled is enough.
static BlockEmitNeighbors piston_nb_air( const BlockState &center ) {
    BlockEmitNeighbors nb;
    for ( int i = 0; i < 27; i++ ) {
        nb.cells[ i ] = BLOCK_STATE_AIR;
    }
    nb.at( 0, 0, 0 ) = center;
    return nb;
}

void piston_land_cell( RepGameState &state, const glm::ivec3 &pos ) {
    World &world = state.world;
    const BlockState cur = world.get_loaded_block( pos );
    if ( cur.id == LAST_BLOCK_ID ) {
        // Land event on an unloaded cell: drop the entry, nothing to write.
        state.piston_moves.erase( pos );
        return;
    }
    const auto it = state.piston_moves.find( pos );
    if ( it != state.piston_moves.end( ) ) {
        if ( cur.id == MOVING_PISTON ) {
            world.set_loaded_block( pos, it->second.carried );
        }
        if ( it->second.body_id != 0 ) {
            // The mover keeps drawing at its slide end until the chunk
            // remeshes — avoids a flicker frame.
            state.world.bodies.take( it->second.body_id, nullptr );
        }
        state.piston_landed[ pos ] = it->second.base;
        state.piston_moves.erase( it );
    } else if ( cur.id == MOVING_PISTON ) {
        // No side-table entry (crash or stale cell): land the {display_id,
        // rotation} fallback encoding.
        const BlockState landed = { cur.display_id, cur.rotation, 0, cur.display_id, 0 };
        world.set_loaded_block( pos, landed );
    }
    // A landed piston re-reads live power: a retraction's MOVING_PISTON base
    // cell ignores redstone while it slides, so re-powering during the slide
    // is picked up here instead (also covers the fallback landing path).
    {
        const BlockState settled = world.get_loaded_block( pos );
        if ( settled.id != LAST_BLOCK_ID && block_definition_get_definition( settled.id )->is_observer ) {
            // MC (Java): the landing's neighbour-shape pass reaches the
            // observer's own facing while it still carries its moved state,
            // so an unpowered observer arms a pulse (observer_schedule_pulse
            // skips powered ones). Runs before the reset below so a powered
            // observer turns off without a fresh pulse.
            observer_schedule_pulse( state, pos );
            // A powered observer landing with no pulse pending turns off —
            // the move consumed its trigger.
            if ( settled.current_redstone_power > 0 && state.pending_observer_ticks.find( pos ) == state.pending_observer_ticks.end( ) ) {
                BlockState unpowered = settled;
                unpowered.current_redstone_power = 0;
                world.set_loaded_block( pos, unpowered );
            }
        }
        if ( settled.id != LAST_BLOCK_ID && block_definition_get_definition( settled.id )->is_piston ) {
            const int power = piston_activation_power( world, pos, settled );
            if ( power != settled.current_redstone_power ) {
                BlockState repowered = settled;
                repowered.current_redstone_power = power;
                world.set_loaded_block( pos, repowered );
            }
            if ( power > 0 ) {
                schedule_redstone_update<PistonEvent>( state, 0, pos );
            }
        }
    }
    // Relay what the cell settled to — the carried/fallback state lands the
    // MOVING_PISTON the start write sent earlier. BodySim: the landing runs
    // on the client simulating the move (the random-tick caller is already
    // owner-gated on this cell).
    sim_write_block( state, pos, world.get_loaded_block( pos ), SimWrite::BodySim, NET_BU_FLAG_NO_DEBRIS );
    queue_neighbor_block_updates( state, pos );
}

void piston_finish_moves( RepGameState &state, const glm::ivec3 &base_pos ) {
    // A power flip mid-move lands the in-flight move first, so the new edge
    // sees settled cells (MC's finish-on-reverse).
    std::vector<glm::ivec3> pending;
    for ( const auto &entry : state.piston_moves ) {
        if ( entry.second.base == base_pos ) {
            pending.push_back( entry.first );
        }
    }
    for ( const glm::ivec3 &pos : pending ) {
        piston_land_cell( state, pos );
    }
}

// --- Slime/honey structure resolution (port of MC's PistonStructureResolver) --

struct PistonStructure {
    std::vector<glm::ivec3> push;    // cells to move; destinations are pos + move_dir
    std::vector<glm::ivec3> destroy; // non-colliding cells broken by the move
};

// A cell coordinate that can never occur — the extend pass's free_cell.
static const glm::ivec3 PISTON_NO_CELL( INT_MIN, INT_MIN, INT_MIN );

// 0 unless the block is a real sticky block (slime=1, honey=2).
static int piston_sticky_group_of( const BlockState &s ) {
    if ( s.id >= LAST_BLOCK_ID ) {
        return 0;
    }
    return block_definition_get_definition( s.id )->piston_sticky_group;
}

// a sticks to b iff either side is sticky and they are not two different
// sticky groups (slime never sticks to honey). Air and PUSH_ONLY blocks
// (glazed terracotta) never stick.
static bool piston_can_stick( const BlockState &a, const BlockState &b ) {
    if ( a.id == AIR || b.id == AIR ) {
        return false;
    }
    if ( block_definition_get_definition( a.id )->piston_push_only || block_definition_get_definition( b.id )->piston_push_only ) {
        return false;
    }
    const int ga = piston_sticky_group_of( a );
    const int gb = piston_sticky_group_of( b );
    return ( ga || gb ) && !( ga && gb && ga != gb );
}

struct PistonResolver {
    World &world;
    const glm::ivec3 base;
    const glm::ivec3 move;
    const glm::ivec3 free_cell; // reads as AIR (the retracting head cell)
    bool extending;
    PistonStructure &out;
    bool failed = false;

    BlockState read( const glm::ivec3 &pos ) {
        if ( pos == free_cell ) {
            return BLOCK_STATE_AIR;
        }
        const BlockState s = world.get_loaded_block( pos );
        if ( s.id == LAST_BLOCK_ID ) {
            failed = true; // an unloaded read fails the whole resolve
        }
        return s;
    }

    bool in_push( const glm::ivec3 &pos ) const {
        return std::find( out.push.begin( ), out.push.end( ), pos ) != out.push.end( );
    }

    // For the 4 directions perpendicular to move, sticky neighbours join the
    // structure. A neighbour that can't move is ignored via add_line's
    // early-return, not failed.
    void add_branching( const glm::ivec3 &pos_ref ) {
        // Copy: callers pass elements of out.push, which nested add_line
        // push_backs may reallocate — a reference would dangle.
        const glm::ivec3 pos = pos_ref;
        const BlockState cs = read( pos );
        for ( int axis = 0; axis < 3; axis++ ) {
            if ( move[ axis ] != 0 ) {
                continue;
            }
            for ( int sign = -1; sign <= 1; sign += 2 ) {
                glm::ivec3 d( 0 );
                d[ axis ] = sign;
                const glm::ivec3 np = pos + d;
                const BlockState ns = read( np );
                if ( failed ) {
                    return;
                }
                if ( piston_can_stick( cs, ns ) && !add_line( np ) ) {
                    failed = true;
                }
                if ( failed ) {
                    return;
                }
            }
        }
    }

    // Walk backwards (-move) to the start of the stuck run containing `from`,
    // then walk forwards (+move) adding cells. Returns false on failure.
    bool add_line( const glm::ivec3 &from ) {
        const BlockState s = read( from );
        if ( failed ) {
            return false;
        }
        if ( s.id == AIR || !piston_can_move( s, extending ) || from == base || in_push( from ) ) {
            return true; // ignored
        }
        glm::ivec3 back = from;
        for ( ;; ) {
            const glm::ivec3 next = back - move;
            if ( next == base ) {
                break;
            }
            const BlockState cs = read( back );
            if ( failed ) {
                return false;
            }
            // MC's addBlockLine back-walk loops while the block it has
            // reached is sticky — a non-sticky block never drags whatever
            // sticks to its back face (a slime behind the pushed cobble
            // stays put).
            if ( piston_sticky_group_of( cs ) == 0 ) {
                break;
            }
            const BlockState ns = read( next );
            if ( failed ) {
                return false;
            }
            if ( !piston_can_stick( cs, ns ) || !piston_can_move( ns, extending ) ) {
                break;
            }
            back = next;
        }
        glm::ivec3 cur = back;
        for ( ;; ) {
            const BlockState cs = read( cur );
            if ( failed ) {
                return false;
            }
            const Block *cb = block_definition_get_definition( cs.id );
            if ( cs.id == AIR || cb->can_be_placed_in ) {
                return true; // free cell ends the line
            }
            const auto it = std::find( out.push.begin( ), out.push.end( ), cur );
            if ( it != out.push.end( ) ) {
                // MC's reorderListAtCollision: the cells after the collision
                // point move to the front (so they are written first), get
                // their branches resolved, and the colliding cell ends last.
                const int n = static_cast<int>( it - out.push.begin( ) );
                std::rotate( out.push.begin( ), out.push.begin( ) + n + 1, out.push.end( ) );
                const int moved = static_cast<int>( out.push.size( ) ) - n - 1;
                std::vector<glm::ivec3> moved_pos( out.push.begin( ), out.push.begin( ) + moved );
                for ( const glm::ivec3 &p : moved_pos ) {
                    add_branching( p );
                    if ( failed ) {
                        return false;
                    }
                }
                return true;
            }
            if ( cur == base ) {
                return false;
            }
            if ( !cb->collides_with_player ) {
                // Destroyable non-solid ends the line and is broken.
                if ( static_cast<int>( out.push.size( ) + out.destroy.size( ) ) + 1 > PISTON_PUSH_LIMIT ) {
                    return false;
                }
                out.destroy.push_back( cur );
                return true;
            }
            if ( !piston_can_move( cs, extending ) ) {
                return false;
            }
            if ( static_cast<int>( out.push.size( ) + out.destroy.size( ) ) + 1 > PISTON_PUSH_LIMIT ) {
                return false;
            }
            out.push.push_back( cur );
            cur += move;
        }
    }
};

static bool piston_resolve( World &world, const glm::ivec3 &base, const glm::ivec3 &start,
                            const glm::ivec3 &move, bool extending, const glm::ivec3 &free_cell,
                            PistonStructure &out ) {
    PistonResolver r{ world, base, move, free_cell, extending, out };
    const BlockState s = r.read( start );
    if ( r.failed ) {
        return false;
    }
    const Block *sb = block_definition_get_definition( s.id );
    if ( s.id == AIR || sb->can_be_placed_in ) {
        return true; // free start: empty structure
    }
    if ( !piston_can_move( s, extending ) ) {
        // On extend a breakable non-solid in front is destroyed; anything
        // else immovable (bedrock, extended piston, head, MOVING_PISTON)
        // refuses the whole move.
        if ( extending && !sb->collides_with_player ) {
            out.destroy.push_back( start );
            return true;
        }
        return false;
    }
    if ( !r.add_line( start ) || r.failed ) {
        return false;
    }
    // Branching appends while iterating — index loop, not range-for.
    for ( size_t i = 0; i < out.push.size( ); i++ ) {
        const BlockState cs = r.read( out.push[ i ] );
        if ( r.failed ) {
            return false;
        }
        if ( piston_sticky_group_of( cs ) != 0 ) {
            r.add_branching( glm::ivec3( out.push[ i ] ) );
            if ( r.failed ) {
                return false;
            }
        }
    }
    return true;
}

// Writes the resolved structure: AIR-vacates cells nothing moves into,
// MOVING_PISTON-writes every destination, spawns one mover per moved block,
// and breaks destroy cells into debris. `reserved_dst` is a destination the
// caller writes itself afterwards (the head cell on extend) and must not be
// AIR-vacated. `fallback_id` names the incoming block for debris when no
// push source is found behind a destroy cell.
static void piston_apply_structure( RepGameState &state, const glm::ivec3 &base, const glm::ivec3 &move,
                                    const PistonStructure &structure, long start_gt, const glm::ivec3 &reserved_dst,
                                    BlockID fallback_id ) {
    World &world = state.world;
    const size_t n = structure.push.size( );
    // Capture states and shape snapshots BEFORE any write.
    std::vector<BlockState> states( n );
    std::vector<BlockEmitNeighbors> snaps( n );
    for ( size_t i = 0; i < n; i++ ) {
        states[ i ] = world.get_loaded_block( structure.push[ i ] );
        snaps[ i ] = BlockBodies::world_snapshot( world, structure.push[ i ] );
    }
    std::vector<BlockState> destroy_states( structure.destroy.size( ) );
    for ( size_t i = 0; i < structure.destroy.size( ); i++ ) {
        destroy_states[ i ] = world.get_loaded_block( structure.destroy[ i ] );
    }
    auto is_dst = [ & ]( const glm::ivec3 &p ) {
        for ( const glm::ivec3 &src : structure.push ) {
            if ( src + move == p ) {
                return true;
            }
        }
        return false;
    };
    for ( size_t i = 0; i < n; i++ ) {
        const glm::ivec3 src = structure.push[ i ];
        if ( !is_dst( src ) && src != reserved_dst ) {
            piston_set_block( state, src, BLOCK_STATE_AIR );
            schedule_redstone_update<PistonLandEvent>( state, PISTON_MOVE_GT, src );
        }
    }
    for ( size_t i = 0; i < n; i++ ) {
        const glm::ivec3 src = structure.push[ i ];
        const glm::ivec3 dst = src + move;
        RepGameState::PistonMove pmove;
        pmove.carried = states[ i ];
        pmove.base = base;
        pmove.body_id = world.bodies.spawn_piston_mover( states[ i ], src, dst, start_gt, PISTON_MOVE_GT, snaps[ i ] );
        state.piston_moves[ dst ] = pmove;
        const BlockState moving = { MOVING_PISTON, states[ i ].rotation, 0, states[ i ].id, 0 };
        piston_set_block( state, dst, moving );
        schedule_redstone_update<PistonLandEvent>( state, PISTON_MOVE_GT, dst );
    }
    for ( size_t i = 0; i < structure.destroy.size( ); i++ ) {
        // The incoming block id: step back along -move until a push source.
        BlockID incoming = fallback_id;
        glm::ivec3 step = structure.destroy[ i ] - move;
        for ( size_t k = 0; k <= n; k++ ) {
            bool found = false;
            for ( size_t j = 0; j < n; j++ ) {
                if ( structure.push[ j ] == step ) {
                    incoming = states[ j ].id;
                    found = true;
                    break;
                }
            }
            if ( found ) {
                break;
            }
            step -= move;
        }
        world.spawn_block_debris( structure.destroy[ i ], destroy_states[ i ], incoming );
    }
}

glm::ivec3 piston_break_target( RepGameState &state, const glm::ivec3 &pos ) {
    const BlockState raw = state.world.get_loaded_block( pos );
    if ( raw.id >= LAST_BLOCK_ID ) {
        return pos;
    }
    const BlockState logical = block_state_piston_interaction( raw );
    const Block *part = block_definition_get_definition( logical.id );
    if ( !part->is_piston_head ) {
        return pos;
    }
    if ( raw.id == MOVING_PISTON ) {
        const auto it = state.piston_moves.find( pos );
        if ( it != state.piston_moves.end( ) && it->second.carried.id < LAST_BLOCK_ID &&
             block_definition_get_definition( it->second.carried.id )->is_piston_head ) {
            return it->second.base;
        }
    }
    return piston_head_base( state.world, pos, logical );
}

void piston_update( RepGameState &repGameState, const glm::ivec3 &block_pos ) {
    World &world = repGameState.world;
    const BlockState base_state = world.get_loaded_block( block_pos );
    if ( base_state.id == LAST_BLOCK_ID ) {
        return;
    }
    const Block *base = block_definition_get_definition( base_state.id );
    if ( !base->is_piston ) {
        return;
    }
    const glm::ivec3 dir = piston_facing_dir( base_state.rotation );
    const glm::ivec3 head_pos = block_pos + dir;
    const BlockState head_state = world.get_loaded_block( head_pos );
    const bool head_present = head_state.id != LAST_BLOCK_ID &&
        ( block_definition_get_definition( head_state.id )->is_piston_head ||
          // A MOVING_PISTON carrying a head only survives here when its
          // side-table entry was lost — the display_id fallback still names
          // the head id.
          ( head_state.id == MOVING_PISTON && block_definition_get_definition( head_state.display_id )->is_piston_head ) );
    const bool powered = base_state.current_redstone_power > 0;

    // Already consistent with the stored power — nothing to transition.
    // Returning before piston_finish_moves keeps a spurious wake (the
    // neighbour-update re-check, which runs piston_update on every update
    // like MC's checkIfExtend) from landing an in-flight slide early.
    if ( powered == head_present ) {
        return;
    }

    // MC's block-drop (TRIGGER_DROP, and the same outcome via triggerEvent's
    // isPushable check): power removed while this piston's own extension is
    // still sliding into pos+2dir — the pushed blocks keep sliding to their
    // destinations; only the arm retracts. Pull/retract moves never have a
    // destination at pos+2dir, so a move there belonging to this base is
    // always its extension. Detected before piston_finish_moves, which
    // would otherwise land the whole slide.
    const auto two_it = repGameState.piston_moves.find( head_pos + dir );
    const auto landed_it = repGameState.piston_landed.find( head_pos + dir );
    const bool drop = !powered && ( ( two_it != repGameState.piston_moves.end( ) && two_it->second.base == block_pos ) ||
                                    ( landed_it != repGameState.piston_landed.end( ) && landed_it->second == block_pos ) );
    if ( drop ) {
        // Consume the head's own in-flight move so its queued land event
        // can't materialize the arm — Java finalTicks the head entity, then
        // the retract removes it. Pushed cells stay in flight and land on
        // their scheduled PistonLandEvents.
        const auto head_move = repGameState.piston_moves.find( head_pos );
        if ( head_move != repGameState.piston_moves.end( ) ) {
            if ( head_move->second.body_id != 0 ) {
                world.bodies.take( head_move->second.body_id, nullptr );
            }
            repGameState.piston_moves.erase( head_move );
        }
    } else {
        // A power flip mid-move lands the in-flight move first, so the new
        // edge sees settled cells (MC's finish-on-reverse).
        piston_finish_moves( repGameState, block_pos );
    }

    const long start_gt = redstone_tick_now( repGameState );

    if ( powered ) {
        // Powered: extend unless already extended (checked above).
        // Resolve the pushed structure: slime/honey groups stick together,
        // free cells (air or liquid) end lines, breakable non-solids are
        // destroyed. Failure (push limit, immovable, unloaded cell) leaves
        // everything untouched.
        PistonStructure structure;
        if ( !piston_resolve( world, block_pos, head_pos, dir, /*extending=*/true, PISTON_NO_CELL, structure ) ) {
            return;
        }

        const BlockID head_id = base->is_sticky_piston ? STICKY_PISTON_ARM_COLLISION : PISTON_ARM_COLLISION;
        // The push is physically happening: mark the base extended. This is
        // the only place the flag is set — a powered piston whose scan
        // returned above (push limit, immovable block, unloaded cell) keeps
        // piston_extended=0 and therefore the retracted body model/collision
        // even though current_redstone_power stays 1.
        BlockState base_extended = base_state;
        base_extended.piston_extended = 1;
        piston_set_block( repGameState, block_pos, base_extended );
        // head_pos is reserved: the head write below lands there after the
        // structure's vacates, so the cell ends MOVING_PISTON.
        piston_apply_structure( repGameState, block_pos, dir, structure, start_gt, head_pos, head_id );
        const BlockState head_block_state = { head_id, base_state.rotation, 0, head_id, 0 };
        RepGameState::PistonMove head_move;
        head_move.carried = head_block_state;
        head_move.base = block_pos;
        // The head slides out of the base cell.
        head_move.body_id = world.bodies.spawn_piston_mover( head_block_state, block_pos, head_pos, start_gt, PISTON_MOVE_GT, piston_nb_air( head_block_state ) );
        repGameState.piston_moves[ head_pos ] = head_move;
        const BlockState moving_head = { MOVING_PISTON, base_state.rotation, 0, head_id, 0 };
        piston_set_block( repGameState, head_pos, moving_head );
        schedule_redstone_update<PistonLandEvent>( repGameState, PISTON_MOVE_GT, head_pos );
        audio_play_sfx_gain( "piston_out", audio_distance_gain( glm::distance( repGameState.camera.pos, glm::dvec3( block_pos ) + 0.5 ) ) );
    } else {
        // Unpowered: retract the head, and sticky pistons pull back the block
        // that was directly in front of it (unless this is a block-drop —
        // the still-sliding push is left to reach its destination). Only
        // pull when the head was actually removed — a stale duplicate
        // retract must not pull twice (head_present checked above).
        audio_play_sfx_gain( "piston_in", audio_distance_gain( glm::distance( repGameState.camera.pos, glm::dvec3( block_pos ) + 0.5 ) ) );
        // The base keeps drawing its extended model for the slide: the cell
        // becomes MOVING_PISTON carrying the retracted (power-0, extension-0)
        // base state, and a stationary mover renders the extended (recessed)
        // base until landing.
        BlockState extended = base_state;
        extended.piston_extended = 1;
        RepGameState::PistonMove base_move;
        BlockState settled_base = base_state;
        settled_base.piston_extended = 0;
        base_move.carried = settled_base;
        base_move.base = block_pos;
        base_move.body_id = world.bodies.spawn_piston_mover( extended, block_pos, block_pos, start_gt, PISTON_MOVE_GT, piston_nb_air( extended ) );
        repGameState.piston_moves[ block_pos ] = base_move;
        const BlockState moving_base = { MOVING_PISTON, base_state.rotation, 0, base_state.id, 0 };
        piston_set_block( repGameState, block_pos, moving_base );
        schedule_redstone_update<PistonLandEvent>( repGameState, PISTON_MOVE_GT, block_pos );
        // The retracting head slides into the base cell and expires at
        // arrival — no table entry, nothing to land.
        BlockState slide_state = head_state;
        if ( head_state.id == MOVING_PISTON ) {
            const auto it = repGameState.piston_moves.find( head_pos );
            slide_state = it != repGameState.piston_moves.end( ) ? it->second.carried : BlockState{ head_state.display_id, head_state.rotation, 0, head_state.display_id, 0 };
        }
        world.bodies.spawn_piston_mover( slide_state, head_pos, block_pos, start_gt, PISTON_MOVE_GT, piston_nb_air( slide_state ) );
        if ( base->is_sticky_piston && !drop ) {
            // Resolve the pulled structure: head_pos reads as AIR (the
            // retracting head cell) and is the destination of the block at
            // head_pos+dir, so it is never vacated. A failed pull (push
            // limit, immovable) retracts just the head — correct MC behaviour.
            PistonStructure structure;
            if ( piston_resolve( world, block_pos, head_pos + dir, -dir, /*extending=*/false, head_pos, structure ) && !structure.push.empty( ) ) {
                piston_apply_structure( repGameState, block_pos, -dir, structure, start_gt, PISTON_NO_CELL,
                                        base->is_sticky_piston ? STICKY_PISTON_ARM_COLLISION : PISTON_ARM_COLLISION );
                return;
            }
        }
        // Nothing follows: the head cell just vacates.
        piston_set_block( repGameState, head_pos, BLOCK_STATE_AIR );
        schedule_redstone_update<PistonLandEvent>( repGameState, PISTON_MOVE_GT, head_pos );
    }
}

void PistonEvent::performAction( RepGameState &repGameState ) {
    piston_update( repGameState, this->block_pos );
}

void PistonLandEvent::performAction( RepGameState &repGameState ) {
    piston_land_cell( repGameState, this->block_pos );
}
