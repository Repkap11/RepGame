# Persistence & save formats

All on-disk state goes through `MapStorage`
(`include/common/utils/map_storage.hpp`,
`src/common/utils/map_storage.cpp`). The storage root is
`getRepGamePath()` (`src/common/utils/file_utils.cpp`): `$HOME/.repgame`
on Linux, `.` on Android/Windows, the WasmFS virtual filesystem root on
WASM. Below it, one directory per world (`MapStorage::init` mkdirs it),
named by the `world_name` argument.

To read these files without starting the game, use the offline inspector:
`RepGame inspect <world> <sub>` or `rep-dbg inspect` (block/slice/column/
chunk/entities/player — all through the real loaders, read-only; see
`src/common/harness/inspect.cpp` and docs/debug-tools.md).

```
<root>/<world>/
    world_type              optional; "flat" selects the flat generator
    player.dat              player position, inventories, settings
    world.dat               server-side world clock (int64) + weather tail
    world.db                sqlite: all per-chunk records (see below)
    world.db-wal            sqlite write-ahead log (live writes)
    chunk_<x>_<y>_<z>       player-edit runs per chunk (v1); legacy saves
                            were a full RLE BlockState volume  [files backend]
    chest_<x>_<y>_<z>       chest contents for a chunk           [files backend]
    furnace_<x>_<y>_<z>     furnace contents+progress for a chunk[files backend]
    sign_<x>_<y>_<z>        sign text for a chunk                [files backend]
    mobs_<x>_<y>_<z>        mob records for a chunk              [files backend]
    items_<x>_<y>_<z>       dropped-item records for a chunk     [files backend]
    carts_<x>_<y>_<z>       vehicle records for a chunk          [files backend]
    timers_<x>_<y>_<z>      in-flight redstone timer events      [files backend]
    hopper_<x>_<y>_<z>      hopper contents for a chunk          [files backend]
```

The `world_type` marker file is read once by
`MapStorage::detect_flat_world` before any generation; `flat` worlds get
a sandstone floor and skip normal terrain (see `docs/mapgen.md`,
`docs/models.md` — `tools/model_to_world.py` writes it).

## Storage backends: `world.db` vs loose files

Every per-chunk record kind (`chunk`/`chest`/`furnace`/`sign`/`mobs`/
`items`/`carts`/`timers`/`hopper`) is a **blob** — the byte payload described by the format
sections below. `MapStorage` has two backends for storing blobs:

- **`world.db` (sqlite)** — built where `REPGAME_MAP_SQLITE` links the
  vendored amalgamation (`sqlite_build/`, fetched by `make install` /
  `make server-install`): the dedicated server and every native client
  (linux/arm/steamframe/windows). One row per record:
  `entries(kind, x, y, z, data)` — `data` is the *exact* byte stream a
  loose file held, so every codec (v1 magic, `record_size` prefix,
  legacy decode, `needs_rewrite`) is byte-identical across backends.
  WAL journal + `synchronous=NORMAL` is app-crash durable; persisting a
  chunk and its sidecars commits in one transaction (`batch_begin`/
  `batch_end`), and `enable_file_index` fills the save-file index with
  one `SELECT` instead of a `readdir`. This is the only *write* backend
  — an unopenable `world.db` is fatal (`repgame_fatal`).

  `init` only marks the db wanted; `world.db` opens **lazily** on the
  first op that needs the backend (`ensure_db`): a store, a remove, or
  the server's `enable_file_index` at startup. Reads open an existing
  db but never create one (`ensure_db_read`), and a `batch_begin` with
  the db still unopened defers its `BEGIN` to the first store inside —
  so a multiplayer client or `REPGAME_2009SCAPE` bridge launch
  (`chunk_io_enabled` off; never touches chunk storage) or a session
  that persists nothing leaves no `world.db` behind. `player.dat` is
  independent of that backend (and bridge launches skip it entirely).
- **Loose files** — the legacy format: one `<kind>_<x>_<y>_<z>` file
  per record under the world dir. Nothing writes this format anymore;
  it survives only as a read source — the one-shot import into
  `world.db` at the first open, and `init_readonly` inspection of
  pre-migration dirs (e.g. `rep-dbg inspect` on an old world or backup).

**Migration is automatic**: when the db first opens (see the lazy-open
rule above — at startup for the server, at the first store for a
single-player client), `sqlite_open` imports every loose `<kind>_*`
file it finds into `world.db` (one transaction), then unlinks the
originals — a file-era world upgrades on first open. Until then, reads
of a pre-migration dir still answer through the loose files, so the
lazy open never hides legacy data. `player.dat`, `world.dat` and
`world_type` stay loose files on all platforms.

**WASM and Android persist no per-chunk world state at all** — they
always run connected, so `load_*`/`persist_*`/`check_if_chunk_exists`
for the chunk kinds early-out (`world_storage_off`). `player.dat` (and
`world_type` for flat worlds) still work on every platform.

## Chunk files (`chunk_x_y_z`)

One file per chunk, written only when `chunk.dirty` — and holding only
the cells runtime edits touched, as sorted non-overlapping runs over
generated terrain (v1):

```
u32 magic                    // 0x4B434752 ('RGCK')
u32 version                  // 1
u32 record_size              // sizeof(BlockState) at write time
u32 run_count
run: { u32 start, u32 count, BlockState state }   // record_size bytes each
```

Every cell not inside a run is generated terrain and is regenerated
rather than read back: `Chunk::load_terrain` always fills the chunk
first, then overlays the saved runs and marks the touched cells in
`chunk.edited` (a bitset in the same `CHUNK_BLOCK_SIZE`, halo-inclusive
index space). Generation normally means MapGen + StructureGen; with
`REPGAME_2009SCAPE` the base layer is the streamed 2009scape scene
instead (see `docs/CONTROL.md`) — and bridge launches run with
`chunk_io_enabled` off, so no records are read or written at all:
every edit is ephemeral and heals on the next load. A
missing file means "no edits", not "no chunk" —
`check_if_chunk_exists`/`load_chunk_edits` return 0 and the chunk is
pure generation.

`record_size` is the forward/backward-compat mechanism: readers copy
only the shared prefix into a `BlockState`, and a file whose record
size differs from this build's sets `ChunkEdits::needs_rewrite` so it is
rewritten in v1 on the next persist. Persisting an empty run set
removes the file.

Writes are atomic: every `world.db` blob lands inside a WAL commit.
(The old loose-file backend did the same with a sibling `*.tmp` +
rename.) A record that exists but fails to decode is never rewritten
from a partial or empty read — `load_chunk_edits` fails closed,
`ServerLogic` refuses to merge such a chunk into its edit cache (the
new edit is dropped for that chunk, the stored data survives), and
`migrate_legacy_chunk_files` skips it.

Writes happen off the render thread inside
`TerrainLoadingThread::process_value` — a departing slot persists
through the work queue before its memory is released — plus
`Chunk::persist` on shutdown, and `ServerLogic::persistChunk` on the
server (its edit cache is the same `{start,count,state}` run shape).

### Legacy format

Files written before v1 have no magic: a `u32 record_size`
(`sizeof(STORAGE_TYPE)`, 8–14 bytes historically — it can't collide
with the magic) followed by RLE runs `{ BlockState; u32 count }` tiling
the whole volume. `load_chunk_edits` decodes them into runs directly:
cells holding `LAST_BLOCK_ID` or `LEGACY_EMPTY_BLOCK_ID` (the server
diff format's hole sentinels) are skipped as natural. A file with no
holes is an old *client snapshot* (`legacy_snapshot`): stored cells are
compared against regenerated terrain at apply time, so only true
differences become edits — a snapshot identical to natural produces no
edits and is unlinked on persist. Every legacy file sets
`needs_rewrite`, so migration is lazy: chunks rewrite in v1 (or are
deleted) the next time they persist.

Fluid flow levels ride the same rotation bits (`docs/fluids.md`) — no
format change; pre-levels fluid cells (rotation 0) load as sources.

## Container sidecars

Container contents persist per chunk through `load_chests`/`persist_chests`
and `load_furnaces`/`persist_furnaces` — the same files on both sides.
Server-side they're driven generically: `ServerContainers` calls the
`load`/`persist` hooks on each `NetContainerKindDef` row
(`docs/multiplayer.md` "Containers"), converting to/from the generic
`ContainerContents` blob at the boundary. The formats below are unchanged.

## Chest files (`chest_x_y_z`)

```
u32 record_size              // sizeof(ChestFileRecord)
u32 num_chests
record: { i32 x, y, z        // world block position
          InventorySlot slots[CHEST_SLOTS] }
```

Same record-size prefix trick; readers copy the `slots` prefix only.
`persist_chests` *removes* the file when the map is empty — a missing
file and "no chests" are equivalent, so deleted chests can't resurrect.

A double chest is two of these records: each latch half is a chest-
family block keeping its own 27-slot entry under its own position, so
merging (`CHEST`→`DOUBLE_CHEST_*_LATCH`) preserves both halves' contents
and splitting loots/persists each half independently — no format change.

Generated-structure chests (nether fortresses) are an exception: their
contents are rolled deterministically from the chest's world position by
`StructureGen::place_fortress_loot` right after the chest sidecar load —
an untouched fortress writes no `chest_*` file at all, and the same chest
re-derives on every load. The roll only fills slots that still hold a
generated chest block and have no sidecar entry, so player edits (and
container-authority contents) always win; once any edit dirties the
chunk its touched chest persists like any other.

Multiplayer: the server has no terrain view, so a freshly rolled
fortress chest exists only on the loading client until that client
holds the chunk's container lease — applying the LEASE keeps the local
entry (absent from the snapshot) and uploads it as a `CONTAINER_STATE`
with the `SEED` flag. The server accepts a SEED only when it has no
store entry or sidecar record for the position, so the first seed wins
and later rolls never overwrite player edits (see `docs/multiplayer.md`).

## Furnace files (`furnace_x_y_z`)

Same envelope as the chest file:

```
u32 record_size              // sizeof(FurnaceFileRecord)
u32 num_furnaces
record: { i32 x, y, z        // world block position
          InventorySlot slots[FURNACE_INVENTORY_SLOTS]  // input/fuel/output
          i32 cook_progress
          i32 burn_ticks }
```

Readers copy the slots prefix and the progress tail independently, so
records from either side of the progress-fields addition still parse.
`persist_furnaces` removes the file when empty, like chests. Both
`FURNACE` and `LIT_FURNACE` blocks share one entry (keyed by position);
the lit state itself lives in the chunk's block data, while
`burn_ticks > 0` is what makes a loaded furnace resume burning.

## Hopper files (`hopper_x_y_z`)

Same envelope as the chest file (`load_hoppers`/`persist_hoppers`,
`MAP_FILE_HOPPER` appended last in the `MAP_FILE_*` enum — kind ids are
never renumbered):

```
u32 record_size              // sizeof(HopperFileRecord)
u32 num_hoppers
record: { i32 x, y, z        // world block position
          InventorySlot slots[HOPPER_SLOTS] }  // 5 slots
```

`cooldown_gt`/`pending_in` are client-local sim state and are never
saved. `persist_hoppers` removes the file when every stored hopper is
empty, like chests/furnaces.

## Sign files (`sign_x_y_z`)

Same envelope as the chest file (`load_signs`/`persist_signs`):

```
u32 record_size              // sizeof(SignFileRecord)
u32 num_signs
record: { i32 x, y, z        // world block position
          u8 line_len[SIGN_LINES]            // 4
          char text[SIGN_LINES][SIGN_LINE_MAX] }
```

Each record holds one sign's front text — four lines of at most
`SIGN_LINE_MAX` (15) printable-ASCII characters each (`SignText`,
`include/common/sign.hpp`). The shared-prefix read convention applies:
readers copy the `x/y/z` prefix, then whatever of the `line_len`/`text`
tail fits the saved record size, and `sign_sanitize` re-validates every
line on load. `persist_signs` *removes* the file when no non-empty text
remains in the chunk, so erased signs can't resurrect. In-world storage
is `ChunkContainers.signs` keyed by in-chunk block index; the map is
converted to/from world positions at the file boundary. Server-side the
same files are driven by `ServerSigns` (`docs/multiplayer.md` "Signs").

## Mob / item / vehicle sidecars (`mobs_*`, `items_*`, `carts_*`)

```
u32 record_size              // sizeof(MobFileRecord|ItemFileRecord|VehicleFileRecord)
u32 count
packed records...
// mobs only, after the records:
u32 removed_count
u8 removed[removed_count]    // tombstoned natural-roll indices
```

`VehicleFileRecord` (`map_storage.hpp`) is a packed
`{ double x, y, z; float vx, vy, vz, yaw; uint32_t type; }` per vehicle —
position, velocity, facing and the `VehicleType` (`VEHICLE_MINECART`,
the `VEHICLE_*_BOAT` family — the enum is append-only; protocol/table
in `docs/entities.md`); records with non-finite positions or an
out-of-range `type` are dropped on read. The trailing `type` field was
appended for vehicles — files written with the old 40-byte record
zero-fill it on prefix-copy load and read back as `VEHICLE_MINECART`.
The on-disk `carts_x_y_z` filename is kept for compatibility (no
migration). In multiplayer the client-side vehicle IO is off and the
server owns `carts_*` persistence: `ServerEntities` loads and writes
these files on chunk cover/uncover exactly like the item sidecars (a
chunk that empties still rewrites, clearing the stale file) — see
`docs/entities.md`.

`MobFileRecord`/`ItemFileRecord` are `__attribute__((packed))` structs
with the shared-prefix read convention (a larger saved record still
loads). `MobFileRecord` ends in `u64 net_id` — the deterministic
`net_natural_mob_id` for natural-spawn products, 0 for ordinary mobs —
and `flags` carries the provenance bits (`NATURAL`/`TOUCHED`) plus the
sheared-sheep state (`SHEARED` — wool stays off until the mob grazes it
back; live anim bits like HURT/DYING/LOVE are masked out). The
appended `i32 grow_ticks` carries breeding state: negative is a baby's
remaining growth ticks (adult at 0), positive is an adult's re-breed
cooldown; pre-`grow_ticks` records zero-fill it (plain adults). The
`removed` section tombstones natural-roll indices that must not
respawn because that mob was touched (it lives on as a record, or died
after being touched). A pre-`net_id` record size and a missing `removed`
section both load fine (old files: `net_id == 0`, empty tombstones).
Invalid records are dropped on read: `type >= MOB_TYPE_COUNT`
for mobs, `!item_id_valid || count <= 0` for items.

File *existence* means nothing for mobs anymore — the deterministic
natural roll always runs on load (pristine naturals are recreated, never
saved; see `docs/mobs.md`). `persist_mobs` therefore *removes* the file
when records and `removed` are both empty, and stale "populated marker"
files from older saves are unlinked the next time that chunk is
persisted. `persist_items`/`persist_vehicles` also remove on an empty
list — a missing file and "no items/vehicles" are equivalent, so
unlinking clears stale records without leaving empty files behind.
Loaders: `MobManager`/`ItemManager`
per-chunk ownership (`docs/mobs.md`, `docs/items-crafting.md`); the
server keeps the same files via `ServerEntities::persist_chunk_entities`.

## Timer-event sidecars (`timers_*`)

```
u32 record_size              // sizeof(TimerFileRecord)
u32 count
packed records...
```

`TimerFileRecord` (`map_storage.hpp`) is a packed
`{ i32 x, y, z; i32 remaining_gt; u8 type; u8 door_mode, state_update,
drops, debris, pad[3]; BlockState state }` — one in-flight redstone-clock
event whose timing is not rederivable from cell state: a repeater pulse
mid-delay (`TIMER_EVENT_REPEATER`), a door power sync
(`TIMER_EVENT_DOOR`), a plate recheck chain
(`TIMER_EVENT_PRESSURE_PLATE`), an observer pulse mid-flight
(`TIMER_EVENT_OBSERVER`) or a delayed mechanism write
(`TIMER_EVENT_BLOCK_WRITE` — torch inversion, repeater on/off, button
releases; only these carry the `state`/drops/debris payload). The type
tags are append-only. `remaining_gt` is redstone game ticks left at
capture time — the redstone clock is a pure function of `tick_number`
and neither persists, so the delay remainder is all a restore needs.

Unlike the entity sidecars, these files are not written by the chunk's
own persist pass: a scan at the top of every block-update drain copies
events whose target chunk has left into the record and removes them
from the queue (exact transfer — the event never fires), writing the
file synchronously, and the shutdown path captures everything still in
flight. `load_terrain` reads the file into the chunk staging and the
load-time revival scan re-schedules each record at now +
`remaining_gt`, deleting the file. The semantics and edge cases are in
`docs/redstone.md` ("Unload/load persistence").

In multiplayer the roles invert: clients persist nothing locally, but
the *server* owns the `timers_*` kind in its `world.db` — a departing
owner's `TIMER_HANDOFF` records merge into the chunk's store in
`ServerEntities` and are persisted by `persist_chunk_entities` /
reloaded by `load_chunk_entities` like the entity sidecars (forwarded
to a live owner or attached to the next OWNER grant before that — see
docs/multiplayer.md "Pending-timer handoff").

## `player.dat`

`PlayerData` (`include/common/player_data.hpp`,
`src/common/utils/player_data.cpp`) is written once at exit and read
once at start (`RepGame::init`/`cleanup` in
`src/common/game/game_init.cpp`). The current format is versioned text:

```
format 1
pos <x> <y> <z>
angles <angle_H> <angle_V>
flying <0|1>
no_clip <0|1>
draw_quality <int>
shadow_quality <int>
spawn_overlay <0|1>
game_mode <int>
peaceful <0|1>
world_time <int64>
weather_kind <int>
weather_prev <int>
weather_transition <int64>
weather_remaining <int64>
weather_transition_ticks <int64>
render_distance <int>
min_ambient <float>
night_ambient <float>
cave_ratio <float>
music_volume <float>
sfx_volume <float>
health <float>
name <str>
spawn <x> <y> <z>
show_imgui <0|1>
mcp_enabled <0|1>
camera_mode <0|1|2>
hotbar_selected <int>
hotbar <slot> <item_id> <quantity>
survival <slot> <item_id> <quantity>
armor <slot> <item_id> <quantity>
```

Rules: `#` comments and blank lines skipped, unknown keys ignored,
missing keys keep `PlayerData` defaults, malformed lines ignored; a file
is this format iff its first non-comment line is `format <n>`, and must
then contain `pos`. **New fields go in as new keys — never rename or
reuse an existing key.**

`health` is the vitals health in half-hearts (`docs/player.md`): absent
or negative in old saves means full; a saved 0 means the player quit on
the death screen and loads as a fresh spawn (health restored to max,
`spawn_pending` re-pins the spawn column). The transient fields —
breath, hurt cooldown, dead, fall distance — are not saved.

`music_volume` / `sfx_volume` are the pause-menu Audio page's gains 0..1
(`input.music_volume_pct` / `sfx_volume_pct` are the source of truth — a
`REPGAME_AUDIO=0` or capture run still round-trips them); absent or
negative means the defaults (0.5 / 1.0); an explicitly set
`REPGAME_MUSIC_VOLUME` / `REPGAME_SFX_VOLUME` overrides the save.

`show_imgui` is the ImGui debug overlay's 'g' toggle; absent (old saves,
fresh worlds) means hidden (`SHOW_IMGUI`). `REPGAME_IMGUI` overrides it.

`mcp_enabled` is the `/mcp on|off` toggle (docs/mcp.md); absent means off.
`REPGAME_MCP=1` forces it on at startup.

`camera_mode` is the third-person camera cycle (`CameraMode`: 0 first,
1 back, 2 front — docs/player.md); absent or out of range means first
person. VR and capture mode still override it at render time
(`effective_camera_mode`).

`name` is the requested multiplayer display name (`docs/chat.md`):
written only when non-empty, absent means init defaults to `Player`.
The saved value is the name the player asked for — the server's
deduped form is never persisted.

`weather_*` is the singleplayer weather state (`docs/weather.md`):
`weather_kind`/`weather_prev` are `WeatherKind` ids, the rest are tick
counts (`weather_transition_ticks` is the in-flight fade length). Absent in old saves (`-1` defaults) means CLEAR with no
transition — the first tick rolls a fresh duration. Out-of-range kinds
are ignored on read.

`spawn` is the bed respawn point set by `repgame_try_sleep`
(`docs/player.md`): the line is written only while a point is set, so old
saves and un-set players respawn at the world-spawn column.

`player_data_parse` falls through to five frozen legacy binary layouts
(`PlayerDataLegacy` → `PlayerDataBinary` in player_data.cpp) when no
`format` line is present. Those structs are frozen — never edit them;
`long` stays `long` because it was 4 bytes in WASM/Windows saves and 8
in Linux saves. A fresh spawn (`spawn_pending`) happens only when no
layout parses.

## `world.dat`

An `int64` world clock in ticks followed by the weather tail —
`u8 kind, u8 prev, u32 transition_elapsed, u32 remaining, u32 rng,
u32 transition_ticks` (26 bytes; `docs/weather.md`). Written by
`ServerLogic` (periodic flush + shutdown) and read on `init`; clients
don't write it (their clock lives in `player.dat`'s `world_time`).
Legacy files still read: the 8-byte bare `int64` comes back as CLEAR
defaults that roll on the first tick, and the v29 22-byte layout (no
`transition_ticks`) takes the kind's profile fade length; any other
size is rejected. See `docs/multiplayer.md`.

## Migration rules

Block id `1249` (`LEGACY_EMPTY_BLOCK_ID`) was the empty-slot sentinel in
pre-2047 saves and is permanently reserved — never reuse it. On load:

- In **chunks**, `1249` is a hole cell (natural terrain) alongside
  `LAST_BLOCK_ID` in legacy files, and any non-sentinel id
  `>= LAST_BLOCK_ID` sanitizes to `AIR` with a log line.
- In **inventory/chest slots**, `save_slot_id_is_empty` (id `1249` or
  anything failing `item_id_valid`) clears the slot to
  `{ LAST_BLOCK_ID, 0 }`.
- `display_id == 1249` falls back to `id`; layouts without `display_id`
  (record size ≤ 16) get `display_id = id`.

## When persistence is bypassed

- **Multiplayer**: while the session is (or was) connected —
  `multiplayer_mode()` is hostname + `connect_pending`/`ever_connected` —
  local `mobs_*`/`items_*`/`carts_*` persistence is off: entities belong to the
  server (`docs/entities.md`, `docs/multiplayer.md`). A hostname whose
  connect fails outright leaves a purely local session that persists
  entities normally; a session that connected and then dropped stays in
  multiplayer mode so server entities can't mix into local files.
  The same `multiplayer_mode()` drives `MapStorage::chunk_io_enabled`
  (set in `game_init.cpp` before the first chunk enqueues, refreshed in
  `World::render`): while off, every per-chunk load/persist path does no
  local IO — chunk edits, containers, signs, timers and the entity
  sidecars all live on the server, so no `chunk_*`/`chest_*`/
  `furnace_*`/`hopper_*`/`sign_*`/`timers_*`/`mobs_*`/`items_*`/
  `carts_*` records are read or written. Chunks already loaded when a connect fails
  outright are *not* reloaded — their saved edits only appear after
  they leave and re-enter the render window.
- **2009scape bridge** (`REPGAME_2009SCAPE`) — the same
  `chunk_io_enabled` gate held off from init: the streamed scene is the
  whole world, so every per-chunk kind is session-only and nothing
  accumulates in the save between launches (docs/CONTROL.md).
  With the live mirror (`REPGAME_2009SCAPE_LIVE`) `player.dat` carries
  only the logout position + view angles between launches —
  `MapStorage::update_player_position` rewrites just those fields, so
  an existing file's other contents survive; terrain-only launches
  persist it fully.
- **WASM + Android** touch no per-chunk storage at all —
  `world_storage_off` early-outs every chunk-kind load/persist (they
  always run connected); `player.dat` still persists.
- **Block world** (`REPGAME_BLOCK_WORLD`) touches no files at all —
  `MapStorage` methods early-out and no map dir is created.
- **Flat worlds** keep chunk saves (the sandstone floor is regenerable,
  edits persist) but the generator path is fixed.
- **Capture/fly/walktest** (`RunPolicy`) and some mob-test modes skip
  `player.dat` writes so scripted teleports don't clobber the save.
- Queued `BlockUpdateEvent`s are never persisted (`docs/redstone.md`) —
  only the resulting cells.
