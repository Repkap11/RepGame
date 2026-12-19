# Multiplayer & wire protocol

Multiplayer is a client/server session over one TCP stream (WebSocket on
WASM). The client runs the full game locally — terrain, redstone,
physics — and the server arbitrates the shared state: block edits, chest
contents, entity ownership, and the world clock. Entity synchronization
(mobs, item drops, block bodies) has its own protocol layer documented
in `docs/entities.md`; this doc covers the transport, the session
handshake, and the non-entity message types.

## Framing

Every frame on the wire (`include/common/net/packet.hpp`,
`src/common/net/framed_socket.cpp`):

```
[ u32 magic = NET_MAGIC 'RGPT' ]
[ u32 crc32 of everything after this field ]
[ u32 payload_len ]
[ payload: protocol_version(1) | msg_type(1) | player_id(4) | body ]
```

All multi-byte fields are little-endian, written/read explicitly via
`PacketWriter`/`PacketReader` so the format is host-endianness
independent. Payloads are bounded by `NET_MAX_PAYLOAD_LEN` (1 MiB —
sized for a worst-case chunk diff) and request box dimensions by
`NET_MAX_BOX_DIM`. `FramedSocket` owns the partial-frame buffers for
both directions; receivers validate magic/length/CRC before dispatch.
`NET_PROTOCOL_VERSION` is checked on every frame's payload header — a
mismatch disconnects (`Multiplayer::mismatched_server_version`, surfaced
by the ImGui overlay). Bump it whenever a message layout changes *or*
the generated base world changes; the server never sends terrain
(clients generate the base locally and apply the server's diffs over
it), so a peer on another base would layer the same diffs onto
different terrain. The `NetMsgType` values are stable on the wire and
must never be renumbered. (v≤23 carried a 0x80 bit folding in the old
`REPGAME_MAP_GEN_LEGACY` build flag — retired in v24 when both
generators became per-band.) `tools/mp_probe.py` parses the legacy
value; `--version` overrides it.
Protocol 6 added `removed_natural` (tombstoned natural-roll indices) to
`CHUNK_ROLE`; protocol 7 added the `FURNACE_*` messages (since folded
into `CONTAINER_*`); protocol 8 added `item` to
`NetEntityActionPayload` plus `NET_ACTION_FEED` — see `docs/entities.md`;
protocol 9 retired the `CHEST_*`/`FURNACE_*` wire families for the unified
`CONTAINER_*` family (see "Containers"); protocol 10 added
`NetEntityKind::ARROW` (bow projectiles — see `docs/entities.md`);
protocol 11 added `health` to `NetPlayerPayload` (player vitals —
`docs/player.md`; peers that can't parse it read health as -1 =
unknown). `held_item` later joined the same payload as another optional
trailing field — old peers that omit it decode as `LAST_BLOCK_ID` =
holding nothing. Protocol 12 reworked `ENTITY_STATE` into a mask-coded
delta stream (`docs/entities.md`): pos deltas vs the receiver's
last-known pos, quantized vel/yaw, gated aux fields, dead-reckoned
send-throttling, and a 12-tick batch cadence. Protocol 13 added
`SIGN_TEXT` (sign front text — see "Signs"); protocol 14 added
`HEARTBEAT` (app-level liveness — see "Liveness"); protocol 15 added
`CHAT` + `PLAYER_NAME` (see "Chat"); protocol 16 added
`NetEntityKind::CART` (minecarts — see `docs/entities.md`) plus the
mount/dismount `ENTITY_ACTION` values and the `riding_cart`
`NetPlayerPayload` field for riding sync; protocol 17 renamed the kind
to `NetEntityKind::VEHICLE` (wire value 4 unchanged), gave
`NetEntityRecord::type` meaning for vehicles (it carries `VehicleType`,
invalid types are dropped), and renamed the payload field to
`riding_vehicle` (layout unchanged). Protocol 18 changed no wire layout:
it fences off the dimension-aware terrain contract — old clients would
generate bedrock where new clients generate the nether band
(`docs/dimensions.md`); protocol 19 dropped the nether floor
heightfield's mid-frequency octave; protocol 20 added `CHUNK_DIFF_DONE`
— one empty frame closing each `CHUNK_DIFF_REQUEST` box (see "Chunk
diffs"). Protocol 27 added the optional trailing
`uint32_t armor[4]` to `NetPlayerPayload` — one `ItemID` per `ArmorSlot`
(`docs/player.md` "Health & food"); old peers that omit it decode as
empty slots (see "Session handshake"). Protocol 28 replaced the
server-authoritative container model with the owner-lease protocol —
`CONTAINER_CLAIM`/`LEASE`/`RELEASE`/`STATE`/`OP`/`OP_RESULT`, retired
client→server `CONTAINER_SET_SLOT`, and removed all server-side
container ticking (see "Containers"): old peers' SET_SLOT writes are
rejected while new holders claim leases a v27 client never sends.
Protocol 29 added server-authoritative weather: the `WEATHER` message
(both directions — server→client authoritative `NetWeatherPayload` snaps
of `kind`/`prev`/`transition_elapsed`/`remaining`/`transition_ticks`,
client→server set requests that use `kind`+`remaining`+the requested
fade length). Protocol 30 added `transition_ticks` to the payload so
command-driven sets can fade faster than the profile default (the
server clamps it to the profile's `transition_ticks`). Protocol 31 added
`WEATHER_CLOUDY` (kind 2) and protocol 32 `WEATHER_RAIN`/
`WEATHER_THUNDERSTORM` (kinds 3–4): an older peer rejects the unknown kind
in the WEATHER deserialize (silently dropping the request), so every new
kind bumps the version to gate mixed-version sessions. The server ticks
`WeatherState` lazily off the world clock while clients are connected
(`ServerLogic::advanceWeatherTicks`), persists it in `world.dat`, snaps
it to connecting clients right after `WORLD_TIME`, broadcasts every
rollover, and piggybacks a snap on each periodic world-time broadcast;
clients count down locally between snaps (`weather_count_down`). See
`docs/weather.md`.

## Transports

`Multiplayer` (`include/common/multiplayer.hpp`) splits into a shared
dispatch/sender core (`src/common/multiplayer_common.cpp`) and
per-platform transport files:

- **Linux/POSIX + Windows** (`src/linux/multiplayer.cpp`): shared by the
  Linux/ARM/SteamFrame builds and the mingw Windows client through
  `include/common/net/socket_compat.hpp` (winsock2 on Windows). `init` spawns
  `connect_async` — DNS + nonblocking `connect` + `poll` on a background
  thread with `MULTIPLAYER_CONNECT_TIMEOUT_MS`, so an unreachable host
  can't stall startup. `process_events` (called each tick) drains
  inbound frames through `handle_frame`; senders write to
  `framed_socket`'s outbound queue and `flush_outbound` pushes it to the
  socket. Any send/recv error calls `disconnect`.
- **WASM** (`src/wasm/multiplayer.cpp`): the same core over a browser
  WebSocket (`ws_handle`), with Emscripten callbacks wired through
  `WasmMultiplayerHooks`.

`Multiplayer::active` flips true only after the connect completes;
`connect_pending` distinguishes "connecting" from "disconnected" for the
overlay, and `ever_connected` latches on the first success.
`multiplayer_mode()` — hostname + (`connect_pending` or
`ever_connected`) — disables local entity-file persistence while the
session participates in server entity state; a connect that fails
outright leaves the session purely local (see `docs/persistence.md`).
It also drives `MapStorage::chunk_io_enabled`: while in multiplayer a
client keeps no local `chunk_*`/`chest_*`/`furnace_*` files at all —
terrain is generated locally and edits live only in the server's diff
files (below), so local saves never mix with server state.

## Session handshake

There is no client hello. On accept the server
(`src/server/server_logic.cpp`, `src/server/server_entities.cpp`) sends
the new client:

- `WELCOME` — the client's `session_id`, the high 32 bits of every
  `NetEntityId` it will mint (`docs/entities.md`).
- `WORLD_TIME` — the server's clock value (`ServerLogic::worldTimeNow`;
  the clock only runs while at least one client is connected).
- `WEATHER` — the server's weather state (`docs/weather.md`), ticked on
  the same lazily-running clock.
- `CLIENT_INIT` — one per already-connected player, carrying that
  player's last `NetPlayerPayload` so the new client's avatar list
  starts populated.
- `PLAYER_CONNECTED` — broadcast to the *other* clients.

The client's side after that is driven by data it already produces:

- `PLAYER_LOCATION` — `update_players_position` is called each render
  pass (`src/common/game/game_render.cpp`) but only sends when
  position/rotation/eye_height/flags/health/held_item changed. On
  receipt, other clients update the avatar
  (`world.multiplayer_avatars`, `src/common/multiplayer_avatars.cpp`).
  The `flags` byte carries `NET_PLAYER_FLAG_TARGETABLE` (not peaceful &&
  !no_clip && !dead) for mob targeting, `NET_PLAYER_FLAG_NO_CLIP` so a
  no-clipping avatar is excluded from soft entity crowding (zero health
  excludes it too), `NET_PLAYER_FLAG_FLYING` (sender flying off the
  ground — the avatar's walk gait freezes, docs/mobs.md), and
  `NET_PLAYER_FLAG_SWINGING` — the sender's
  `held_swing` input latch (any world-aimed left/right button hold:
  mining, mob hits, placement, air swings). The receiver latches it onto
  the avatar's `Mob::swing` (`set_remote_swinging`) and `tick_remote`
  runs the same `HeldSwing` chop, posed on the held arm in
  `bone_worlds` — the flag stays high for the whole hold, so remote
  clients see a continuous swing loop rather than per-swing packets.
  `health` is client-authoritative: a drop between
  updates flashes that player's avatar red
  (`MobManager::flash_remote_hurt`, the same `hurt_ticks` timer as local
  mobs) and plays a distance-faded hurt sound. `held_item` is the
  sender's selected hotbar item (`hotbar.getSelectedItem()`): the avatar
  is drawn holding it in the right hand — flat items and non-isometric
  block icons as an extruded sprite, isometric block icons as their
  `block_icon_box_count` shape boxes (see `docs/mobs.md`). A trailing
  `uint32_t armor[4]` (protocol 27) carries the sender's equipped armor
  as one `ItemID` per `ArmorSlot` —
  `MultiplayerAvatars::update_position` hands it to
  `MobManager::set_remote_armor`, and `update_render` rebuilds the
  avatar's armor part instances on change (see `docs/mobs.md` "Equipped
  armor"). The server
  also stores the last health, held item and armor in
  `PacketType_DataPlayer` so `CLIENT_INIT` replays them to late joiners
  (it now replays `riding_vehicle` too — the field was stored but never
  sent until protocol 27). A final optional
  `uint64_t riding_vehicle` (protocol 16 added it as `riding_cart`,
  17 renamed it) carries the net id of the vehicle the sender rides —
  receivers seat that avatar in the vehicle (`docs/entities.md`,
  "Vehicles"); absent on old peers = 0 (standing).
  Positions feed dimension filtering too: a packet that lands in a
  different dimension band despawn the avatar mob (respawned on
  re-entry) while the streamed position stays on file for
  `/tp <player>` — see `docs/dimensions.md`.
- `VIEW` — sent by `NetEntities::send_view` once welcomed: the view
  center chunk plus radius (clamped to `NET_ENTITY_RADIUS_XZ`/`_Y`).
  The server answers with `CHUNK_ROLE` grants — see `docs/entities.md`.
- `PLAYER_DISCONNECTED` — server broadcast when a client leaves; the
  remaining clients drop the avatar.

## Block updates

`Multiplayer::set_block` sends `BLOCK_UPDATE` for every local write
(called from `World::set_loaded_block` paths, e.g.
`PlayerBlockPlacedEvent`). The server records the edit
(`ServerLogic::record_block` — including mirroring boundary cells into
the neighbouring chunk's diff set) and relays the message to every other
client. Receivers apply it via `world.set_loaded_block` — a plain cell
write, *not* a redstone event, so remote edits don't re-run neighbour
checks locally (`docs/redstone.md`). The payload ends with an optional
`NET_BU_FLAG_*` byte (absent on old peers = 0): senders set
`NET_BU_FLAG_NO_DEBRIS` on in-place conversions and moves — grazes,
tills, tramples, grass spread/death, crop growth, lit swaps, piston
moves, falling-block releases, scripted writes — and receivers suppress
the break-debris replay on it (`multiplayer_common.cpp`). Unflagged
writes keep the legacy debris-on-id-change behaviour.

## Chunk diffs

The server never sends terrain — clients generate it themselves. What
travels is the per-chunk edit set:

- `CHUNK_DIFF_REQUEST` asks for a box of chunks
  (`request_chunks_box`). `ChunkLoader::render_chunks` fires one box for
  the whole visible window on connect
  (`initial_chunk_request_pending`, retried until it sends) and one box
  covering all newly-entered positions after every window shift —
  including the current targets of slots still `CHUNK_LOADING`, since a
  worker retargets an in-flight load at pick-up and can land it on a
  position that entered the window while the slot was busy.
  `slot_diff_req` records the last requested target per slot and
  `slot_diff_seq` the request's sequence (`diff_boxes_sent` right after
  the send); `finalize_loaded_chunk` re-requests any landed position
  still uncovered, so a chunk can never go live as pure generated
  terrain while neighbours' halo mirrors hold the real border edits.
- `CHUNK_DIFF_RESULT` is one frame per chunk: a list of
  `(blocks_index, BlockState)` pairs covering the chunk's *internal*
  (halo-inclusive) index space. `apply_diff_block` writes each cell and
  mirrors boundary cells into loaded neighbours so seams remesh
  together. A halo diff cell is only a *copy* of a neighbour's interior
  border cell: when that owner chunk is already live, `apply_diff_block`
  substitutes the owner's current interior value for the payload's —
  the owner carries its own diff plus every live update since, so its
  value is never older than this diff's snapshot (without this, a
  late-arriving diff could rewind a resumed sim's border write —
  e.g. a flying machine's slime — to AIR on this client only).
  The remesh itself runs asynchronously on the terrain
  workers with all-or-nothing per-component publish — see "Async
  server-diff remesh" in docs/chunks.md (`REPGAME_ASYNC_REMESH=0`
  restores the synchronous path).
- `CHUNK_DIFF_DONE` (protocol 20) is one empty frame the server queues
  after all per-chunk responses to a request box — and the only frame
  an all-clean box produces, since edited chunks are the only ones that
  emit `CHUNK_DIFF_RESULT`. It's also sent for a rejected oversized
  request so the client's bookkeeping stays paired. `Multiplayer`
  counts sent boxes (`diff_boxes_sent`, incremented only when a request
  actually went out) and received DONEs (`diff_boxes_done`, incremented
  in `handle_frame` on the same dispatch point that applies diffs);
  because boxes are served synchronously and in order over TCP,
  `done >= N` means every one of the first N boxes' diffs is applied —
  portal travel's destination-search gate waits on that (see
  `docs/dimensions.md` "Portals"), and so does the chunk settle gate:

**Diff-gated reveal.** While the gate is on (`REPGAME_CHUNK_DIFF_GATE`,
default) a generated chunk does not finalize on an unanswered request:
`finalize_loaded_chunk` flips the slot to `CHUNK_SETTLE_WAIT` and returns
early, so players never see generated-but-undiffed terrain — no edit
pop-in, no seams — and every block reader (portal search, collision,
probes) keeps seeing `LAST_BLOCK_ID`. A slot is *settled* when
`slot_diff_req` names its position and `slot_diff_seq` is behind the
`diff_boxes_done` watermark (`ChunkLoader::chunk_settled`); offline or
with the gate off everything is settled by definition. Each frame
`ChunkLoader::settle_scan` re-runs the whole finalize for entries that
settled — bounded by `CHUNK_FINALIZE_BUDGET_US`, so a burst of DONEs
streams in over a few frames — and the staged `pending_diffs` drain
inside it, so the first live state already carries every edit. A slot
unanswered for ~3 s re-issues its covering request once; past ~15 s it
force-reveals with a warning rather than leaving a hole. While the
connect is still in flight (`is_connecting()`) nothing is settled —
otherwise chunks generated before the socket comes up (the WASM
WebSocket handshake routinely loses that race) would reveal undiffed and
flash when the connect box lands. Those entries' reask/force clocks only
start once the connect resolves, and any not covered by the connect box
get their own request in `settle_scan`. A failed connect or a disconnect
settles everything immediately (neither active nor connecting).

**Late results on live chunks.** A `CHUNK_DIFF_RESULT` can also arrive
for a chunk that is already live — a reask answered twice, or a
grid-shift request box whose bounding box covers still-live chunks
between the new positions. A normally revealed chunk already applied
every diff of its covering request (the settle gate waited for the
DONE), so a later result is at best a duplicate and at worst a stale
snapshot that would rewind live state — `handle_frame` drops it unless
the chunk's `accept_late_diff` flag is set. Only the settle-wait
timeout reveal sets that flag (its answer may genuinely still be in
flight); the first accepted result consumes it and later ones drop.

Diffs routinely beat terrain gen to the client, so a result for a
non-live chunk goes into `Multiplayer::pending_diffs` and lands during
`finalize_loaded_chunk` via `apply_pending_diffs` — before light
finalize, so lighting sees the final blocks. The same queue absorbs
local `BLOCK_UPDATE` writes to parked slots and a sender's own writes to
unloaded chunks (`World::set_loaded_block`). Server side, recorded edits
idle for `CHUNK_IDLE_SAVE_SECONDS` before being written to the world's
`chunk_*` files (`scheduleChunkSave`; the deadline lives on the cache
entry's `wake_deadline`, `wake_schedule` is just the ordered hint) — the
file format is the same `docs/persistence.md` describes.

## Containers

Synced containers (chests, furnaces, hoppers, and any future kind) share
one wire family and one sync model — the `CONTAINER_*` messages all carry
a `NetContainerKind` byte plus a block position, and the per-kind
differences are data in a `NetContainerKindDef` row
(`include/common/container.hpp`): slot/aux arity, the block predicate,
and sidecar load/persist hooks. Adding a kind is a new row plus client
World storage, not another copy of the sync machinery.

The authority model mirrors the block-update one: the client holding
OWNER for a chunk also holds its *container lease* and is the sole
simulator and writer of that chunk's containers. The server is a
store + router — it never ticks containers.

- `CONTAINER_CLAIM` (client→server): sent when a CHUNK_ROLE OWNER grant
  applies. The server answers `CONTAINER_LEASE` — the grant plus a full
  snapshot of every container it holds in the chunk (or queues the claim
  while another client still holds the lease). Applying a lease REPLACES
  the chunk's World containers and starts local simulation (hoppers,
  furnaces) under `container_authority`
  (`src/common/hopper_sim.cpp`) — true in singleplayer or while the
  lease is held.
- `CONTAINER_RELEASE` (client→server): the departing holder uploads a
  final snapshot of the same shape on ownership loss, chunk unload, or
  quit; entries absent from it are erased server-side. The next queued
  claimant that still owns the chunk gets the lease.
- `CONTAINER_STATE` (client→server): the holder's dirty upload — every
  container its sims or local writes touched, flushed every 4 game
  ticks. Accepted only from the lease holder; the server stores it,
  bumps the entry's revision, and relays `CONTAINER_CONTENTS` to that
  position's *other* subscribers. `flags` bit0
  (`NET_CONTAINER_STATE_SEED`) marks a first-write seed: a chest entry
  rolled client-side at chunk load (`StructureGen::place_fortress_loot`)
  that the server has never seen — a `SEED` is accepted only from the
  holder and only when the store has no entry for the position, so
  player edits and persisted records always win. Applying a LEASE keeps
  such non-empty local chest entries (absent from the snapshot) and
  uploads them as SEED (`World::replace_chunk_containers`).
- `CONTAINER_OP` / `CONTAINER_OP_RESULT`: mutations by non-holders. A
  GUI edit batches the click's slot writes into one all-or-nothing
  `CAS` ({slot, expected, value} triples — `container_cas` in
  `src/common/container_ops.cpp`); a hopper pushing into a foreign
  container sends `INSERT`, pulling sends `EXTRACT`. CAS requires the
  requester to have the position open; INSERT/EXTRACT require the
  requester to hold the lease of a chunk containing a hopper within 1
  block of the target (plus 1 extra for a double-chest partner). With
  no lease, the server applies the op on its store directly; with a
  lease it forwards under a server-minted op id and relays the holder's
  `OP_RESULT`. `NOT_AUTHORITY` answers are re-routed to the current
  holder; `RETRY`/`REJECTED` hand back to the requester.
- `CONTAINER_OPEN` subscribes the client to that position (a client
  holds at most one open container per non-chest kind and up to two
  open chest positions — the merged double chest's halves — with the
  oldest evicted past the cap); the server answers with
  `CONTAINER_CONTENTS`, a full snapshot: the kind's slot array plus
  its aux ints (furnaces carry `cook_progress` and `burn_ticks`).
  Opening a position the store has never seen answers an empty
  snapshot without creating an entry, so a later SEED can still fill it.
- `CONTAINER_SET_SLOT` is retired client→server: the server ignores it
  and answers `CONTAINER_CONTENTS` as a correction. Server→client the
  frame still carries single-slot relays.
- `CONTAINER_CLOSE` unsubscribes just the named position (a double
  chest closes one half at a time); disconnect drops all subscriptions.
- Overwriting a container block in a leased chunk is looted by the
  holder's own write path (contents spawn as item entities before the
  erase); the server just erases its store copy. In an *unleased*
  chunk it triggers the old `CONTAINER_CONTENTS` snapshot to the
  breaker, consumed via `RepGameState::pending_container_loot`.

CAS rejection/RETRY is the visitor-edit race path: the click's write
was already applied optimistically to World, so on failure the client
re-opens the container (the server's CONTENTS self-heals the optimistic
copy) and reverses the player side by conservation — the CAS triples'
per-item delta is taken back from the cursor→hotbar→survival or given
back (`NetContainers::cas_reverse_player`), overflow dropping at the
player.

A double chest needs no protocol additions: each latch half is a
position-keyed chest container like any other, so a client opening a
pair simply sends `CONTAINER_OPEN` for both cells and every
CAS/CONTENTS/loot flow stays per half — a CAS or push aimed at the
combined inventory tries one half then the other
(`World::get_chest_pair`). Two viewers of the same pair share the two
halves' contents through the same relay as a single chest.
Merge/split travel as ordinary `BLOCK_UPDATE`s (`CHEST` ↔
`DOUBLE_CHEST_*_LATCH`); the server treats the latch ids as chest-
family (`block_is_chest`) so a merge preserves both contents entries
and a split loots only the broken half (`docs/ui.md`).

Client side, `NetContainers` (`state.multiplayer.containers`,
`src/common/net_containers.cpp`) owns the lease lifecycle: CLAIM on
OWNER grants (`NetEntities::apply_chunk_role`), RELEASE on role loss /
unload / quit (the same funnels as the timer handoff), dirty STATE
flushes, the CAS op journal, and hopper INSERT/EXTRACT reservations
(`hopper_inflight`, one op per hopper; failure doubles the cooldown up
to 32 gt, and the reserved item is put back or spilled). Hopper item
suction in MP goes through `PICKUP_REQUEST` on net-synced item
entities, with `hopper_pickups` routing the `PICKUP_RESULT` into the
hopper instead of the player inventory (`docs/entities.md`).

Server side, `ServerContainers`
(`src/server/server_containers.cpp`) owns the per-chunk container cache,
the lease table (`leases[chunk] = {fd, waiting deque}`), subscriber
maps, lazy sidecar IO (`chest_*`/`furnace_*`/`hopper_*` files,
`docs/persistence.md`), op routing/authorization, and the correction
path — `ServerLogic` just delegates to it. Leases survive chunk cache
eviction (a leased or subscribed chunk cache is never evicted);
disconnect frees held leases (the store keeps the last upload), serves
waiters, and answers the holder's pending forwarded ops with RETRY.

## Signs

Sign text can't use the container's open-to-subscribe model — every
client that can *see* a sign needs its text without opening anything —
so it gets its own message and sync model (`SIGN_TEXT`,
`NetSignTextPayload`: block position plus `SIGN_LINES` length-prefixed
lines):

- **Client → server** is an edit request sent when the sign editor
  commits (`Multiplayer::send_sign_text`, called from
  `repgame_close_sign_editor`). The server validates that the block at
  the position is a sign in its recorded edits
  (`ServerLogic::recorded_block_at` — the server has no full terrain
  view), sanitizes the text (printable ASCII, `SIGN_LINE_MAX` per
  line), stores it, and **broadcasts the stored text to every client,
  sender included** — there is no optimistic local copy to diverge.
  An all-empty payload erases the record.
- **Server → client** travels two ways: the broadcast after each
  accepted edit, and once per stored sign alongside each
  `CHUNK_DIFF_REQUEST` response (`ServerSigns::respondToChunkRequest`),
  so late joiners see existing text.
- **Pending queue**: sign text routinely arrives before its chunk is
  live, so `Multiplayer::pending_signs` holds it per chunk and
  `apply_pending_signs` drains it in `finalize_loaded_chunk` next to
  `apply_pending_diffs`.
- **Clear-on-break**: when `record_block` sees a sign position
  overwritten by a non-sign block, `ServerSigns` drops the record and
  broadcasts an all-empty `SIGN_TEXT` so every client erases it.
  Replacing a sign with another sign keeps the text.
- **Server storage**: `ServerSigns` (`include/server/server_signs.hpp`,
  `src/server/server_signs.cpp`) is a per-chunk `SignTextMap` cache that
  lazy-loads `sign_*` sidecars (`docs/persistence.md`), schedules chunk
  saves on edit, and flushes on idle eviction and shutdown — the same
  lifecycle as the diff cache and `ServerContainers`.

Client side, `World::set_sign_text_from_net` applies inbound text
(replacing or erasing the record in `ChunkContainers.signs`); rendering
is covered in `docs/rendering.md`.

## Chat

Player chat and display names ride two small string messages
(`NetChatPayload`, `NetPlayerNamePayload` — `kind`/`from`/`target`/`text`
and `name`, all length-prefixed with bounds checked before allocation).
The shared vocabulary (`ChatKind`, `CHAT_NAME_MAX`/`CHAT_TEXT_MAX`,
sanitizers) is `include/common/chat.hpp`; the client-side box and slash
commands are `docs/chat.md`.

- **Names (`PLAYER_NAME`)**: the client sends its configured
  `state.player_name` right after WELCOME and again whenever `/name`
  changes it. `ServerChat` (`include/server/server_chat.hpp`) sanitizes
  it and dedupes case-insensitively against every connected name —
  `alice` while `Alice` is online becomes `alice_2` (fits inside
  `CHAT_NAME_MAX`), with `Player<fd>` when nothing survives. The
  accepted name is broadcast back as `PLAYER_NAME` (the client updates
  its `player_names` map; the requested name, not the deduped one, is
  what persists locally). A new joiner gets one `PLAYER_NAME` per
  already-connected client, and joins/renames/leaves go out as SYSTEM
  chat lines so the log tells the story. Names also drive the floating
  nametag over each avatar — the world-text pass draws
  `name_of(player_id)` (or the `Player<fd>` fallback) billboarded above
  the avatar's head; see `docs/rendering.md`.
- **Chat (`CHAT`)**: client → server carries `kind` and `text`
  (`PLAYER`, `WHISPER` with a `target` name, `EMOTE`); the server
  sanitizes, drops empties, stamps the authoritative `from` from its own
  table — a spoofed `from` field is ignored — and broadcasts. Whispers
  go only to the named target plus an echo to the sender (a self-whisper
  lands once); an unknown target earns the sender a private
  `No player named X` error instead. Every line is logged on the
  server's stdout.
- **No history**: `ServerChat` keeps only the fd→name table. There is
  no replay of past messages — a late joiner sees chat from the moment
  their name lands.

## Sender / codec layer

The hand-written `net_serialize_*`/`net_deserialize_*` pairs stay the
source of truth for each wire format, but they're registered once in
the codec table (`net_codec_table`, `src/common/net/packet.cpp`): one
row per `NetMsgType` carrying the message name and make/destroy/ser/de
hooks. The table backs:

- `Multiplayer::send<P>(type, payload)` / `Server::send<P>` — the typed
  sender every outbound message uses (serialize → queue → flush →
  error-check, in one place);
- `Server::broadcast` / `broadcast_to` / `broadcast_empty` — the
  fan-out helpers replacing hand-rolled per-fd loops;
- `net_msg_type_name` — readable names for `REPGAME_NET_TRACE` logs and
  debugger output;
- the registry-driven round-trip tests (`test_net_codec_registry`),
  which exercise *every* payload row — a new message type without a row
  fails the contiguity check, so coverage can't silently lag.

`REPGAME_NET_TRACE=1` logs `net_in`/`net_out <name> … n=<bytes>` at the
four transport funnels (client `handle_frame`/`send_payload`, server
`handle_client_ready_for_read`/`queue_message`) — the cheap way to
watch a sync conversation end to end.

## World time

`WORLD_TIME` flows both ways: the server broadcasts it on connect, after
every client `WORLD_TIME` set request (PageUp/PageDown sends
`send_world_time`), and periodically (`WORLD_TIME_SYNC_SECONDS`) to
correct drift. Clients snap `state.world_time` to the value and keep
advancing locally between syncs. The server persists the clock to
`world.dat` (`ServerLogic::init` reads it back; a fresh world starts at
`DAY_LENGTH_TICKS / 4`, noon).

## Liveness (HEARTBEAT)

TCP cannot tell "peer idle" from "peer hung" — a deadlocked process still
ACKs at the kernel level, which is how a dead client can keep entity
ownership (and every record in its chunks) indefinitely. So liveness is
application-level: each side stamps `last_send`/`last_recv` at its
transport funnels (client `send_payload`/`handle_frame`, server
`queue_*`/`handle_client_ready_for_read`), emits an empty `HEARTBEAT`
frame whenever outbound has been quiet for
`NET_HEARTBEAT_INTERVAL_SECONDS` (any real traffic suppresses it — the
frame is only a gap-filler), and treats `NET_HEARTBEAT_TIMEOUT_SECONDS`
of inbound silence as a dead peer.

Consequences, not just detection: the server-side reap runs the normal
disconnect path, so a dead client's chunks re-elect a living owner and
its entity records resume streaming instead of dead-reckoning forever.
Client-side, `NetEntities::tick` drops the connection on the same
silence — the player sees the normal "connection lost" path rather than
a world frozen mid-dead-reckon. WASM needs nothing extra: its frames
ride the same logic through the websockify bridge.

`REPGAME_NET_TIMEOUT_SECONDS` (default 20) sets the timeout on both
ends; `0` disables heartbeats and the watchdog (e.g. long debugger
pauses — a paused process is indistinguishable from a hung one).

## Simulation authority

Block-update side effects run on the chunk's OWNER, not the client that
caused them (`include/common/sim_authority.hpp`,
`sim_owns_cell(state, pos)`): singleplayer owns everything; in
multiplayer a client simulates only cells in chunks where it holds
NET_ROLE_OWNER — chunks with no local owner are simply frozen, like MC
unloaded chunks. The rules:

- Every queued `BlockUpdateEvent` is gated at drain time by
  `sim_allowed` — checked in `processAllBlockUpdates`/`processUpTo`
  just before `performAction`, so an ownership flip between scheduling
  and firing is honoured. Dropped events run `on_sim_dropped`, which
  releases the dedupe slot (`pending_repeater_ticks`,
  `pending_fluid_updates`, `pending_leaf_decay`) `performAction` would
  have freed, and bump `state.sim_events_dropped` (vs
  `sim_events_run`). Scheduling helpers that insert those sets
  (`repeater_schedule_update`, `fluid_schedule_update`, the leaf-decay
  insert, revival candidates) also early-return on foreign cells so
  the sets don't churn.
- `BlockNextToChangeEvent` is allowed when *either* of its cells is
  owned, and each individual effect inside `perform_checks` is gated
  by the cell it writes/schedules for — the torch rewrite targets the
  affecting cell, support-breaks/falling the changed cell, fluid/
  repeater/leaf scheduling per position.
- The redstone settle skips non-owned cells entirely: no write, no
  spread, no edge triggers — but foreign cells are still read as
  inputs, so an owned wire computes against the real neighbouring
  state.
- Random ticks (grass/crops/saplings/trees, stranded-fluid re-arming,
  MOVING_PISTON orphan rescue) are per-cell gated the same way.
- Player *intent* runs locally regardless of ownership: the player's
  own `change_block` edit (and debug `setblock`), button press +
  release, lever toggle, door TOGGLE, and pressure-plate updates carry
  `intent=true` (`PlayerBlockPlacedEvent` ctor flag; `DoorEvent` is
  intent iff TOGGLE; `PressurePlateEvent` always — only the local
  player presses plates, so plates stay presser-simulated). Intent
  covers the write itself plus inseparable halves (door/wing, bed,
  chest-merge partner); the consequences — redstone edge triggers,
  support breaks, wakes — remain owner work.
- Cross-chunk propagation needs no explicit forwarding: a received
  `BLOCK_UPDATE` on a live chunk calls
  `queue_neighbor_block_updates`, which wakes the owner's side of the
  boundary and seeds its settle. Owner A writes a boundary cell and
  relays; owner B's wake on the relayed write evaluates B's cells and
  relays its own writes back. Writes only happen on change, so the
  chain terminates.
- Timing across owners is not synchronized — a clock straddling a
  boundary ticks at the speed of its cross-client relay loop, not a
  shared redstone clock (tick_number is client-local; only world_time
  is shared).
- Bodies (TNT/falling blocks/pistons) stay causer-simulated entities —
  but their *spawning* block events are owner-gated, so the owner
  becomes the causer. A primed TNT's `TntExplodeEvent` is the exception:
  it's the body's terminal effect, scheduled only by whichever client
  simulates the body (or its transfer-reschedule), so it follows the
  body's sim like `settle_land`'s landing write — a blast into a
  foreign chunk writes on the causer and relays. Furnaces and hoppers
  follow the container lease of their chunk — the lease holder ticks
  them, not the server (see "Containers").
  Revival candidates (`docs/redstone.md`) evaluate only on the owner.
- `NET_PROTOCOL_VERSION` 26 carries this semantic: a v25 peer would
  double-simulate (it never gates) or leave cells frozen (it never
  wakes on received writes).

The mp-test dump's `sim` object reports `{run, dropped, queued}` —
cumulative events executed/dropped by the gate across both queues plus
the in-flight total — and the `owner_sim_*` scenarios exercise the
split end to end.

### Writes state their authority

Every simulation write goes through `sim_write_block`
(`include/common/sim_authority.hpp`), which takes a `SimWrite` reason —
`Owner` (block-update side effect: written only if `sim_owns_cell`,
else skipped), `Intent` (the local player's own action and its
inseparable door/bed/chest partner halves), `BodySim` (written by the
client simulating an entity body — TNT blast, falling/piston landing),
or `Structure` (multi-cell effect authorised once at its origin —
tree/bamboo growth, piston push — all-or-nothing, never split at a
chunk border). The helper writes locally and relays as `BLOCK_UPDATE`;
it returns false only for `Owner` on a foreign cell. Neighbour wakes
stay with the caller. Raw `multiplayer.set_block`/`set_loaded_block`
pairs are only allowed with a `// sim-write exempt:` comment — the
received-write apply in `multiplayer_common.cpp` is the canonical
exemption (local write of an already-authoritative relay, no
re-relay).

### Adding block behaviour

Checklist for a new block-update event or simulation write:

- Pick the `sim_allowed` authority: owner of the target cell /
  player intent / the body's simulating client — all three virtuals
  (`sim_allowed`, `on_sim_dropped`, `capture_timer`) are pure, so the
  compiler demands an answer.
- Release every dedupe slot the event holds in `on_sim_dropped`
  (`pending_repeater_ticks`, `pending_fluid_updates`,
  `pending_leaf_decay`, `watched_pressure_plates`, `piston_moves`).
- Decide `capture_timer`: a persisted `TimerFileRecord` needs the
  restore path in `redstone_persist` too; transient events that
  random ticks or wakes re-derive return false.
- Player actions pass `intent=true` on `PlayerBlockPlacedEvent`.
- Every world write goes through `sim_write_block` with the right
  `SimWrite`; partner halves of one edit use `Intent`/`Structure`.
- Add the event to `test_sim_authority`'s per-event matrix
  (`src/common/tests/test_sim_authority.cpp`).
- Test in multiplayer — the `owner_sim_*` mp-test scenarios — because
  singleplayer owns every cell and never exercises the gate.

## Pending-timer handoff

Owner-gating freezes a chunk's queued redstone-clock events when its
owner goes away — an OWNER→non-OWNER revoke, a chunk unload, or a quit
would otherwise drop every in-flight `RepeaterEvent`, button release,
door sync and plate recheck. `TIMER_HANDOFF` (wire id 38, both
directions) carries those events between owners as
`TimerFileRecord`s — the same record shape the singleplayer `timers_*`
sidecar uses (`include/common/utils/map_storage.hpp`).

Client side (`net_entities.cpp`, `redstone_persist.cpp`):

- `redstone_take_chunk_timers` captures every persistable redstone-queue
  event targeting a chunk into records (its `remaining_gt` frozen at
  take time), removes the events from the queue, and drops the chunk's
  revival candidates — the records now own that chunk's pending timing.
- It runs on an OWNER→non-OWNER `CHUNK_ROLE` transition (before the role
  update), on the per-tick unload capture when an owned chunk leaves
  locally, and on clean quit for every chunk still holding events —
  each take uploads as `TIMER_HANDOFF`. Sends flush eagerly, so the quit
  path just has to run before `Multiplayer::cleanup` closes the fd
  (see `RepGame::cleanup` in `game_init.cpp`).
- Receive: if the chunk is live and locally owned the records restore
  via `redstone_restore_timer` (dedupe sets re-armed) and any revival
  candidate at those cells is erased; live but not owned (ownership
  raced away mid-flight) sends them straight back for the server to
  re-route; not live yet stashes them next to `pending_roles` for the
  same per-tick apply.
- An OWNER grant's `NetChunkRolePayload::timers` rides the same path and
  restores *before* `redstone_revive_gates` runs — a restored event's
  exact owed timing wins over the confirm-window re-derivation.

Server side (`server_entities.cpp`): the chunk entry's `timers` list is
the store. A `TIMER_HANDOFF` merges into it deduped by `(x,y,z,type)`
with the incoming record winning; when the chunk has a different live
owner the whole store forwards immediately as `TIMER_HANDOFF` and
clears, otherwise it waits for the next OWNER grant (which attaches and
clears it — the disconnect re-election produces exactly that grant) or
for the chunk's persist, which writes it to the `timers_*` sidecar via
`map_storage.persist_timers` (empty deletes). `load_chunk_entities`
reads it back on cover, so records survive the last logout and a server
restart identically to the entity sidecars. `se_pr_debug` lines mark
each receive/forward/attach/persist/load.

`remaining_gt` is a *frozen duration*: no shared tick exists between
clients or the server (tick_number is client-local), so records carry
"time left", and the receiving owner re-anchors it against its own
redstone clock — MC-like semantics where unowned/unloaded time doesn't
advance.

Crash fallback: an owner lost without a handoff (SIGKILL, heartbeat
timeout) leaves no records — the revival candidate scan with
`REDSTONE_REVIVAL_CONFIRM_GT` (docs/redstone.md) is what restarts a
frozen gate in that case, exactly as before handoff existed.

## Testing

- The `net_*` tests (`src/common/tests/test_net.cpp`, `make tests
  TESTS=net`) round-trip every payload serializer — the codec registry
  test enumerates the whole table — plus the container kind defs and
  the entity protocol.
- `RepGameServer --selftest` (`src/server/server_selftest.cpp`,
  `make server-test`) simulates clients against `ServerLogic` directly:
  WELCOME sessions, VIEW/CHUNK_ROLE coverage, transfers, and the
  container conversation (CLAIM→LEASE, deferred claims and holder-
  disconnect service, holder-only STATE + subscriber relays, op
  routing/forwarding, server-applied ops when unleased, NOT_AUTHORITY
  re-route, RETRY on disconnect, lease-aware loot, sidecar
  persistence), the timer-handoff store (merge →
  OWNER-grant attach, forward-to-owner, persist → reload deduped), plus
  the sign conversation (edit →
  broadcast, rejection on non-sign cells, sanitization, diff-request
  re-sync, clear-on-break, sidecar persist/reload).
- `make mp-test` drives real server + headless clients through JSONL
  assertions — see the `mp-test` skill and `docs/entities.md`; the
  `containers` scenario drives `copen`/`cset`/`cprobe` end to end
  (holder writes, visitor CAS, unauthorized-write correction, break
  loot, double chest, lease-holder furnace tick, restart persistence);
  `hopper_chain_owner` covers in-chunk transfer with visitor relays,
  `hopper_cross_owner` pushes across the ownership border via
  CONTAINER_OP, `container_handoff` quits the holder mid-transfer +
  mid-smelt, and `visitor_cas_reject` collides two visitors' CAS writes
  on one slot (conservation rollback),
  `sign_text` drives `signedit`/`signprobe` (edit broadcast, late-join
  sync, clear-on-break) and `redstone_clock_rejoin` drives a torch
  clock through owner disconnect + fresh-join revival
  (docs/redstone.md). The `timer_*` scenarios cover the handoff
  lifecycle: `timer_handoff_flip` (owner revoke mid-press → forwarded
  release fires on the new owner), `timer_button_logout_restart` (clean
  quit → world.db → restart → grant restore), and `timer_crash_fallback`
  (SIGKILL → revival path, no handoff).

## Load-in tracing (`REPGAME_MPLOAD_TRACE`)

`REPGAME_MPLOAD_TRACE=1` makes both sides print `MPLOAD t=<ms> <event>` lines
(ms since process start, `include/common/net/mpload_trace.hpp`) for the
chunk-diff load-in path:

- client: `connected` (first active `process_events`), `req` (each
  `CHUNK_DIFF_REQUEST` send, `initial=1` for the connect box), `recv`
  (each `CHUNK_DIFF_RESULT`, `state=live|queued`), `done` (each
  `CHUNK_DIFF_DONE`), `apply_pending` (queued diff applied at finalize),
  `pe` (per `process_events` drain:
  frame count, 100-frame cap hit, elapsed µs, diff count),
  `settle-wait`/`settle-reveal` (diff-gated defer and reveal, with the
  slot's covering seq vs the done watermark; `forced=1` on the timeout
  fallback), `finalize`
  (per `finalize_loaded_chunk`, `pending=1` when a queued diff existed),
  `diff_remesh` (live diff → remesh latency), `frame_stats` (once a
  second: fps, remesh backlog, pending diff queue, chunks loading,
  settle-wait list depth);
- server: `srv_req`/`srv_served` (diff request box: chunks, frames and
  bytes queued, loop µs), `srv_flush` (per write-ready flush: frames
  sent/left, µs), `srv_stats` (once a second: inbound frame counts by
  type, epoll iterations), `srv_mem` (every 10 s: RSS, `world_cache`
  chunks, dirty cells, per-kind save-file index sizes, diff-cache
  entries/accounted bytes/hits/misses/evictions).

### Server diff-request path

Answering a `CHUNK_DIFF_REQUEST` box layers three structures so steady
state costs no disk IO (`ServerLogic::respondToChunkRequest`):

1. `world_cache` holds chunks with unsaved edits (authoritative, encoded
   fresh per request);
2. `DiffCache` (`src/server/diff_cache.cpp`) is an LRU of *encoded*
   `CHUNK_DIFF_RESULT` payloads for clean chunks — hits replay the stored
   bytes without decoding the file again. Bounded by
   `REPGAME_SERVER_DIFF_CACHE_MB`/`REPGAME_SERVER_DIFF_CACHE_MAX`;
   `record_block` invalidates every chunk it dirties (halo neighbours
   included) so a cached payload can never go stale;
3. the save-file index (`MapStorage::enable_file_index`, one `readdir` at
   server start kept current by every persist/unlink) answers "no file"
   from a hash set, so fileless box chunks cost a lookup, not a `stat`.

Server init also rewrites any chunk files still in the pre-v1 legacy
format once (`migrate_legacy_chunk_files`), and `record_block` early
persists the least-recently-edited chunks when total dirty cells pass
`REPGAME_SERVER_DIRTY_CELLS_MAX` — the 30 s idle-save timer is no longer
the only bound on dirty memory. Requests in a box are served nearest-first
from the requester's player chunk (box centre when unknown).

`tools/mp_probe.py` measures the same path without a game client:

```
tools/mp_probe.py <host> <port> [--box minx,miny,minz,sx,sy,sz] \
    [--view cx,cy,cz,rxz,ry] [--repeat N] [--duration S] [--json]
```

Each repeat opens a fresh connection, sends one `CHUNK_DIFF_REQUEST` box
(default `-9,-4,-8 17×9×17`, the client's startup box), optionally a
`VIEW` right after, and reports connect time, total bytes, and
count/first/last-arrival ms for `CHUNK_DIFF_RESULT` and `CHUNK_ROLE`.
The wire version is parsed from `packet.hpp` (`--version` overrides).
