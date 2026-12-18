// Server container sync — see server_containers.hpp for the model. This is
// the generic merge of what used to be ~500 lines of near-verbatim
// chest/furnace machinery in server_logic.cpp: the differences that remain
// are the NetContainerKindDef rows (wire arity, block predicate, sidecar
// file) in common/container.cpp.
//
// v28: no server ticking — the chunk OWNER simulates containers under the
// lease and uploads CONTAINER_STATE; the server keeps the store, routes
// CONTAINER_OP requests, and relays CONTENTS to open GUIs only.

#include "server/server_containers.hpp"

#include <stdio.h>

#include <algorithm>
#include <cmath>

#include "common/chunk.hpp"
#include "common/constants_world.hpp"
#include "common/container_ops.hpp"
#include "server/server.hpp"
#include "server/server_logic.hpp"

#define pr_debug( fmt, ... ) fprintf( stdout, "%s:%d:%s():" fmt "\n", __FILE__, __LINE__, __func__, ##__VA_ARGS__ );

void ServerContainers::init( ServerLogic *logic ) {
    this->logic = logic;
    for ( int i = 0; i < NET_CONTAINER_KIND_COUNT; i++ ) {
        this->sets[ i ].def = net_container_kind_def( static_cast<uint8_t>( i ) );
    }
}

ServerContainerChunk &ServerContainers::ensureChunk( Set &set, const glm::ivec3 &chunk_pos ) {
    ServerContainerChunk &chunk = set.chunks[ chunk_pos ];
    if ( !chunk.loaded ) {
        chunk.loaded = true;
        // First access in a chunk pulls in every container the sidecar file
        // has, so persisting writes the complete set.
        ContainerContentsMap loaded;
        set.def->load( this->logic->map_storage, chunk_pos, loaded );
        for ( auto &pair : loaded ) {
            chunk.entries[ pair.first ].contents = std::move( pair.second );
        }
    }
    return chunk;
}

ServerContainerEntry &ServerContainers::entryFor( Set &set, ServerContainerChunk &chunk, const glm::ivec3 &pos ) {
    ServerContainerEntry &entry = chunk.entries[ pos ];
    // Entries always carry the kind's exact slot/aux arity — a default-
    // constructed entry gets normalized here (loads already arrive exact).
    if ( static_cast<int>( entry.contents.slots.size( ) ) != set.def->slots ) {
        entry.contents.slots.assign( set.def->slots, InventorySlot{ LAST_BLOCK_ID, 0 } );
    }
    if ( static_cast<int>( entry.contents.aux.size( ) ) != set.def->aux ) {
        entry.contents.aux.assign( set.def->aux, 0 );
    }
    return entry;
}

void ServerContainers::persistChunk( Set &set, const glm::ivec3 &chunk_pos ) {
    const auto it = set.chunks.find( chunk_pos );
    if ( it == set.chunks.end( ) || !it->second.dirty ) {
        return;
    }
    ContainerContentsMap contents;
    for ( const auto &pair : it->second.entries ) {
        contents[ pair.first ] = pair.second.contents;
    }
    set.def->persist( this->logic->map_storage, chunk_pos, contents );
    it->second.dirty = false;
}

bool ServerContainers::chunkHasSubscribers( const Set &set, const glm::ivec3 &chunk_pos ) const {
    const auto cit = set.chunks.find( chunk_pos );
    if ( cit == set.chunks.end( ) ) {
        return false;
    }
    for ( const auto &pair : cit->second.entries ) {
        const auto sit = set.subscribers.find( pair.first );
        if ( sit != set.subscribers.end( ) && !sit->second.empty( ) ) {
            return true;
        }
    }
    return false;
}

int ServerContainers::leaseHolder( const glm::ivec3 &chunk_pos ) const {
    const auto it = this->leases.find( chunk_pos );
    return it == this->leases.end( ) ? -1 : it->second.fd;
}

int ServerContainers::lease_waiters( const glm::ivec3 &chunk_pos ) const {
    const auto it = this->leases.find( chunk_pos );
    return it == this->leases.end( ) ? 0 : static_cast<int>( it->second.waiting.size( ) );
}

void ServerContainers::sendContents( Server &server, int client_fd, const Set &set, const glm::ivec3 &pos, const ServerContainerEntry &entry ) {
    NetContainerContentsPayload p;
    p.kind = set.def->kind;
    p.x = pos.x;
    p.y = pos.y;
    p.z = pos.z;
    p.revision = entry.revision;
    p.slots = entry.contents.slots;
    p.aux = entry.contents.aux;
    server.send( client_fd, NetMsgType::CONTAINER_CONTENTS, p );
}

void ServerContainers::sendContentsToSubscribers( Server &server, const Set &set, const glm::ivec3 &pos, const ServerContainerEntry &entry, int exclude_fd ) {
    const auto sit = set.subscribers.find( pos );
    if ( sit == set.subscribers.end( ) ) {
        return;
    }
    NetContainerContentsPayload p;
    p.kind = set.def->kind;
    p.x = pos.x;
    p.y = pos.y;
    p.z = pos.z;
    p.revision = entry.revision;
    p.slots = entry.contents.slots;
    p.aux = entry.contents.aux;
    PacketWriter w;
    net_serialize_container_contents( w, p );
    server.broadcast_to( sit->second, NetMsgType::CONTAINER_CONTENTS, 0, w.buf( ), exclude_fd );
}

void ServerContainers::sendCorrection( Server &server, int client_fd, const Set &set, const glm::ivec3 &pos ) {
    // Never materialize an entry for the correction — an unknown container
    // corrects to an empty snapshot.
    const glm::ivec3 chunk_pos = glm::floor( glm::vec3( pos ) / CHUNK_SIZE_F );
    ServerContainerEntry empty;
    empty.contents.slots.assign( set.def->slots, InventorySlot{ LAST_BLOCK_ID, 0 } );
    empty.contents.aux.assign( set.def->aux, 0 );
    const ServerContainerEntry *entry = &empty;
    const auto cit = set.chunks.find( chunk_pos );
    if ( cit != set.chunks.end( ) ) {
        const auto eit = cit->second.entries.find( pos );
        if ( eit != cit->second.entries.end( ) ) {
            entry = &eit->second;
        }
    }
    this->sendContents( server, client_fd, set, pos, *entry );
}

void ServerContainers::unsubscribePos( Set &set, int client_fd, const glm::ivec3 &pos ) {
    const auto it = set.client_open.find( client_fd );
    if ( it == set.client_open.end( ) ) {
        return;
    }
    std::vector<glm::ivec3> &positions = it->second;
    const auto pit = std::find( positions.begin( ), positions.end(), pos );
    if ( pit == positions.end( ) ) {
        return;
    }
    positions.erase( pit );
    if ( positions.empty( ) ) {
        set.client_open.erase( it );
    }
    const auto sit = set.subscribers.find( pos );
    if ( sit != set.subscribers.end( ) ) {
        sit->second.erase( client_fd );
        if ( sit->second.empty( ) ) {
            set.subscribers.erase( sit );
        }
    }
    const glm::ivec3 chunk_pos = glm::floor( glm::vec3( pos ) / CHUNK_SIZE_F );
    if ( this->leaseHolder( chunk_pos ) < 0 && !this->chunkHasSubscribers( set, chunk_pos ) ) {
        // Last viewer closed: evict an unmodified cache now, or let the
        // idle timer write+evict a dirty one.
        const auto cit = set.chunks.find( chunk_pos );
        if ( cit != set.chunks.end( ) && !cit->second.dirty ) {
            set.chunks.erase( cit );
        } else if ( cit != set.chunks.end( ) ) {
            this->logic->scheduleChunkSave( chunk_pos );
        }
    }
}

void ServerContainers::unsubscribe( Set &set, int client_fd ) {
    const auto it = set.client_open.find( client_fd );
    if ( it == set.client_open.end( ) ) {
        return;
    }
    const std::vector<glm::ivec3> positions = it->second;
    for ( const glm::ivec3 &pos : positions ) {
        this->unsubscribePos( set, client_fd, pos );
    }
}

void ServerContainers::handleOpen( Server &server, Set &set, int client_fd, const glm::ivec3 &pos ) {
    // One open container per client: a second OPEN closes the previous
    // subscriptions (a double chest counts as one).
    const size_t max_open = set.def->kind == NetContainerKind::CHEST ? 2 : 1;
    while ( true ) {
        const auto oit = set.client_open.find( client_fd );
        if ( oit == set.client_open.end( ) || oit->second.size( ) < max_open ) {
            break;
        }
        // Copy: unsubscribePos erases the element out from under the ref.
        const glm::ivec3 evict_pos = oit->second.front( );
        this->unsubscribePos( set, client_fd, evict_pos );
    }
    const glm::ivec3 chunk_pos = glm::floor( glm::vec3( pos ) / CHUNK_SIZE_F );
    // ensureChunk loads the sidecar but does NOT materialize an entry —
    // a never-seen container stays absent so a later SEED STATE (fortress
    // loot rolled client-side) can still seed it.
    this->ensureChunk( set, chunk_pos );
    set.subscribers[ pos ].insert( client_fd );
    std::vector<glm::ivec3> &positions = set.client_open[ client_fd ];
    if ( std::find( positions.begin( ), positions.end( ), pos ) == positions.end( ) ) {
        positions.push_back( pos );
    }
    // Answer with the existing entry or an empty snapshot (sendCorrection
    // does exactly that without creating one).
    this->sendCorrection( server, client_fd, set, pos );
}

// A block update turned a container into something else while the chunk
// was UNLEASED: send the contents to the breaker so it can loot them,
// drop the entry, and persist. (Leased chunks take the erase-only branch
// in on_block_update — the holder loots locally.)
void ServerContainers::handleRemoved( Server &server, Set &set, int client_fd, const glm::ivec3 &pos ) {
    const glm::ivec3 chunk_pos = glm::floor( glm::vec3( pos ) / CHUNK_SIZE_F );
    ServerContainerChunk &chunk = this->ensureChunk( set, chunk_pos );
    const auto it = chunk.entries.find( pos );
    if ( it == chunk.entries.end( ) ) {
        return;
    }
    this->sendContents( server, client_fd, set, pos, it->second );
    chunk.entries.erase( it );
    chunk.dirty = true;
    this->logic->scheduleChunkSave( chunk_pos );
    const auto sit = set.subscribers.find( pos );
    if ( sit != set.subscribers.end( ) ) {
        for ( int fd : sit->second ) {
            const auto oit = set.client_open.find( fd );
            if ( oit != set.client_open.end( ) ) {
                std::vector<glm::ivec3> &positions = oit->second;
                positions.erase( std::remove( positions.begin( ), positions.end( ), pos ), positions.end( ) );
                if ( positions.empty( ) ) {
                    set.client_open.erase( oit );
                }
            }
        }
        set.subscribers.erase( sit );
    }
}

// ---------------------------------------------------------------------------
// Lease protocol
// ---------------------------------------------------------------------------

// Grants `chunk_pos`'s container lease to client_fd and sends the store's
// snapshot of every container in the chunk.
void ServerContainers::grantLease( Server &server, int client_fd, const glm::ivec3 &chunk_pos ) {
    NetContainerLeasePayload p;
    p.cx = chunk_pos.x;
    p.cy = chunk_pos.y;
    p.cz = chunk_pos.z;
    for ( Set &set : this->sets ) {
        ServerContainerChunk &chunk = this->ensureChunk( set, chunk_pos );
        for ( auto &pair : chunk.entries ) {
            NetContainerLeaseEntry e;
            e.kind = set.def->kind;
            e.x = pair.first.x;
            e.y = pair.first.y;
            e.z = pair.first.z;
            e.slots = pair.second.contents.slots;
            e.aux = pair.second.contents.aux;
            p.entries.push_back( std::move( e ) );
        }
    }
    server.send( client_fd, NetMsgType::CONTAINER_LEASE, p );
    this->leases[ chunk_pos ].fd = client_fd;
}

// Serves the claim queue once a lease frees: the next waiter still owning
// the chunk gets it; stale entries (disconnected, lost ownership) drop.
void ServerContainers::serveWaiters( Server &server, const glm::ivec3 &chunk_pos ) {
    Lease &lease = this->leases[ chunk_pos ];
    while ( lease.fd == -1 && !lease.waiting.empty( ) ) {
        const int fd = lease.waiting.front( );
        lease.waiting.pop_front( );
        if ( this->logic->entities.owner_of( chunk_pos ) != fd ) {
            continue;
        }
        this->grantLease( server, fd, chunk_pos );
    }
    if ( lease.fd == -1 && lease.waiting.empty( ) ) {
        this->leases.erase( chunk_pos );
    }
}

void ServerContainers::handleClaim( Server &server, int client_fd, const glm::ivec3 &chunk_pos ) {
    // Only the chunk's OWNER may claim it.
    if ( this->logic->entities.owner_of( chunk_pos ) != client_fd ) {
        return;
    }
    Lease &lease = this->leases[ chunk_pos ];
    if ( lease.fd == -1 || lease.fd == client_fd ) {
        this->grantLease( server, client_fd, chunk_pos );
        return;
    }
    // Held by someone else: queue. Served on release/disconnect, and only
    // if the claimer still owns the chunk then.
    if ( std::find( lease.waiting.begin( ), lease.waiting.end( ), client_fd ) == lease.waiting.end( ) ) {
        lease.waiting.push_back( client_fd );
    }
}

// Force a client-supplied contents blob to the kind's exact arity with
// sanitized slots (pad empty/0, truncate extra).
static void normalize_contents( const NetContainerKindDef *def, ContainerContents &contents ) {
    contents.slots.resize( def->slots, InventorySlot{ LAST_BLOCK_ID, 0 } );
    for ( InventorySlot &slot : contents.slots ) {
        slot = container_clean_slot( slot );
    }
    contents.aux.resize( def->aux, 0 );
}

void ServerContainers::handleRelease( Server &server, int client_fd, const NetContainerLeasePayload &p ) {
    const glm::ivec3 chunk_pos( p.cx, p.cy, p.cz );
    const auto it = this->leases.find( chunk_pos );
    if ( it == this->leases.end( ) || it->second.fd != client_fd ) {
        return; // not the holder — a stale release changes nothing
    }
    // The holder's snapshot replaces the store for the chunk, per kind;
    // entries absent from the snapshot are erased.
    for ( Set &set : this->sets ) {
        ServerContainerChunk &chunk = this->ensureChunk( set, chunk_pos );
        std::map<glm::ivec3, ServerContainerEntry, Compare_I_Vec3> keep;
        for ( const auto &pair : chunk.entries ) {
            keep[ pair.first ] = pair.second;
        }
        chunk.entries.clear( );
        for ( const NetContainerLeaseEntry &e : p.entries ) {
            if ( e.kind != set.def->kind ) {
                continue;
            }
            const glm::ivec3 pos( e.x, e.y, e.z );
            ServerContainerEntry &entry = chunk.entries[ pos ];
            entry.contents.slots = e.slots;
            entry.contents.aux = e.aux;
            normalize_contents( set.def, entry.contents );
            const auto kit = keep.find( pos );
            entry.revision = kit == keep.end( ) ? 0 : kit->second.revision + 1;
        }
        chunk.dirty = true;
        this->logic->scheduleChunkSave( chunk_pos );
    }
    it->second.fd = -1;
    this->serveWaiters( server, chunk_pos );
}

void ServerContainers::handleState( Server &server, int client_fd, const NetContainerStatePayload &p ) {
    const glm::ivec3 pos( p.x, p.y, p.z );
    const glm::ivec3 chunk_pos = glm::floor( glm::vec3( pos ) / CHUNK_SIZE_F );
    // Uploads are accepted only from the chunk's lease holder — a stale
    // STATE arriving after a release drops.
    if ( this->leaseHolder( chunk_pos ) != client_fd ) {
        return;
    }
    Set &set = this->sets[ static_cast<uint8_t>( p.kind ) ];
    ServerContainerChunk &chunk = this->ensureChunk( set, chunk_pos );
    if ( ( p.flags & NET_CONTAINER_STATE_SEED ) && chunk.entries.count( pos ) ) {
        // SEED fills a never-seen position only — ensureChunk already
        // loaded the sidecar, so any existing entry (player edits or a
        // persisted record) wins and the seed drops silently.
        return;
    }
    ServerContainerEntry &entry = this->entryFor( set, chunk, pos );
    entry.contents.slots = p.slots;
    entry.contents.aux = p.aux;
    normalize_contents( set.def, entry.contents );
    entry.revision++;
    chunk.dirty = true;
    this->logic->scheduleChunkSave( chunk_pos );
    // Relay to this position's other viewers — an open GUI sees the
    // owner's sim; the sender already knows.
    this->sendContentsToSubscribers( server, set, pos, entry, client_fd );
}

// ---------------------------------------------------------------------------
// Confirmed ops
// ---------------------------------------------------------------------------

// CAS/EXTRACT need the position open like CONTAINER_SET_SLOT did. INSERT/
// EXTRACT from a hopper owner need the requester to hold the lease on a
// chunk whose store has a hopper within 1 block of pos (plus 1 extra hop
// for a double-chest partner) — the same trust level as handleOpen.
bool ServerContainers::opAuthorized( int client_fd, const NetContainerOpPayload &p ) const {
    const glm::ivec3 pos( p.x, p.y, p.z );
    const Set &set = this->sets[ static_cast<uint8_t>( p.kind ) ];
    if ( p.type == NetContainerOpType::CAS ) {
        const auto it = set.client_open.find( client_fd );
        return it != set.client_open.end( ) &&
               std::find( it->second.begin( ), it->second.end( ), pos ) != it->second.end( );
    }
    // INSERT/EXTRACT: the requester holds the lease of a chunk containing
    // a recorded HOPPER block within 1 block of pos — or within 1 of a
    // recorded chest adjacent to pos (double-chest partner). Recorded
    // edits, not the store: empty hoppers have no store entry.
    const auto holds_lease = [ this, client_fd ]( const glm::ivec3 &cell ) {
        const glm::ivec3 c = glm::floor( glm::vec3( cell ) / CHUNK_SIZE_F );
        const auto it = this->leases.find( c );
        return it != this->leases.end( ) && it->second.fd == client_fd;
    };
    const auto hopper_at = [ this, &holds_lease ]( const glm::ivec3 &cell ) {
        BlockState bs;
        return this->logic->recorded_block_at( cell, bs ) && bs.id == HOPPER && holds_lease( cell );
    };
    for ( int dx = -1; dx <= 1; dx++ ) {
        for ( int dy = -1; dy <= 1; dy++ ) {
            for ( int dz = -1; dz <= 1; dz++ ) {
                const glm::ivec3 cell = pos + glm::ivec3( dx, dy, dz );
                if ( hopper_at( cell ) ) {
                    return true;
                }
                if ( p.kind != NetContainerKind::CHEST ) {
                    continue;
                }
                BlockState bs;
                if ( !this->logic->recorded_block_at( cell, bs ) || bs.id != CHEST ) {
                    continue;
                }
                // Double-chest partner: a hopper reaching it reaches pos.
                for ( int ddx = -1; ddx <= 1; ddx++ ) {
                    for ( int ddy = -1; ddy <= 1; ddy++ ) {
                        for ( int ddz = -1; ddz <= 1; ddz++ ) {
                            if ( hopper_at( cell + glm::ivec3( ddx, ddy, ddz ) ) ) {
                                return true;
                            }
                        }
                    }
                }
            }
        }
    }
    return false;
}

// Applies one op to a contents blob; returns the result status and echoes
// the granted item/count for INSERT/EXTRACT.
static NetContainerOpStatus container_apply_op( const NetContainerOpPayload &p, ContainerContents &contents,
                                                int32_t &item, int32_t &count ) {
    item = p.item;
    count = 0;
    switch ( p.type ) {
        case NetContainerOpType::CAS:
            return container_cas( contents, p.cas ) ? NetContainerOpStatus::OK : NetContainerOpStatus::REJECTED;
        case NetContainerOpType::INSERT:
            count = container_insert( p.kind, contents, static_cast<ItemID>( p.item ), p.count, p.from );
            return count > 0 ? NetContainerOpStatus::OK : NetContainerOpStatus::REJECTED;
        case NetContainerOpType::EXTRACT: {
            // One extract per op: take up to `count` items one at a time.
            int32_t got = 0;
            ItemID got_item = LAST_BLOCK_ID;
            for ( int32_t i = 0; i < p.count; i++ ) {
                InventorySlot out;
                if ( !container_extract_one( p.kind, contents, out ) ) {
                    break;
                }
                got_item = out.item_id;
                got += out.quantity;
            }
            item = static_cast<int32_t>( got_item );
            count = got;
            return got > 0 ? NetContainerOpStatus::OK : NetContainerOpStatus::REJECTED;
        }
    }
    return NetContainerOpStatus::REJECTED;
}

void ServerContainers::routeOp( Server &server, int client_fd, const NetContainerOpPayload &p ) {
    const glm::ivec3 pos( p.x, p.y, p.z );
    const glm::ivec3 chunk_pos = glm::floor( glm::vec3( pos ) / CHUNK_SIZE_F );
    NetContainerOpResultPayload result;
    result.op_id = p.op_id;
    result.item = p.item;
    result.count = 0;
    if ( !this->opAuthorized( client_fd, p ) ) {
        result.status = NetContainerOpStatus::REJECTED;
        server.send( client_fd, NetMsgType::CONTAINER_OP_RESULT, result );
        return;
    }
    const int holder = this->leaseHolder( chunk_pos );
    if ( holder >= 0 && holder != client_fd ) {
        // Forward to the lease holder under a server-minted op id; its
        // OP_RESULT comes back through handleOpResult.
        NetContainerOpPayload fwd = p;
        const uint32_t sid = this->next_op_id++;
        if ( this->next_op_id == 0 ) {
            this->next_op_id = 1;
        }
        fwd.op_id = sid;
        this->pending_ops[ sid ] = PendingOp{ client_fd, p.op_id, holder, p };
        server.send( holder, NetMsgType::CONTAINER_OP, fwd );
        return;
    }
    if ( holder == client_fd ) {
        // The holder asking about its own chunk: its World is the
        // authority — its LEASE was sent but not yet applied (chunk not
        // live). Applying to the store would diverge the two.
        result.status = NetContainerOpStatus::RETRY;
        server.send( client_fd, NetMsgType::CONTAINER_OP_RESULT, result );
        return;
    }
    // Unleased: the server is the authority — apply to the store.
    Set &set = this->sets[ static_cast<uint8_t>( p.kind ) ];
    ServerContainerChunk &chunk = this->ensureChunk( set, chunk_pos );
    ServerContainerEntry &entry = this->entryFor( set, chunk, pos );
    int32_t item, count;
    result.status = container_apply_op( p, entry.contents, item, count );
    result.item = item;
    result.count = count;
    if ( result.status == NetContainerOpStatus::OK ) {
        entry.revision++;
        chunk.dirty = true;
        this->logic->scheduleChunkSave( chunk_pos );
        this->sendContentsToSubscribers( server, set, pos, entry, client_fd );
    }
    server.send( client_fd, NetMsgType::CONTAINER_OP_RESULT, result );
}

void ServerContainers::handleOpResult( Server &server, int client_fd, const NetContainerOpResultPayload &p ) {
    const auto it = this->pending_ops.find( p.op_id );
    if ( it == this->pending_ops.end( ) ) {
        return; // unknown or already settled
    }
    const PendingOp pending = it->second;
    this->pending_ops.erase( it );
    if ( pending.holder_fd != client_fd ) {
        return; // not the fd the op was forwarded to — ignore
    }
    if ( p.status == NetContainerOpStatus::NOT_AUTHORITY ) {
        // The holder just released: re-route the original request through
        // the same decision (new holder, or the store).
        NetContainerOpPayload original = pending.op;
        original.op_id = pending.requester_op_id;
        this->routeOp( server, pending.requester_fd, original );
        return;
    }
    NetContainerOpResultPayload fwd = p;
    fwd.op_id = pending.requester_op_id;
    server.send( pending.requester_fd, NetMsgType::CONTAINER_OP_RESULT, fwd );
}

// ---------------------------------------------------------------------------

bool ServerContainers::on_client_message( Server &server, int client_fd, NetMsgType type, PacketReader &r ) {
    switch ( type ) {
        case NetMsgType::CONTAINER_OPEN: {
            NetContainerPosPayload p;
            if ( !net_deserialize_container_pos( r, p ) ) {
                pr_debug( "Malformed CONTAINER_OPEN from:%d", client_fd );
                return true;
            }
            this->handleOpen( server, this->sets[ static_cast<uint8_t>( p.kind ) ], client_fd, glm::ivec3( p.x, p.y, p.z ) );
            return true;
        }
        case NetMsgType::CONTAINER_CLOSE: {
            NetContainerPosPayload p;
            if ( !net_deserialize_container_pos( r, p ) ) {
                pr_debug( "Malformed CONTAINER_CLOSE from:%d", client_fd );
                return true;
            }
            Set &set = this->sets[ static_cast<uint8_t>( p.kind ) ];
            // CLOSE is scoped to the container it names — a stale close for
            // a different position mustn't drop the current subscription.
            // A double-chest close arrives per half.
            this->unsubscribePos( set, client_fd, glm::ivec3( p.x, p.y, p.z ) );
            return true;
        }
        case NetMsgType::CONTAINER_SET_SLOT: {
            // v28 removed client->server slot writes — visitors use
            // CONTAINER_OP/CAS. Drain the payload and correct the sender.
            NetContainerSetSlotPayload p;
            if ( !net_deserialize_container_set_slot( r, p ) ) {
                pr_debug( "Malformed CONTAINER_SET_SLOT from:%d", client_fd );
                return true;
            }
            pr_debug( "CONTAINER_SET_SLOT from:%d is retired — sending correction", client_fd );
            this->sendCorrection( server, client_fd, this->sets[ static_cast<uint8_t>( p.kind ) ], glm::ivec3( p.x, p.y, p.z ) );
            return true;
        }
        case NetMsgType::CONTAINER_CLAIM: {
            NetContainerClaimPayload p;
            if ( !net_deserialize_container_claim( r, p ) ) {
                pr_debug( "Malformed CONTAINER_CLAIM from:%d", client_fd );
                return true;
            }
            this->handleClaim( server, client_fd, glm::ivec3( p.cx, p.cy, p.cz ) );
            return true;
        }
        case NetMsgType::CONTAINER_RELEASE: {
            NetContainerLeasePayload p;
            if ( !net_deserialize_container_lease( r, p ) ) {
                pr_debug( "Malformed CONTAINER_RELEASE from:%d", client_fd );
                return true;
            }
            this->handleRelease( server, client_fd, p );
            return true;
        }
        case NetMsgType::CONTAINER_STATE: {
            NetContainerStatePayload p;
            if ( !net_deserialize_container_state( r, p ) ) {
                pr_debug( "Malformed CONTAINER_STATE from:%d", client_fd );
                return true;
            }
            this->handleState( server, client_fd, p );
            return true;
        }
        case NetMsgType::CONTAINER_OP: {
            NetContainerOpPayload p;
            if ( !net_deserialize_container_op( r, p ) ) {
                pr_debug( "Malformed CONTAINER_OP from:%d", client_fd );
                return true;
            }
            this->routeOp( server, client_fd, p );
            return true;
        }
        case NetMsgType::CONTAINER_OP_RESULT: {
            NetContainerOpResultPayload p;
            if ( !net_deserialize_container_op_result( r, p ) ) {
                pr_debug( "Malformed CONTAINER_OP_RESULT from:%d", client_fd );
                return true;
            }
            this->handleOpResult( server, client_fd, p );
            return true;
        }
        default:
            return false;
    }
}

void ServerContainers::on_block_update( Server &server, int client_fd, const glm::ivec3 &pos, const BlockState &state ) {
    const glm::ivec3 chunk_pos = glm::floor( glm::vec3( pos ) / CHUNK_SIZE_F );
    for ( Set &set : this->sets ) {
        if ( set.def->block_is( state.id ) ) {
            continue; // placement: nothing to do — entries appear on demand
        }
        ServerContainerChunk &chunk = this->ensureChunk( set, chunk_pos );
        if ( chunk.entries.find( pos ) == chunk.entries.end( ) ) {
            continue;
        }
        if ( this->leaseHolder( chunk_pos ) >= 0 ) {
            // Leased: the holder loots locally — drop the store entry and
            // answer the breaker's pending_container_loot with an empty
            // snapshot so the pending flag can't swallow a later
            // CONTENTS for a new container at the same position.
            const auto eit = chunk.entries.find( pos );
            NetContainerContentsPayload ep;
            ep.kind = set.def->kind;
            ep.x = pos.x;
            ep.y = pos.y;
            ep.z = pos.z;
            ep.revision = eit->second.revision;
            ep.slots.assign( set.def->slots, InventorySlot{ LAST_BLOCK_ID, 0 } );
            server.send( client_fd, NetMsgType::CONTAINER_CONTENTS, ep );
            chunk.entries.erase( pos );
            chunk.dirty = true;
            this->logic->scheduleChunkSave( chunk_pos );
        } else {
            this->handleRemoved( server, set, client_fd, pos );
        }
    }
}

void ServerContainers::on_client_disconnected( Server &server, int client_fd ) {
    for ( Set &set : this->sets ) {
        this->unsubscribe( set, client_fd );
    }
    // Free the fd's lease holdings (the store keeps its last upload) and
    // drop it from any claim queues.
    for ( auto &pair : this->leases ) {
        Lease &lease = pair.second;
        lease.waiting.erase( std::remove( lease.waiting.begin( ), lease.waiting.end( ), client_fd ),
                             lease.waiting.end( ) );
        if ( lease.fd == client_fd ) {
            lease.fd = -1;
        }
    }
    // Ops that were forwarded to the dead holder are unanswerable — RETRY
    // so the requester can resend once the store or a new holder answers.
    for ( auto it = this->pending_ops.begin( ); it != this->pending_ops.end( ); ) {
        const PendingOp &pending = it->second;
        const glm::ivec3 chunk_pos = glm::floor( glm::vec3( pending.op.x, pending.op.y, pending.op.z ) / CHUNK_SIZE_F );
        const auto lit = this->leases.find( chunk_pos );
        if ( lit != this->leases.end( ) && lit->second.fd == -1 ) {
            NetContainerOpResultPayload result;
            result.op_id = pending.requester_op_id;
            result.status = NetContainerOpStatus::RETRY;
            result.item = pending.op.item;
            result.count = 0;
            server.send( pending.requester_fd, NetMsgType::CONTAINER_OP_RESULT, result );
            it = this->pending_ops.erase( it );
        } else {
            ++it;
        }
    }
    // Serve the claim queues of the freed leases (new owners get granted
    // with the store's snapshot — the disconnected holder's last upload).
    for ( auto it = this->leases.begin( ); it != this->leases.end( ); ) {
        if ( it->second.fd == -1 && !it->second.waiting.empty( ) ) {
            const glm::ivec3 chunk_pos = it->first;
            ++it;
            this->serveWaiters( server, chunk_pos );
        } else if ( it->second.fd == -1 && it->second.waiting.empty( ) ) {
            it = this->leases.erase( it );
        } else {
            ++it;
        }
    }
}

void ServerContainers::persist_chunk( const glm::ivec3 &chunk_pos ) {
    for ( Set &set : this->sets ) {
        this->persistChunk( set, chunk_pos );
    }
}

void ServerContainers::evict_unwatched( const glm::ivec3 &chunk_pos ) {
    // Container data survives eviction only while nobody is viewing or
    // leasing it; subscribers/leases keep the entry (and its file stays
    // saved) so an open or simulated container remains editable.
    if ( this->leaseHolder( chunk_pos ) >= 0 ) {
        return;
    }
    for ( Set &set : this->sets ) {
        if ( !this->chunkHasSubscribers( set, chunk_pos ) ) {
            set.chunks.erase( chunk_pos );
        }
    }
}

void ServerContainers::persist_all( ) {
    for ( Set &set : this->sets ) {
        for ( const auto &[ chunk_pos, entry ] : set.chunks ) {
            (void)entry;
            this->persistChunk( set, chunk_pos );
        }
        set.chunks.clear( );
        set.subscribers.clear( );
        set.client_open.clear( );
    }
    this->leases.clear( );
    this->pending_ops.clear( );
}

const ServerContainerEntry *ServerContainers::find( NetContainerKind kind, const glm::ivec3 &pos ) const {
    const uint8_t k = static_cast<uint8_t>( kind );
    if ( k >= NET_CONTAINER_KIND_COUNT ) {
        return nullptr;
    }
    const Set &set = this->sets[ k ];
    const glm::ivec3 chunk_pos = glm::floor( glm::vec3( pos ) / CHUNK_SIZE_F );
    const auto cit = set.chunks.find( chunk_pos );
    if ( cit == set.chunks.end( ) ) {
        return nullptr;
    }
    const auto eit = cit->second.entries.find( pos );
    return eit == cit->second.entries.end( ) ? nullptr : &eit->second;
}

int ServerContainers::subscriber_count( NetContainerKind kind, const glm::ivec3 &pos ) const {
    const uint8_t k = static_cast<uint8_t>( kind );
    if ( k >= NET_CONTAINER_KIND_COUNT ) {
        return 0;
    }
    const auto sit = this->sets[ k ].subscribers.find( pos );
    return sit == this->sets[ k ].subscribers.end( ) ? 0 : static_cast<int>( sit->second.size( ) );
}
