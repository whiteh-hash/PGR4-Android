# Generating the recompiled game code (bring your own disc)

The repo ships **no game data and no generated C++** — codegen consumes your
own legally obtained copy of Project Gotham Racing 4 (any region; the PAL and
NTSC discs are file-identical per upstream) plus **Title Update #2**, and
runs entirely on your machine. Never redistribute the output.

## What you need

1. A PGR4 Xbox 360 disc dump (`.iso` or extracted folder). If you only have
   a Games-on-Demand dump, convert it with
   [god2iso](https://github.com/raburton/god2iso) as upstream suggests.
2. The PGR4 **Title Update #2** package (the game does not launch without a
   title update).
3. Optional: DLC packages (STFS) — the PC build reads them from the game
   folder's `Content\` directory.

## One-time codegen (host PC or Linux box)

The generated C++ is host-independent; only the final native build is
per-platform. Follow upstream PGR4-Recomp / Setup.md for the extraction
(`xextool` for the XEX from your dump) and manifest setup, then:

```sh
# build the host codegen tool from the SDK (no Android toolchain here)
cmake -S rexglue-sdk -B build-host -DCMAKE_BUILD_TYPE=Release
cmake --build build-host --parallel
./build-host/bin/rexglue codegen manifest.toml   # produces generated/sources.cmake
```

The upstream manifests live in the PGR4-Recomp tree
(`generated/rexglue.cmake` is (re)produced by this step; the Geometry Wars
arcade title is generated separately from `gw/gw_manifest.toml`).

## Building the Android game library and APK (Gate B)

The generated tree lands here (both are git-ignored, never commit them):

```
game/pgr4_recompiled_manifest.toml     your manifest
game/generated/                        main title codegen output
game/gw/                               optional Geometry Wars tree
```

```sh
# 1. install the Android runtime as a CMake package (once per runtime build)
cmake --install .work/build-android --prefix .work/rexglue-install

# 2. build the title shared library on the SDK find_package contract
#    (FIND_ROOT_PATH_MODE_PACKAGE=BOTH lets the NDK toolchain see the
#    installed package: the toolchain defaults it to ONLY, which hides it)
cmake -S game -B game/build-android -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_HOME/ndk/29.0.14206865/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=28 -DANDROID_STL=c++_shared \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$PWD/.work/rexglue-install" \
  -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=BOTH
cmake --build game/build-android --target pgr4_recompiled
# -> game/build-android/libpgr4_recompiled.so (exports pgr4_recompiled_entry)

# 3. stage it into the shell APK (third argument or $GAME_LIB)
NDK="$ANDROID_HOME/ndk/29.0.14206865" \
  host/android/build_libshell.sh .work/rexglue-sdk/out/android-arm64 \
    .work/rexglue-sdk game/build-android/libpgr4_recompiled.so
cd host/android && ./gradlew assembleDebug --no-daemon
```

Notes:

- `game/CMakeLists.txt` consumes your generated tree through the SDK's own
  CMake contract (`rexglue_project` + `rexglue_setup_target`, recompiler
  options included). If Ninja ever tries to re-run codegen with the
  Android-side `rexglue` tool (it cannot execute on the host), refresh the
  copied output timestamps with `touch game/generated/*` and rebuild.
- `build_libshell.sh` verifies the staged game lib actually exports
  `pgr4_recompiled_entry` before packaging it.

## What you should see (Gate B verdict)

```sh
adb install -r host/android/app/build/outputs/apk/debug/app-debug.apk
adb logcat -s PGR4SMOKE SDL
```

With the game lib staged, the shell log flips from the Gate A smoke run to
the title session:

```
PGR4SMOKE: recompiled game code present (libpgr4_recompiled.so)
PGR4SMOKE: game entry resolved — booting title (Gate B)
... (rexglue runtime logs: settings, modules, drivers, title load)
PGR4SMOKE: PASS Gate B title session ended (exit code 0)
```

`--gpu.driver=vulkan` selects the Xenos Vulkan provider and `--app.root`
points the title at the app-private data dir below. The shell exits with
the title's exit code.

## Data placement (Gate B/C)

The recompiled title reads game data from the standard ReXGlue data dirs;
on Android this maps to app storage:

```
/sdcard/Android/data/dev.whiteh.pgr4/files/   (SDL_GetPrefPath("whiteh", "pgr4-android"))
```

Expected layout mirrors the PC build's game folder (content volumes, title
update, optional DLC). A first-boot "select your game folder" picker is
planned for Gate C, following the pattern of other ReXGlue Android ports.

## Size optimization notes

PGR4 ships multiple language packs. The planned optimized packaging
(Gate C) keeps one audio language + the UI languages you select and drops
the rest at repack time, with a verification manifest — the same
trim-and-verify approach used in the SRTT port work.
