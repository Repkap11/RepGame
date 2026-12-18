#pragma once

// Server side of container sync — the CONTAINER_* wire family, mirroring
// the client's NetContainers hub (and the ServerEntities pattern of
// feature-owned state living outside ServerLogic).
//
// Authority model (v28, docs/multiplayer.md): the chunk OWNER's client
// simulates that chunk's containers under a CONTAINER_LEASE and uploads
// changes via CONTAINER_STATE; while a chunk is unleased the server's
// store is the authority (nothing ticks — ownerless chunks are frozen).
// Non-authority requests arrive as CONTAINER_OP and are applied to the
// store or forwarded to the lease holder.
//
// One `Set` per NetContainerKindDef carries the machinery every container
// kind shares: a lazy per-chunk contents cache backed by the kind's
// sidecar file (def->load/def->persist), a subscriber set per container
// position, open-container bookkeeping per client, and loot-on-break.

#include <deque>
#include <map>
#include <set>
#include <vector>

#include <glm/glm.hpp>

#include "common/container.hpp"
#include "common/net/packet.hpp"

class Server;
class ServerLogic;
class PacketReader;

// One container's synced state in the server cache: the contents blob plus
// the write counter stamped into CONTENTS.
struct ServerContainerEntry {
    ContainerContents contents;
    uint32_t revision = 0;
};

// All containers of ONE kind in one chunk, keyed by world block position —
// the same shape the kind's MapStorage sidecar uses.
struct ServerContainerChunk {
    bool loaded = false;
    bool dirty = false;
    std::map<glm::ivec3, ServerContainerEntry, Compare_I_Vec3> entries;
};

class ServerContainers {
    ServerLogic *logic = nullptr;

    // One per NetContainerKindDef: chunk cache + subscriber bookkeeping.
    struct Set {
        const NetContainerKindDef *def;
        std::map<glm::ivec3, ServerContainerChunk, Compare_I_Vec3> chunks;
        // pos -> viewing client fds; client_fd -> open positions, oldest
        // first (a double chest holds two chest subscriptions at once).
        std::map<glm::ivec3, std::set<int>, Compare_I_Vec3> subscribers;
        std::map<int, std::vector<glm::ivec3>> client_open;
    };
    Set sets[ NET_CONTAINER_KIND_COUNT ];

    // Container lease per chunk: the holder fd plus claimants that arrived
    // while it was held (served in order on release/disconnect).
    struct Lease {
        int fd = -1;
        std::deque<int> waiting;
    };
    std::map<glm::ivec3, Lease, Compare_I_Vec3> leases;

    // Ops forwarded to a lease holder: server op id -> original request.
    // The payload is kept so a NOT_AUTHORITY answer can re-route.
    struct PendingOp {
        int requester_fd;
        uint32_t requester_op_id;
        int holder_fd; // fd the op was forwarded to
        NetContainerOpPayload op;
    };
    std::map<uint32_t, PendingOp> pending_ops;
    uint32_t next_op_id = 1;

    ServerContainerChunk &ensureChunk( Set &set, const glm::ivec3 &chunk_pos );
    // entries[pos] sized to the kind's slot/aux arity (creates on demand).
    ServerContainerEntry &entryFor( Set &set, ServerContainerChunk &chunk, const glm::ivec3 &pos );
    void persistChunk( Set &set, const glm::ivec3 &chunk_pos );
    bool chunkHasSubscribers( const Set &set, const glm::ivec3 &chunk_pos ) const;
    int leaseHolder( const glm::ivec3 &chunk_pos ) const;
    void sendContents( Server &server, int client_fd, const Set &set, const glm::ivec3 &pos, const ServerContainerEntry &entry );
    void sendContentsToSubscribers( Server &server, const Set &set, const glm::ivec3 &pos, const ServerContainerEntry &entry, int exclude_fd );
    // Answers an unauthorized/invalid write with the authoritative snapshot
    // for that container — the optimistic client's state self-heals.
    void sendCorrection( Server &server, int client_fd, const Set &set, const glm::ivec3 &pos );
    // Drops one (fd,pos) subscription; unsubscribe drops all of a client's.
    void unsubscribePos( Set &set, int client_fd, const glm::ivec3 &pos );
    void unsubscribe( Set &set, int client_fd );
    void handleOpen( Server &server, Set &set, int client_fd, const glm::ivec3 &pos );
    void handleRemoved( Server &server, Set &set, int client_fd, const glm::ivec3 &pos );

    // Lease protocol.
    void grantLease( Server &server, int client_fd, const glm::ivec3 &chunk_pos );
    void serveWaiters( Server &server, const glm::ivec3 &chunk_pos );
    void handleClaim( Server &server, int client_fd, const glm::ivec3 &chunk_pos );
    void handleRelease( Server &server, int client_fd, const NetContainerLeasePayload &p );
    void handleState( Server &server, int client_fd, const NetContainerStatePayload &p );

    // Confirmed ops: authorization, local apply, holder forwarding.
    bool opAuthorized( int client_fd, const NetContainerOpPayload &p ) const;
    void routeOp( Server &server, int client_fd, const NetContainerOpPayload &p );
    void handleOpResult( Server &server, int client_fd, const NetContainerOpResultPayload &p );

  public:
    void init( ServerLogic *logic );

    // CONTAINER_* dispatch; true when the type was consumed.
    bool on_client_message( Server &server, int client_fd, NetMsgType type, PacketReader &r );
    // BLOCK_UPDATE hook: runs loot-on-break when a write overwrites a
    // container (snapshot to the breaker only while the chunk is unleased).
    void on_block_update( Server &server, int client_fd, const glm::ivec3 &pos, const BlockState &state );
    void on_client_disconnected( Server &server, int client_fd );

    // Idle-save plumbing (ServerLogic::persistChunk / the wake loop):
    // persist writes each kind's dirty sidecar data for the chunk;
    // evict_unwatched drops kind caches no client is viewing or leasing.
    void persist_chunk( const glm::ivec3 &chunk_pos );
    void evict_unwatched( const glm::ivec3 &chunk_pos );
    void persist_all( );

    // Selftest/debug visibility.
    const ServerContainerEntry *find( NetContainerKind kind, const glm::ivec3 &pos ) const;
    int subscriber_count( NetContainerKind kind, const glm::ivec3 &pos ) const;
    int lease_holder( const glm::ivec3 &chunk_pos ) const { return this->leaseHolder( chunk_pos ); }
    int lease_waiters( const glm::ivec3 &chunk_pos ) const;
    int pending_op_count( ) const { return static_cast<int>( this->pending_ops.size( ) ); }
};
