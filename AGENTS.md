# RepGame

Voxel game (C++17, SDL3, OpenGL). Build artifacts go to `out/`; the Linux
binary lands at `out/linux/release/RepGame`, the server at
`out/server/RepGameServer`.

## Build / run

C++ compilation is CMake — top-level `CMakeLists.txt`, helpers in `cmake/`,
presets in `CMakePresets.json`. The make targets below are thin wrappers
(each re-runs `cmake --preset` + `cmake --build`).

- `make linux` / `make linux_debug` — release / debug build for Linux
  (`make linux PERF=1` keeps frame pointers for `perf record --call-graph fp`).
  Debug builds are -Og (not -O0 — playable framerates need glm/lighting
  inlining) and compile GPU objects for a single arch (compute_75 /
  gfx12-generic only)
- `make linux_asan` / `make linux_tsan` — ASan+UBSan / TSan client builds
  (`out/linux/asan|tsan/RepGame`); used via `rep-dbg --build asan|tsan`
  (docs/debug-tools.md)
- `make linux-run` — build and launch fullscreen, connecting to
  `www.repkap11.com` (`linux-run2` uses the second world)
- `make linux_debug-run` — debug build, single-player on `localhost`
  (`make dev` is an alias)
- `make linux-run-blocks` — launch the block world (`REPGAME_BLOCK_WORLD=1`,
  see `docs/blocks.md`)
- `make linux-run-mobs MOBS="500[,ai=0][,pig,...]"` — the mob stress world
  (`REPGAME_MOB_WORLD`, docs/mobs.md); headless numbers via the
  `mob-stress` rep-dbg scenario (docs/debug-tools.md)
- `make linux-vr` / `make linux-vr-run` — OpenXR client build / run against
  a locally built Monado simulated HMD (`docs/vr.md`)
- `make server` / `make server-run` — build / run the dedicated server
- Run: `./out/linux/release/RepGame <WorldName> <host>`
  (e.g. `RepGame World1 localhost`); no args defaults to World1 on
  www.repkap11.com, a world alone is single-player.
  Server: `RepGameServer [port|--selftest]`
- `make linux-bridge-run` / `linux_debug-bridge-run` — offline 2009scape
  terrain on the desktop: RepGame spawns `rt4-export-scene` as a child
  (needs the sibling `../2009scape-client-rs` checkout; `BRIDGE_WORLD`,
  default BridgeStream — docs/CONTROL.md). `make appimage-terrain-*`
  packages the same thing as an AppImage (docs/platforms.md)
- `make android-bridge` / `android-bridge-run` — offline 2009scape terrain
  APK (`com.repkap11.repgame.scape`, cache bundled as assets); needs the
  sibling `../2009scape-client-rs` checkout (docs/platforms.md, Android)
- Other platforms (ARM, Steam Frame, WASM, Windows, Android, Docker,
  AppImage, flatpak) and all deploy targets: `docs/platforms.md`.

`REPGAME_PCH` (CMake option, default ON) precompiles the vendored headers —
glm/entt/imgui/SDL3 for the client (SDL2 on wasm), glm for the server
(the server never includes EnTT — its include dir is client-target only).
Vendored headers only, never project headers: a PCH edit rebuilds the
serialized pch before every TU. `-DREPGAME_PCH=OFF` on the cmake command
line disables it for troubleshooting.

ccache: `USE_CCACHE=1` (default) sets `CMAKE_CXX_COMPILER_LAUNCHER`, and
common.mk exports `CCACHE_SLOPPINESS=pch_defines,time_macros` — without it
every `-include-pch` TU is uncacheable and ccache only covers imgui/.S/
server compiles. Builds take cmake/ninja from PATH; a toolchain-bundled
cmake earlier in PATH gets baked into custom commands via
`${CMAKE_COMMAND}` (e.g. STM32CubeCLT's `/etc/profile.d` drop-in — check
`which cmake ninja` if build behavior looks off).

## Testing

- `make tests` — debug client unit tests (`RepGame --tests`,
  `src/common/tests/`); `make tests TESTS="net_ mobs"` runs only tests whose
  name contains a filter. Six slow tests (`mapgen dimension fortress farming
  grass grass_persist` — minutes of terrain surveys / long tick sims) are
  excluded from the default no-filter run; name them in TESTS to opt in
- `make server-test` — server self-test (`RepGameServer --selftest`)
- `make test` — tests + server-test (`test-all` adds mp-test, mcp-test)
- `make mp-test` — end-to-end multiplayer scenarios; see the `mp-test` skill
- `make mcp-test` — MCP attach end-to-end: headless client +
  `RepGame --mcp` as a fake agent (`tools/mcp_test.py`,
  `tests/mcp/attach.rds`, docs/mcp.md)
- `make scenarios` — scripted game scenarios (`tests/scenarios/*.rds` via
  `rep-dbg script`; `SCENARIOS="substr"` filters); part of `test-all`
- `make check` — cppcheck over `src/`; verified false positives live in
  `tools/cppcheck-suppressions.txt` (vendor dirs use `*:path/*` entries).
  Caches per-file results under `out/cppcheck` — reruns are seconds;
  delete that dir to force a full recheck (~5-6 min cold). Expensive: a
  cold run is ~6 min and editing a widely-included header
  (constants.hpp etc.) invalidates most of the cache — run only when
  needed, not as a routine build/test verification step
- `tools/rep-dbg` — structured headless runs (`fly`/`walk`/`run` presets)
  with per-run `result.json`/`results.jsonl` under `~/.repgame/rep-dbg`;
  `rep-dbg inspect <world|run> <sub>` reads saved worlds offline
  (block/slice/chunk/entities/player); `rep-dbg gc` reclaims old
  runs/perf.data/worktrees plus retained mp-test artifacts;
  `python3 -m unittest discover tools/rep_dbg/tests` covers the Python
  side. See docs/debug-tools.md and the `debug-tools` skill
- ALL agent-created `/tmp` files and directories belong under
  `/tmp/repgame/` — screenshots, `.rds` scripts, patches, logs, temp
  homes, build/test scratch, and explicit `tempfile` dirs alike. Never
  write loose `/tmp/tmp*` or other paths directly in `/tmp` or the repo;
  pass `dir=/tmp/repgame` to tempfile APIs, and if a tool forces a loose
  path, move or clean it in the same command. `/tmp` is tmpfs (RAM/swap),
  so large scratch must also be deleted as soon as it is no longer needed.
  Persistent rep-dbg run output lives under `~/.repgame/rep-dbg`; mp-test
  failure artifacts land in `/tmp/repgame/mptest_*` and are reclaimed by
  mp-test/`rep-dbg gc` retention
- Capture-diff caveat: `capture_0` flat captures are bistable run-to-run —
  rerun a diff once before treating it as a regression (see the `capture`
  skill).
- Headless runs: `SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy`.

## Flat worlds / model voxelizer

A save dir with a `world_type` file containing `flat` gets a sandstone floor
and no terrain/multiplayer; `tools/model_to_world.py` voxelizes 3D models
into such worlds. `make car` / `make car-run` build and launch the car
model(s) in `CAR_GLB` — multiple glbs go in a row along +x (incremental;
`make clean-car` wipes the world so the next `make car` regenerates).
See `docs/models.md`.

## Repo map

- `src/common/` — platform-independent game code (world, mobs, items,
  bodies, crafting, light, net sync). World implementation lives in
  `src/common/world/` and mob implementation in `src/common/mobs/`, each
  split by concern
- `src/common/game/` — the `RepGame` member-function implementation,
  split by concern (player input/physics, inventory+crafting UI, tick +
  game_harness.cpp for the scripted/debug tick phases, init/save, render,
  VR); `src/common/RepGame.cpp` keeps only the thin
  harness/state accessors. `include/common/game/` holds the matching state
  types — `RepGame.hpp` is the API; `game_state.hpp` carries
  `RepGameState` + `ScreenState`, with `player_state.hpp`, `ui_state.hpp`,
  `vr_state.hpp` for the sub-structs
- `src/common/harness/` — `RunPolicy`: the parsed capture/fly/walktest/
  teleport debug state; all `REPGAME_*` env reads go through
  `include/common/utils/env_config.hpp`. `harness/results.cpp` is the
  `REPGAME_RESULTS` JSONL event-stream writer (docs/debug-tools.md)
- `src/common/tests/` — the in-game `rep_tests` suite, one file per
  subsystem, run via `RepGame --tests` / `make tests`
- `src/common/utils/map_storage.cpp` + `player_data.cpp` — per-chunk save
  records and `player.dat`. The record blobs live in a sqlite
  `world.db` (server + all native clients, vendored amalgamation in
  `sqlite_build/` via `make install`), which opens lazily on the first
  record op — a multiplayer client never creates one; loose
  `<kind>_<x>_<y>_<z>` files survive only as the legacy read/migration
  format. WASM/Android persist no per-chunk state. The player save is a
  human-readable text format
  (`include/common/player_data.hpp`), with the five historical binary
  layouts still accepted on read
- `src/linux/` — SDL3 desktop client (also base for ARM/SteamFrame/Windows)
- `src/server/` — dedicated server (`ServerEntities`, `ServerLogic`)
- `src/wasm/` — Emscripten client (SDL2, WASMFS, WebGPU backend)
- `src/shaders/` — GLSL/WGSL sources, preprocessed at build time
- `include/common/`, `include/server/` — headers. Keep the include graph
  shallow: `block_types.hpp` is the leaf block vocabulary (Block/BlockState/
  BlockCell, FACE_*/NO_LIGHT_* defines) — `block_definitions.hpp` is only
  the definition table; `chunk_render.hpp` holds Chunk's GL draw state so
  `chunk.hpp` needs no renderer headers. `item_definitions_gen.inc` lives
  in item.cpp — generated tables never go in headers.
- `data/` — block/item/recipe/shape/texture definitions (JSON + PNGs)
- `tools/` — importers, deploy scripts, test drivers (`mp_test.py`,
  `wasm_capture.cjs`, `rep-dbg` + `rep_dbg/` debug runner)
- `makefiles/` — per-platform `.mk` files included by `Makefile`; thin cmake
  wrappers + task/deploy/asset rules (Android compiles via its own Gradle
  CMake)
- `cmake/` + `CMakeLists.txt` — all C++ compilation parameterized by
  `REPGAME_PLATFORM` (linux/arm/steamframe/windows/wasm): blobs, shader
  preprocessing, WASM preload staging, nvcc/hipcc custom commands, cross
  toolchains in `cmake/toolchains/`, CMakePresets.json

`*_gen.*` sources and `bitmaps/blocks.png` / `bitmaps/mobs.png` are
generated by `make blocks-import` / `make mobs-import` — never hand-edit.

## Critical gotchas

- Stale-pch failure: after a distro package update touches system-header
  mtimes, clang fatals every TU with "has been modified since the
  precompiled header ... was built" while ninja sees the pch as up to
  date (the reinstalled mtime still predates it). Recover with `make pch`,
  which deletes every `cmake_pch.hxx.pch`/`.gch` under `out/`.
- Corrupt ninja deps log: `ninja: warning: premature end of file;
  recovering` means `.ninja_deps` was truncated (e.g. an interrupted
  build) and some objects may have lost their header deps
  (`ninja -C <dir> -t deps <obj>` shows `#deps 0`). Those objects never
  rebuild on header edits, so a class layout change leaves stale code
  reading wrong offsets — inexplicable runtime bugs that a clean/ASan
  build doesn't show. Recover with `rm <build-dir>/.ninja_deps` and
  rebuild (ccache keeps it fast).
- Block/item ids are never renumbered; id 1249 is permanently reserved.
- `make blocks-import` must stay idempotent — a dirty diff after rerun is a
  bug.
- Never use `SDL_OpenAudioDeviceStream` — it silently kills all SFX
  (docs/audio.md).
- `setenv`/`unsetenv` don't exist under mingw — `make windows` needs the
  `REPGAME_WINDOWS` shim in `src/common/tests/test_util.hpp` (test code)
  or `_putenv_s`; check before using POSIX env calls in shared code.
- GLSL hash math must stay `highp` (docs/rendering.md).
- Don't bundle runtime-provided libs in the flatpak (docs/platforms.md).
- Don't bump `SF_SNAPSHOT` blindly — later steamrt3 snapshots have no arm64
  images (docs/platforms.md).
- Never download assets from Mojang's asset CDN (or any third party) except
  with repkap11's explicit permission. Sound sources come only from
  `mc_pack_full.tar.gz` on repkap11.com (`make mc_pack_build`); new manifest
  sources must be added to that tarball and re-uploaded before merging
  (see the sourcing policy in tools/sounds_manifest.txt).
- `make server-deploy` ships the binary to the live host;
  `make server-restart` restarts the live public server on repkap11.com.
- Keep headers standalone-parseable: forward-declare types used only by
  reference rather than pulling a big header mid-include (in particular,
  never `#include "common/RepGame.hpp"` from another header). `.clangd`
  points at the CMake compile DBs; include-cleaner diagnostics are off
  because several headers intentionally provide types transitively.
- GPU-animated particles (debris, hearts) live on the `u_Time` clock
  (`fmod(now, 3600)`): stamp spawn fields with the frame's `time_s`, not a
  mid-frame `now()` — and treat small negative ages as "not yet born",
  only diffs past half the period are a real rollover
  (`HeartParticles::expired`).
- Block-update events must override the pure-virtual
  `sim_allowed`/`on_sim_dropped`/`capture_timer`, and simulation writes
  go through `sim_write_block` with an explicit `SimWrite` — singleplayer
  owns every cell, so authority bugs only show in multiplayer
  (docs/multiplayer.md "Adding block behaviour").

## Docs index — read before working on the matching area

- `docs/platforms.md` — all non-Linux builds, packaging and deploy targets
- `docs/vr.md` — OpenXR/VR session, input bindings, VR env vars
- `docs/rendering.md` — shaders, quality tiers, render distance, fog,
  light/mipmap tunables, fly-mode stress runs, FLYMET glossary
- `docs/audio.md` — sound pipeline, music/SFX runtime, audio env vars
- `docs/blocks.md` — block/texture JSON, importer, shapes, block world
- `docs/items-crafting.md` — items, drops, dropped-item entities, recipes,
  crafting UI
- `docs/mobs.md` — mob sim/AI, models/skins, spawner, persistence
- `docs/entities.md` — block bodies (falling blocks/TNT), arrows, and
  multiplayer entity sync
- `docs/multiplayer.md` — wire protocol, session handshake, chunk diffs,
  chest sync, world clock, simulation authority (chunk OWNER simulates
  block updates), timer handoff, the add-block-behaviour checklist
- `docs/chat.md` — chat box, slash commands, name/whisper routing
- `docs/redstone.md` — redstone power model, mechanisms, the
  block-update event queue
- `docs/fluids.md` — water/lava flow sim, levels in rotation bits,
  lava reactions, buckets
- `docs/persistence.md` — `~/.repgame` layout, chunk/chest/mob/item
  files, `player.dat`/`world.dat`
- `docs/lighting.md` — light model: packed volume, skylight columns,
  BFS propagation, uploads
- `docs/chunks.md` — chunk torus, lifecycle, load/light/mesh/draw
  pipeline, parking
- `docs/player.md` — key bindings, movement physics, collision,
  mining/placement, game modes
- `docs/ui.md` — `RepGameState::ui`, inventory panels, chest/crafting
  UI, overlays
- `docs/models.md` — flat worlds, model voxelizer, `make car`
- `docs/dimensions.md` — overworld/nether bands in chunk-y, dimension
  profile, portals, cross-dimension filtering
- `docs/weather.md` — weather state machine/effects, procedural sky dome,
  WEATHER sync + persistence
- `docs/CONTROL.md` — 2009scape cache streaming bridge protocol, voxel
  mapping and runtime setup
- `docs/mapgen.md` — terrain generation: generator selection, multi-backend
  dialect, legacy vs new fields, structures, editing gotchas
- `docs/env-vars.md` — table of every `REPGAME_*` variable
- `docs/debug-tools.md` — `rep-dbg` results model (`results.jsonl` records,
  `result.json` schema), subcommands, recipes
- `docs/mcp.md` — the opt-in MCP agent attach server: `--mcp` shim, socket
  protocol, `/mcp` commands, tools, undo journal
- `docs/lighting-thread-plan.md` — lighting worker/queue design notes
- `docs/bridge-appimage-plan.md` — planned move of the live bridge
  AppImage's launch into RepGame's scene-server launcher

## Skills index

- `ui-layout` — add/move/debug UI panels through the shared Clay layout pass
- `mp-test` — run/extend/debug the multiplayer e2e harness (`make mp-test`)
- `capture` — deterministic screenshots, capture diffs, WASM capture,
  fly/walktest stress runs
- `add-content` — add a block, item or recipe (the blocks-import pipeline)
- `add-mob` — add a mob type (mobs-import pipeline)
- `bridge-block-mapping` — adjust how 2009scape cache terrain/locs map to
  RepGame blocks (`src/common/bridge/voxelize_*.cpp`, docs/CONTROL.md)
- `debug-tools` — `tools/rep-dbg` structured runs, results.jsonl/result.json
  queries, `--rev` worktrees
- `repgame-ai-listen` — listen on the repgame MCP server and handle in-game `/ai`
  prompts (next_request → build → finish_request loop, docs/mcp.md)
- `deploy-check` — build + verify everything `make deploy` ships (windows,
  android, wasm, AppImage, …) without rsyncing; platform build-break fixes

## Doc upkeep

When behaviour, a make target or an env var in a subsystem changes, update
the matching `docs/*.md` / skill in the same change. Prefer pointing at
code (file/symbol) over restating volatile numbers.
