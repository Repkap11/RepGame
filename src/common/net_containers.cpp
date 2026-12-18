// Client container sync — see net_containers.hpp for the model. Inbound
// frames only update World-owned container state (+ the pending-loot flag
// and lease bookkeeping); the open UI panel repaints itself each tick
// through repgame_*_sync_icons, so nothing here touches ui state.

#include "common/net_containers.hpp"

#include "common/RepGame.hpp"
#include "common/hopper.hpp"
#include "common/multiplayer.hpp"
#include "common/world.hpp"
#include "common/chunk.hpp"
#include "common/item.hpp"
#include "common/item_entities.hpp"
#include "common/block_update_events/schedule.hpp"
#include "common/mp_test.hpp"
#include "common/game/game_internal.hpp"

#define HOPPER_COOLDOWN_GT 8
#define HOPPER_BACKOFF_CAP_GT 32
// CONTAINER_STATE upload cadence (game ticks).
#define CONTAINER_STATE_FLUSH_GT 4

static glm::ivec3 container_chunk_of( const glm::ivec3 &pos ) {
    return glm::floor( glm::vec3( pos ) / CHUNK_SIZE_F );
}

void NetContainers::open( NetContainerKind kind, const glm::ivec3 &pos ) {
    const NetContainerPosPayload p{ kind, pos.x, pos.y, pos.z };
    this->mp->send( NetMsgType::CONTAINER_OPEN, p );
}

void NetContainers::close( NetContainerKind kind, const glm::ivec3 &pos ) {
    const NetContainerPosPayload p{ kind, pos.x, pos.y, pos.z };
    this->mp->send( NetMsgType::CONTAINER_CLOSE, p );
}

void NetContainers::reset( ) {
    for ( auto &rev : this->revisions ) {
        rev.clear( );
    }
    this->leases.clear( );
    this->pending_leases.clear( );
    this->pending_ops.clear( );
    this->hopper_inflight.clear( );
    this->hopper_pickups.clear( );
    this->cas_batch.clear( );
    this->next_op_id = 1;
    this->last_state_flush_gt = -1;
}

uint32_t NetContainers::last_revision( NetContainerKind kind, const glm::ivec3 &pos ) const {
    const uint8_t k = static_cast<uint8_t>( kind );
    if ( k >= NET_CONTAINER_KIND_COUNT ) {
        return 0;
    }
    const auto it = this->revisions[ k ].find( pos );
    return it == this->revisions[ k ].end( ) ? 0 : it->second;
}

// --- Leases -----------------------------------------------------------------

bool NetContainers::lease_held( const glm::ivec3 &chunk_pos ) const {
    return this->leases.count( chunk_pos ) != 0;
}

void NetContainers::claim( RepGameState &state, const glm::ivec3 &chunk_pos ) {
    (void)state;
    const NetContainerClaimPayload p{ chunk_pos.x, chunk_pos.y, chunk_pos.z };
    this->mp->send( NetMsgType::CONTAINER_CLAIM, p );
}

void NetContainers::release( RepGameState &state, const glm::ivec3 &chunk_pos ) {
    if ( !this->leases.count( chunk_pos ) ) {
        return;
    }
    NetContainerLeasePayload p;
    p.cx = chunk_pos.x;
    p.cy = chunk_pos.y;
    p.cz = chunk_pos.z;
    state.world.collect_chunk_containers( chunk_pos, p.entries );
    this->mp->send( NetMsgType::CONTAINER_RELEASE, p );
    this->leases.erase( chunk_pos );
    this->pending_leases.erase( chunk_pos );
    mp_test::event( &state, "container_release", "\"chunk\":[%d,%d,%d],\"n\":%zu",
                    chunk_pos.x, chunk_pos.y, chunk_pos.z, p.entries.size( ) );
}

void NetContainers::release_all( RepGameState &state ) {
    const std::set<glm::ivec3, Compare_I_Vec3> held = this->leases;
    for ( const glm::ivec3 &chunk_pos : held ) {
        this->release( state, chunk_pos );
    }
}

void NetContainers::release_unloaded( RepGameState &state ) {
    if ( !this->mp->is_active( ) ) {
        return;
    }
    const std::set<glm::ivec3, Compare_I_Vec3> held = this->leases;
    for ( const glm::ivec3 &chunk_pos : held ) {
        if ( !state.world.chunk_is_live( chunk_pos ) ) {
            this->release( state, chunk_pos );
        }
    }
}

void NetContainers::apply_lease( RepGameState &state, const glm::ivec3 &chunk, const NetContainerLeasePayload &p ) {
    state.world.replace_chunk_containers( chunk, p.entries );
    this->leases.insert( chunk );
    mp_test::event( &state, "container_lease", "\"chunk\":[%d,%d,%d],\"n\":%zu",
                    chunk.x, chunk.y, chunk.z, p.entries.size( ) );
}

// --- Ops --------------------------------------------------------------------

void NetContainers::send_op( RepGameState &state, const PendingOp &op ) {
    NetContainerOpPayload p;
    const uint32_t op_id = this->next_op_id++;
    if ( this->next_op_id == 0 ) {
        this->next_op_id = 1;
    }
    p.op_id = op_id;
    p.kind = op.kind;
    p.x = op.pos.x;
    p.y = op.pos.y;
    p.z = op.pos.z;
    p.type = op.type;
    p.from = InsertFrom::ANY;
    p.item = op.item;
    p.count = op.count;
    p.cas = op.cas;
    this->pending_ops[ op_id ] = op;
    this->mp->send( NetMsgType::CONTAINER_OP, p );
    (void)state;
}

void NetContainers::record_slot_write( NetContainerKind kind, const glm::ivec3 &pos, uint32_t slot,
                                       const InventorySlot &expected, const InventorySlot &value ) {
    std::map<uint32_t, SlotCas> &batch = this->cas_batch[ CasKey{ kind, pos } ];
    auto it = batch.find( slot );
    if ( it == batch.end( ) ) {
        batch[ slot ] = SlotCas{ slot, expected, value };
    } else {
        // Repeated writes to one slot keep the first expected value.
        it->second.value = value;
    }
}

void NetContainers::flush_cas( RepGameState &state ) {
    for ( auto &pair : this->cas_batch ) {
        PendingOp op;
        op.type = NetContainerOpType::CAS;
        op.kind = pair.first.kind;
        op.pos = pair.first.pos;
        op.item = 0;
        op.count = 0;
        for ( const auto &slot_pair : pair.second ) {
            op.cas.push_back( slot_pair.second );
        }
        this->send_op( state, op );
    }
    this->cas_batch.clear( );
}

bool NetContainers::hopper_op_in_flight( const glm::ivec3 &hopper_pos ) const {
    return this->hopper_inflight.count( hopper_pos ) != 0;
}

// Pops one `item` out of the hopper's first matching slot (the INSERT
// reservation). Returns false when nothing matched.
static bool hopper_reserve_out( World &world, const glm::ivec3 &hopper_pos, ItemID item ) {
    HopperContents *h = world.get_or_create_hopper_contents( hopper_pos );
    if ( h == nullptr ) {
        return false;
    }
    for ( int i = 0; i < HOPPER_SLOTS; i++ ) {
        InventorySlot &slot = h->slots[ i ];
        if ( slot.item_id == item && slot.quantity > 0 ) {
            if ( --slot.quantity <= 0 ) {
                slot.item_id = LAST_BLOCK_ID;
                slot.quantity = 0;
            }
            world.mark_container_dirty( NetContainerKind::HOPPER, hopper_pos );
            return true;
        }
    }
    return false;
}

bool NetContainers::send_hopper_insert( RepGameState &state, const glm::ivec3 &hopper_pos, NetContainerKind kind,
                                        const glm::ivec3 &target, InsertFrom from, ItemID item ) {
    if ( this->hopper_op_in_flight( hopper_pos ) || !this->lease_held( container_chunk_of( hopper_pos ) ) ) {
        return false;
    }
    if ( !hopper_reserve_out( state.world, hopper_pos, item ) ) {
        return false;
    }
    PendingOp op;
    op.type = NetContainerOpType::INSERT;
    op.kind = kind;
    op.pos = target;
    op.hopper_pos = hopper_pos;
    op.item = static_cast<int32_t>( item );
    op.count = 1;
    const uint32_t op_id = this->next_op_id++;
    if ( this->next_op_id == 0 ) {
        this->next_op_id = 1;
    }
    NetContainerOpPayload p;
    p.op_id = op_id;
    p.kind = kind;
    p.x = target.x;
    p.y = target.y;
    p.z = target.z;
    p.type = NetContainerOpType::INSERT;
    p.from = from;
    p.item = op.item;
    p.count = 1;
    this->pending_ops[ op_id ] = op;
    this->hopper_inflight[ hopper_pos ] = op_id;
    this->mp->send( NetMsgType::CONTAINER_OP, p );
    return true;
}

bool NetContainers::send_hopper_extract( RepGameState &state, const glm::ivec3 &hopper_pos, NetContainerKind kind,
                                         const glm::ivec3 &source ) {
    if ( this->hopper_op_in_flight( hopper_pos ) || !this->lease_held( container_chunk_of( hopper_pos ) ) ) {
        return false;
    }
    HopperContents *h = state.world.get_or_create_hopper_contents( hopper_pos );
    if ( h == nullptr ) {
        return false;
    }
    // Only ask for what fits: an extract OK'ing into a full hopper
    // spills the item as an entity.
    int empty = 0;
    for ( int i = 0; i < HOPPER_SLOTS; i++ ) {
        if ( h->slots[ i ].item_id == LAST_BLOCK_ID || h->slots[ i ].quantity <= 0 ) {
            empty++;
        }
    }
    if ( empty <= h->pending_in ) {
        return false;
    }
    h->pending_in++;
    PendingOp op;
    op.type = NetContainerOpType::EXTRACT;
    op.kind = kind;
    op.pos = source;
    op.hopper_pos = hopper_pos;
    op.item = 0;
    op.count = 1;
    const uint32_t op_id = this->next_op_id++;
    if ( this->next_op_id == 0 ) {
        this->next_op_id = 1;
    }
    NetContainerOpPayload p;
    p.op_id = op_id;
    p.kind = kind;
    p.x = source.x;
    p.y = source.y;
    p.z = source.z;
    p.type = NetContainerOpType::EXTRACT;
    p.from = InsertFrom::ANY;
    p.item = 0;
    p.count = 1;
    this->pending_ops[ op_id ] = op;
    this->hopper_inflight[ hopper_pos ] = op_id;
    this->mp->send( NetMsgType::CONTAINER_OP, p );
    return true;
}

void NetContainers::request_pickup( RepGameState &state, NetEntityId id, const glm::ivec3 &hopper_pos, int32_t room ) {
    if ( room <= 0 || this->hopper_pickups.count( id ) ) {
        return;
    }
    ItemEntities::ItemEntity *it = state.world.items.find_by_net_id( id );
    if ( it == nullptr || it->pickup_pending ) {
        return;
    }
    it->pickup_pending = true;
    this->hopper_pickups[ id ] = hopper_pos;
    this->mp->entities.send_pickup_request( id, room );
}

bool NetContainers::take_hopper_pickup( NetEntityId id, glm::ivec3 *pos ) {
    const auto it = this->hopper_pickups.find( id );
    if ( it == this->hopper_pickups.end( ) ) {
        return false;
    }
    *pos = it->second;
    this->hopper_pickups.erase( it );
    return true;
}

// --- Backoff + put-back helpers ----------------------------------------------

static void hopper_op_fail_backoff( World &world, const glm::ivec3 &hopper_pos ) {
    if ( HopperContents *h = world.get_or_create_hopper_contents( hopper_pos ) ) {
        h->fail_backoff_gt = h->fail_backoff_gt == 0 ? HOPPER_COOLDOWN_GT : h->fail_backoff_gt * 2;
        if ( h->fail_backoff_gt > HOPPER_BACKOFF_CAP_GT ) {
            h->fail_backoff_gt = HOPPER_BACKOFF_CAP_GT;
        }
        h->cooldown_gt = h->fail_backoff_gt;
    }
}

// Puts a reserved item back into the hopper; overflow spills as an item
// entity above it (conservation).
static void hopper_put_back( RepGameState &state, const glm::ivec3 &hopper_pos, ItemID item, int count ) {
    HopperContents *h = state.world.get_or_create_hopper_contents( hopper_pos );
    if ( h != nullptr ) {
        ContainerContents blob = container_to_blob( *h );
        const int accepted = container_insert( NetContainerKind::HOPPER, blob, item, count, InsertFrom::ANY );
        if ( accepted > 0 ) {
            container_from_blob( blob, *h );
            state.world.set_hopper_contents( hopper_pos, *h );
            count -= accepted;
        }
    }
    if ( count > 0 ) {
        state.world.items.spawn( item, count, glm::dvec3( hopper_pos ) + glm::dvec3( 0.5, 1.0, 0.5 ),
                                 repgame_item_drop_hop( ), 10 );
    }
}

// --- CAS rollback (conservation) ----------------------------------------------

// Take `n` of `item` back from the player: cursor stack first, then
// hotbar, then survival. Returns how many could not be taken (the visitor
// may have already dropped them — a bounded race per the design doc).
static int take_from_player( RepGameState &state, ItemID item, int n ) {
    InventorySlot &held = state.ui.held_slot;
    if ( held.item_id == item && held.quantity > 0 ) {
        const int take = std::min( n, held.quantity );
        held.quantity -= take;
        n -= take;
        if ( held.quantity <= 0 ) {
            held.item_id = LAST_BLOCK_ID;
            held.quantity = 0;
            state.ui.holding_slot = false;
        }
    }
    while ( n > 0 && state.hotbar.consumeItem( item, 1 ) ) {
        n--;
    }
    while ( n > 0 && state.survival_inventory.consumeItem( item, 1 ) ) {
        n--;
    }
    return n;
}

void NetContainers::cas_rollback( RepGameState &state, const PendingOp &op ) {
    // Re-fetch: the server answers with the store's snapshot, self-healing
    // the optimistic container writes.
    this->open( op.kind, op.pos );
    cas_reverse_player( state, op.cas );
}

void NetContainers::cas_reverse_player( RepGameState &state, const std::vector<SlotCas> &cas ) {
    // Conservation: the CAS triples give the container's net delta per
    // item — reverse the player side to match.
    std::map<int32_t, int> delta;
    for ( const SlotCas &c : cas ) {
        const InventorySlot e = container_clean_slot( c.expected );
        const InventorySlot v = container_clean_slot( c.value );
        if ( e.item_id != LAST_BLOCK_ID ) {
            delta[ e.item_id ] -= e.quantity;
        }
        if ( v.item_id != LAST_BLOCK_ID ) {
            delta[ v.item_id ] += v.quantity;
        }
    }
    for ( const auto &pair : delta ) {
        const ItemID item = static_cast<ItemID>( pair.first );
        int n = pair.second;
        if ( n < 0 ) {
            // The container lost items the player now holds — take them
            // back; overflow can't be created this way, but a shortfall
            // just stays with the player (bounded race).
            take_from_player( state, item, -n );
        } else if ( n > 0 ) {
            // The container gained items the player deposited — return
            // them; inventory overflow drops on the ground.
            const int leftover = RepGame::give_item_to_player( state, item, n );
            if ( leftover > 0 ) {
                state.world.items.spawn( item, leftover, state.camera.pos, repgame_item_drop_hop( ), 10 );
            }
        }
    }
}

// --- Inbound ops (this client holds the lease) --------------------------------

void NetContainers::handle_op( RepGameState &state, const NetContainerOpPayload &p ) {
    const glm::ivec3 pos( p.x, p.y, p.z );
    NetContainerOpResultPayload result;
    result.op_id = p.op_id;
    result.item = p.item;
    result.count = 0;
    if ( !this->lease_held( container_chunk_of( pos ) ) ) {
        result.status = NetContainerOpStatus::NOT_AUTHORITY;
        this->mp->send( NetMsgType::CONTAINER_OP_RESULT, result );
        return;
    }
    ContainerContents blob;
    state.world.get_container_contents( p.kind, pos, blob );
    const NetContainerKindDef *def = net_container_kind_def( static_cast<uint8_t>( p.kind ) );
    blob.slots.resize( def->slots, InventorySlot{ LAST_BLOCK_ID, 0 } );
    blob.aux.resize( def->aux, 0 );
    bool changed = false;
    switch ( p.type ) {
        case NetContainerOpType::CAS:
            result.status = container_cas( blob, p.cas ) ? NetContainerOpStatus::OK : NetContainerOpStatus::REJECTED;
            changed = result.status == NetContainerOpStatus::OK;
            break;
        case NetContainerOpType::INSERT: {
            const int accepted = container_insert( p.kind, blob, static_cast<ItemID>( p.item ), p.count, p.from );
            result.count = accepted;
            result.status = accepted > 0 ? NetContainerOpStatus::OK : NetContainerOpStatus::REJECTED;
            changed = accepted > 0;
            break;
        }
        case NetContainerOpType::EXTRACT: {
            InventorySlot taken;
            int got = 0;
            for ( int i = 0; i < p.count && container_extract_one( p.kind, blob, taken ); i++ ) {
                result.item = static_cast<int32_t>( taken.item_id );
                got += taken.quantity;
            }
            result.count = got;
            result.status = got > 0 ? NetContainerOpStatus::OK : NetContainerOpStatus::REJECTED;
            changed = got > 0;
            break;
        }
    }
    if ( changed ) {
        state.world.set_container_contents( p.kind, pos, blob );
        // Marks container_dirty — the 4-tick flush uploads it.
        if ( p.kind == NetContainerKind::HOPPER ) {
            // A hopper fed by a foreign op charges its chain cooldown on
            // empty->non-empty, same as a local push.
            HopperContents *h = state.world.get_or_create_hopper_contents( pos );
            if ( h != nullptr && h->cooldown_gt == 0 ) {
                h->cooldown_gt = HOPPER_COOLDOWN_GT;
            }
        }
    }
    this->mp->send( NetMsgType::CONTAINER_OP_RESULT, result );
}

void NetContainers::handle_op_result( RepGameState &state, const NetContainerOpResultPayload &p ) {
    const auto it = this->pending_ops.find( p.op_id );
    if ( it == this->pending_ops.end( ) ) {
        return;
    }
    const PendingOp op = it->second;
    this->pending_ops.erase( it );
    if ( op.type != NetContainerOpType::CAS ) {
        this->hopper_inflight.erase( op.hopper_pos );
    }
    const bool ok = p.status == NetContainerOpStatus::OK;
    switch ( op.type ) {
        case NetContainerOpType::CAS:
            if ( !ok ) {
                // REJECTED / RETRY (NOT_AUTHORITY is re-routed server-side).
                this->cas_rollback( state, op );
            }
            break;
        case NetContainerOpType::INSERT: {
            HopperContents *h = state.world.get_or_create_hopper_contents( op.hopper_pos );
            if ( ok && p.count > 0 ) {
                if ( h != nullptr ) {
                    h->cooldown_gt = HOPPER_COOLDOWN_GT;
                    h->fail_backoff_gt = 0;
                }
            } else {
                hopper_op_fail_backoff( state.world, op.hopper_pos );
                hopper_put_back( state, op.hopper_pos, static_cast<ItemID>( op.item ), 1 );
            }
            break;
        }
        case NetContainerOpType::EXTRACT: {
            HopperContents *h = state.world.get_or_create_hopper_contents( op.hopper_pos );
            if ( h != nullptr && h->pending_in > 0 ) {
                h->pending_in--;
            }
            if ( ok && p.count > 0 ) {
                if ( h != nullptr ) {
                    h->cooldown_gt = HOPPER_COOLDOWN_GT;
                    h->fail_backoff_gt = 0;
                }
                hopper_put_back( state, op.hopper_pos, static_cast<ItemID>( p.item ), p.count );
            } else {
                hopper_op_fail_backoff( state.world, op.hopper_pos );
            }
            break;
        }
    }
}

// --- Frame dispatch ---------------------------------------------------------

bool NetContainers::handle( RepGameState &state, NetMsgType type, int32_t player_id, PacketReader &r ) {
    World &world = state.world;
    ( void )player_id; // container frames are server-originated; id unused
    switch ( type ) {
        case NetMsgType::CONTAINER_LEASE: {
            NetContainerLeasePayload p;
            if ( !net_deserialize_container_lease( r, p ) ) {
                pr_debug( "Malformed CONTAINER_LEASE, skipping" );
                return true;
            }
            const glm::ivec3 chunk( p.cx, p.cy, p.cz );
            if ( world.chunk_is_live( chunk ) ) {
                this->apply_lease( state, chunk, p );
            } else {
                this->pending_leases[ chunk ] = std::move( p );
            }
            return true;
        }
        case NetMsgType::CONTAINER_CONTENTS: {
            NetContainerContentsPayload p;
            if ( !net_deserialize_container_contents( r, p ) ) {
                pr_debug( "Malformed CONTAINER_CONTENTS, skipping" );
                return true;
            }
            const NetContainerKindDef *def = net_container_kind_def( static_cast<uint8_t>( p.kind ) );
            const glm::ivec3 pos( p.x, p.y, p.z );
            this->revisions[ static_cast<uint8_t>( p.kind ) ][ pos ] = p.revision;
            // Two roles: the answer to CONTAINER_OPEN for a live container,
            // or the loot snapshot for one we broke (pending_container_loot).
            // The pending flag is consumed either way so a stale entry can't
            // loot a future container placed at the same position.
            if ( state.pending_container_loot.erase( pos ) ) {
                if ( !def->block_is( world.get_loaded_block( pos ).id ) ) {
                    repgame_loot_container( state, pos, p.slots.data( ), static_cast<int>( p.slots.size( ) ) );
                }
            } else if ( this->lease_held( container_chunk_of( pos ) ) ) {
                // The store is a relay of OUR truth — applying it would
                // overwrite live World state with an up-to-one-flush-stale
                // copy. Revision still recorded above.
            } else if ( def->block_is( world.get_loaded_block( pos ).id ) ) {
                ContainerContents c;
                c.slots = std::move( p.slots );
                c.aux = std::move( p.aux );
                world.set_container_contents( p.kind, pos, c );
            }
            return true;
        }
        case NetMsgType::CONTAINER_SET_SLOT: {
            NetContainerSetSlotPayload p;
            if ( !net_deserialize_container_set_slot( r, p ) ) {
                pr_debug( "Malformed CONTAINER_SET_SLOT, skipping" );
                return true;
            }
            const glm::ivec3 pos( p.x, p.y, p.z );
            this->revisions[ static_cast<uint8_t>( p.kind ) ][ pos ] = p.revision;
            if ( this->lease_held( container_chunk_of( pos ) ) ) {
                // Same stale-store reason as CONTENTS above — the holder's
                // World is authoritative.
                return true;
            }
            // Authoritative write from another viewer (or the correction for
            // one of ours the server normalized). World applies it; the open
            // panel repaints itself from World each tick.
            world.set_container_slot( p.kind, pos, static_cast<int>( p.slot_index ), p.slot_value );
            return true;
        }
        case NetMsgType::CONTAINER_OP: {
            NetContainerOpPayload p;
            if ( !net_deserialize_container_op( r, p ) ) {
                pr_debug( "Malformed CONTAINER_OP, skipping" );
                return true;
            }
            this->handle_op( state, p );
            return true;
        }
        case NetMsgType::CONTAINER_OP_RESULT: {
            NetContainerOpResultPayload p;
            if ( !net_deserialize_container_op_result( r, p ) ) {
                pr_debug( "Malformed CONTAINER_OP_RESULT, skipping" );
                return true;
            }
            this->handle_op_result( state, p );
            return true;
        }
        default:
            return false;
    }
}

// --- Per-tick pump ----------------------------------------------------------

void NetContainers::tick( RepGameState &state ) {
    if ( !this->mp->is_active( ) ) {
        // Singleplayer clears the dirty set — nothing uploads.
        if ( !state.world.container_dirty.empty( ) ) {
            state.world.container_dirty.clear( );
        }
        if ( !state.world.container_seed.empty( ) ) {
            state.world.container_seed.clear( );
        }
        if ( !this->leases.empty( ) ) {
            this->reset( );
        }
        return;
    }
    // Pending LEASEs whose chunks finalized.
    for ( auto it = this->pending_leases.begin( ); it != this->pending_leases.end( ); ) {
        const glm::ivec3 chunk = it->first;
        if ( state.world.chunk_is_live( chunk ) ) {
            NetContainerLeasePayload p = std::move( it->second );
            it = this->pending_leases.erase( it );
            this->apply_lease( state, chunk, p );
        } else {
            ++it;
        }
    }
    this->flush_cas( state );
    // Dirty upload: every 4 game ticks (redstone-clock edges), containers
    // in leased chunks go out as CONTAINER_STATE.
    const long now_gt = redstone_tick_now( state );
    if ( now_gt - this->last_state_flush_gt < CONTAINER_STATE_FLUSH_GT ) {
        return;
    }
    this->last_state_flush_gt = now_gt;
    std::set<std::tuple<uint8_t, int32_t, int32_t, int32_t>> dirty;
    state.world.take_container_dirty( dirty );
    std::set<std::tuple<uint8_t, int32_t, int32_t, int32_t>> seed;
    state.world.take_container_seed( seed );
    for ( const auto &entry : dirty ) {
        const glm::ivec3 pos( std::get<1>( entry ), std::get<2>( entry ), std::get<3>( entry ) );
        const glm::ivec3 chunk_pos = container_chunk_of( pos );
        if ( !this->lease_held( chunk_pos ) ) {
            continue;
        }
        const NetContainerKind kind = static_cast<NetContainerKind>( std::get<0>( entry ) );
        ContainerContents blob;
        if ( !state.world.get_container_contents( kind, pos, blob ) ) {
            continue;
        }
        NetContainerStatePayload p;
        p.kind = kind;
        p.x = pos.x;
        p.y = pos.y;
        p.z = pos.z;
        // SEED: a fortress-chest entry kept through the LEASE apply —
        // fills the server's store only when it has no entry there yet.
        p.flags = seed.count( entry ) ? NET_CONTAINER_STATE_SEED : 0;
        p.slots = blob.slots;
        p.aux = blob.aux;
        this->mp->send( NetMsgType::CONTAINER_STATE, p );
    }
}
