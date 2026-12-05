---
name: deploy-check
description: Pre-deploy gate — build every artifact `make deploy` ships (linux, server, windows/mingw, wasm/emscripten, android/NDK, portable AppImage in Docker) WITHOUT rsyncing anything to repkap11.com, verify each artifact, and fix the platform-specific compile breaks (GCC-only warnings, NDK libc++ missing includes, platform #if gaps). Use before deploying, or when asked whether all platform builds still work.
---

# Deploy check (build everything, ship nothing)

`make deploy` = the rsync of six artifacts plus their build deps. This
skill builds exactly those artifacts and checks them, so breakage in the
non-Linux toolchains is caught before a real deploy.

**Never run** `make deploy`, any `*-deploy` target, `make server-restart`,
or `arm-run` from this skill — they touch the live host. The user deploys
themselves once the check is green.

| make target | compiler | artifact (what deploy rsyncs) |
|---|---|---|
| `linux` | host clang++, LTO, PCH | `out/linux/release/RepGame` |
| `server` | host clang++ | `out/server/RepGameServer` |
| `windows` | mingw-w64 **g++** (static SDL3) | `out/windows/RepGame.exe` |
| `wasm` | emscripten (SDL2, WebGPU) | `out/wasm/delivery/` |
| `android` | Gradle + NDK clang/libc++, **no PCH** | `android/app/build/outputs/apk/release/RepGame-release.apk` |
| `appimage-portable` | Docker Ubuntu 24.04 clang | `out/appimage-portable/RepGame-1-x86_64.AppImage` |

Source of truth is the `deploy:` prerequisites in `makefiles/*.mk`; confirm
with `make -n deploy | grep ^rsync`. The script warns if that rsync count
stops matching its list — then update `ALL_TARGETS`/`artifact_of` in
`deploy_check.sh` and this table.

## Step 1 — run the check

```sh
.devin/skills/deploy-check/deploy_check.sh            # all six
.devin/skills/deploy-check/deploy_check.sh windows android   # subset
```

Run it in the background (`timeout: 0`) and poll; a full run after a big
change takes many minutes (appimage-portable rebuilds the docker image and
does a cold-ish clang build in `out/linux-portable`). Targets run one at a
time — each `make` is already `-j$(nproc)` — and a failure doesn't stop the
others, so one run lists every broken platform. Per-target logs:
`/tmp/repgame/deploy-check/<target>.log`. The summary line per target is
`OK` / `FAIL` (make failed) / `BAD_ARTIFACT` (built but check failed), plus
`rebuilt`/`unchanged` (artifact mtime).

Artifact checks: ELF x86-64 for linux/server; Windows exe is PE32+ and
imports only system DLLs (an import of libstdc++/libgcc/winpthread/SDL3/
glew means the static link regressed — the exe must stay single-file);
wasm delivery has js/wasm/data + the html/css/js/icon copies; APK contains
`libRepGameAndroid.so`; AppImage is executable, and the portable binary's
max `GLIBC_` symbol version is printed (must stay ≤ Ubuntu 24.04's).

## Step 2 — runtime smoke (cheap, do it)

Compiling isn't the whole check for the two binaries that run on the
server/desktop:

```sh
make server-test      # RepGameServer --selftest
make tests            # debug client unit tests (default filter set)
```

Don't run `make check` (cppcheck) as part of this — it's slow and not a
deploy gate.

## Step 3 — fix breaks

Reproduce with the single target (`make windows`, `make android`, …) and
read the first error in its log. Fix in shared code so every platform
still builds, then re-run `deploy_check.sh` for the failed targets **plus
`linux`** (and `android` + `windows` whenever touching `src/common/`, since
they're the strictest). Recurring failure classes from history:

- **mingw g++ only** (clang tolerates these; `-Werror` makes them fatal):
  - `-Wclass-memaccess`: `memset`/`memcpy` on a type that gained an NSDMI
    or ctor (`BlockState`, `Input`) — value-initialize (`T x{}`) instead.
  - binding a packed struct field to a non-const reference
    (`read_i32(rec.field)`) — read into a local, then assign.
  - `-Wstringop-overflow` / `-Warray-bounds` false positives after
    inlining adjacent array members — pass the containing struct.
  - POSIX-only calls (`setenv`, `unsetenv`, …) — see the
    `REPGAME_WINDOWS` shim in `src/common/tests/test_util.hpp`.
- **Android NDK** (`android/app/CMakeLists.txt`, no PCH, libc++, own warning set):
  - missing includes that the desktop PCH hid (glm `gtx/hash.hpp` for
    `unordered_map<glm::ivec3>`, `<algorithm>`, `<cstring>`, …) — include
    what the TU uses.
  - `-Werror=unused-function`/`unused-variable` for helpers whose only
    caller is behind a feature guard (`SUPPORTS_IMGUI_OVERLAY`,
    `REPGAME_MAP_STORAGE`, …) — move the helper inside the same guard.
  - Android compiles `src/common/**` + `src/android/*.cpp` only — never
    `src/linux/`. Calls into Linux-only functions need the platform `#if`.
  - Gradle runs its bundled cmake 3.22 (CMP0116 OLD is deliberate).
  - Native errors are in the log under `externalNativeBuild`/`ninja`;
    `-q` hides Gradle noise but not compiler errors.
- **WASM**: SDL2 (not SDL3) and no world storage (`REPGAME_MAP_STORAGE`
  off, same as Android); threads use SharedArrayBuffer.
- **AppImage portable**: Ubuntu 24.04's older clang/libstdc++/headers in
  Docker — newer-library APIs that work on the host fail here. Uses
  `out/linux-portable` so it doesn't clobber `out/linux`.
- Generic: stale PCH after a distro update → `make pch`;
  `ninja: warning: premature end of file` → delete that build dir's
  `.ninja_deps` (AGENTS.md "Critical gotchas").

### Environment vs code failures

Report these to the user instead of "fixing" code:

- `emsdk/upstream/emscripten/em++` missing → `make emsdk_build`.
- `windows_build/` missing (SDL3 static lib / glew zip) → `make windows_build`.
- Android needs `JAVA_HOME=~/.jdks/jbr-17.0.9` (`JAVA_HOME_LOC` in
  `makefiles/android.mk`) and the Android SDK/NDK Gradle expects.
- Docker daemon not running / permission denied → user's environment.
- Network fetches (SDL3 tarball, Gradle deps, docker base image) failing.

## Step 4 — report

Give the user the summary table (target, status, rebuilt/unchanged, time),
any fixes made (file + one-line why, per platform), and smoke-test
results. Commit fixes only if the user asks — one commit per platform
break, `Fix <platform> build: <cause>` style (see `git log --grep build`).
Remind them the real ship is `make deploy` and that the live server keeps
its old binary until `make server-restart`.
