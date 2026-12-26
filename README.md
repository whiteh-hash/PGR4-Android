# PGR4-Android

Native Android (arm64-v8a) port of **Project Gotham Racing 4** (Xbox 360,
2007) built on [ReXGlue](https://github.com/rexglue/rexglue-sdk) static
recompilation with a Vulkan renderer, SDL3 host and touch input.

As of this first release there is **no native Android port of PGR4 anywhere**
(verified against the DroidPorts, androidports.games, AllRecomps and
PCGamingWiki catalogs, December 2026) — this repo fills that gap.

> Bring your own disc. This repository contains no game data, no game
> executables and no recompiled C++. The C++ generated from your own copy of
> the game **must not be published**, same rule as upstream.

## Lineage and credits

- [beatrixzy/PGR4-Recomp](https://github.com/beatrixzy/PGR4-Recomp) (MIT) —
  the original static recompilation; its app-layer design (`src/main.cpp`,
  hooks, Geometry Wars second title) is the upstream of this port.
- [shaunsingh/pgr4-native](https://github.com/shaunsingh/pgr4-native) — native
  D3D12 renderer research on top of the same recomp.
- [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk) — the Xbox 360 → C++
  static recompilation framework that makes all of this possible.
- [Xenia Canary](https://github.com/xenia-canary/xenia-canary) (BSD-3) —
  source of many GPU fixes reused by the ReXGlue Xenos providers.
- [Saint-row (whiteh-hash)](https://github.com/whiteh-hash/Saint-row) — this
  project's proven ReXGlue Android ARM64 toolchain, patches and host pattern
  come from our earlier Saints Row: The Third port work.

## Status

| Gate | Scope | State |
|---|---|---|
| Gate A (toolchain) | ReXGlue runtime compiles + links for arm64-v8a (API 28) | proven in CI |
| Gate A (shell) | SDL3 boot, Vulkan Android surface, full runtime load check, game-code probe, packaged as an installable APK | this repo, CI-built |
| Gate B (game boot) | title bridge (`pgr4_recompiled_entry`), boot path in the shell, contract-verified in CI with a stub init header; game code from your own ISO + Title Update #2 | host wiring merged; codegen → `libpgr4_recompiled.so` → Gate B APK automated end-to-end in the private CI pipeline |
| Gate B (inputs) | on-device XEX2 validation (header-sized window, regression-tested) + TU STFS parsing with block SHA-1 verification and patched-XEX extraction (`tools/stfs.py`, `tools/prepare_game.py`) | this repo, CI-tested |
| Gate C (playable) | Data pipeline on-device, touch controls, per-device fixes | in progress (0.9.2-gateb-tu): the silent Gate B "exit code 1" root-caused — the SDK refuses to boot without `--update_data_root`, and IMPORTAR JUEGO preserved the dump layout so the Title Update arrived only as a loose XEX/STFS package the shell never passed; the shell now stages `TitleUpdate/default.xex` on device (search, copy or SHA-1-verified STFS extraction, `pgr4_stfs.h` + `scripts/test_stfs_native.cpp`), fails the boot with a loud verdict instead of a silent exit, the bridge logs every TitleApp step and overrides `ReportError` to mirror the SDK's failure text to stderr, VER LOG shows stdout.log and the SDK's own `{app.root}/logs` tail; allocator unification, rate-limited handler, stderr mirror, touch HUD v2, crash diagnostics and keep-screen-on from 0.8/0.9.1 |

CI on every push: build the full ReXGlue Android runtime (17+ shared libs)
and its CMake package install, compile the host shell against it, package
`pgr4-android-gatea-apk` and verify its contents, and build the Gate B
bridge against a synthetic init header (`game-bridge-contract`, no game
data) to prove the title-entry contract.

The Gate B game module is built in CI too — not here, but in the owner's
PRIVATE pipeline repo (`whiteh-hash/pgr4-inbox`, `.github/workflows/codegen.yml`):
a single `workflow_dispatch` run downloads the verified release assets
(see `docs/TRANSFER.md`), runs `tools/prepare_game.py` + `rexglue codegen`,
compiles `libpgr4_recompiled.so` with the NDK against this repo's exact
runtime recipe, assembles the Gate B APK and publishes it as a private
release. This public repo still ships zero proprietary content.

## Repo layout

```
patches/rexglue/       six Android ARM64 adaptations for ReXGlue SDK v0.13.1
scripts/               apply/verify scripts for the pinned SDK
host/android/          Gradle host app (SDL3 activity + pgr4_shell native)
game/                  Gate B: title bridge + CMake build of libpgr4_recompiled.so
docs/ANDROID_PORT.md   architecture and gate plan
docs/CODEGEN.md        how to generate the game code from your own disc
```

## Building locally

Requires: Android NDK r29, CMake >= 3.25, Ninja, JDK 21, Android SDK 35.

```sh
# 1. runtime
git clone --branch v0.13.1 --recurse-submodules https://github.com/rexglue/rexglue-sdk.git .work/rexglue-sdk
python3 scripts/apply_rexglue_android.py .work/rexglue-sdk
cmake -S .work/rexglue-sdk -B .work/build-android -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_HOME/ndk/29.0.14206865/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=28 -DANDROID_STL=c++_shared \
  -DCMAKE_BUILD_TYPE=Release -DREXGLUE_BUILD_TESTS=OFF -DREXGLUE_ENABLE_TRACY=OFF \
  -DREXGLUE_ENABLE_PERF_COUNTERS=OFF -DREXGLUE_ENABLE_SANITIZERS=OFF -DREXGLUE_ENABLE_TSAN=OFF
cmake --build .work/build-android --parallel

# 2. shell APK
NDK="$ANDROID_HOME/ndk/29.0.14206865" \
  host/android/build_libshell.sh .work/rexglue-sdk/out/android-arm64 .work/rexglue-sdk
cd host/android && ./gradlew assembleDebug --no-daemon
```

Install the APK and open **PGR4 Recomp**. The app starts into a native
launcher (like the other ReXGlue Android ports): live system status
(SDL3, Vulkan device, ReXGlue runtime, game code), options, and the log of
the last run — no PC needed. **INICIAR** runs the SDL shell (Vulkan surface
smoke, or the title once game code is staged) and returns; the launcher
shows the verdict. The full trace is still in logcat:

```sh
adb logcat -s PGR4SMOKE SDL
# expected: PGR4SMOKE: PASS clean shutdown after full Gate A
```

## License

MIT (see LICENSE). Upstream PGR4-Recomp is MIT © 2026 Bea; the Android host,
patches and CI here are MIT © 2026 whiteh-hash. Game trademarks belong to
their respective owners; this project is not affiliated with Microsoft or
Turn 10/Bizarre Creations.
