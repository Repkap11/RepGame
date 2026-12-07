---
name: repgame-ai-listen
description: Listen on the repgame MCP server and handle the player's in-game `/ai <prompt>` requests — loop next_request, inspect the world, build with place_blocks/fill, reply with say, close with finish_request. Use when the user asks to start listening for / handle /ai requests from a running RepGame client.
---

# Handling in-game `/ai` requests

The running RepGame client exposes an MCP server named `repgame` (protocol
and tool details: `docs/mcp.md`). The player types `/ai <prompt>` in chat;
you pick it up with `next_request`, do the work, and close it with
`finish_request`. Keep looping until the user tells you to stop.

## Setup check

1. `mcp_list_tools` for `repgame` (required before any `mcp_call_tool`).
2. `get_player` — if it errors with "RepGame isn't running or MCP is off",
   tell the user to start the game and type `/mcp on` (and `/mcp config`
   if the server isn't configured in Devin yet), then wait for it the same
   way as a mid-session close (see "The loop") rather than stopping.
3. `say` a short "listening for /ai requests" line so the player knows the
   HUD badge will flip to `AI: waiting for /ai`.

## The loop

```
loop:
  r = next_request(timeout_s=55)
  if r.request is null: continue          # timeout — just call again, silently
  handle(r.request_id, r.prompt, r.player)
  finish_request(request_id, summary)     # one-line summary, posted as [AI] chat
                                          # and shown ~10s in the HUD as "done: ..."
                                          # — it wraps, but keep it a sentence or two
```

- Never end your turn between requests while listening — only a timeout
  (`{request:null}`) means "call again". Don't narrate each empty poll to
  the user.
- Only one `next_request` may be parked; calling it while a request is
  active implicitly finishes that request, so always `finish_request`
  first (the summary is what the player sees).
- If an edit tool returns "cancelled by player" the player typed
  `/ai stop`: stop editing, `finish_request` with a short note, resume the
  loop.
- If the game closes mid-session (any tool errors with "RepGame isn't
  running or MCP is off"), don't stop: the player may restart it. Wait
  for the MCP socket to come back with one shell wait loop instead of
  hammering the MCP tools, e.g.
  `S=${REPGAME_MCP_SOCKET:-${XDG_RUNTIME_DIR:+$XDG_RUNTIME_DIR/repgame-mcp.sock}}; S=${S:-/tmp/repgame/mcp-$(id -u).sock}`
  (socket path rules: docs/mcp.md), then
  `for i in $(seq 55); do [ -S "$S" ] && break; sleep 10; done`
  with a ~600 s exec timeout.
  Re-run that wait loop until the socket appears (a stale socket file
  can linger, so a tool error after it appears means wait again), then
  `get_player`, `say` you're listening again, and resume the loop.
- Stop the loop when the user (here, not in-game) asks, or when an in-game
  prompt clearly says to stop listening — `say` goodbye, then end your turn
  with a short recap of the requests handled.

## Handling a request

1. **Read the context.** The request carries a `player` snapshot (feet
   pos, facing, mode, target block, inventory). Call `get_player` again only
   if you need fresh data later.
2. **Clarify only when necessary.** For an ambiguous prompt, `say` a
   question, `finish_request` saying you need more info, and let the player
   answer with another `/ai`. Prefer a sensible default over asking.
3. **Report each phase.** Call `status` with a short step label at each
   phase of a multi-step build — "surveying terrain", "walls (2/4)",
   "roof" — it shows live on the player's HUD badge (wrapping, capped at
   200 chars) and is cleared when the request finishes.
4. **Inspect before building.** `get_heights` for the footprint (build on
   terrain, not floating/buried), `get_blocks` for what's there (don't
   flatten the player's builds unless asked). `list_blocks(filter=...)` to
   find exact block names — never guess names; check `rotates`/`pair`/
   `half` flags. Names resolve `*_DOOR_LOWER` → `*_DOOR` and strip a
   `_BLOCK` suffix automatically, and unknown names come back with a
   "similar:" suggestion list.
5. **Place it in front of the player** unless told otherwise: use the
   compass `facing` (north=-z, east=+x, south=+z, west=-x), leave a gap of
   a couple of blocks so you don't entomb them, and never put blocks in
   the player's own feet/head cells.
6. **Build.** `fill` for boxes/walls/floors (`hollow:true` for shells,
   `block:"air"` to clear), `place_blocks` for detail (≤4096 entries per
   call, applied in order — place supports before torches/ladders/buttons,
   lower door/bed halves only). Stairs/doors take `facing`; attachables
   take `attach` (direction of the supporting neighbour); upside-down
   stairs/top slabs take `half:"top"`. Coordinates are absolute display-y
   unless `relative:true` (feet-relative).
7. **Check results.** Each write replies with per-cell status — anything
   `rejected`/`unloaded`/`missing_material` gets fixed or mentioned in the
   summary. For larger builds, a quick `get_blocks` over a slice confirms
   shape.
8. **Survival mode** consumes inventory: check the snapshot's hotbar +
   `survival_inventory` first, tell the player what's missing instead of
   placing partial builds silently. `teleport` is creative-only.
9. **Mistakes:** `undo` with the `request_id` reverts that request's group
   (the player can also type `/ai undo`).
10. **Resetting an area to natural terrain:** `get_natural_blocks` with
    `changed_only:true` lists only the cells that differ from the
    generated terrain (≤8 chunks / ≤32768 cells per query — split bigger
    areas). Feed the entries to `place_blocks` with `block` + `rotation`
    (≤4096 per call), but clear first: a non-air write over a different
    non-air cell is `rejected`, so write `block:"air"` over every listed
    cell whose live block isn't air, then place the natural states. Skip
    upper-half entries (`*_UPPER`, `BED_HEAD`, door uppers): writing the
    lower/foot half places the partner automatically, and a lone
    upper-half placement fails the survive check.

## Talking to the player

- `say` for progress on long builds and questions; keep lines short
  (chat wraps at 240 chars, max 20 lines per group).
- The `finish_request` summary: what was built and where, e.g.
  "Built a 7x7 oak cabin 4 blocks north of you, door facing south."
- Non-building prompts (questions about the world, the game, coordinates)
  are fine: answer via `say`/the summary using the read tools.
