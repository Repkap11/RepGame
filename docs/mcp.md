# MCP agent attach server

An opt-in, per-world MCP server in the Linux-family client (linux, arm,
steamframe — every `REPGAME_LINUX` platform, so the AppImage is covered).
An agent you start yourself attaches through a `RepGame --mcp` stdio
shim, then calls tools over MCP to inspect the world and build.

## Architecture

```
Agent (MCP client)
   | stdio, newline-delimited JSON-RPC 2.0 (MCP)
   v
RepGame --mcp        shim: owns initialize/ping/tools/list/tools/call/
                   notifications/cancelled; no SDL/GL
   | unix socket, newline JSON {id,tool,args} <-> {id,result|error}
   v
RepGame client: listener thread -> inbox (mutex) -> mcp::tick() in the
                harness phase of RepGame::tick -> outbox -> thread
```

- The shim (`src/linux/mcp_shim.cpp`) is the MCP server. `initialize`
  negotiates the protocol version (echoes `2025-06-18`/`2025-03-26`/
  `2024-11-05`, else the newest) and advertises `capabilities.tools`;
  `instructions` carries the loop contract and coordinate conventions.
  Only `tools/call` is forwarded to the game. Calls while the game is
  unreachable answer `isError` with "RepGame isn't running or MCP is off
  (no game socket at <path>) - type /mcp on in-game. ..." — the message
  names the path the shim dialed and points at `REPGAME_MCP_SOCKET`
  when `/mcp status` disagrees. On connect the shim sends
  `{"hello":{clientInfo}}` so the game can name the agent. The newest
  shim wins — a reconnect replaces the old client fd. An agent named
  `2009scape-bridge` additionally gets the player's submitted chat lines
  mirrored onto the socket as unsolicited `{"event":"chat","name":..,
  "text":..}` lines (`mcp::chat_submitted`, fired from `chat_submit`)
  so the bridge can relay them into the other game. The name gates
  nothing else — world behaviour (mob suppression, persistence) keys
  off `REPGAME_2009SCAPE` at launch, not attach order.
- stdout hygiene: the shim `dup`s fd 1 for protocol and `dup2(2,1)`s so
  stray `pr_debug` logging lands on stderr.
- The tool table (`include/common/mcp/mcp_tools.hpp`,
  `src/common/mcp/mcp_tools.cpp`) is shared by both halves of the one
  binary, so `tools/list` always matches what the game dispatches.
- Threading: the listener thread (`mcp_transport.cpp`) runs `poll()`
  over the listen fd, client fd and a wake pipe, moving lines through
  mutexed queues. All game-state access is in `mcp::tick(RepGameState&)`,
  called from `game_harness.cpp` right after `script::tick`. The thread
  joins on `/mcp off` and at client cleanup.
- Write tools (`place_blocks`/`fill`) reply *after* the
  block-update drain that applied them: the cells are scheduled with
  delay 0 through `PlayerBlockPlacedEvent` (the same call
  `dbgcmd::setblock` makes — pair blocks, survive rules and multiplayer
  intent semantics included), and the pending call verifies each cell's
  live state on the next `mcp::tick` once the schedule tick has passed.
  `set_blocks`, `set_sparse` and `undo` write chunk storage directly and
  reply immediately — the per-cell bookkeeping `World::set_loaded_block`
  pays (dirty/save flags, remesh queue, lighting) is batched per touched
  chunk, with a whole-chunk relight in place of per-cell rechecks.

## Turning it on

- `/mcp` — status (on/off, socket path, attached agent, pending writes)
- `/mcp on` / `/mcp off` — start/stop the listener; saved as
  `mcp_enabled` in `player.dat` so it comes back next launch
- `/mcp config` — prints `{"mcpServers":{"repgame":{"command":"<path>",
  "args":["--mcp"],"env":{"REPGAME_MCP_SOCKET":"<socket>"}}}}` and
  copies it to the clipboard. `<path>` is
  `$APPIMAGE` when set (inside an AppImage `/proc/self/exe` resolves
  into the temp mount), else `realpath(/proc/self/exe)`. `<socket>` is
  the live socket path — pinned in the env because clients that don't
  inherit `XDG_RUNTIME_DIR` would otherwise compute a different
  fallback than the game.
- `REPGAME_MCP=1` forces it on; `REPGAME_MCP_SOCKET` overrides the socket
  path on both sides (game and shim). Default path:
  `$XDG_RUNTIME_DIR/repgame-mcp.sock`, else `/run/user/<uid>/repgame-mcp.sock`
  when that dir exists (the same runtime dir on systemd boxes where the
  env var didn't propagate), else `/tmp/repgame/mcp-<uid>.sock`
  (dir 0700, socket 0600; a stale socket is unlinked and rebound, a live
  one fails with "another RepGame instance owns MCP").
- Non-`REPGAME_MCP` builds (windows/wasm/android) answer every `/mcp`
  form with "MCP is only available on the Linux client".

## Tools (v1)

Coordinates are integer world blocks; y is the chat-command display
frame (`dim_display_block_y`/`dim_encode_block_y` like `chat_parse_pos3`)
and writes fold into the player's dimension band. `relative:true` makes
coordinates feet-relative. `facing` = the placing player's look
direction (north=-z, east=+x, south=+z, west=-x, up, down; matching
`/pos`). Pistons and observers orient back at the placer like a real
placement — `facing:"north"` points a piston head south and
`facing:"down"` points it up; an observer watches the `facing`
direction and pulses toward the placer. `attach` names the
supporting neighbour's direction for torches/ladders/buttons;
`half:"top"` gives upside-down stairs/top slabs; a raw `rotation`
overrides them all. The `facing`/`attach`/`half` inputs map onto the
shared `block_placement_rotation` helper (`block.hpp`) that
`RepGame::getPlacedRotation` wraps, so placements match mouse behaviour.
Unloaded cells report `unloaded`.

| Tool | Status |
|---|---|
| `get_player` | snapshot: feet pos (display y), block, dimension, yaw + compass facing, mode, health, flying, mouse button/click-delay state plus monotonic platform-event press counters (so slow agents do not miss short clicks), target block/face, `target_mob`/`target_item` crosshair mirrors with stable caller keys, selected slot, hotbar + survival inventory + armor `{item,count}` |
| `get_blocks` | ≤32768 cells; name palette + non-air `[x,y,z,idx,rot]` entries, `unloaded` count, `truncated` flag |
| `get_heights` | top non-air display-y per column of a ≤128×128 rect (null column = unloaded chunk) |
| `get_natural_blocks` | natural generated terrain (no edits) for a ≤32768-cell box spanning ≤8 chunks; same palette/entry shape as `get_blocks`, plus `changed` count. `changed_only:true` lists only cells differing from natural (their natural state, incl. `air`) — feed entries to `place_blocks` to reset an area |
| `list_blocks` | `{blocks:[...]}` of placeable names + `rotates`/`pair`/`half` flags; optional `filter`, `limit`≤200 |
| `place_blocks` | ≤4096 ordered cells; per-cell status `placed\|rejected\|unloaded\|missing_material\|skipped`, rejections carry `reason` (`occupied` + `by` name, or `no_support`). Same-cell entries are spaced a tick apart — an earlier `air` entry clears a cell for a later write in the same call |
| `fill` | inclusive box ≤65536 cells, `hollow:true` shells only; same statuses/reasons (no same-cell trick — clear with a separate `air` fill) |
| `set_blocks` | dense box ≤238328 cells (one chunk) written straight into chunk storage — bypasses the event queue and its ~100k-events-per-drain abort, so it's the bulk-import path. `palette` = array of exact block names; `cells` = flat `[palette_idx,rotation]` pair for every box cell in `get_blocks` order (x outer, y, z inner); every cell is written — gaps need explicit `air`. Creative only; no occupied/support/pair checks (door uppers etc. are the caller's cells). Immediate `{written,skipped,unloaded}` reply; journaled for undo |
| `set_sparse` | sparse sibling of `set_blocks`: ≤8192 `place_blocks`-shaped entries written straight into chunk storage in order (last same-position entry wins; occupants are replaced, no air-clear needed). Same immediate semantics — no occupied/support/pair checks, one relight per touched chunk. Creative only. Immediate `{written,skipped,unloaded,cells,more}` reply; journaled for undo |
| `undo` | restores a journal group; `request_id` picks a request group, else the newest |
| `teleport` | moves the player's feet (display y); creative only, except in the 2009scape bridge where authoritative position corrections need it |
| `sync_mobs` | mirrors ephemeral external entities as remote mobs. Each entry is `{key,type,pos:[x,y,z],yaw?,pitch?,name?,collides?,held?,armor?,swinging?,interactable?}`; `key` is caller-stable, `type` is an exact game mob type (`player`, `cow`, `chicken`, …), `pos` is feet position in display-y coordinates, and `name` draws an overhead nametag. `held` is an exact RepGame item name/null for the avatar hand, `armor` is `[head,chest,legs,feet]` exact armor names or null entries, and `swinging` holds the arm-swing pose; omitted cosmetic fields stay unchanged. `interactable:true` includes the mirror in crosshair raycasts, reports it as `target_mob`, and consumes clicks without applying local damage/use so the agent can forward them. Keys absent from the next call are removed unless `remove_missing:false`. Entries that fail validation are listed in `failed` without blocking valid entries. Session-only: never persisted and removed when the shim disconnects |
| `register_external_items` | registers session-scoped external items for later exact-name use in `sync_items`/`sync_container`/`sync_player_inventory`. Entries are `{key,name?,icon?,max_stack?}`; `key` is caller-stable and idempotent, `name` is normalized to uppercase RepGame item-token form (defaulting from the key), `icon` names an existing block-atlas texture (default stone), and `max_stack` defaults to 64. Later item fields accept either the key or normalized name. External items are visual/inventory vocabulary only: no crafting, eating, equipment, placement or local gameplay behavior |
| `sync_items` | mirrors ephemeral external ground items as dropped-item entities. Each entry is `{key,item,pos:[x,y,z],count}`; `item` is an exact RepGame item, block-item or registered external-item name and `pos` is bottom-center in display-y coordinates. They render at double scale (suited to the 2009scape bridge's two-blocks-per-tile frame), crosshair hits are reported as `target_item`, and clicks are consumed without local pickup so the agent can forward take actions. Same complete-set/removal/session-only semantics as `sync_mobs` |
| `sync_arrows` | mirrors ephemeral external projectiles as non-colliding arrow/fireball/ender-pearl visuals. Each entry is `{key,pos:[x,y,z],vel?,kind?}`; `pos` is the projectile center in display-y coordinates, `vel` is blocks/tick and drives orientation/dead-reckoning, and `kind` is `arrow`, `fireball`, or `ender_pearl` (default `arrow`). Same complete-set/removal/session-only semantics as `sync_mobs` |
| `sync_container` | overwrites a single chest's 27 slots from `{slot,item,count}` entries for read-only-style external container mirrors. `pos` is the chest cell in display-y coordinates; unspecified slots clear, and contents clear again when the shim disconnects. Use a dedicated ephemeral chest: prior contents are overwritten and the normal chest UI can still mutate them between syncs |
| `sync_player_inventory` | overwrites the player's own hotbar + survival grid + armor slots for external inventory mirrors (the 2009scape bridge). `items` is `{slot,item,count}` over the flattened space 0..9 = hotbar, 10..36 = survival grid; `armor` is `{slot,item}` over the 4 worn slots (0 head, 1 chest, 2 legs, 3 feet — the piece must be armor for that slot). Unspecified slots clear; omit an array to leave it alone. The player's prior contents are restored when the shim disconnects, and a `player.dat` save while mirrored writes the stash rather than the mirror |
| `sync_player_health` | sets the player's health from an authoritative external `{current,max}` hitpoints pair (the 2009scape bridge). The ratio maps onto the 10-heart row rounded to the nearest half heart, with positive current hitpoints keeping at least a half heart; it never applies damage feedback or opens the death screen |
| `next_request` | parks ≤`timeout_s` (≤55, default 25) for the next `/ai` prompt → `{request_id,prompt,player}` or `{request:null}` |
| `finish_request` | `{request_id,summary}` seals the undo group and says the summary |
| `status` | `{text}` — the agent's own progress line on HUD badge line 2 (wraps in the HUD, capped at 200 chars); cleared when the request finishes |
| `say` | `{text}` to the player: `[AI] ...` chat lines (multiplayer sends real chat; SP is a local `CHAT_KIND_AI` line) |
| `chat` | `{text,name?}` injects a local-only chat line — never on the wire. With `name` it renders as a player line `<name> text`; without one it renders as a plain system line. For external chat relays (the 2009scape bridge shows the other game's chat with it) |

Write replies return counts plus at most 50 non-placed cells
(`{pos,status}`, plus `reason`/`by` on rejections) and a `more` count —
placed cells are never listed. Block names resolve exact, then a
`_BLOCK` suffix strip; unknown names error with
a "similar:" list drawn from `list_blocks`' enumeration.

## The `/ai` request loop

- `/ai <prompt>` queues a prompt (FIFO of 8, local echo
  `You -> AI: <prompt>`, never on the wire). With no agent attached it
  errors and points at `/mcp config`.
- `/ai` reports status; `/ai stop` makes edit tools answer `isError`
  "cancelled by player" until the next `next_request`; `/ai undo` undoes
  the newest group.
- One parked `next_request` at a time — a second waiter answers the
  first with `{request:null}`. Calling `next_request` while a request is
  active implicitly finishes it. `finish_request` closes the group and
  flips the HUD to its ~10s green `AI done: <summary>` state (an
  implicit finish shows a bare `AI done`). While a request runs the
  agent should
  call `status` at each step — it renders on badge line 2 and errors
  with "no active request" outside one. The undo group's id is the
  `request_id`; edits outside a request land in the implicit direct
  group, which closes when a request starts.
- `say` word-wraps to ≤240-char chunks and caps at 20 chat lines per
  group (extras are dropped). Multiplayer sends each chunk via
  `send_chat(CHAT_KIND_PLAYER,"","[AI] "+chunk)` — the server broadcasts
  it back, so everyone sees it. Single-player pushes a local
  `CHAT_KIND_AI` line (kind 6, client-only, never serialized).
- `notifications/cancelled` forwards `{"cancel":<sock_id>}` to the
  game: a parked `next_request` unblocks with `{request:null}`; other
  calls ignore it and their reply is dropped shim-side.

## Survival writes

In survival, `place_blocks`/`fill` budget the batch per item in list
order: cells past stock are `missing_material` and the result tallies
`missing:{item:n}`. Verified placed cells consume from the hotbar first
then the survival inventory (same order as `player_projectiles.cpp`) and
refresh `ui.overlay.set_holding_item`; removals drop like a player break
(`BreakDrops::Survival`). `undo` refunds items for cells it actually
reverted — hotbar, then survival, overflow spawns a dropped item at the
player. In the 2009scape bridge these MCP writes are mirror maintenance:
they do not consume the mirrored inventory or drop break loot even though
the visible game mode is survival. `teleport` and `set_blocks` stay
creative-only outside the bridge; bridge mode still permits `teleport`
for authoritative position corrections.

## HUD badge

While MCP is on (and no menu is open) a badge sits under the top-right
screen edge (top-left is the debug overlay), each row right-aligned.
With `/mcp off` nothing is drawn at all. Line 1 states, in precedence order (`HudTone` → colour):

| State | Line 1 | Tone |
|---|---|---|
| no agent attached | `AI: not connected - set up an agent with /mcp config` | Off (grey) |
| request active | `AI working (m:ss): <prompt>` — `m:ss` is the elapsed request clock | Working (amber) |
| queue non-empty, not listening | `AI not listening - N request(s) queued` | Warn (orange-red) |
| done window (~10s after a request) | `AI done[: <summary>]` / `AI stopped by player` | Done (green) / Warn |
| agent listening | `AI: waiting for /ai` | Ready (sky blue) |
| agent attached, not listening | `AI connected - not listening for /ai` | Warn |

"Listening" means a `next_request` is parked or one was released within
the last ~3s (`waiter_last_tick`) — agents re-poll after each timeout,
so the gap must not flicker to Warn. Line 2 appears only while a
request runs: `> <status> (<activity>)` — `status` comes from the
agent's `status` tool calls, `activity` is derived automatically from
each tool the agent calls (`describe_call` in mcp_server.cpp: "reading
blocks WxHxD", "placing N blocks", "filling WxHxD <BLOCK>", "talking",
…). Line-2 rows always draw in a soft near-white regardless of tone.

Both lines word-wrap to the badge width and stack downward from the
anchor (`mcp::hud_badge_rows`, capped at 8 rows with an ellipsized tail)
— nothing is truncated for display; `status_text` and the done summary
are only capped at 200 chars against a runaway agent. Layout is the
`ai_status` rect in `UiLayout::compute` — one badge row of
`1.6 * label_h` (cap height plus leading); the draw pass
(`game_render.cpp` under `draw_hud`, `mcp::hud_badge`) repeats that
pitch per wrapped row, and the rect is exposed in the `uistate` script
dump.

## Undo

Every write batch journals each cell's previous `BlockState` — pair
blocks also journal their partner cell (door/tall-plant upper at +y, bed
head at `block_bed_partner_dir`). Groups: an implicit "direct" group
holds edits outside any request; request groups come with `/ai`. The
last 16 groups are kept, session-only. `undo`/`/ai undo` replays a
group's cells in reverse, restoring `prev` only where the live cell
still holds what the agent wrote — cells the player changed since are
skipped and counted.

## Testing

`make tests TESTS="mcp save chat ui_layout"` — `test_mcp` covers the
shim's step function (version negotiation, tools/list, -32601,
ping-while-in-flight, out-of-order replies, cancel suppression,
disconnect failing in-flight calls), the request queue
(`queue_prompt`/`next_request`/`finish_request`/`/ai stop`), `say`
wrap + cap, the write path (creative + survival clip/consume/refund,
door/bed pair undo, player-changed-cell skip) and the read tools
(including `get_natural_blocks` matching `NaturalTerrain` and the
changed_only → `place_blocks` reset round-trip);
`test_save` round-trips `mcp_enabled`; `test_ui_layout` pins the badge
rect across the aspect matrix.

`make mcp-test` — `tools/mcp_test.py` runs a headless flat-world client
(`tests/mcp/attach.rds` via `rep-dbg script`) with `REPGAME_MCP=1` +
`REPGAME_MCP_SOCKET` under `/tmp/repgame/mcp_test/`, and drives
`RepGame --mcp` as a fake agent: initialize → next_request →
place_blocks → say → finish_request while the scenario asserts the
blocks and the `[AI]` line, then `/ai undo` and air. `test-all`
includes it; it stays out of `make scenarios` (it lives in
`tests/mcp/`, not `tests/scenarios/`).

## Using it

Point an MCP client at the shim (`/mcp config` copies the snippet):
any stdio client can then call the tools — e.g. run the game with
`/mcp on`, add the config to your client's `mcpServers`, type
`/ai <prompt>` in-game and the agent picks it up on `next_request`.
With Devin: paste the snippet into your MCP settings; the session's
tools appear as `mcp_repgame_*`. With an Ollama-backed client (e.g.
`mcp-client-for-ollama`): Ollama itself doesn't speak MCP, so the
bridge process owns the stdio connection and exposes the tools to the
local model.
