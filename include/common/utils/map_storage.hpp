#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <unordered_set>
#include <vector>

#if defined( REPGAME_MAP_SQLITE )
#include <pthread.h>
struct sqlite3;
struct sqlite3_stmt;
#endif

class Chunk;
struct PlayerData;
struct BlockState;

#define MAP_NAME_MAX_LENGTH 512
#define CHUNK_NAME_MAX_LENGTH 640
#define FILE_ROOT_CHUNK "%s/chunk_%d_%d_%d"
#define FILE_ROOT_CHEST "%s/chest_%d_%d_%d"
#define FILE_ROOT_FURNACE "%s/furnace_%d_%d_%d"
#define FILE_ROOT_SIGN "%s/sign_%d_%d_%d"
#define FILE_ROOT_MOBS "%s/mobs_%d_%d_%d"
#define FILE_ROOT_ITEMS "%s/items_%d_%d_%d"
#define FILE_ROOT_CARTS "%s/carts_%d_%d_%d"
#define FILE_ROOT_TIMERS "%s/timers_%d_%d_%d"
#define FILE_ROOT_HOPPER "%s/hopper_%d_%d_%d"
#define FILE_ROOT_PLAYER_DATA "%s/player.dat"
#define FILE_ROOT_WORLD_DATA "%s/world.dat"
#include <glm/glm.hpp>

#include "common/chest.hpp"
#include "common/furnace.hpp"
#include "common/hopper.hpp"
#include "common/item.hpp"
#include "common/sign.hpp"
#include "common/weather.hpp" // WeatherState (world.dat layout)

// Save migration (pre-2047 format): LEGACY_EMPTY_BLOCK_ID was the empty-slot
// marker, and ids now past LAST_BLOCK_ID or undefined (in either the block
// or item range) load as empty slots or as AIR in chunks.
static inline bool save_slot_id_is_empty( uint32_t id ) {
    return id == LEGACY_EMPTY_BLOCK_ID || !item_id_valid( id );
}

static inline BlockID save_chunk_block_id( uint32_t id ) {
    return ( id == LEGACY_EMPTY_BLOCK_ID || id >= LAST_BLOCK_ID ) ? AIR : static_cast<BlockID>( id );
}

// Per-mob save record (persist_mobs/load_mobs). Packed on disk; readers copy
// only the shared prefix so records from a build with a different size still
// parse. Records with type >= MOB_TYPE_COUNT are skipped by the loader.
// net_id is the natural-mob id (net_natural_mob_id) for records produced by
// the natural roll, 0 otherwise — older files without it load as 0.
struct __attribute__( ( packed ) ) MobFileRecord {
    uint16_t type;
    uint16_t variant;
    double x, y, z;
    float yaw;
    float health;
    uint32_t flags;
    uint64_t net_id;
    // Breeding state: negative = a baby's remaining growth ticks (grown up
    // at 0), positive = an adult's re-breed cooldown. Older files zero-fill.
    int32_t grow_ticks;
};

// Per-item save record (persist_items/load_items). Packed on disk; readers
// copy only the shared prefix so records from a build with a different size
// still parse. Records whose item fails item_id_valid or whose count <= 0
// are skipped by the loader. Pickup delay is not persisted — loaded items
// are pickable immediately.
struct __attribute__( ( packed ) ) ItemFileRecord {
    uint32_t item;
    int32_t count;
    double x, y, z;
    float vx, vy, vz;
    int32_t age_ticks;
};

// Per-vehicle save record (persist_vehicles/load_vehicles). Packed on
// disk; readers copy only the shared prefix so records from a build with
// a different size still parse — a shorter on-disk record zero-fills the
// tail, so pre-`type` files load as VEHICLE_MINECART. Records with a
// non-finite position or an invalid type are skipped by the loader.
struct __attribute__( ( packed ) ) VehicleFileRecord {
    double x, y, z;
    float vx, vy, vz;
    float yaw;
    uint32_t type; // VehicleType — last field, appended in protocol 17
};


// Timer event type tags for TimerFileRecord.type — append-only.
#define TIMER_EVENT_REPEATER 1
#define TIMER_EVENT_DOOR 2
#define TIMER_EVENT_PRESSURE_PLATE 3
#define TIMER_EVENT_BLOCK_WRITE 4
#define TIMER_EVENT_OBSERVER 5

// Per-chunk timer-event save record (persist_timers/load_timers): one
// in-flight redstone-clock event whose timing is not rederivable from cell
// state — a repeater pulse mid-delay, a button's pending release, a door
// power sync, a plate recheck chain, an observer pulse mid-flight, or a
// delayed mechanism write
// (torch inversion, repeater on/off). Packed on disk with the shared-prefix
// read convention like the other sidecars. remaining_gt is the redstone
// game ticks left at capture time; re-scheduling adds it to the load-time
// clock. The BlockState payload is only meaningful for
// TIMER_EVENT_BLOCK_WRITE (zero elsewhere); drops/debris/state_update are
// its PlayerBlockPlacedEvent flags, door_mode the DoorEvent::Mode.
struct __attribute__( ( packed ) ) TimerFileRecord {
    int32_t x, y, z;
    int32_t remaining_gt;
    uint8_t type;
    uint8_t door_mode;
    uint8_t state_update;
    uint8_t drops;
    uint8_t debris;
    uint8_t pad[ 3 ];
    BlockState state;
};

struct PlayerData;

// ---- Chunk edit files (format v1) ----------------------------------------
// A chunk_<x>_<y>_<z> file holds only the cells that differ from generated
// terrain (MapGen + StructureGen), as sorted, non-overlapping runs:
//   u32 magic (0x4B434752), u32 version (1), u32 record_size
//   (sizeof(BlockState) at write time — readers copy the shared prefix),
//   u32 run_count, then run_count records of
//   { u32 start, u32 count, record_size bytes of BlockState }.
// Every cell not inside a run is natural. Files without the magic decode
// through the legacy full-chunk RLE branch (see map_storage.cpp).
struct ChunkEditRun {
    uint32_t start;
    uint32_t count;
    BlockState state;
};
struct ChunkEdits {
    std::vector<ChunkEditRun> runs;
    // The file was a legacy client full snapshot (no hole cells): stored
    // states that match natural terrain aren't real edits and are skipped
    // at apply time.
    bool legacy_snapshot = false;
    // Every legacy file, plus a v1 file whose record_size differs from this
    // build's: the chunk rewrites in v1 on the next persist (or unlinks
    // when nothing differs from natural).
    bool needs_rewrite = false;
};

// Per-chunk file kinds tracked by the save-file index
// (MapStorage::enable_file_index). Values index file_index[].
enum MapFileKind {
    MAP_FILE_CHUNK = 0,
    MAP_FILE_MOBS,
    MAP_FILE_ITEMS,
    MAP_FILE_CARTS,
    MAP_FILE_CHEST,
    MAP_FILE_FURNACE,
    MAP_FILE_SIGN,
    MAP_FILE_TIMERS,
    MAP_FILE_HOPPER,
    MAP_FILE_KIND_COUNT
};

class MapStorage {
    char map_name[ MAP_NAME_MAX_LENGTH ];

    // ---- Storage backend ---------------------------------------------------
    // Each per-chunk record kind is a "blob": the byte payload one
    // <kind>_<x>_<y>_<z> file held. The sqlite world.db (compiled where
    // REPGAME_MAP_SQLITE links the vendored amalgamation: server + all
    // native clients) is the only write backend — loose files survive
    // purely as the legacy read format (migration import + init_readonly
    // inspection). The codecs never see the difference — read_kind_blob
    // hands back the stored bytes either way, and persists encode into a
    // buffer that store_kind_blob then makes durable.
    bool use_sqlite( ) const {
#if defined( REPGAME_MAP_SQLITE )
        return this->db != nullptr;
#else
        return false;
#endif
    }
    // Reads the stored blob for (kind, pos) into `out`. 1 when a record
    // exists — even when it holds zero bytes.
    int read_kind_blob( int kind, const glm::ivec3 &pos, std::vector<unsigned char> &out );
    // Stores `len` bytes as the record for (kind, pos): INSERT OR REPLACE
    // on sqlite. Indexes once durable. 1 on success — 0 when there is no
    // writable backend (no loose-file fallback exists anymore).
    int store_kind_blob( int kind, const glm::ivec3 &pos, const void *data, size_t len );
    // Deletes the kind's record at pos (DELETE row) + unindexes it.
    void remove_kind( int kind, const glm::ivec3 &pos );
    // First 4 bytes of the stored blob (format magic peek). False = absent.
    bool peek_kind_u32( int kind, const glm::ivec3 &pos, uint32_t &out );

#if defined( REPGAME_MAP_SQLITE )
    // sqlite world.db — non-null selects the sqlite backend. Types are
    // forward-declared so this header stays sqlite-free; pthread_mutex_t
    // (not std::mutex) because nvcc TUs include this header and can't
    // parse <mutex>.
    sqlite3 *db = nullptr;
    sqlite3_stmt *stmt_get = nullptr;
    sqlite3_stmt *stmt_put = nullptr;
    sqlite3_stmt *stmt_del = nullptr;
    sqlite3_stmt *stmt_exists = nullptr;
    sqlite3_stmt *stmt_enum = nullptr;
    sqlite3_stmt *stmt_kind_enum = nullptr;
    sqlite3_stmt *stmt_size = nullptr;
    sqlite3_stmt *stmt_peek = nullptr;
    // Serializes sqlite calls (client terrain workers persist
    // concurrently) and is held across a batch_begin/end transaction
    // span. Recursive so blob writes inside a batch re-lock harmlessly.
    // Recursive-initializer spelling: _NP is glibc-only, mingw's
    // winpthreads ships only the POSIX name.
#if defined( REPGAME_WINDOWS )
    pthread_mutex_t db_mutex = PTHREAD_RECURSIVE_MUTEX_INITIALIZER;
#else
    pthread_mutex_t db_mutex = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
#endif
    int db_txn_depth = 0;
    // A BEGIN IMMEDIATE is outstanding on the connection (vs. batch depth,
    // which counts begin/end pairs — the two differ while the db is still
    // unopened inside a deferred batch).
    bool db_txn_open = false;
    // init() marks world.db wanted but doesn't open it: the db file
    // materializes on the first blob op that needs the backend, so a
    // multiplayer client (or a session that never persists a chunk)
    // never creates an empty world.db.
    bool db_wanted = false;
    // Opens <map_name>/world.db (create + migrate loose files when `create`,
    // read-only otherwise). Returns 1 when the sqlite backend went live.
    int sqlite_open( bool create );
    // Performs the lazy open — caller holds db_mutex; fatal on failure.
    int ensure_db( );
    // Read-side variant: opens only an existing world.db, never creates.
    int ensure_db_read( );
    // Finalizes the prepared statements and closes the handle. Open a new
    // db with sqlite_open afterwards if needed — used by the destructor.
    void sqlite_close( );
    int sqlite_exec( const char *sql );
    // Imports every loose <kind>_<x>_<y>_<z> file into world.db, then
    // unlinks the originals — the one-shot upgrade for file-era worlds.
    void migrate_loose_files( );
#endif

    // Save-file index (opt-in, server only): one scan at enable time
    // (readdir, or one SELECT on the sqlite backend) fills a set per kind
    // holding the packed chunk coords of every stored blob;
    // persists/unlinks keep it current. While enabled,
    // check_if_chunk_exists and the load_* functions answer "no file"
    // from the index instead of stat/fopen/SELECT. Single-threaded only —
    // the dedicated server calls these from its event loop; the client
    // never enables it, so client behaviour is unchanged.
    bool file_index_enabled = false;
    std::unordered_set<uint64_t> file_index[ MAP_FILE_KIND_COUNT ];
    // Test/debug counter: existence checks the index answered without a
    // filesystem probe.
    size_t file_index_short_circuits = 0;
    // Index maintenance — all no-ops while the index is disabled.
    void index_insert( int kind, const glm::ivec3 &pos );
    void index_remove( int kind, const glm::ivec3 &pos );
    // True only when the index is enabled AND says this kind's file can't
    // exist at `pos` (also counts the short-circuit).
    bool index_miss( int kind, const glm::ivec3 &pos );

  public:
    ~MapStorage( );
    void init( const char *world_name );
    // Points map_name at an existing directory without creating anything —
    // the offline inspector's read-only mode.
    void init_readonly( const char *map_dir );
    // Reads `<world dir>/world_type`; a first token of `flat` sets
    // g_repgame_flat_world (sandstone-floor generator, see
    // MapGen::flat_world_id). Must run before init()/any chunk generation.
    static bool detect_flat_world( const char *world_name );
    void persist_chunk( const Chunk &chunk );
    // Reads a chunk's edit runs: 1 when the file decoded (runs may be
    // empty), 0 when no file exists (or chunk IO is disabled), -1 when the
    // file exists but couldn't be decoded.
    int load_chunk_edits( const glm::ivec3 &pos, ChunkEdits &out );
    // Writes the runs in v1 format; an empty run list removes the file.
    void persist_chunk_edits( const glm::ivec3 &pos, const std::vector<ChunkEditRun> &runs );
    // Tests/selftest only: writes the pre-v1 legacy RLE format (a raw
    // CHUNK_BLOCK_SIZE BlockState array, hole sentinels included) so the
    // migration paths can be exercised. Production code never calls this.
    void persist_chunk_legacy( const glm::ivec3 &chunk_offset, const BlockState *blocks );
    // Local-world-state gate: while false, every per-chunk load/persist
    // path (chunk edits, chest/furnace/hopper/sign/timer files and the
    // mob/item/vehicle sidecars) does no disk IO — that state either lives
    // on the server (multiplayer) or is fully ephemeral (the 2009scape
    // bridge regenerates terrain from the scene cache). Set from
    // multiplayer_mode() && !scene_source_enabled() each frame
    // (World::render) and once during init before the first chunk
    // enqueues. The server never touches it.
    std::atomic<bool> chunk_io_enabled{ true };
    void set_chunk_io_enabled( const bool enabled ) {
        this->chunk_io_enabled.store( enabled, std::memory_order_relaxed );
    }
    // Writes (or, when `chests` is empty, removes) the chest contents file for
    // a chunk. Keys are world block positions.
    void persist_chests( const glm::ivec3 &chunk_offset, const ChestContentsMap &chests );
    int check_if_chunk_exists( const glm::ivec3 &chunk_offset );
    // Loads all chest contents stored for a chunk into `out` (keyed by world
    // block position). Returns 1 when a chest file existed, 0 otherwise.
    int load_chests( const glm::ivec3 &chunk_offset, ChestContentsMap &out );
    // Same for furnace contents (slots + cook/burn progress). Keys are world
    // block positions.
    void persist_furnaces( const glm::ivec3 &chunk_offset, const FurnaceContentsMap &furnaces );
    int load_furnaces( const glm::ivec3 &chunk_offset, FurnaceContentsMap &out );
    // Hopper sidecar: hopper_<x>_<y>_<z>, same envelope as the furnace file.
    void persist_hoppers( const glm::ivec3 &chunk_offset, const HopperContentsMap &hoppers );
    int load_hoppers( const glm::ivec3 &chunk_offset, HopperContentsMap &out );
    // Same for sign front text (4 printable-ASCII lines). Keys are world
    // block positions; empty-text entries are dropped, and an all-empty
    // map removes the file.
    void persist_signs( const glm::ivec3 &chunk_offset, const SignTextMap &signs );
    int load_signs( const glm::ivec3 &chunk_offset, SignTextMap &out );
    // Writes the chunk's mob records plus the tombstoned natural-roll
    // indices (`removed`). A file's existence no longer marks the chunk
    // populated — the deterministic roll always runs on load — so when
    // records and removed are both empty the file is deleted instead of
    // written.
    void persist_mobs( const glm::ivec3 &chunk_offset, const std::vector<MobFileRecord> &mobs, const std::vector<uint8_t> &removed = {} );
    // Loads mob records into `out`, and (when `removed` is given) the
    // tombstoned natural-roll indices stored after the records. Returns 1
    // when the file existed — even when it holds zero records.
    int load_mobs( const glm::ivec3 &chunk_offset, std::vector<MobFileRecord> &out, std::vector<uint8_t> *removed = nullptr );
    // Writes the chunk's dropped-item records. An empty list removes the
    // file — a missing file and "no items" are equivalent, and unlinking
    // keeps a chunk whose items were all picked up from resurrecting stale
    // records without leaving an empty file behind.
    void persist_items( const glm::ivec3 &chunk_offset, const std::vector<ItemFileRecord> &items );
    // Loads dropped-item records into `out`. Returns 1 when the file existed.
    int load_items( const glm::ivec3 &chunk_offset, std::vector<ItemFileRecord> &out );
    // Writes the chunk's vehicle records. An empty list removes the file,
    // same convention as items (keeps stale records from reviving).
    void persist_vehicles( const glm::ivec3 &chunk_offset, const std::vector<VehicleFileRecord> &vehicles );
    // Loads minecart records into `out`. Returns 1 when the file existed.
    int load_vehicles( const glm::ivec3 &chunk_offset, std::vector<VehicleFileRecord> &out );
    // Writes the chunk's timer-event records. An empty list removes the
    // file, same convention as items — restoring a chunk consumes its
    // records and clears the file so stale events can't resurrect.
    void persist_timers( const glm::ivec3 &chunk_offset, const std::vector<TimerFileRecord> &timers );
    // Loads timer-event records into `out`. Returns 1 when the file existed.
    int load_timers( const glm::ivec3 &chunk_offset, std::vector<TimerFileRecord> &out );
    int read_player_data( PlayerData &player_data );
    void write_player_data( const PlayerData &player_data );
    // Bridge (2009scape) sessions persist only the logout position + view
    // angles; every other player.dat field survives untouched.
    void update_player_position( const glm::dvec3 &pos, float angle_H, float angle_V );
    // Server-side world clock + weather (world.dat): int64 world_time, then
    // u8 kind, u8 prev, u32 transition_elapsed, u32 remaining, u32 rng, u32
    // transition_ticks. Legacy 8-byte (weatherless) and 22-byte (v29, no
    // transition_ticks) files read with defaults. A weatherless file reads
    // as CLEAR with no remaining (rolls on the first tick). Returns 1 if
    // the file existed and parsed; 0 leaves `world_time` untouched. `weather`
    // and `weather_rng` may be null to skip the weather fields.
    int read_world_data( int64_t &world_time, WeatherState *weather, uint32_t *weather_rng );
    void write_world_data( int64_t world_time, const WeatherState *weather, uint32_t weather_rng );
    // Builds the save-file index (see the file_index comment above): one
    // scan of the world dir (or the entries table) fills the per-kind sets.
    // Called once from ServerLogic::init, after init().
    void enable_file_index( );
    // Every chunk coord that stores a blob of `kind` — enumerate_kind is
    // the offline inspector's way to find chests/mobs/items/carts without
    // knowing the backend. Returns the count appended to `out`.
    int enumerate_kind( int kind, std::vector<glm::ivec3> &out );
    // Stored byte size of the kind's record at `pos` (file size or blob
    // length); -1 when absent.
    long stored_size( int kind, const glm::ivec3 &pos );
    // Test/tooling hook: stores `len` raw bytes as the kind's record at
    // `pos` through the active backend — lets tests craft foreign/corrupt
    // payloads without depending on the loose-file layout. 1 on success.
    int write_kind_blob( int kind, const glm::ivec3 &pos, const void *data, size_t len );
    // Groups persists into one sqlite transaction (BEGIN IMMEDIATE at
    // depth 0 once the db is open, COMMIT when the last ends). Nested
    // calls ref-count; both are no-ops on the file backend. The mutex is
    // held across the span so a worker's transaction can't interleave
    // statements. A batch whose db isn't open yet defers the BEGIN to the
    // first store/removal inside, so a no-op batch creates nothing.
    void batch_begin( );
    void batch_end( );
    // "files" or "world.db" — debug/log labelling only. Reports world.db
    // from init() on, even before the lazy open has run.
    const char *backend_name( ) const {
#if defined( REPGAME_MAP_SQLITE )
        return ( this->db != nullptr || this->db_wanted ) ? "world.db" : "files";
#else
        return "files";
#endif
    }
    // Rewrites every indexed chunk file that lacks the v1 magic by
    // round-tripping it through load_chunk_edits + persist_chunk_edits.
    // Returns the number rewritten; 0 while the index is off. Idempotent.
    int migrate_legacy_chunk_files( );
    // Per-kind index entry counts for the server stats line.
    void file_index_counts( size_t out[ MAP_FILE_KIND_COUNT ] ) const;
    // Test hook: fs probes the index answered since enable_file_index.
    size_t index_short_circuits( ) const {
        return this->file_index_short_circuits;
    }
    char *get_map_name( );
};