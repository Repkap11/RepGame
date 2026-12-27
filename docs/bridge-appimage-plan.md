# Live bridge AppImage: moving launch into RepGame (plan)

Status: not started. Follow-up to the terrain-only launcher
(`src/common/bridge/scene_server.cpp`, docs/CONTROL.md), which made
`make linux-bridge-run`, the `appimage-terrain-*` AppImage and the Android
`bridge` flavor all start `rt4-export-scene` the same way. The live bridge
AppImage (`appimage-bridge-*`, docs/platforms.md) still launches through
the shell script `src/linux/RepGameBridgeAppRun`.

## Today

`RepGameBridgeAppRun`:

1. Makes a per-run dir `${TMPDIR:-/tmp}/repgame/2009scape-<uid>-<pid>/`
   holding four socket paths: control (`rt4-drive.sock`), scene
   (`r4scene.sock`), live scene (`r4scene-live.sock`) and RepGame MCP
   (`repgame-mcp.sock`).
2. Starts `rt4-bridge` in the background with all four paths, the bundled
   cache, the login (`RT4_USER`/`RT4_PASS`), the `RT4_*` scale settings and
   the network target (`RT4_TCP`/`RT4_WS`).
3. Polls until the control, scene and live sockets exist (up to 10 s).
4. Exports `REPGAME_MCP=1`, `REPGAME_MCP_SOCKET`, `REPGAME_2009SCAPE`,
   `REPGAME_2009SCAPE_LIVE` and the `RT4_*` scale variables, then starts
   RepGame in the background.
5. Runs a watchdog subshell that kills RepGame if `rt4-bridge` dies.
6. After RepGame exits, waits up to 5 s for `rt4-bridge` to quit by itself
   (the mirror notices the MCP socket closing and logs the headless client
   out), then the `trap` kills it and removes the dir.

These are the same problems the terrain launcher removed: a polling
startup, cleanup that only runs if the shell survives (SIGKILL of the
AppRun leaves `rt4-bridge` logged in and its sockets on disk), and a
separate watchdog process.

## Sockets and who listens

| Socket | Listener | Connector | Notes |
|---|---|---|---|
| scene | `rt4-bridge` (`serve_scene_socket` thread) | RepGame terrain workers | a zone requested while connect fails falls back to sandstone; this is the startup race that matters |
| live scene | `rt4-bridge` (`live_scene::serve`) | RepGame `scene_client.cpp` live loop | the client retries every second, so a late listener is harmless |
| control | `rt4-bridge` (`control::transport::Server`) | `rt4-bridge`'s own mirror thread, plus optional external tools (`rt4-mcp`) | RepGame never touches it |
| RepGame MCP | RepGame (`REPGAME_MCP_SOCKET`) | `rt4-bridge` mirror (`repgame_mirror`, retries) | reverse direction: the child connects back to the parent |

## Target design

The AppImage gets the same shape as `RepGameScapeAppRun`: AppRun sets
variables and `exec`s RepGame, and RepGame starts `rt4-bridge`.

- **Selecting live mode.** `REPGAME_2009SCAPE_SERVER` keeps naming the
  binary. A new `REPGAME_2009SCAPE_SERVER_MODE=live` (unset means terrain)
  makes the launcher build `rt4-bridge` arguments instead of
  `rt4-export-scene` ones. Live mode also needs `RT4_USER`/`RT4_PASS`,
  which the launcher passes as `--user`/`--pass`. Passing them through the
  environment instead of argv would keep the password out of `ps`; prefer
  that if `rt4-bridge` gains env fallbacks.
- **Sockets RepGame binds** (before init reads them, as in terrain mode):
  - scene → `fd:3`, same as today's terrain path.
  - live scene → `fd:5`, so the live listener exists before the client's
    first poll. That isn't strictly needed given the retry, but keeps
    "RepGame owns the sockets" uniform.
  - The parent-death pipe stays on `fd:4`.
- **Left to the child:** the control socket. Nothing in RepGame uses it,
  and external tools need a stable path, so `rt4-bridge` keeps binding it
  at a path the launcher chooses inside the per-run runtime dir.
- **MCP:** in live mode the launcher sets `REPGAME_MCP=1` and a per-run
  `REPGAME_MCP_SOCKET` before MCP init, and passes the same path as
  `--repgame`. No fd passing is needed: RepGame is the listener, and the
  mirror already retries.
- **Lifetime:**
  - Live mode treats the child's death as fatal: RepGame shows an error
    or quits (replacing the AppRun watchdog) and does not respawn, since
    a respawned client would log in a second time.
  - On a clean quit, `stop_scene_server` must give the mirror time to log
    out before the pipe EOF / SIGKILL. Order: MCP stop (already first in
    `RepGame::cleanup`), then close the pipe, wait up to ~5 s, then
    SIGKILL. The terrain path keeps its 2 s.
  - On a parent SIGKILL, `rt4-bridge` exits on pipe EOF, so the headless
    client disconnects without a clean logout; the server times the
    session out as it would for any dropped client.
- **Runtime dir:** the launcher creates
  `$XDG_RUNTIME_DIR/repgame/bridge-<pid>/` (with the `/tmp/repgame`
  fallback the terrain path already uses) and removes it in
  `stop_scene_server`.

## Rust changes (2009scape-client-rs)

- `rt4-bridge`:
  - accept `--scene fd:N` and `--scene-live fd:N` (via
    `offline_scene::scene_listener`, plus a `live_scene` equivalent);
  - accept `--parent-fd N` (`offline_scene::watch_parent_fd`), and, on
    EOF, ask the driver to log out and quit instead of a bare
    `process::exit`, with a short deadline;
  - accept `--cache-manifest` if Android ever runs the live bridge (out of
    scope for this step).
- `serve_scene_socket` can then become a thin wrapper over
  `scene_listener` + `serve_scene_listener`.

## RepGame changes

- `scene_server.cpp`:
  - a mode enum;
  - per-mode argv building;
  - an optional second listener;
  - a configurable stop grace;
  - in live mode, no respawn and a "server died" flag that the tick loop
    turns into a quit (or a pause-screen message).
- `RepGameBridgeAppRun` shrinks to roughly `RepGameScapeAppRun` plus the
  `RT4_USER`/`RT4_PASS`/`RT4_TCP`/`RT4_WS`/`RT4_BRIDGE_EXTRA_ARGS`
  passthrough.
- A `make linux-bridge-live-run` target, the desktop counterpart that
  replaces `2009scape-client-rs/run_repgame_bridge.sh`.
- Docs: docs/CONTROL.md (launch section), docs/platforms.md
  (`appimage-bridge-*`), docs/env-vars.md (the mode variable).

## Verification

Needs a reachable 2009scape server and a test login (the default target is
`launcher::DEFAULT_TCP`).

- AppImage start: RepGame is the parent of `rt4-bridge`; the scene and
  live scene sockets show up as fds in the child; the mirror attaches over
  MCP; live loc changes (e.g. a door) show in RepGame.
- Clean quit: the server-side session logs out within the grace period;
  no processes or sockets are left behind.
- `kill -9` RepGame: `rt4-bridge` exits within ~1 s.
- `kill` `rt4-bridge`: RepGame quits (or shows the error) instead of
  running on with a dead mirror.
- Terrain mode is unchanged: `make linux-bridge-run` and the
  `appimage-terrain-*` image behave as before.
