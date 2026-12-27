# Platform builds, packaging and deploy targets

Everything here is a `make` target. The everyday Linux build/run/test
targets are in `AGENTS.md`; this file covers the other platforms and the
packaging/deploy plumbing. Internal helper targets (`*_build` dirs,
`imgui_build`, `entt_build`, `packages`, `install`, `vars`, `nothing`,
file-level `out/...` rules) are omitted on purpose.

## Linux extras

- `make linux-deploy` — rsync the release binary to repkap11.com's website
  dir. `make deploy` builds the portable AppImage and rsyncs it instead
  (see AppImage below).
- `make linux-run2` — build and launch against `www.repkap11.com` with the
  `WORLD_DEBUG` world (second client alongside `linux-run`).
- Linux build knobs: `LINUX_CXX` (compiler), `LINUX_USE_LLD`, `LINUX_LTO`
  (thin LTO on the Release build via `REPGAME_LTO`/`CMAKE_INTERPROCEDURAL_OPTIMIZATION`,
  default 1 — `make linux LINUX_LTO=0` disables it). With clang+lld a ThinLTO
  cache under `<build dir>/thinlto-cache` makes incremental release relinks
  cheap (wiped by clean-linux); the gcc flatpak path gets no cache.
- `make player` — delete `~/.repgame/$(WORLD)/player.dat`.
- Window icon: `repgame_set_window_icon` in `src/linux/RepGameSDL3.cpp`
  decodes the embedded `window_icon` blob (`bitmaps/icons/icon_512.png`,
  the Android launcher icon) and calls `SDL_SetWindowIcon` — shared by all
  SDL3 desktop builds (linux/arm/steamframe/windows). On GNOME/Wayland
  `SDL_SetWindowIcon` is ignored, so the same file also calls
  `SDL_SetAppMetadata("RepGame", nullptr, "com.repkap11.repgame")`: the
  shell matches the window's app_id (X11 WM_CLASS) to a same-named
  `.desktop` file to find the icon. Both the flatpak and the AppImage
  ship `com.repkap11.repgame.desktop` + a `com.repkap11.repgame.png`
  icon under hicolor/512x512/apps for that reason.
- Icons are generated from the game's block textures by `tools/icons/`:
  `export_desktop.py` writes `bitmaps/icons/*` + the legacy Android
  `mipmap-*/ic_launcher.png` (the adaptive icon below, cropped to its
  visible area with rounded-square corners); `perspective.py export` writes the shipped
  Android 8+ adaptive layers (`mipmap-*/ic_launcher_background/
  _foreground.png`, wired by `mipmap-anydpi-v26/ic_launcher.xml`): the
  grass block under a perspective camera (3 block-widths away, front
  corner centred) with straight-on REP/GAME. Alternatives: `flat.py
  export` (same lettering over an isometric block) and
  `export_adaptive.py [zoom] [shift] [stretch]` (lettering projected onto
  the side faces); each script alone renders a comparison sheet. Previews go to
  `/tmp/repgame/icon_ideas/` (`make_icons.py` alone renders the concept
  sheets there). The 2009scape bridge APK overrides both adaptive layers
  (`android/app/src/bridge/res/mipmap-*/`): `export_bridge.py` splits the
  shipped icon diagonally, keeping the grass and REP/GAME text in the
  top-left half and putting the 2009scape star (from the sibling
  `../2009scape-client-rs`) in the bottom-right half; rerun it after
  re-exporting the main icon.
- `make bedrock_samples_build` — clone Mojang's bedrock-samples (pinned
  `BEDROCK_SAMPLES_TAG`) into `bedrock-samples/` (git-ignored); the input
  to `make blocks-import` / `make mobs-import` (see docs/blocks.md).
- `make sounds-prebuilt` — convert every manifest sound into
  `prebuilt/sounds/` on the host; `make flatpak` consumes these (its
  sandbox has no ffmpeg).
- `make hip` / `make cuda` — compile the GPU mapgen/mesh objects (cmake
  custom commands around hipcc/nvcc — cmake/RepGameGpu.cmake — driven from a
  GPU-only configure in `$(LINUX_OUT)/cmake-gpu`). Debug client builds compile
  only compute_75 (CUDA) / gfx12-generic (HIP); Release and `make gpu-prebuilt`
  keep the full arch lists.
  `make hip-install` installs the HIP toolchain.
- `make clean` / `make clean-<platform>` — remove `out/` trees
  (`clean-linux`, `clean-android`, `clean-arm`, `clean-appimage`,
  `clean-bitmaps`, `clean-cuda`, `clean-flatpak`, `clean-hip`,
  `clean-openxr`, `clean-server`, `clean-sounds`, `clean-steamframe`,
  `clean-wasm`, `clean-windows`).

## ARM build (aarch64 board, GLES/Wayland)

Cross-compiles the Linux client for an aarch64 board (PowerVR GLES 3.2,
Weston; device now runs Ubuntu 24.04) using a Yocto SDK on the host. `REPGAME_GLES` selects the GLES port:
GLES headers instead of glew, an ES 3.2 context, `glTexStorage2DMultisample`
resizes + `glCopyImageSubData` for the depth snapshot, and its own even
smaller chunk radii (`CHUNK_RADIUS_XZ` 6, default 1 — below the
Android/WASM small torus) since the AXM-8-256 is a weak GPU.
SDL3 is built static from source under `out/arm-sdl3` with the SDK toolchain.
Compile is CMake (`REPGAME_PLATFORM=arm`, toolchain
`cmake/toolchains/arm.cmake` driven by `ARM_SDK`); arm.mk is the task runner,
so arm can be built in the same invocation as other platforms (e.g.
`make linux arm`).

- `make arm` / `make arm_debug` — release/debug binaries in `out/arm/`.
- `make arm-sdl3` — (re)build the static SDL3.
- `make arm-deploy` — rsync the release binary to `$(ARM_DEVICE):$(ARM_DEPLOY_DIR)`.
- `make arm-run` / `make arm_debug-run` — deploy + run over ssh.
- Overrides: `ARM_SDK` (Yocto SDK path), `ARM_DEVICE` (default
  `ubuntu@renesas-v4h`), `ARM_DEPLOY_DIR`, `ARM_SDL3_VERSION`.
- Running over ssh needs Wayland env vars:
  `XDG_RUNTIME_DIR=/run/user/1000 WAYLAND_DISPLAY=wayland-1`.
- GPU on the Ubuntu image (`libpvr1-v4h`): the proprietary GLES stack lives
  in `/usr/lib/aarch64-linux-gnu/pvr` and is NOT registered with glvnd, so a
  plain run loads Mesa — Zink rejects the PowerVR Vulkan device
  (`fillModeNonSolid`) and you get llvmpipe. `arm-run`/`arm_debug-run` set
  `LD_LIBRARY_PATH` to the pvr dir (same thing the image's `pvr-run` wrapper
  does); check the `Using OpenGL Renderer` log line — `PowerVR A-Series
  AXM-8-256` means GPU, `llvmpipe` means Mesa. On the Yocto BSP the pvr libs
  were the system default so no wrapper was needed.
- The device has no working DNS, so `arm-run`'s public-server connect fails —
  use `arm_debug-run` (single-player) or plain ssh.

## Steam Frame build (aarch64, GLES, OpenXR)

Cross-compiles the Linux client for the Steam Frame (aarch64, GLES) against a
pinned Steam Runtime 3 ARM64 sysroot. The sysroot snapshot is
`3.0.20260602.240810` (`com.valvesoftware.SteamRuntime.Sdk-arm64-sniper-sysroot`)
— later steamrt3 snapshots publish no arm64 images, so `SF_SNAPSHOT` should not
be bumped blindly. A host `wayland-scanner` 1.18 is built to match the sysroot's
wayland version. SDL3 and the OpenXR loader are linked static; the makefile
verifies the result is glibc ≤ 2.31 and pulls no `libstdc++`/`libgcc_s`.
Compile is CMake (`REPGAME_PLATFORM=steamframe`); the SDL3/OpenXR/RepGame
builds share the checked-in `cmake/toolchains/steamframe.cmake`.

- `make steamframe` / `make steamframe_debug` — `out/steamframe/<release|debug>/RepGame`.
- `make steamframe-dist` — `out/steamframe/dist/RepGame` upload payload.
- Deploy: upload `out/steamframe/dist` with the SteamOS Devkit Client, runtime
  "Steam Linux Runtime 3.0 ARM64 (Sniper)", start command
  `RepGame World1 repkap11.com`.
- Overrides: `SF_SNAPSHOT`, `SF_SYSROOT_DIR`, `SF_SDL3_VERSION`, `SF_OPENXR=0`.
- `make steamframe-sysroot` / `make steamframe-sdl3` / `make clean-steamframe-deps`
  — fetch the sysroot, (re)build SDL3, wipe both.
- `make openxr-host` / `make openxr-steamframe` — static OpenXR-SDK 1.1.63
  loader installs under `out/openxr-{host,steamframe}/install`.

## WASM

- `make wasm` — Emscripten build into `out/wasm/delivery/` (needs emsdk —
  `make emsdk_build` clones it into `emsdk/`; override with
  `EM_ROOT` or `EMSDK_VERSION`. `make wasm-install` installs the
  host packages). Compile/link is CMake (`REPGAME_PLATFORM=wasm`, emsdk's
  Emscripten.cmake); the WASMFS preload is staged under `out/wasm/cmake/fs`.
- `make wasm-start-server` — serve `out/wasm/delivery` on :8080 via
  `wasm_server.py` (COOP/COEP headers for SharedArrayBuffer). `index.js`
  skips loading the game when the page isn't cross-origin isolated
  (embedded previews/iframes can never be) and points at a dedicated tab
  or the missing headers instead of hitting the SAB abort.
- Startup screen: the play button starts disabled ("Loading RepGame…")
  and `onModuleReady` enables it. Until then `#load_area` shows a progress
  bar driven by `Module.setStatus`, which the file packager calls with
  `RepGame.data` byte progress. The wasm download and runtime init have no
  byte count, so those phases sweep the bar instead. `Module.onAbort`
  reports load failures.
- `make wasm-run` — build + open in Chrome (`WASM_START_COMMAND`).
- `make wasm-deploy` — rsync `out/wasm/delivery/` to repkap11.com.
- Touch: `input.touch_ui` defaults on for `matchMedia('(pointer: coarse)')`
  (override with `?touch=0|1`). SDL finger events forward to the shared
  `TouchControls` (src/common/touch_controls.cpp); with touch UI on,
  `SDL_HINT_TOUCH_MOUSE_EVENTS=0` suppresses SDL's emulated mouse and
  pointer lock is never requested. With it off, touch degrades to SDL's
  normal emulated mouse.
- Soft keyboard: `index.js` keeps a hidden focusable `<input>`; it is
  focused on `touchend` when `repgame_wasm_wants_text()` reports a text
  capture (chat, sign edit, creative-search focus). `beforeinput`/`input`
  and Enter forward through `repgame_wasm_text`/`repgame_wasm_text_key`.
- Back: the browser back/history path calls `repgame_wasm_back()` →
  `Input::backPressed()` (text field → escape, search → close, else the
  pause menu) instead of exiting the game.

## Windows

- `make windows` — cross-compile `out/windows/RepGame.exe` (CMake
  `REPGAME_PLATFORM=windows`, mingw toolchain
  `cmake/toolchains/windows-mingw.cmake`). The exe is self-contained: SDL3 is
  a static `libSDL3.a` built from the release tarball (`make windows-sdl3`,
  `WINDOWS_SDL3_VERSION`) and `-static` links libgcc/libstdc++/winpthread, so
  it only imports DLLs that ship with Windows. A generated `repgame.rc` embeds
  `bitmaps/icons/icon.ico` (the multi-size render of the Android launcher
  icon) so the .exe itself has the icon in explorer and the taskbar.
- `make windows-run` — run the exe under wine against www.repkap11.com
  (`WORLD`), like `linux-run`. Multiplayer works: the client shares the Linux socket
  transport (`src/linux/multiplayer.cpp` over
  `include/common/net/socket_compat.hpp`, ws2_32).
- Launch: `RepGame.exe <World> <host>` (host optional); with no args it
  defaults to World1 on www.repkap11.com, a world alone is single-player.
- `make windows-deploy` — rsync the exe to repkap11.com.

## Android

- `make android` / `make android_debug` — Gradle APK build; shaders,
  bitmaps and fonts embed in libRepGameAndroid.so as blobs like the
  desktop platforms (android/app/CMakeLists.txt reuses
  `cmake/RepGameBlobs.cmake`).
- `make android-run` / `make android_debug-run` — install to a device over
  adb and tail logcat.
- `make android-deploy` — rsync the release APK to repkap11.com.
- Gradle has two product flavors (`flavorDimensions "app"` in
  android/app/build.gradle). `normal` is the ordinary app
  (`com.repkap11.repgame`); all the targets above build/install it
  (`assembleNormalRelease`, `installNormalRelease`, …, output in
  `apk/normal/release/`). `bridge` is the offline 2009scape terrain app
  (`com.repkap11.repgame.scape`, label "RepGame 2009scape", arm64-v8a
  only, minSdk 26), which installs next to the normal app. It streams
  cache scenes only, with no RepGame server, no 2009scape login or live
  mirror, and no mobs — the Android equivalent of `make linux-bridge-run`.
  - `make android-bridge` / `android-bridge_debug` /
    `android-bridge-run` / `android-bridge_debug-run`.
    `android-bridge-stage` cargo-builds the `rt4-export-scene` binary
    (`-p rt4-app --bin rt4-export-scene` in `RT4_DIR`, default
    `../2009scape-client-rs`) for aarch64-linux-android with the NDK
    clang linker. Needs `rustup target add aarch64-linux-android`. It
    then copies the cache (`main_file_cache.*` + `xteas.json`) into
    `out/android-bridge/assets` and the binary as
    `out/android-bridge/jniLibs/arm64-v8a/librt4_export_scene.so` — the
    `lib*.so` name is what makes the APK extract it into
    nativeLibraryDir, where exec works.
  - The cache entries must be STORED in the APK
    (`androidResources.noCompress` lists dat2/json/idx0..idx255).
    `start_bridge_scene_server` in src/android/RepGameAndroid.cpp opens
    each one with `AAsset_openFileDescriptor64` for its (offset, len)
    and resolves the backing APK path via `/proc/self/fd` readlink, then
    writes `<filesDir>/rt4_cache_manifest.txt` — the child reads the
    cache in place through `--cache-manifest` (`CacheSource::Files` in
    offline_scene.rs).
  - The JNI side only sets `REPGAME_2009SCAPE` /
    `REPGAME_2009SCAPE_SERVER` / `REPGAME_2009SCAPE_CACHE` + the `RT4_*`
    scale vars (`RT4_SCENE_CACHE_MB=256`); `repgame.init`'s shared
    launcher (src/common/bridge/scene_server.cpp) binds
    `<filesDir>/r4scene.sock` and fork+execs the child — fork/exec
    because bionic's `posix_spawn` needs API 28 while the bridge
    flavor's minSdk is 26. Logcat tags: `RepGameAndroid`, `rt4scene`
    (per-zone export times).
  - Executing out of nativeLibraryDir needs extracted native libs, so
    the bridge flavor alone sets `useLegacyPackaging` through
    `androidComponents.onVariants` in android/app/build.gradle (the
    normal flavor's packaging is unchanged).
- Input is a thin JNI bridge: `RepGameActivity` installs an
  `OnTouchListener` on the `GLSurfaceView` and forwards every
  `MotionEvent` as `(phase, pointerId, x, y)` through
  `queueEvent(...)` → `touchEvent(...)` → `repgame.touch_event`, so all
  `Input` writes happen on the GL thread. The phase constants in
  `RepGameJNIWrapper` mirror `TouchPhase` (touch_controls.hpp). The
  on-screen controls themselves are the shared C++ `TouchControls`
  (`input.touch_ui` is forced on at init) — there is no Java overlay.
- The system back button queues `Input::backPressed()` on the GL thread
  (text field → escape, creative search → close, else pause-menu toggle).
  Exit is polled once per `onDrawFrame` via `shouldExit()` and finishes
  the Activity on the UI thread.
- Soft keyboard: the renderer polls `wantsText()` once per frame
  (`text_input_active || search_focused`); on an edge the activity
  shows/hides the IME on the UI thread. `RepGameSurfaceView` reports as
  a text editor and its `BaseInputConnection` queues committed text and
  DEL/ENTER onto the GL thread as `text()`/`textKey()` JNI calls feeding
  the same `text_chars`/`text_*` counters as SDL text input (the WASM
  `repgame_wasm_*` bridge is the same shape).
  `windowSoftInputMode=adjustPan` pans the surface so the chat bar stays
  above the keyboard. The touch Chat button toggles the box open and
  closed.
- The engine is init-once (`globalGameState` is process-global): the
  manifest pins `RepGameActivity` to `singleTask` + `configChanges` so
  it isn't recreated, and if a second GL surface still appears in a
  live process `onSurfaceCreated` saves via `cleanup()` and the Java
  side restarts the process (`relaunchProcess`).

## Docker

- `make docker-image` — build the `repgame` image (Ubuntu 24.04, source SDL3,
  HIP + CUDA toolchains).
- `make docker-shell` — shell inside the image with the repo mounted.
- `make docker-run` — build + run the AppImage inside the container
  (X11 forwarded, `--gpus all`).
- `make docker-save` — export the image to `repgame_docker.tar.gz`.

## AppImage / flatpak

- `make appimage-host` / `make appimage-host-run` — host-built AppImage
  (not portable — uses your host's glibc and libs) into `out/appimage`.
- `make appimage-portable` — portable AppImage built inside Docker
  (Ubuntu 24.04, glibc 2.38 floor) into `out/appimage-portable`, using
  separate output dirs so host and Docker artifacts don't clobber each
  other. `make appimage-portable-run` runs it;
  `make appimage-portable-deploy` rsyncs it to repkap11.com (this is what
  `make deploy` does). GPU mapgen ships enabled: CUDA links cudart
  statically and needs only the host's NVIDIA driver. The HIP objects
  bind to src/linux/hip/hip_shim.cpp, which dlopens libamdhip64 at first
  use instead of linking it — HIP-built binaries still launch (CPU
  fallback) with no ROCm install, and the .stamp rule copies the whole
  ROCm runtime set (amdhip64, hsa-runtime64, rocprofiler-register, the
  mandatory code-object manager amd_comgr, drm_amdgpu, numa, elf, zstd,
  bsd, md, ffi, plus libhsakmt on ROCm≤6 builds) into usr/lib, resolved
  via the exe's $ORIGIN/../lib RUNPATH. HIP still needs the host's
  amdgpu/KFD kernel driver (/dev/kfd); with no usable GPU, mapgen falls
  back to the CPU path. The AppImage ships
  `com.repkap11.repgame.desktop` (Exec=RepGame, which `RepGameAppRun`
  reads back) and a matching hicolor icon so the shell can resolve the
  app_id to an icon (see the window-icon bullet above).
- `make appimage-bridge-host` / `make appimage-bridge-portable` — separate
  2009scape bridge AppImages in `out/appimage-bridge` /
  `out/appimage-bridge-portable`. These do not replace the ordinary RepGame
  AppImage: they additionally contain the unified Rust `rt4-bridge` daemon and
  the 2009scape cache from the sibling `../2009scape-client-rs` checkout
  (override with `RT4_DIR`). The Rust daemon is compiled on the host even for
  the portable image because the packaging Docker image has no Rust toolchain;
  only the RepGame binary and AppImage link are built inside Docker. At launch
  `RepGameBridgeAppRun` creates isolated sockets under `/tmp/repgame`, starts
  `rt4-bridge`, waits for the static/control/live sockets, then starts RepGame
  in the single-player `BridgeStream` world. Positional AppImage arguments
  remain RepGame world/host arguments; `RT4_USER`, `RT4_PASS`, `RT4_TCP`,
  `RT4_WS`, the usual `RT4_*` scale variables, and `RT4_BRIDGE_EXTRA_ARGS`
  configure the bridge.
- `make appimage-terrain-host` / `make appimage-terrain-host-run` /
  `make appimage-terrain-portable` / `make appimage-terrain-portable-run` —
  the terrain-only 2009scape AppImages in `out/appimage-terrain` /
  `out/appimage-terrain-portable` (`RepGame2009scape-1-x86_64.AppImage`,
  `com.repkap11.repgame.scape.desktop` like the Android bridge APK). Unlike
  the live `appimage-bridge-*` images these ship `rt4-export-scene` (not
  `rt4-bridge`) in usr/bin plus the cache in usr/share/rt4/cache
  (`appimage-terrain-stage` → `out/rt4-scene-bundle`); there is no daemon to
  orchestrate — `RepGameScapeAppRun` just exports
  `REPGAME_2009SCAPE_SERVER`/`REPGAME_2009SCAPE_CACHE` and execs RepGame in
  `BridgeStream`, and RepGame spawns the scene server as its child through
  the shared launcher (docs/CONTROL.md). The Rust binary is host-built even
  for the portable image (no Rust toolchain in the packaging Docker); only
  the RepGame binary and AppImage link build inside Docker.
  `appimage-terrain-portable-deploy` exists (rsync like the other
  `-deploy` targets) but is not part of `make deploy`.
- `make flatpak` — build + install the flatpak (`flatpak run com.repkap11.repgame`).
  The flatpak `command:` is `flatpak/RepGameRun`, a wrapper like the AppImage's
  AppRun: no args → `RepGameBin World1 repkap11.com` (public server);
  explicit args pass through. `make flatpak-run` runs it. The manifest also
  installs `src/linux/com.repkap11.repgame.desktop` and the hicolor icon
  (`icon_512.png` → `com.repkap11.repgame.png`) so the exported desktop entry
  matches the window's app_id (see the window-icon bullet).
- `make gpu-prebuilt` — compile HIP/CUDA objects + harvest runtime libs in Docker
  into `prebuilt/gpu` (gitignored). `make flatpak` depends on this: the flatpak
  sandbox has no hipcc/nvcc, so its manifest links the prebuilt objects via
  `GPU_PREBUILT_DIR` (see cmake/RepGameGpu.cmake) and installs the runtime libs the
  freedesktop runtime lacks into `/app/lib` (see `flatpak/com.repkap11.repgame.yml`
  for the whitelist — do NOT bundle runtime-provided libs like libdrm_amdgpu,
  they shadow the GL extension's copies and break EGL).
  `gpu-prebuilt-in-docker` is the in-container half of that target.

## Server packaging

- `make server-install` — one-time setup for a server-only host: apt-installs
  just `SERVER_PACKAGES` (clang, ccache, cmake, ninja, wget, bsdtar, tmux) and
  fetches `sqlite_build/`. No SDL3/GLEW/CUDA/HIP/imgui/EnTT — the server
  never compiles against them (EnTT's include dir is on the client target
  only) — so use it instead of `make install` on repkap11.com.
- `make server-deploy` — rsync `out/server/RepGameServer` to
  repkap11.com's `/home/paul/website/repgame/` like the other deploy
  targets. The VPS is too small to compile optimized builds, so nothing
  builds or pushes on the remote; both ends run the same toolchain. rsync's
  temp-file+rename is safe against the running binary.
- `make server-restart` — `tools/server_restart.sh`: `systemctl --user
  restart RepGameServer` on repkap11.com; SIGTERM triggers the server's
  graceful flush. Overrides: `SERVER_HOST`, `SERVER_SERVICE`.
- `make server-systemd-install` — installs `RepGameServer.service` as a
  user-level unit (`~/.config/systemd/user`) on repkap11.com, enables it,
  and sets `loginctl enable-linger` so it starts on boot without a login.
  No sudo needed. `server-status`, `server-logs-live` and
  `server-systemd-uninstall` wrap the matching `systemctl --user`/
  `journalctl --user` calls over ssh.
  `make server-logs` dumps the last `LOG_LINES` (200) journal lines —
  the tmux capture-pane equivalent; `server-logs-live` follows live.
- `make server-systemd-install` / `server-status` /
  `server-logs-live` / `server-systemd-uninstall` — install, inspect and
  remove the `RepGameServer.service` systemd unit.
