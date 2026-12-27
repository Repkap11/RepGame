# Environment variables

Every `REPGAME_*` variable read in `src/`/`include/` (plus the
WASM URL-param seam). Reads go through the typed helpers in
`include/common/utils/env_config.hpp` (`env_is_set`, `env_bool`,
`env_int`, `env_long`, `env_float`, `env_double`, `env_str`) — don't add
new `getenv` calls. The capture/fly/walktest harness variables are parsed
once at startup into `RunPolicy` (`include/common/harness/run_policy.hpp`,
`src/common/harness/run_policy.cpp`); production code reads the policy,
not the environment. On WASM every `REPGAME_*` URL query parameter becomes
an environment variable (`src/wasm/index.js` `preRun` copies them into
Emscripten's `ENV`), so all of these work as `?REPGAME_FOO=...` there.
"Platforms" lists where the variable is actually read; unset vars elsewhere
are silently ignored. Deeper prose lives in the linked doc — this table is
the index, not the reference.

| Variable | Default | Platforms | Effect | Details |
|---|---|---|---|---|
| `REPGAME_2009SCAPE` | unset | linux | `unix:/path.sock` streams 2009scape scene zones from `rt4-export-scene --serve` instead of procedural terrain; columns no fetched zone covers get a flat sandstone floor (top cell at `RT4_FLAT_Y`, default `RT4_BASE_Y`) instead of normal mapgen. Also disables all per-chunk persistence (`chunk_io_enabled` off — edits are ephemeral) and local mob spawning (`MobManager::bridge_mode`) | docs/CONTROL.md |
| `REPGAME_2009SCAPE_SERVER` | unset | linux/android | path to an `rt4-export-scene` binary RepGame spawns as a child at `RepGame::init` — RepGame binds the unix socket itself (at `REPGAME_2009SCAPE`'s `unix:` path if set, else an auto runtime-dir path it exports), hands it to the child as `fd:3` with a parent-death pipe on `fd:4`, and respawns it if it dies | docs/CONTROL.md |
| `REPGAME_2009SCAPE_CACHE` | unset | linux/android | cache source handed to the spawned server: a directory becomes `--cache-dir`, a regular file `--cache-manifest`; omitted when unset (the server then uses its own default lookup) | docs/CONTROL.md |
| `REPGAME_2009SCAPE_LIVE` | unset | linux | `unix:/path.sock` polls the live scene from `rt4-drive --scene-live` and mirrors dynamic loc changes (doors, trees, rocks…) into the world as edits; static locs come from `REPGAME_2009SCAPE` | docs/CONTROL.md |
| `REPGAME_ASYNC_REMESH` | 1 | client | server chunk-diff remeshing on terrain workers (all-or-nothing per component); `0` = synchronous render-thread remesh. Forced off with no worker threads (WASM without pthreads) | docs/chunks.md |
| `REPGAME_AUDIO` | on (when built with audio) | all | `0` disables all audio; also a build-time switch (`REPGAME_AUDIO=0` compiles the stub; default 0 when `sounds/` is absent) | docs/audio.md |
| `REPGAME_BLOCK_WORLD` | off | all | `1` runs the block world debug mode (no terrain/mobs/persistence/network) | docs/blocks.md |
| `REPGAME_CAPTURE` | unset | all | `"x,y,z,yaw,pitch[,flags];..."` — presence enables capture mode | capture skill |
| `REPGAME_CAPTURE_ANOMALY` | off | all | `1` scans each display frame for isolated bright outliers; `2` also scans scene alpha (heavy) | capture skill |
| `REPGAME_CAPTURE_CAMERA` | first | all | `first|back|front` — third-person camera for capture shots; default keeps capture output first-person | docs/player.md |
| `REPGAME_CAPTURE_PERIODIC` | off | all | `n`: dump all FBO attachments + display every n frames | capture skill |
| `REPGAME_CAPTURE_QUALITY` | 1 (MEDIUM) | all | draw quality `0..3` during captures | capture skill |
| `REPGAME_CAPTURE_SETTLE` | 60 | all | consecutive idle ticks required before shooting a view | capture skill |
| `REPGAME_CAPTURE_TIME` | noon (`DAY_LENGTH_TICKS/4`) | all | world_time in ticks during captures | capture skill |
| `REPGAME_CAPTURE_TIMEOUT` | `30 * UPS_RATE` | all | max ticks per view before shooting anyway | capture skill |
| `REPGAME_CAPTURE_VIEW_TICKS` | 0 (idle-settle) | all | `n>0`: views after the first shoot exactly n ticks after the camera jump | capture skill |
| `REPGAME_CHUNK_DIFF_GATE` | 1 | client | `0` disables the multiplayer settle gate: generated chunks finalize immediately and late diffs apply on top of visible terrain | docs/multiplayer.md |
| `REPGAME_CRASH_BACKTRACE` | off | desktop (SDL3) | presence installs SIGSEGV/SIGBUS/SIGABRT handlers printing the fault address + `backtrace_symbols_fd` to stderr, then re-raises | — |
| `REPGAME_DISPLAY` | primary | desktop (SDL3) | 0-based index into the SDL display list; invalid values warn and fall back to primary | — |
| `REPGAME_FACE_GROW_PX` | 0.125 (`CHUNK_FACE_GROW_PX`) | all | screen-space face grow in pixels | docs/rendering.md |
| `REPGAME_FLY` | unset | all | `"x,y,z,yaw,pitch[,speed]"` — scripted no-clip flight; presence enables fly mode | docs/rendering.md |
| `REPGAME_FLY_FLY_TICKS` | -1 (until `FLY_TICKS`) | all | flight duration in ticks, then the camera holds its final position | docs/rendering.md |
| `REPGAME_FLY_METRICS` | 1 | all | FLYMET telemetry cadence in ticks | docs/rendering.md |
| `REPGAME_FLY_RD` | unset | all | `"tick:radius,tick:radius"` render-distance schedule during flight | docs/rendering.md |
| `REPGAME_FLY_SETTLE` | 0 (fly immediately) | all | consecutive idle loader/light ticks required before the flight begins | docs/rendering.md |
| `REPGAME_FLY_SETTLE_TIMEOUT` | `30 * UPS_RATE` | all | give up waiting for settle after this many ticks | docs/rendering.md |
| `REPGAME_FLY_TICKS` | 0 (run forever) | all | exit at fly tick n via the normal cleanup path | docs/rendering.md |
| `REPGAME_FOG_RANGE` | 96 | all | width of the distance-fog band in blocks (capped at 38% of render distance) | docs/rendering.md |
| `REPGAME_GIT` | unset | all | `<sha>` stamped into the `REPGAME_RESULTS` header record (set by rep-dbg) | docs/debug-tools.md |
| `REPGAME_IMGUI` | `player.dat` `show_imgui` (else 0, `SHOW_IMGUI`) | desktop | initial state of the ImGui debug overlay; overrides the saved value ('g' toggles at runtime). rep-dbg sets `0` so run screenshots are overlay-free — `--env REPGAME_IMGUI=1` opts back in | docs/ui.md |
| `REPGAME_IMGUI_TUNE` | 0 | desktop | `1` makes the ImGui overlay interactive while the cursor is free and shows the water and held-pose tuning controls (first-person + avatar/bow) | docs/ui.md |
| `REPGAME_ITEM_TEST` | unset | all | `"name,x,y,z[,count][;...]"` deterministic non-persistent item spawns at init | docs/items-crafting.md |
| `REPGAME_LIGHT_CLAIM_RADIUS` | 1 | all | `1..4`: Chebyshev claim-conflict radius between light-job center columns | docs/rendering.md |
| `REPGAME_LIGHT_MIPMAPS` | 1 | all | `0`/`1`: mipmapped light volume vs flat RG8 volume | docs/rendering.md |
| `REPGAME_LIGHT_SMOOTH` | unset | all | `0`/`1`: force the Shadows quality mode (overrides the pause-menu setting) | docs/lighting.md |
| `REPGAME_LIGHT_SMOOTH_RADIUS` | 5 | all | chunk radius around the camera that gets upload smoothing under "Shadows: Smoother"; outside it textures upload the raw field | docs/lighting.md |
| `REPGAME_LIGHT_VERIFY` | 0 | desktop | `1`: in fly mode, verify the light field, halo mirrors and uploaded textures at settle and after the post-flight hover drains; `2`: hover check only (the settle check stalls the main loop for seconds and skews flight timing); logs mismatches | docs/lighting.md |
| `REPGAME_LIGHT_WORKERS` | 4 | all | `1..8`: light worker pool size | docs/rendering.md |
| `REPGAME_MIN_AMBIENT` | unset | all | absolute light floor 0..1 (caves not pure black); overrides the `cave_ratio` fraction set by the pause-menu Cave Brightness row until a Cave button clears it | docs/rendering.md |
| `REPGAME_MOBS` | on | all | `0` disables local mobs (spawn/sim/persistence), not remote players | docs/mobs.md |
| `REPGAME_MOB_SPAWNER` | on | all | `0` disables only the night spawner | docs/mobs.md |
| `REPGAME_MOB_TEST` | unset | all | `"type,x,y,z,yaw[,pitch[,sneak[,item]]][;...]"` deterministic mob spawns; disables natural spawn + mob-file loading | docs/mobs.md |
| `REPGAME_MOB_WORLD` | unset | all | `"<count>[,ai=0\|1][,max=N][,type...]"` runs the mob stress world (implies the block world's no-terrain/disk/network mode; walled arena, population held at the target) | docs/mobs.md |
| `REPGAME_MCP` | unset | linux/arm/steamframe | `1` starts the MCP agent listener at startup (does NOT persist `mcp_enabled` — only `/mcp on` writes player.dat) | docs/mcp.md |
| `REPGAME_MCP_SOCKET` | `$XDG_RUNTIME_DIR/repgame-mcp.sock` else `/tmp/repgame/mcp-<uid>.sock` | linux/arm/steamframe | unix socket path override for the game listener and the `--mcp` shim (tests use this) | docs/mcp.md |
| `REPGAME_MOUSE_SMOOTHING_MS` | `MOUSE_SMOOTHING_MS` (20) | client | time constant of the exponential mouse-look smoothing; `0` applies raw deltas | docs/player.md |
| `REPGAME_MP_CTL` | unset | all | append-only command file drained each tick (mp-test seam) | mp-test skill |
| `REPGAME_MP_DUMP` | unset | all | JSONL dump path; presence enables the mp-test client harness | mp-test skill |
| `REPGAME_MP_DUMP_EVERY` | 5 | all | state-dump cadence in ticks | mp-test skill |
| `REPGAME_MPLOAD_TRACE` | off | all | `1` prints `MPLOAD` timing lines for multiplayer chunk-diff load-in (client + server) | docs/multiplayer.md |
| `REPGAME_MSAA` | on (4x) | WASM | `0` requests a non-antialiased WebGL context | capture skill |
| `REPGAME_DEBUG_CRASH` | unset | all | `segv|abort[@tick]` — deliberate crash inside `RepGame::tick` at the first tick `>= @tick`; no `@tick` crashes on the first tick. A debug-tools self-test hook for `rep-dbg --gdb` and the sanitizer builds | docs/debug-tools.md |
| `REPGAME_DEBUG_DEBRIS` | unset | all | presence logs every `World::spawn_block_debris` call (pos, prev block, new block, particle count) to stdout — every debris burst funnels through that one function | — |
| `REPGAME_MUSIC` | on | all | `0` mutes music only (SFX still play) | docs/audio.md |
| `REPGAME_MUSIC_GAP` | 240 | all | max seconds between tracks; gap uniform in `[gap/4, gap]`, `0` = continuous | docs/audio.md |
| `REPGAME_MUSIC_VOLUME` | 0.5 | all | linear music gain 0..1; overrides `player.dat`'s `music_volume` when set | docs/audio.md |
| `REPGAME_NET_TIMEOUT_SECONDS` | 20 | client + server | app-level liveness: a HEARTBEAT fills any 5s outbound-quiet gap, and this much inbound silence declares the peer dead (server reaps the fd, client drops the connection); `0` disables both — e.g. for long debugger pauses | docs/multiplayer.md |
| `REPGAME_NET_TRACE` | off | client + server | `1` logs `net_in`/`net_out` at the transport funnels with wire names from the codec table | docs/multiplayer.md |
| `REPGAME_NET_WHY` | off | client | set → `net_why:` tallies of mob `ENTITY_STATE` emit reasons (keyframe/drift/vel/yaw/aux/crossing) every ~5 s | docs/entities.md |
| `REPGAME_NIGHT_AMBIENT` | 0.20 | all | moonlight floor on the daylight factor 0..1; overrides the `player.dat` value set by the pause-menu Night Brightness row | docs/rendering.md |
| `REPGAME_NO_HIP` | unset | desktop (HIP builds) | forces the CPU path for all HIP GPU work | docs/rendering.md |
| `REPGAME_NO_HIP_MAPGEN` | unset | desktop (HIP builds) | forces CPU terrain mapgen only | docs/mapgen.md |
| `REPGAME_NO_HIP_MESH` | unset | desktop (HIP builds) | forces CPU meshing only | docs/rendering.md |
| `REPGAME_NO_WEBGPU_MAPGEN` | unset | WASM | disables the WebGPU mapgen half of the backend | docs/mapgen.md |
| `REPGAME_NO_WEBGPU_MESH` | unset | WASM | disables the WebGPU mesh half of the backend | docs/rendering.md |
| `REPGAME_OCCLUSION` | 1 | all | `0` disables the hardware occlusion-culling probe pass | docs/rendering.md |
| `REPGAME_PORT` | 25566 | all | server port override (read in `RepGame::init` when a hostname is given) | mp-test skill |
| `REPGAME_RENDER_DISTANCE` | `RENDER_RADIUS_DEFAULT` | all | initial horizontal render distance in chunks (`1..RENDER_RADIUS_MAX`); overrides the `player.dat` value | docs/rendering.md |
| `REPGAME_PROFILE` | 0 | all | `1` enables the `PROFILE_SCOPE` per-tick timers; each metric record gains a `"prof"` block (`src/common/utils/profile.cpp`) | docs/debug-tools.md |
| `REPGAME_RESULTS` | unset | all | JSONL event-stream path (header/metric/event/probe/assert/summary records); presence enables the results writer | docs/debug-tools.md |
| `REPGAME_RESULTS_EVERY` | 20 | all | metric record cadence in ticks | docs/debug-tools.md |
| `REPGAME_SCREENSHOT_TICK` | 0 (off) | all | request a framebuffer screenshot on tick n (`./screenshots/`); only consulted under `REPGAME_WALKTEST` | capture skill |
| `REPGAME_SCRIPT` | unset | all | path to a `.rds` scripted-scenario file: one debug command per line, run one per tick until a blocking command stalls (set by rep-dbg `script`) | docs/debug-tools.md |
| `REPGAME_SCRIPT_KEEP` | 0 | all | `1` keeps the game running (camera released) after the script ends instead of exiting | docs/debug-tools.md |
| `REPGAME_SERVER_DIFF_CACHE_MB` | 16 | server | byte budget (MB) for the LRU of encoded `CHUNK_DIFF_RESULT` payloads; `0` disables the cache | docs/multiplayer.md |
| `REPGAME_SERVER_DIFF_CACHE_MAX` | 65536 | server | hard entry cap for the diff payload cache (bounds per-entry bookkeeping) | docs/multiplayer.md |
| `REPGAME_SERVER_DIRTY_CELLS_MAX` | 200000 | server | max unsaved block-edit cells held in `world_cache`; beyond it the least-recently-edited chunks persist+evict early (`0` = persist every edit immediately) | docs/multiplayer.md |
| `REPGAME_SFX_VOLUME` | 1.0 | all | linear SFX gain 0..1; overrides `player.dat`'s `sfx_volume` when set | docs/audio.md |
| `REPGAME_SPAWN_OVERLAY` | `player.dat` `spawn_overlay` (else 0) | all | `1` forces the Spawn Marks overlay on (captures); while on it also forces the raw light upload over `REPGAME_LIGHT_SMOOTH` | docs/rendering.md |
| `REPGAME_TELEPORT` | unset | all | `"x,y,z,angle,sprint,spin_deg_per_tick[,pitch[,walk]]"` — teleport on tick 1 then hold forward (`walk=0` pans in place); only consulted under `REPGAME_WALKTEST` | capture skill |
| `REPGAME_TEX_MIPMAPS` | 1 | all | `0` restores NEAREST minification of the block atlas | docs/rendering.md |
| `REPGAME_TRANSLUCENT_AFTER_WATER` | `split` | all | `split` splits the translucent pass per-fragment at the sea-level water plane (far side before water, camera side after; exact for sea water); `1` draws it all after water; `0` draws it all before water (old order). Ignored when `REPGAME_TRANSLUCENT_BLEND=legacy` | docs/rendering.md |
| `REPGAME_TRANSLUCENT_BLEND` | `alpha` | all | `legacy`/`alpha`/`multiply`: translucent-pass (stained glass, ice, ...) compositing — `legacy` = old depth-writing behaviour, `alpha` = no depth writes, `multiply` = order-independent colour-filter blend | docs/rendering.md |
| `REPGAME_VALIDATE_INSTANCES` | off | all | when set, sanity-check every BlockCoords instance before GPU upload | docs/rendering.md |
| `REPGAME_VR` | on (OpenXR builds) | OpenXR | `0` disables VR entirely | docs/vr.md |
| `REPGAME_VR_MIRROR` | 1 desktop / 0 Steam Frame | OpenXR | blit eye 0 to the desktop window | docs/vr.md |
| `REPGAME_VR_QUALITY` | 0 (LOW) | OpenXR | world draw quality in VR `0..3` | docs/vr.md |
| `REPGAME_VR_RENDER_SCALE` | 1.0 | OpenXR | per-eye resolution scale (clamped to runtime max) | docs/vr.md |
| `REPGAME_VR_SMOOTH_TURN` | 0 (snap) | OpenXR | smooth turn rate in deg/sec | docs/vr.md |
| `REPGAME_VR_SNAP_DEGREES` | 30 | OpenXR | snap-turn angle | docs/vr.md |
| `REPGAME_VR_UI_DIST` | 1.0 | OpenXR | UI quad distance in meters | docs/vr.md |
| `REPGAME_VR_UI_WIDTH` | 1.0 | OpenXR | UI quad width in meters | docs/vr.md |
| `REPGAME_WALKTEST` | unset | all | when set: scripted forward walk each tick + `WT ...` movement logging to stderr | capture skill |
| `REPGAME_WALKTEST_TICKS` | 0 (run forever) | all | quit after n ticks through the normal exit path (walktest only) | capture skill |
| `REPGAME_WATER_DARKEN` | 0.10 | all | initial water-surface rgb darkening amount, clamped to 0..1; live-tunable in the ImGui Water controls | docs/rendering.md |
| `REPGAME_WATER_DISTANCE_START` | 0 | all | initial start of the water-surface distance-effect ramp in blocks; live-tunable in the ImGui Water controls | docs/rendering.md |
| `REPGAME_WATER_DISTANCE_END` | 30 | all | initial end of the water-surface distance-effect ramp in blocks; live-tunable in the ImGui Water controls | docs/rendering.md |
| `REPGAME_WATER_DISTANCE_DARKEN` | 0.35 | all | initial extra water-surface rgb darkening over the configurable camera-distance ramp while not underwater, clamped to 0..1; live-tunable in the ImGui Water controls | docs/rendering.md |
| `REPGAME_WATER_DISTANCE_OPACITY` | 0.75 | all | initial extra water-surface opacity over the configurable camera-distance ramp while not underwater, clamped to 0..1; live-tunable in the ImGui Water controls | docs/rendering.md |
| `REPGAME_WATER_FOG` | 0 | all | initial geometric water-fog state; `1` restores legacy dry-camera submerged-leg fog while normal fog always remains underwater, as does the underwater wash/tint; live-tunable in the ImGui Water controls | docs/rendering.md |
| `REPGAME_WATER_OPACITY_BOOST` | 0.20 | all | initial mix of water-surface alpha toward opaque, clamped to 0..1; live-tunable in the ImGui Water controls | docs/rendering.md |
| `REPGAME_WEATHER` | unset | all | `<clear|cloudy|overcast|rain|thunderstorm>` forces+freezes that weather kind (overrides server snaps); capture mode pins `clear` when unset | docs/weather.md |
| `REPGAME_WEBGPU` | 0 | WASM | `1` opts into the WebGPU terrain-gen/mesh backend | docs/rendering.md |
| `REPGAME_WINDOW_MSAA` | on (`MSAA_SAMPLES`) | desktop (SDL3) | `0` requests a non-multisampled window | docs/rendering.md |
| `REPGAME_WINDOW_SIZE` | fullscreen | desktop (SDL3) | `"WxH"` opens a windowed window at that size; under `SDL_VIDEODRIVER=offscreen` it also sets the drawable size, so rep-dbg `screenshot` is faithful at any aspect (pair with the `resize` verb for mid-run layout checks) | docs/debug-tools.md |

Non-`REPGAME_*` env seams used by tests: `SDL_VIDEODRIVER=offscreen` +
`SDL_AUDIODRIVER=dummy` for headless runs (the dummy audio driver keeps test
runs from playing music/sfx).

Compile-time tunables that are NOT env vars (`#define`s at the top of
`src/shaders/chunk_fragment.glsl`): `LIGHT_LOD_BIAS` / `LIGHT_FAR_AO` /
`LIGHT_FAR_OCC` and `CUTOUT_FADE_START` / `CUTOUT_FADE_END` — see
docs/rendering.md.
