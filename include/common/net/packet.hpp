#pragma once

// Framed, validated, platform-independent wire protocol for multiplayer.
//
// Each message on the wire is:
//   [ uint32 magic      = NET_MAGIC ("RGPT" = 0x52475054) ]
//   [ uint32 crc32      of everything after this field ]
//   [ uint32 payload_len  bytes following this field ]
//   [ payload: protocol_version(1) | msg_type(1) | player_id(4) | type-specific ]
//
// All multi-byte fields are little-endian on the wire. Readers/writers use
// explicit shift/mask so the format is identical on any host endianness
// (Linux, Android, future Windows/WASM).

#include <cstdint>
#include <cstring>
#include <vector>

#include "common/chat.hpp"
#include "common/chunk_dimensions.hpp"
#include "common/container.hpp"
#include "common/container_ops.hpp" // InsertFrom, SlotCas
#include "common/map_gen_consts.hpp"
#include "common/sign.hpp"
#include "common/utils/map_storage.hpp" // TimerFileRecord

// CHUNK_BLOCK_SIZE is defined in chunk.hpp as (CHUNK_SIZE_INTERNAL_X *
// CHUNK_SIZE_INTERNAL_Y * CHUNK_SIZE_INTERNAL_Z) = 34*34*34 = 39304. We avoid
// pulling chunk.hpp (which drags in renderer headers) into the net module, so
// restate the bound here and assert it matches.
static constexpr int32_t NET_CHUNK_BLOCK_SIZE = ( CHUNK_SIZE_X + 2 ) * ( CHUNK_SIZE_Y + 2 ) * ( CHUNK_SIZE_Z + 2 );

// Wire-format constants. Keep in sync with framed_socket.cpp.
static constexpr uint32_t NET_MAGIC = 0x52475054u; // 'R','G','P','T' little-endian
// The server never sends terrain — clients generate the base world
// locally and apply the server's edit diffs over it — so a terrain change
// is a wire change: the same diffs would land on a different "unmodified"
// base, and mismatched builds fail the per-frame version check on both
// ends. v18 = dimension bands (dimension.hpp): nether-band chunk-y values
// generate nether terrain, so v17 peers would produce a different
// "unmodified" base in those chunks. v19 = nether floor height lost its
// mid-frequency octave (map_gen_nether.hpp) — same-band peers would
// generate a different base under the same diffs.
// v20 = CHUNK_DIFF_DONE: one empty frame closing each CHUNK_DIFF_REQUEST
// box — a v19 server never sends it, so clients would wait on a signal
// that never comes. v21 = nether stack raised (floor/roof/lava sea mids
// up ~40, basin lakebeds, deepened carve fades in map_gen_nether.hpp) —
// same-band peers would generate a different base under the same diffs.
// v22 = nether fortresses (structure_fortress.cpp): generated nether-band
// terrain now includes fortress structures, so v21 peers would produce a
// different unmodified base under the same diffs.
// v23 = the End dimension (map_gen_end.hpp): band slot 2 generates end
// islands instead of empty filler, so v22 peers would produce a different
// unmodified base under the same diffs.
// v24 = the Repheim dimension (map_logic.hpp): band slot 3 generates
// reworked-generator overworld terrain instead of empty filler, and both
// generators are always compiled — the 0x80 generator-selection bit is
// retired (v23's 0x80/23 and 23 peers both produce a different base).
// v25 = BlockState wire serialization gains a piston_extended byte
// (PacketWriter::write_block_state): a v24 peer would desync every
// subsequent field in a multi-state packet.
// v26 = chunk-OWNER block simulation (sim_authority.hpp): clients wake
// neighbour checks on received BLOCK_UPDATEs and gate every queued event
// on chunk ownership. A mixed pair would double-simulate (v25 peer) or
// leave foreign cells frozen (v26 client missing the wakes). v26 also
// adds pending-timer handoff: TIMER_HANDOFF (both directions) carries a
// departing owner's in-flight redstone-queue records through the server
// to the next owner, CHUNK_ROLE's OWNER grant piggybacks the stored
// records, and the server persists them in the timers_* sidecar.
// v28 = owner-authoritative containers: the chunk OWNER simulates its
// containers (furnaces, hoppers) under a CONTAINER_LEASE, uploads dirty
// state via CONTAINER_STATE, and non-owners go through confirmed
// CONTAINER_OP requests. Server furnace ticking and client->server
// CONTAINER_SET_SLOT are gone — a mixed pair would double-simulate or
// leave containers frozen.
// v29 = server-authoritative weather (WEATHER message, both directions —
// server->client authoritative sync, client->server set request). The
// server ticks WeatherState lazily like the world clock; a mixed pair
// would disagree on the sky (v28 peer never receives the snap).
// v30 = WEATHER carries the transition length (`transition_ticks`) so
// command-driven sets can fade faster than the profile default.
// v31 = WEATHER_CLOUDY (kind 2): a v30 peer rejects any kind >= 2 in the
// WEATHER deserialize, so the bump gates mixed-version joins.
// v32 = WEATHER_RAIN/WEATHER_THUNDERSTORM (kinds 3-4). A cloudy-only v31
// server was deployed, so these needed their own bump — every new
// WeatherKind must bump the version, even before a release.
static constexpr uint8_t NET_PROTOCOL_VERSION = 32;
// Largest payload we will accept. Chunk diffs dominate; a chunk can have at
// most CHUNK_BLOCK_SIZE (~35k) diffs, each ~12 bytes -> ~420KB. Round up.
static constexpr uint32_t NET_MAX_PAYLOAD_LEN = 1u << 20; // 1 MiB
// Cap on each dimension of a CHUNK_DIFF_REQUEST box. 64^3 = 262k chunks is
// far beyond any realistic load, but bounds server memory per request.
static constexpr uint8_t NET_MAX_BOX_DIM = 64;

// Liveness: each side emits a HEARTBEAT whenever the connection has been
// outbound-silent this long (any real traffic suppresses it), and declares
// the peer dead after this much inbound silence. REPGAME_NET_TIMEOUT_SECONDS
// overrides the timeout on both ends (0 disables heartbeats + the watchdog).
static constexpr int NET_HEARTBEAT_INTERVAL_SECONDS = 5;
static constexpr int NET_HEARTBEAT_TIMEOUT_SECONDS = 20;

// Message types. Values are stable on the wire; do not renumber. Ids 7-10
// (CHEST_*) and 25-28 (FURNACE_*) were retired by the CONTAINER_* family in
// protocol v9 and are never reused — they stay un-named here so stale code
// fails to compile, but the codec table keeps placeholder rows for logging.
enum class NetMsgType : uint8_t {
    PLAYER_LOCATION = 0,
    BLOCK_UPDATE = 1,
    CLIENT_INIT = 2,
    PLAYER_CONNECTED = 3,
    PLAYER_DISCONNECTED = 4,
    CHUNK_DIFF_REQUEST = 5,
    CHUNK_DIFF_RESULT = 6,
    // 7-10: retired chest messages
    WORLD_TIME = 11,
    WELCOME = 12,
    VIEW = 13,
    CHUNK_ROLE = 14,
    ENTITY_SPAWN = 15,
    ENTITY_STATE = 16,
    ENTITY_REMOVE = 17,
    ENTITY_TRANSFER = 18,
    ENTITY_ACTION = 19,
    PICKUP_REQUEST = 20,
    PICKUP_RESULT = 21,
    PLAYER_HIT = 22,
    EXPLOSION = 23,
    CHUNK_POPULATED = 24,
    // 25-28: retired furnace messages
    CONTAINER_OPEN = 29,
    CONTAINER_CLOSE = 30,
    CONTAINER_CONTENTS = 31,
    CONTAINER_SET_SLOT = 32,
    SIGN_TEXT = 33,
    HEARTBEAT = 34,
    CHAT = 35,
    PLAYER_NAME = 36,
    // Sent once per CHUNK_DIFF_REQUEST box after every per-chunk response
    // (also for a rejected oversized box) — the client's "edits complete"
    // signal, since clean chunks emit no CHUNK_DIFF_RESULT.
    CHUNK_DIFF_DONE = 37,
    // Pending-timer handoff (both directions): a client losing ownership of
    // a chunk (role revoke, chunk unload, clean quit) uploads the chunk's
    // in-flight redstone-queue timer records; the server merges them into
    // the chunk's stored set and forwards them to the chunk's other owner,
    // or attaches them to the next OWNER grant (which carries them in
    // NetChunkRolePayload::timers). remaining_gt is frozen while records
    // are in transit or stored — see docs/multiplayer.md.
    TIMER_HANDOFF = 38,
    // Container lease/authority family (v28) — see docs/multiplayer.md.
    // CLAIM: client requests the container lease for a chunk it was just
    // granted OWNER of. LEASE: server grants it with a contents snapshot.
    // RELEASE: departing owner uploads the final contents snapshot.
    // STATE: lease holder's dirty upload (flags reserved for SEED). OP /
    // OP_RESULT: confirmed non-authority requests (GUI CAS, hopper
    // INSERT/EXTRACT) routed by the server to the lease holder.
    CONTAINER_CLAIM = 39,
    CONTAINER_LEASE = 40,
    CONTAINER_RELEASE = 41,
    CONTAINER_STATE = 42,
    CONTAINER_OP = 43,
    CONTAINER_OP_RESULT = 44,
    // Server-authoritative weather sync / set request (v29) — see
    // docs/multiplayer.md and docs/weather.md.
    WEATHER = 45,
};
// One past the highest NetMsgType value; the codec table (below) has exactly
// this many rows, one per wire id.
static constexpr int NET_MSG_TYPE_COUNT = 46;

// NetCodec<P>: compile-time map from a payload struct to its wire codec.
// Specializations are declared next to the registry at the bottom of this
// header and delegate to the named net_serialize_*/net_deserialize_* pairs.
// senders (Multiplayer::send<P>) and the codec-table tests dispatch through
// it — a new payload type must provide a specialization or send<P> won't
// compile.
template <typename P>
struct NetCodec;

// ---------------------------------------------------------------------------
// Entity sync ("server arbitrates, owner client simulates").
// A NetEntityId is (session_id << 32) | counter; session 0 ids are minted by
// the server for disk-loaded entities.
// ---------------------------------------------------------------------------
typedef uint64_t NetEntityId;

enum class NetEntityKind : uint8_t {
    MOB = 0,
    ITEM = 1,
    BODY = 2,
    ARROW = 3,
    VEHICLE = 4,
};

// Kinds simulated by their causing client rather than the chunk owner:
// ENTITY_SPAWN fixes the sim fd, ENTITY_STATE/REMOVE are accepted only from
// it, records are never persisted and never transfer on chunk crossing —
// the sim hands over to the chunk owner only when the causer disconnects.
inline bool net_entity_causer_simulated( NetEntityKind kind ) {
    return kind == NetEntityKind::BODY || kind == NetEntityKind::ARROW;
}

// Kinds a player can ride: the server arbitrates mount/dismount and the
// rider's session (record `count`) becomes the sim fd. A future rideable
// mob kind plugs in here.
inline bool net_entity_rideable( NetEntityKind kind ) {
    return kind == NetEntityKind::VEHICLE;
}

// Entity sync window (half-extent in chunks, chebyshev). The client clamps
// its VIEW radius to these.
static constexpr int NET_ENTITY_RADIUS_XZ = 8;
static constexpr int NET_ENTITY_RADIUS_Y = 3;
// How often an owner batches ENTITY_STATE for its entities (~12 Hz).
static constexpr int NET_ENTITY_STATE_INTERVAL_TICKS = 12;
// Bound on batched record/state lists per message.
static constexpr uint32_t NET_ENTITY_MAX_LIST = 4096;

// CHUNK_ROLE roles.
enum NetChunkRole : uint8_t {
    NET_ROLE_NONE = 0,
    NET_ROLE_VIEWER = 1,
    NET_ROLE_OWNER = 2,
};

// ENTITY_REMOVE reasons.
enum NetEntityRemoveReason : uint8_t {
    NET_REMOVE_DESPAWN = 0,
    NET_REMOVE_DIED = 1,
    NET_REMOVE_MERGED = 2,
    NET_REMOVE_LANDED = 3,
    NET_REMOVE_EXPLODED = 4,
    NET_REMOVE_PICKED_UP = 5,
    NET_REMOVE_LEFT_VIEW = 6,
};

// ENTITY_ACTION actions.
enum NetEntityAction : uint8_t {
    NET_ACTION_HIT = 0,
    NET_ACTION_FEED = 1,  // feed the mob the `item` field (breeding)
    NET_ACTION_SHEAR = 2, // shear the mob with the `item` field (shears -> wool drop)
    // Reserved for mounted-minecart sync (phase 2) — defined now so the
    // protocol only bumps once.
    NET_ACTION_MOUNT = 3,
    NET_ACTION_DISMOUNT = 4,
};

// NetPlayerPayload flags (bit0: targetable = !peaceful && !no_clip && !dead;
// bit1: the sender is no-clipping and skips soft entity crowding; bit2: the
// sender is holding a world-aimed mouse button — mine/attack/place — so the
// remote avatar's arm runs the same HeldSwing chop as the first-person item;
// bit3: the sender is flying off the ground — the avatar's walk gait freezes).
static constexpr uint8_t NET_PLAYER_FLAG_TARGETABLE = 0x1;
static constexpr uint8_t NET_PLAYER_FLAG_NO_CLIP = 0x2;
static constexpr uint8_t NET_PLAYER_FLAG_SWINGING = 0x4;
static constexpr uint8_t NET_PLAYER_FLAG_FLYING = 0x8;

// NetEntityRecord.flags / NetEntityStateEntry.flags bits for MOB entities.
// Low bits are live anim state (not persisted); the high bits are spawn
// provenance persisted through the records.
static constexpr uint32_t NET_MOB_FLAG_HURT = 1u << 0;        // hurt_ticks > 0
static constexpr uint32_t NET_MOB_FLAG_DYING = 1u << 1;       // death anim playing
static constexpr uint32_t NET_MOB_FLAG_FUSE = 1u << 2;        // creeper fuse lit
static constexpr uint32_t NET_MOB_FLAG_LOVE = 1u << 3;        // love_ticks > 0 (rising edge opens the feed-heart window)
static constexpr uint32_t NET_MOB_FLAG_DESPAWNABLE = 1u << 8; // night-spawner mob, never persisted
static constexpr uint32_t NET_MOB_FLAG_NATURAL = 1u << 9;     // deterministic natural-spawn roll
static constexpr uint32_t NET_MOB_FLAG_TOUCHED = 1u << 10;    // player interacted: a natural mob becomes persistable
static constexpr uint32_t NET_MOB_FLAG_BABY = 1u << 11;       // age_ticks < 0: half-scale juvenile
static constexpr uint32_t NET_MOB_FLAG_SHEARED = 1u << 12;    // sheared sheep: wool model off until it grazes

// NetEntityRecord.flags / NetEntityStateEntry.flags bits for VEHICLE entities.
static constexpr uint32_t NET_VEHICLE_FLAG_HURT = 1u << 0; // hurt wobble running

// Deterministic id for a natural-spawn roll product: top byte 0xFF keeps it
// out of the client (session<<32, session >= 1) and server (session 0) id
// spaces, while the rest packs the home chunk + the roll index so the id is
// invertible — tombstones and persistence key off the index alone.
//   [63:56] 0xFF | [55:35] chunk.x s21 | [34:14] chunk.z s21 | [13:6] chunk.y s8 | [5:0] index u6
// spawn_mobs emits at most 16 records per chunk (4 passive types x herd 4),
// so the 6-bit index never overflows in practice.
inline NetEntityId net_natural_mob_id( const glm::ivec3 &chunk, int index ) {
    return ( 0xFFull << 56 ) |                                                            //
           ( ( static_cast<uint64_t>( chunk.x ) & 0x1FFFFFull ) << 35 ) |                 //
           ( ( static_cast<uint64_t>( chunk.z ) & 0x1FFFFFull ) << 14 ) |                 //
           ( ( static_cast<uint64_t>( chunk.y ) & 0xFFull ) << 6 ) |                      //
           ( static_cast<uint64_t>( index ) & 0x3Full );
}
inline bool net_is_natural_mob_id( NetEntityId id ) {
    return ( id >> 56 ) == 0xFFull;
}
inline glm::ivec3 net_natural_mob_home( NetEntityId id ) {
    const auto sign_extend = []( uint64_t v, int bits ) {
        v &= ( 1ull << bits ) - 1;
        const uint64_t m = 1ull << ( bits - 1 );
        return static_cast<int32_t>( ( v ^ m ) - m );
    };
    return glm::ivec3( sign_extend( id >> 35, 21 ), sign_extend( id >> 6, 8 ), sign_extend( id >> 14, 21 ) );
}
inline int net_natural_mob_index( NetEntityId id ) {
    return static_cast<int>( id & 0x3Full );
}

// Chunk assignment for net entities. Spawns and records use the plain
// chunk; streamed positions advance through net_entity_next_chunk so the
// server and every client apply the same boundary hysteresis — an entity
// resting within NET_ENTITY_CHUNK_MARGIN of a boundary stays in its
// current chunk instead of bouncing between owners.
inline glm::ivec3 net_entity_chunk_of( const glm::dvec3 &pos ) {
    return glm::ivec3( glm::floor( pos / glm::dvec3( CHUNK_SIZE_X, CHUNK_SIZE_Y, CHUNK_SIZE_Z ) ) );
}

static constexpr double NET_ENTITY_CHUNK_MARGIN = 0.5;

// Chunk the entity occupies after a streamed ENTITY_STATE at pos, given
// the record currently sits in cur. A chunk axis only changes once the
// entity sits at least NET_ENTITY_CHUNK_MARGIN inside the new chunk.
inline glm::ivec3 net_entity_next_chunk( const glm::ivec3 &cur, const glm::dvec3 &pos ) {
    glm::ivec3 next = net_entity_chunk_of( pos );
    if ( next == cur ) {
        return cur;
    }
    const double sz[ 3 ] = { CHUNK_SIZE_X, CHUNK_SIZE_Y, CHUNK_SIZE_Z };
    const double p[ 3 ] = { pos.x, pos.y, pos.z };
    for ( int a = 0; a < 3; a++ ) {
        const double fr = p[ a ] - next[ a ] * sz[ a ];
        if ( next[ a ] > cur[ a ] && fr < NET_ENTITY_CHUNK_MARGIN ) {
            next[ a ] = cur[ a ]; // still pressed on the boundary
        } else if ( next[ a ] < cur[ a ] && fr > sz[ a ] - NET_ENTITY_CHUNK_MARGIN ) {
            next[ a ] = cur[ a ];
        }
    }
    return next;
}

// ---------------------------------------------------------------------------
// PacketWriter: append-only little-endian byte buffer.
// ---------------------------------------------------------------------------
class PacketWriter {
  public:
    PacketWriter( ) = default;
    explicit PacketWriter( NetMsgType type, int32_t player_id );

    void write_u8( uint8_t v );
    void write_u16( uint16_t v );
    void write_u32( uint32_t v );
    void write_i32( int32_t v );
    void write_u64( uint64_t v );
    void write_i64( int64_t v );
    void write_f32( float v );
    void write_f64( double v );
    void write_bytes( const void *data, size_t len );

    // Serialize a BlockState field-by-field (no padding/endianness drift).
    void write_block_state( const BlockState &bs );

    const std::vector<uint8_t> &buf( ) const { return buf_; }
    std::vector<uint8_t> take_buf( ) { return std::move( buf_ ); }

  private:
    std::vector<uint8_t> buf_;
};

// ---------------------------------------------------------------------------
// PacketReader: bounds-checked little-endian reader over a fixed buffer.
// Every read returns false on overflow; callers should bail on false.
// ---------------------------------------------------------------------------
class PacketReader {
  public:
    PacketReader( const uint8_t *data, size_t len )
        : data_( data ), len_( len ), pos_( 0 ) {
    }

    bool read_u8( uint8_t &out );
    bool read_u16( uint16_t &out );
    bool read_u32( uint32_t &out );
    bool read_i32( int32_t &out );
    bool read_u64( uint64_t &out );
    bool read_i64( int64_t &out );
    bool read_f32( float &out );
    bool read_f64( double &out );
    bool read_bytes( void *out, size_t n );
    bool read_block_state( BlockState &out );

    bool eof( ) const { return pos_ == len_; }
    size_t remaining( ) const { return len_ - pos_; }

  private:
    const uint8_t *data_;
    size_t len_;
    size_t pos_;
};

// ---------------------------------------------------------------------------
// CRC32 (IEEE 802.3). Table-based; initialized on first use.
// ---------------------------------------------------------------------------
uint32_t net_crc32( const uint8_t *data, size_t len );

// ---------------------------------------------------------------------------
// Typed payload (de)serialization. Each writes/reads only the type-specific
// payload (after the fixed header of version|type|player_id). The header is
// applied by framed_socket when building/validating a complete frame.
// ---------------------------------------------------------------------------

// PLAYER_LOCATION / CLIENT_INIT share the same payload shape.
struct NetPlayerPayload {
    float x, y, z;
    float rotation[ 16 ];
    float eye_height; // feet-to-eye distance (drops while sneaking)
    uint8_t flags;    // NET_PLAYER_FLAG_*
    // Client-authoritative survival health in half-hearts (0..20); a drop
    // between updates flashes the remote avatar. Creative sends max.
    float health;
    // Optional trailing field (absent on old peers reads as LAST_BLOCK_ID):
    // the sender's selected hotbar item (ItemID) — the remote avatar's
    // held-item draw.
    uint32_t held_item;
    // Optional trailing field (absent on old peers reads as 0): the
    // NetEntityId of the vehicle the sender rides, 0 = not riding — remote
    // avatars seat themselves in that vehicle's mirror.
    uint64_t riding_vehicle;
    // Optional trailing field (absent on old peers reads all LAST_BLOCK_ID):
    // the sender's equipped armor pieces, one ItemID per ArmorSlot
    // (LAST_BLOCK_ID = empty) — drawn on the remote avatar.
    uint32_t armor[ 4 ];
};
void net_serialize_player( PacketWriter &w, const NetPlayerPayload &p );
bool net_deserialize_player( PacketReader &r, NetPlayerPayload &p );

// BLOCK_UPDATE flags byte (optional trailing field; absent reads as 0).
// NO_DEBRIS: the write is an in-place conversion or move, not a break —
// receivers suppress the break-debris replay. Unflagged writes keep the
// legacy behaviour (debris on any id change).
static constexpr uint8_t NET_BU_FLAG_NO_DEBRIS = 0x01;

// BLOCK_UPDATE
struct NetBlockUpdatePayload {
    int32_t x, y, z;
    BlockState blockState;
    uint8_t flags; // NET_BU_FLAG_*
};
void net_serialize_block_update( PacketWriter &w, const NetBlockUpdatePayload &p );
bool net_deserialize_block_update( PacketReader &r, NetBlockUpdatePayload &p );

// CHUNK_DIFF_REQUEST: a box of chunks.
struct NetChunkDiffRequestPayload {
    int32_t min_x, min_y, min_z;
    uint8_t size_x, size_y, size_z;
};
void net_serialize_chunk_diff_request( PacketWriter &w, const NetChunkDiffRequestPayload &p );
bool net_deserialize_chunk_diff_request( PacketReader &r, NetChunkDiffRequestPayload &p );

// CHUNK_DIFF_RESULT: variable-length list of (index, BlockState) diffs.
// One frame per chunk. Caller validates num_diffs and each index against
// CHUNK_BLOCK_SIZE before applying.
struct NetChunkDiffEntry {
    uint32_t blocks_index;
    BlockState blockState;
};
struct NetChunkDiffResultPayload {
    int32_t chunk_x, chunk_y, chunk_z;
    uint32_t num_diffs;
    // Not owned; points into the reader's buffer after deserialize, or into a
    // caller-owned vector when serializing. Kept simple: deserialize copies
    // into this vector, serialize reads from it.
    std::vector<NetChunkDiffEntry> diffs;
};
void net_serialize_chunk_diff_result( PacketWriter &w, const NetChunkDiffResultPayload &p );
bool net_deserialize_chunk_diff_result( PacketReader &r, NetChunkDiffResultPayload &p );

// CONTAINER_OPEN / CONTAINER_CLOSE (client -> server): subscribe/unsubscribe
// the sender to the container of `kind` at world block pos. A client holds
// at most one open container; OPEN implicitly closes the previous one.
struct NetContainerPosPayload {
    NetContainerKind kind;
    int32_t x, y, z;
};
void net_serialize_container_pos( PacketWriter &w, const NetContainerPosPayload &p );
bool net_deserialize_container_pos( PacketReader &r, NetContainerPosPayload &p );

// CONTAINER_CONTENTS (server -> client): authoritative full snapshot —
// the answer to OPEN, a throttled progress update for ticking kinds, or
// the loot snapshot for a broken container. `revision` is the server's
// per-container write counter, stamped into every CONTENTS and accepted
// SET_SLOT; clients record it for staleness checks/debugging.
// slots.size()/aux.size() are kind-defined (NetContainerKindDef) and
// validated by the deserializer.
struct NetContainerContentsPayload {
    NetContainerKind kind;
    int32_t x, y, z;
    uint32_t revision;
    std::vector<InventorySlot> slots;
    std::vector<int32_t> aux;
};
void net_serialize_container_contents( PacketWriter &w, const NetContainerContentsPayload &p );
bool net_deserialize_container_contents( PacketReader &r, NetContainerContentsPayload &p );

// CONTAINER_SET_SLOT (both directions): one slot write. client->server is
// an optimistic write (revision ignored); the server broadcasts the
// accepted write to the other viewers stamped with the revision it
// produced, and answers a rejected write with a corrective CONTENTS
// snapshot instead.
struct NetContainerSetSlotPayload {
    NetContainerKind kind;
    int32_t x, y, z;
    uint32_t slot_index;
    InventorySlot slot_value;
    uint32_t revision;
};
void net_serialize_container_set_slot( PacketWriter &w, const NetContainerSetSlotPayload &p );
bool net_deserialize_container_set_slot( PacketReader &r, NetContainerSetSlotPayload &p );

// CONTAINER_CLAIM (client -> server): the sender was just granted OWNER of
// `chunk` and wants its container lease. Ignored unless the server agrees
// the sender owns the chunk; queued while another client holds the lease.
struct NetContainerClaimPayload {
    int32_t cx, cy, cz;
};
void net_serialize_container_claim( PacketWriter &w, const NetContainerClaimPayload &p );
bool net_deserialize_container_claim( PacketReader &r, NetContainerClaimPayload &p );

// One container snapshot inside a CONTAINER_LEASE / CONTAINER_RELEASE
// chunk payload — kind + world pos + contents blob (wire arity validated
// against the kind table like CONTAINER_CONTENTS).
struct NetContainerLeaseEntry {
    NetContainerKind kind;
    int32_t x, y, z;
    std::vector<InventorySlot> slots;
    std::vector<int32_t> aux;
};

// CONTAINER_LEASE (server -> client): grants the chunk's container lease
// and snapshots every container the server holds there. The client
// REPLACES the chunk's World containers and starts simulating.
// CONTAINER_RELEASE (client -> server): the departing holder's final
// snapshot of the same shape — entries absent from it are erased.
struct NetContainerLeasePayload {
    int32_t cx, cy, cz;
    std::vector<NetContainerLeaseEntry> entries;
};
void net_serialize_container_lease( PacketWriter &w, const NetContainerLeasePayload &p );
bool net_deserialize_container_lease( PacketReader &r, NetContainerLeasePayload &p );

// CONTAINER_STATE (client -> server): the lease holder's upload of one
// container it changed (dirty flush, every 4 game ticks). Accepted only
// from the holder; `flags` is reserved (bit0 = SEED for fortress-chest
// seeding, Phase 5).
struct NetContainerStatePayload {
    NetContainerKind kind;
    int32_t x, y, z;
    uint8_t flags;
    std::vector<InventorySlot> slots;
    std::vector<int32_t> aux;
};
void net_serialize_container_state( PacketWriter &w, const NetContainerStatePayload &p );
bool net_deserialize_container_state( PacketReader &r, NetContainerStatePayload &p );

// CONTAINER_STATE flag bits.
static constexpr uint8_t NET_CONTAINER_STATE_SEED = 0x01;

// CONTAINER_OP request types (wire u8).
enum class NetContainerOpType : uint8_t {
    CAS = 0,     // visitor GUI edit: all-or-nothing slot compare-and-swap
    INSERT = 1,  // hopper push into a foreign container
    EXTRACT = 2, // hopper pull from a foreign container
};

// CONTAINER_OP_RESULT statuses (wire u8). NOT_AUTHORITY is answered by a
// lease holder that just released — the server re-routes the op.
enum class NetContainerOpStatus : uint8_t {
    OK = 0,
    REJECTED = 1,     // CAS expected values mismatched / op not permitted
    RETRY = 2,        // authority went away mid-flight; caller may resend
    NOT_AUTHORITY = 3,
};

// CONTAINER_OP (client -> server, forwarded to the lease holder):
// CAS carries the slot triples; INSERT/EXTRACT carry item+count (`from`
// is the insert face for INSERT, unused otherwise). op_id is the sender's
// request id (the server substitutes its own when forwarding).
struct NetContainerOpPayload {
    uint32_t op_id;
    NetContainerKind kind;
    int32_t x, y, z;
    NetContainerOpType type;
    InsertFrom from;
    int32_t item;  // ItemID for INSERT
    int32_t count; // for INSERT/EXTRACT
    std::vector<SlotCas> cas;
};
void net_serialize_container_op( PacketWriter &w, const NetContainerOpPayload &p );
bool net_deserialize_container_op( PacketReader &r, NetContainerOpPayload &p );

// CONTAINER_OP_RESULT (server -> requester, or lease holder -> server):
// item/count echo the granted amount (INSERT accepts <= count).
struct NetContainerOpResultPayload {
    uint32_t op_id;
    NetContainerOpStatus status;
    int32_t item;
    int32_t count;
};
void net_serialize_container_op_result( PacketWriter &w, const NetContainerOpResultPayload &p );
bool net_deserialize_container_op_result( PacketReader &r, NetContainerOpResultPayload &p );

// WORLD_TIME (both directions): server -> client is an authoritative sync of
// the day/night clock; client -> server is a set request (e.g. PageUp/PgDn).
// world_time is in RepGame::tick units (DAY_LENGTH_TICKS per day).
struct NetWorldTimePayload {
    int64_t world_time;
};
void net_serialize_world_time( PacketWriter &w, const NetWorldTimePayload &p );
bool net_deserialize_world_time( PacketReader &r, NetWorldTimePayload &p );

// WEATHER (both directions): server -> client is an authoritative snap of
// the server-ticked WeatherState (weather.hpp — kind, transition progress,
// ticks until the next roll); client -> server is a set request (/weather)
// where only `kind` + `remaining` are used. kind/prev are WeatherKind ids
// (< WEATHER_COUNT); the client advances locally with weather_count_down
// between snaps.
struct NetWeatherPayload {
    uint8_t kind;
    uint8_t prev;
    uint32_t transition_elapsed;
    uint32_t remaining;
    // v30: length of the in-flight transition in ticks. In a client->server
    // set request this is the requested fade length (0 = profile default);
    // the server clamps it to <= the profile's transition_ticks.
    uint32_t transition_ticks;
};
void net_serialize_weather( PacketWriter &w, const NetWeatherPayload &p );
bool net_deserialize_weather( PacketReader &r, NetWeatherPayload &p );

// ---------------------------------------------------------------------------
// Entity sync messages (see NetEntityKind above).
// ---------------------------------------------------------------------------

// One record shape for all entity kinds; unused per-kind fields are 0.
//   pos       MOB: feet, ITEM/VEHICLE: box bottom-center, BODY: min corner
//   type      MOB: MobType, ITEM: ItemID, BODY: BodyKind,
//             VEHICLE: VehicleType (invalid types are dropped on read)
//   count     ITEM: stack count, MOB: variant, VEHICLE: rider session id
//             (server-authoritative; clients never stream NET_SE_COUNT on
//             a VEHICLE entry — the server strips it)
//   flags     MOB: MobFileRecord.flags + anim bits, BODY: unused,
//             VEHICLE: NET_VEHICLE_FLAG_*
//   age_ticks ITEM: despawn timing; MOB: breed/age state — negative is a
//             baby's remaining growth, positive the parent's re-breed
//             cooldown (same encoding as MobFileRecord::grow_ticks)
struct NetEntityRecord {
    NetEntityId id = 0;
    NetEntityKind kind = NetEntityKind::MOB;
    double x = 0.0, y = 0.0, z = 0.0;
    float vx = 0.0f, vy = 0.0f, vz = 0.0f;
    float yaw = 0.0f;
    uint32_t type = 0;
    int32_t count = 0;
    float health = 0.0f;
    int32_t age_ticks = 0;
    int32_t pickup_delay = 0;
    uint32_t flags = 0;
    BlockState block_state = { AIR, 0, 0, AIR, 0, 0 };
    int32_t fuse_ticks = 0;
};
void net_write_entity_record( PacketWriter &w, const NetEntityRecord &rec );
bool net_read_entity_record( PacketReader &r, NetEntityRecord &rec );

// WELCOME (server -> client): session id for minting NetEntityIds.
struct NetWelcomePayload {
    uint32_t session_id;
};
void net_serialize_welcome( PacketWriter &w, const NetWelcomePayload &p );
bool net_deserialize_welcome( PacketReader &r, NetWelcomePayload &p );

// VIEW (client -> server): view center chunk + radius (client clamps to
// NET_ENTITY_RADIUS_*).
struct NetViewPayload {
    int32_t cx, cy, cz;
    uint8_t radius_xz, radius_y;
};
void net_serialize_view( PacketWriter &w, const NetViewPayload &p );
bool net_deserialize_view( PacketReader &r, NetViewPayload &p );

// CHUNK_ROLE (server -> client): role grant/revoke for one chunk, with the
// chunk's authoritative entity records for VIEWER/OWNER (n=0 for NONE).
// `populated` means the natural-spawn roll already ran during this server
// coverage; `removed_natural` lists roll indices tombstoned by touched
// naturals (never re-rolled). `timers` is non-empty only on OWNER grants:
// the chunk's stored pending-timer records (TimerFileRecord — see
// map_storage.hpp) hand over with the role.
struct NetChunkRolePayload {
    int32_t cx, cy, cz;
    uint8_t role;
    uint8_t populated;
    std::vector<NetEntityRecord> records;
    std::vector<uint8_t> removed_natural;
    std::vector<TimerFileRecord> timers;
};
void net_serialize_chunk_role( PacketWriter &w, const NetChunkRolePayload &p );
bool net_deserialize_chunk_role( PacketReader &r, NetChunkRolePayload &p );

// TIMER_HANDOFF (client -> server -> owner): one chunk's pending-timer
// records. See the enum comment for the lifecycle.
struct NetTimerHandoffPayload {
    int32_t cx, cy, cz;
    std::vector<TimerFileRecord> timers;
};
void net_serialize_timer_handoff( PacketWriter &w, const NetTimerHandoffPayload &p );
bool net_deserialize_timer_handoff( PacketReader &r, NetTimerHandoffPayload &p );

// ENTITY_SPAWN (client -> server -> viewers): one record.
// Serialization is net_write_entity_record / net_read_entity_record.

// ENTITY_STATE (owner -> server -> viewers; also server-originated):
// mask-coded per-entity update. `present` is both the wire mask and the
// in-memory "which fields are valid" bitmap. Positions are absolute f64
// (POS_ABS — keyframes and first sends) or i16 deltas in 1/256-block units
// against the receiver's last-known pos (POS_DELTA). Receivers
// dead-reckon the pos forward with the streamed vel between states, so
// owners only emit when the sim diverges from that prediction.
// `baseline` is in-memory only (never serialized): the pos the receiver
// last knew — sent_pos for owner sends, the pre-update record for server
// relays, and the decoder's last-received pos on apply paths.
static constexpr uint8_t NET_SE_POS_ABS = 0x01;
static constexpr uint8_t NET_SE_POS_DELTA = 0x02;
static constexpr uint8_t NET_SE_VEL = 0x04;
static constexpr uint8_t NET_SE_YAW = 0x08;
static constexpr uint8_t NET_SE_COUNT = 0x10;
static constexpr uint8_t NET_SE_HEALTH = 0x20;
static constexpr uint8_t NET_SE_FLAGS = 0x40;
// Pos deltas: i16 units of 1/256 block -> +-128 block range per entry.
static constexpr double NET_STATE_POS_SCALE = 256.0;
// Vel: i16 units of 1/4096 block/tick -> +-8 range (game vels are < 1).
static constexpr double NET_STATE_VEL_SCALE = 4096.0;

struct NetEntityStateEntry {
    NetEntityId id = 0;
    uint8_t kind = 0;
    uint8_t present = 0;                          // NET_SE_*
    glm::dvec3 baseline = glm::dvec3( 0.0 );      // in-memory delta anchor
    double x = 0.0, y = 0.0, z = 0.0;             // absolute pos (decoded value)
    float vx = 0.0f, vy = 0.0f, vz = 0.0f;
    float yaw = 0.0f;
    int32_t count = 0;
    float health = 0.0f;
    uint32_t flags = 0;
};
struct NetEntityStatePayload {
    std::vector<NetEntityStateEntry> entries;
};

// Resolves the pos a receiver last knew for `id` (POS_DELTA decode);
// return false -> baseline 0 (unknown ids decode to garbage and are
// skipped by the handlers as usual).
typedef bool ( *NetStateBaselineFn )( void *ctx, NetEntityId id, uint8_t kind, glm::dvec3 &out );

void net_serialize_entity_state( PacketWriter &w, const NetEntityStatePayload &p );
bool net_deserialize_entity_state( PacketReader &r, NetEntityStatePayload &p );
bool net_deserialize_entity_state( PacketReader &r, NetEntityStatePayload &p, NetStateBaselineFn baseline_fn, void *ctx );
// Single-entry codec shared by the batch (de)serializers. Write encodes
// vs e.baseline (delta out of range falls back to POS_ABS); read resolves
// POS_DELTA against `baseline` into absolute x/y/z and records it in
// e.baseline.
void net_state_write_entry( PacketWriter &w, const NetEntityStateEntry &e );
bool net_state_read_entry( PacketReader &r, NetEntityStateEntry &e, const glm::dvec3 &baseline );

// ENTITY_REMOVE (owner -> server -> viewers).
struct NetEntityRemovePayload {
    NetEntityId id;
    uint8_t reason; // NetEntityRemoveReason
};
void net_serialize_entity_remove( PacketWriter &w, const NetEntityRemovePayload &p );
bool net_deserialize_entity_remove( PacketReader &r, NetEntityRemovePayload &p );

// ENTITY_TRANSFER (server -> client): the entity moved to a chunk with a
// different owner. adopt=1: you now simulate it; adopt=0: you no longer do.
struct NetEntityTransferPayload {
    NetEntityRecord record;
    uint8_t adopt;
};
void net_serialize_entity_transfer( PacketWriter &w, const NetEntityTransferPayload &p );
bool net_deserialize_entity_transfer( PacketReader &r, NetEntityTransferPayload &p );

// ENTITY_ACTION (client -> server -> entity chunk's owner).
struct NetEntityActionPayload {
    NetEntityId id;
    uint8_t action; // NetEntityAction
    float damage;
    double ax, ay, az; // attacker position
    uint8_t attacker_survival;
    uint32_t item; // FEED: the breed item the client claims to hold
};
void net_serialize_entity_action( PacketWriter &w, const NetEntityActionPayload &p );
bool net_deserialize_entity_action( PacketReader &r, NetEntityActionPayload &p );

// PICKUP_REQUEST (client -> server): requester can hold `room` of the item.
struct NetPickupRequestPayload {
    NetEntityId id;
    int32_t room;
};
void net_serialize_pickup_request( PacketWriter &w, const NetPickupRequestPayload &p );
bool net_deserialize_pickup_request( PacketReader &r, NetPickupRequestPayload &p );

// PICKUP_RESULT (server -> requester): granted items (0 = denied/missing).
struct NetPickupResultPayload {
    NetEntityId id;
    uint32_t item;
    int32_t granted;
};
void net_serialize_pickup_result( PacketWriter &w, const NetPickupResultPayload &p );
bool net_deserialize_pickup_result( PacketReader &r, NetPickupResultPayload &p );

// PLAYER_HIT (mob owner -> server -> target client).
struct NetPlayerHitPayload {
    int32_t target_player_id;
    double fx, fy, fz; // hit source position
    float damage;
};
void net_serialize_player_hit( PacketWriter &w, const NetPlayerHitPayload &p );
bool net_deserialize_player_hit( PacketReader &r, NetPlayerHitPayload &p );

// EXPLOSION (client -> server -> all other clients).
struct NetExplosionPayload {
    double x, y, z;
    float radius;
};
void net_serialize_explosion( PacketWriter &w, const NetExplosionPayload &p );
bool net_deserialize_explosion( PacketReader &r, NetExplosionPayload &p );

// CHUNK_POPULATED (client -> server): the chunk's natural-spawn roll ran —
// mark it populated so no other owner re-rolls it.
struct NetChunkPopulatedPayload {
    int32_t cx, cy, cz;
};
void net_serialize_chunk_populated( PacketWriter &w, const NetChunkPopulatedPayload &p );
bool net_deserialize_chunk_populated( PacketReader &r, NetChunkPopulatedPayload &p );

// SIGN_TEXT (both directions): the front text of one sign block.
// client->server is an edit request: the server checks the recorded block
// is a sign, sanitizes, stores, and broadcasts the stored text to every
// client (the sender included) so all end up with the server's copy.
// server->client carries stored text — on a broadcast after an edit, and
// once per sign in each CHUNK_DIFF_REQUEST response for later joiners.
// All-empty lines mean "no text" and clear the record.
// Wire: i32 x,y,z then SIGN_LINES x (u8 len, len bytes). A len over
// SIGN_LINE_MAX fails the decode; non-printable bytes are sanitized by the
// applier (client) / rejected by the server, not by the codec.
struct NetSignTextPayload {
    int32_t x, y, z;
    SignText text;
};
void net_serialize_sign_text( PacketWriter &w, const NetSignTextPayload &p );
bool net_deserialize_sign_text( PacketReader &r, NetSignTextPayload &p );

// CHAT (both directions): one chat line. client->server: the server
// ignores `from` and stamps it from its own name table (senders can't
// spoof); `target` matters only for WHISPER. server->client: `from` is
// the sender name (empty for SYSTEM); for WHISPER, `target` is the
// recipient. Wire: u8 kind, u8 len+from (<= CHAT_NAME_MAX),
// u8 len+target (<= CHAT_NAME_MAX), u16 len+text (<= CHAT_TEXT_MAX).
// An oversize length fails the decode before any allocation, as
// SIGN_TEXT does.
struct NetChatPayload {
    uint8_t kind; // ChatKind
    std::string from;
    std::string target;
    std::string text;
};
void net_serialize_chat( PacketWriter &w, const NetChatPayload &p );
bool net_deserialize_chat( PacketReader &r, NetChatPayload &p );

// PLAYER_NAME (both directions): the display name of the client whose fd
// is the frame header's player_id. client->server sets (or changes) the
// sender's name; the server sanitizes + dedupes and broadcasts the
// effective name back to everyone, and replays existing names to a newly
// connected client. Wire: u8 len (<= CHAT_NAME_MAX) + bytes.
struct NetPlayerNamePayload {
    std::string name;
};
void net_serialize_player_name( PacketWriter &w, const NetPlayerNamePayload &p );
bool net_deserialize_player_name( PacketReader &r, NetPlayerNamePayload &p );

// ---------------------------------------------------------------------------
// Codec registry.
//
// NetCodec<P> specializations map each payload struct to its
// net_serialize_*/net_deserialize_* pair (the named functions remain the
// implementation). `fill` writes a deterministic non-trivial sample used by
// the registry-driven round-trip tests — it must exercise every serialized
// field with a value that survives its deserializer's normalization.
//
// net_codec_table() has exactly NET_MSG_TYPE_COUNT rows in wire-id order:
//   - payload-bearing rows carry make/destroy/ser/de so tests can round-trip
//     every message generically;
//   - payloadless rows (PLAYER_CONNECTED, PLAYER_DISCONNECTED) and retired
//     wire ids carry only a name, for net_msg_type_name().
// RULE: adding a NetMsgType bumps NET_MSG_TYPE_COUNT and appends the matching
// row; test_net asserts the table stays contiguous (row[i].type == i).
// ---------------------------------------------------------------------------

template <> struct NetCodec<NetPlayerPayload> {
    static void ser( PacketWriter &w, const NetPlayerPayload &p ) { net_serialize_player( w, p ); }
    static bool de( PacketReader &r, NetPlayerPayload &p ) { return net_deserialize_player( r, p ); }
    static void fill( NetPlayerPayload &p );
};
template <> struct NetCodec<NetBlockUpdatePayload> {
    static void ser( PacketWriter &w, const NetBlockUpdatePayload &p ) { net_serialize_block_update( w, p ); }
    static bool de( PacketReader &r, NetBlockUpdatePayload &p ) { return net_deserialize_block_update( r, p ); }
    static void fill( NetBlockUpdatePayload &p );
};
template <> struct NetCodec<NetChunkDiffRequestPayload> {
    static void ser( PacketWriter &w, const NetChunkDiffRequestPayload &p ) { net_serialize_chunk_diff_request( w, p ); }
    static bool de( PacketReader &r, NetChunkDiffRequestPayload &p ) { return net_deserialize_chunk_diff_request( r, p ); }
    static void fill( NetChunkDiffRequestPayload &p );
};
template <> struct NetCodec<NetChunkDiffResultPayload> {
    static void ser( PacketWriter &w, const NetChunkDiffResultPayload &p ) { net_serialize_chunk_diff_result( w, p ); }
    static bool de( PacketReader &r, NetChunkDiffResultPayload &p ) { return net_deserialize_chunk_diff_result( r, p ); }
    static void fill( NetChunkDiffResultPayload &p );
};
template <> struct NetCodec<NetContainerPosPayload> {
    static void ser( PacketWriter &w, const NetContainerPosPayload &p ) { net_serialize_container_pos( w, p ); }
    static bool de( PacketReader &r, NetContainerPosPayload &p ) { return net_deserialize_container_pos( r, p ); }
    static void fill( NetContainerPosPayload &p );
};
template <> struct NetCodec<NetContainerContentsPayload> {
    static void ser( PacketWriter &w, const NetContainerContentsPayload &p ) { net_serialize_container_contents( w, p ); }
    static bool de( PacketReader &r, NetContainerContentsPayload &p ) { return net_deserialize_container_contents( r, p ); }
    static void fill( NetContainerContentsPayload &p );
};
template <> struct NetCodec<NetContainerSetSlotPayload> {
    static void ser( PacketWriter &w, const NetContainerSetSlotPayload &p ) { net_serialize_container_set_slot( w, p ); }
    static bool de( PacketReader &r, NetContainerSetSlotPayload &p ) { return net_deserialize_container_set_slot( r, p ); }
    static void fill( NetContainerSetSlotPayload &p );
};
template <> struct NetCodec<NetContainerClaimPayload> {
    static void ser( PacketWriter &w, const NetContainerClaimPayload &p ) { net_serialize_container_claim( w, p ); }
    static bool de( PacketReader &r, NetContainerClaimPayload &p ) { return net_deserialize_container_claim( r, p ); }
    static void fill( NetContainerClaimPayload &p );
};
template <> struct NetCodec<NetContainerLeasePayload> {
    static void ser( PacketWriter &w, const NetContainerLeasePayload &p ) { net_serialize_container_lease( w, p ); }
    static bool de( PacketReader &r, NetContainerLeasePayload &p ) { return net_deserialize_container_lease( r, p ); }
    static void fill( NetContainerLeasePayload &p );
};
template <> struct NetCodec<NetContainerStatePayload> {
    static void ser( PacketWriter &w, const NetContainerStatePayload &p ) { net_serialize_container_state( w, p ); }
    static bool de( PacketReader &r, NetContainerStatePayload &p ) { return net_deserialize_container_state( r, p ); }
    static void fill( NetContainerStatePayload &p );
};
template <> struct NetCodec<NetContainerOpPayload> {
    static void ser( PacketWriter &w, const NetContainerOpPayload &p ) { net_serialize_container_op( w, p ); }
    static bool de( PacketReader &r, NetContainerOpPayload &p ) { return net_deserialize_container_op( r, p ); }
    static void fill( NetContainerOpPayload &p );
};
template <> struct NetCodec<NetContainerOpResultPayload> {
    static void ser( PacketWriter &w, const NetContainerOpResultPayload &p ) { net_serialize_container_op_result( w, p ); }
    static bool de( PacketReader &r, NetContainerOpResultPayload &p ) { return net_deserialize_container_op_result( r, p ); }
    static void fill( NetContainerOpResultPayload &p );
};
template <> struct NetCodec<NetWorldTimePayload> {
    static void ser( PacketWriter &w, const NetWorldTimePayload &p ) { net_serialize_world_time( w, p ); }
    static bool de( PacketReader &r, NetWorldTimePayload &p ) { return net_deserialize_world_time( r, p ); }
    static void fill( NetWorldTimePayload &p );
};
template <> struct NetCodec<NetWeatherPayload> {
    static void ser( PacketWriter &w, const NetWeatherPayload &p ) { net_serialize_weather( w, p ); }
    static bool de( PacketReader &r, NetWeatherPayload &p ) { return net_deserialize_weather( r, p ); }
    static void fill( NetWeatherPayload &p );
};
template <> struct NetCodec<NetWelcomePayload> {
    static void ser( PacketWriter &w, const NetWelcomePayload &p ) { net_serialize_welcome( w, p ); }
    static bool de( PacketReader &r, NetWelcomePayload &p ) { return net_deserialize_welcome( r, p ); }
    static void fill( NetWelcomePayload &p );
};
template <> struct NetCodec<NetViewPayload> {
    static void ser( PacketWriter &w, const NetViewPayload &p ) { net_serialize_view( w, p ); }
    static bool de( PacketReader &r, NetViewPayload &p ) { return net_deserialize_view( r, p ); }
    static void fill( NetViewPayload &p );
};
template <> struct NetCodec<NetChunkRolePayload> {
    static void ser( PacketWriter &w, const NetChunkRolePayload &p ) { net_serialize_chunk_role( w, p ); }
    static bool de( PacketReader &r, NetChunkRolePayload &p ) { return net_deserialize_chunk_role( r, p ); }
    static void fill( NetChunkRolePayload &p );
};
template <> struct NetCodec<NetTimerHandoffPayload> {
    static void ser( PacketWriter &w, const NetTimerHandoffPayload &p ) { net_serialize_timer_handoff( w, p ); }
    static bool de( PacketReader &r, NetTimerHandoffPayload &p ) { return net_deserialize_timer_handoff( r, p ); }
    static void fill( NetTimerHandoffPayload &p );
};
template <> struct NetCodec<NetEntityRecord> {
    static void ser( PacketWriter &w, const NetEntityRecord &p ) { net_write_entity_record( w, p ); }
    static bool de( PacketReader &r, NetEntityRecord &p ) { return net_read_entity_record( r, p ); }
    static void fill( NetEntityRecord &p );
};
template <> struct NetCodec<NetEntityStatePayload> {
    static void ser( PacketWriter &w, const NetEntityStatePayload &p ) { net_serialize_entity_state( w, p ); }
    static bool de( PacketReader &r, NetEntityStatePayload &p ) { return net_deserialize_entity_state( r, p ); }
    static void fill( NetEntityStatePayload &p );
};
template <> struct NetCodec<NetEntityRemovePayload> {
    static void ser( PacketWriter &w, const NetEntityRemovePayload &p ) { net_serialize_entity_remove( w, p ); }
    static bool de( PacketReader &r, NetEntityRemovePayload &p ) { return net_deserialize_entity_remove( r, p ); }
    static void fill( NetEntityRemovePayload &p );
};
template <> struct NetCodec<NetEntityTransferPayload> {
    static void ser( PacketWriter &w, const NetEntityTransferPayload &p ) { net_serialize_entity_transfer( w, p ); }
    static bool de( PacketReader &r, NetEntityTransferPayload &p ) { return net_deserialize_entity_transfer( r, p ); }
    static void fill( NetEntityTransferPayload &p );
};
template <> struct NetCodec<NetEntityActionPayload> {
    static void ser( PacketWriter &w, const NetEntityActionPayload &p ) { net_serialize_entity_action( w, p ); }
    static bool de( PacketReader &r, NetEntityActionPayload &p ) { return net_deserialize_entity_action( r, p ); }
    static void fill( NetEntityActionPayload &p );
};
template <> struct NetCodec<NetPickupRequestPayload> {
    static void ser( PacketWriter &w, const NetPickupRequestPayload &p ) { net_serialize_pickup_request( w, p ); }
    static bool de( PacketReader &r, NetPickupRequestPayload &p ) { return net_deserialize_pickup_request( r, p ); }
    static void fill( NetPickupRequestPayload &p );
};
template <> struct NetCodec<NetPickupResultPayload> {
    static void ser( PacketWriter &w, const NetPickupResultPayload &p ) { net_serialize_pickup_result( w, p ); }
    static bool de( PacketReader &r, NetPickupResultPayload &p ) { return net_deserialize_pickup_result( r, p ); }
    static void fill( NetPickupResultPayload &p );
};
template <> struct NetCodec<NetPlayerHitPayload> {
    static void ser( PacketWriter &w, const NetPlayerHitPayload &p ) { net_serialize_player_hit( w, p ); }
    static bool de( PacketReader &r, NetPlayerHitPayload &p ) { return net_deserialize_player_hit( r, p ); }
    static void fill( NetPlayerHitPayload &p );
};
template <> struct NetCodec<NetExplosionPayload> {
    static void ser( PacketWriter &w, const NetExplosionPayload &p ) { net_serialize_explosion( w, p ); }
    static bool de( PacketReader &r, NetExplosionPayload &p ) { return net_deserialize_explosion( r, p ); }
    static void fill( NetExplosionPayload &p );
};
template <> struct NetCodec<NetChunkPopulatedPayload> {
    static void ser( PacketWriter &w, const NetChunkPopulatedPayload &p ) { net_serialize_chunk_populated( w, p ); }
    static bool de( PacketReader &r, NetChunkPopulatedPayload &p ) { return net_deserialize_chunk_populated( r, p ); }
    static void fill( NetChunkPopulatedPayload &p );
};
template <> struct NetCodec<NetSignTextPayload> {
    static void ser( PacketWriter &w, const NetSignTextPayload &p ) { net_serialize_sign_text( w, p ); }
    static bool de( PacketReader &r, NetSignTextPayload &p ) { return net_deserialize_sign_text( r, p ); }
    static void fill( NetSignTextPayload &p );
};
template <> struct NetCodec<NetChatPayload> {
    static void ser( PacketWriter &w, const NetChatPayload &p ) { net_serialize_chat( w, p ); }
    static bool de( PacketReader &r, NetChatPayload &p ) { return net_deserialize_chat( r, p ); }
    static void fill( NetChatPayload &p );
};
template <> struct NetCodec<NetPlayerNamePayload> {
    static void ser( PacketWriter &w, const NetPlayerNamePayload &p ) { net_serialize_player_name( w, p ); }
    static bool de( PacketReader &r, NetPlayerNamePayload &p ) { return net_deserialize_player_name( r, p ); }
    static void fill( NetPlayerNamePayload &p );
};

// One codec-table row. make/destroy/ser/de are null for payloadless and
// retired ids. make() heap-allocates a filled sample (a real object —
// payloads may own vectors), destroy() frees it; both exist only so tests
// can round-trip payloads without knowing their concrete type.
struct NetCodecEntry {
    NetMsgType type;
    const char *name;
    size_t payload_size;
    void *( *make )( );
    void ( *destroy )( void *p );
    void ( *ser )( PacketWriter &w, const void *p );
    bool ( *de )( PacketReader &r, void *p );
};

const NetCodecEntry *net_codec_table( size_t *count );
const char *net_msg_type_name( NetMsgType type );

// REPGAME_NET_TRACE=1 logs every framed message at the four transport
// funnels (client in/out, server in/out) with its wire name — the cheap way
// to watch a sync conversation end to end.
bool net_trace_enabled( );
