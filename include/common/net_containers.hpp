#pragma once

// Client side of container sync — the CONTAINER_* wire family (v28
// lease/authority model, docs/multiplayer.md). Lives on Multiplayer as
// `state.multiplayer.containers`, mirroring NetEntities.
//
// Roles: the holder of a chunk's CONTAINER_LEASE simulates its containers
// (hopper_sim gates on container_authority -> lease_held) and uploads
// dirty state via CONTAINER_STATE; on any container a client doesn't
// hold, GUI clicks and hopper transfers go through confirmed CONTAINER_OP
// requests. UI panels repaint by pulling from World each frame
// (repgame_*_sync_icons), so handle() never touches ui state — it parses,
// bounds-checks, applies, and runs the conservation rollback on rejected
// visitor edits.

#include <deque>
#include <map>
#include <set>
#include <vector>

#include <glm/glm.hpp>

#include "common/container.hpp"
#include "common/container_ops.hpp"
#include "common/net/packet.hpp"

class Multiplayer;
struct RepGameState;

class NetContainers {
    Multiplayer *mp;

    // Chunks whose container lease this client holds (simulates + uploads).
    std::set<glm::ivec3, Compare_I_Vec3> leases;

    // Last redstone-clock tick the dirty CONTAINER_STATE flush ran at
    // (flushes on redstone edges, every 4 gt — not physics ticks).
    long last_state_flush_gt = -1;

    // CONTAINER_LEASEs that arrived before their chunk was CHUNK_LIVE —
    // applied from tick() once the chunk finalizes (the pending_signs
    // pattern).
    std::map<glm::ivec3, NetContainerLeasePayload, Compare_I_Vec3> pending_leases;

    // In-flight CONTAINER_OP requests by requester op_id.
    struct PendingOp {
        NetContainerOpType type;
        NetContainerKind kind;
        glm::ivec3 pos;        // container the op targets
        glm::ivec3 hopper_pos; // INSERT/EXTRACT: the local hopper doing it
        int32_t item;
        int32_t count;
        // CAS: the click's slot triples — the rollback's container delta
        // is computed from these (expected -> value per slot).
        std::vector<SlotCas> cas;
    };
    std::map<uint32_t, PendingOp> pending_ops;
    uint32_t next_op_id = 1;
    // Max one in-flight op per hopper: hopper pos -> requester op_id.
    std::map<glm::ivec3, uint32_t, Compare_I_Vec3> hopper_inflight;

    // Suction reservations: net entity id -> hopper pos. A recorded
    // PICKUP_RESULT routes into the hopper instead of the inventory.
    std::map<NetEntityId, glm::ivec3> hopper_pickups;

    // Last revision the server reported per container (one entry per
    // kind+pos), stamped into CONTENTS/SET_SLOT relays — cprobe's "rev"
    // event field and staleness debugging.
    std::map<glm::ivec3, uint32_t, Compare_I_Vec3> revisions[ NET_CONTAINER_KIND_COUNT ];

    // Visitor-GUI click batch: one CAS op per (kind,pos) collecting the
    // click's slot changes; flushed at the end of the tick.
    struct CasKey {
        NetContainerKind kind;
        glm::ivec3 pos;
        bool operator<( const CasKey &o ) const {
            if ( kind != o.kind ) {
                return kind < o.kind;
            }
            return Compare_I_Vec3( )( pos, o.pos );
        }
    };
    std::map<CasKey, std::map<uint32_t, SlotCas>> cas_batch;

    void send_op( RepGameState &state, const PendingOp &op );
    void apply_lease( RepGameState &state, const glm::ivec3 &chunk, const NetContainerLeasePayload &p );
    void handle_op( RepGameState &state, const NetContainerOpPayload &p );
    void handle_op_result( RepGameState &state, const NetContainerOpResultPayload &p );
    void cas_rollback( RepGameState &state, const PendingOp &op );

  public:
    explicit NetContainers( Multiplayer *mp ) : mp( mp ) {
    }

    // Senders (no-ops while disconnected, like every Multiplayer send).
    void open( NetContainerKind kind, const glm::ivec3 &pos );
    void close( NetContainerKind kind, const glm::ivec3 &pos );

    // Lease plumbing. claim goes out when a CHUNK_ROLE OWNER grant
    // applies; release uploads the chunk's full container snapshot and
    // drops the lease; release_all is the quit path (before cleanup).
    bool lease_held( const glm::ivec3 &chunk_pos ) const;
    void claim( RepGameState &state, const glm::ivec3 &chunk_pos );
    void release( RepGameState &state, const glm::ivec3 &chunk_pos );
    void release_all( RepGameState &state );
    // Per-tick unload release: any leased chunk that left the loaded set
    // gets its RELEASE (snapshot) sent — the ownership-lost and quit paths
    // call release/release_all directly.
    void release_unloaded( RepGameState &state );

    // Visitor GUI edits: *_sync_slot calls record_slot_write when the
    // client isn't the authority — the write already landed in World, so
    // `expected` is the value the slot held before this click's first
    // write to it. flush_cas sends one CONTAINER_OP per container.
    void record_slot_write( NetContainerKind kind, const glm::ivec3 &pos, uint32_t slot,
                            const InventorySlot &expected, const InventorySlot &value );
    void flush_cas( RepGameState &state );
    // Conservation half of the CAS rejection rollback: take/give the
    // player items matching the container's net per-item delta (cursor,
    // hotbar, survival; give-overflow drops at the player). Static and
    // public for the rep_tests suite.
    static void cas_reverse_player( RepGameState &state, const std::vector<SlotCas> &cas );

    // Hopper ops to foreign containers (the hopper's chunk is leased —
    // the target's isn't). send_hopper_insert reserves 1 `item` out of
    // the hopper and sends INSERT; send_hopper_extract reserves room via
    // pending_in and sends EXTRACT for one item. Both no-op while an op
    // is in flight for the hopper.
    bool hopper_op_in_flight( const glm::ivec3 &hopper_pos ) const;
    bool send_hopper_insert( RepGameState &state, const glm::ivec3 &hopper_pos, NetContainerKind kind,
                             const glm::ivec3 &target, InsertFrom from, ItemID item );
    bool send_hopper_extract( RepGameState &state, const glm::ivec3 &hopper_pos, NetContainerKind kind,
                              const glm::ivec3 &source );

    // MP suction: sends PICKUP_REQUEST for `id` with `room` = hopper free
    // space minus pending_in, and routes the result into the hopper.
    void request_pickup( RepGameState &state, NetEntityId id, const glm::ivec3 &hopper_pos, int32_t room );
    // PICKUP_RESULT hook: when `id` was a hopper pickup, fills `pos` and
    // returns true (the caller inserts into the hopper, not the player).
    bool take_hopper_pickup( NetEntityId id, glm::ivec3 *pos );

    // Dispatch for CONTAINER_* message types; returns true when the type
    // was consumed. `r` reads the type-specific payload.
    bool handle( RepGameState &state, NetMsgType type, int32_t player_id, PacketReader &r );

    // Per game tick: apply pending LEASEs, flush the CAS batch and the
    // container_dirty upload (every 4 ticks, leased chunks only).
    void tick( RepGameState &state );

    uint32_t last_revision( NetContainerKind kind, const glm::ivec3 &pos ) const;
    void reset( );
};
