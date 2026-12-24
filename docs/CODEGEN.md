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

## Building the Android APK with game code

```sh
# drop the generated tree where the host CMake expects it
#   game/generated/ (main title) + game/gw/generated/ (Geometry Wars)
NDK=$ANDROID_HOME/ndk/29.0.14206865 \
  host/android/build_libshell.sh .work/rexglue-sdk/out/android-arm64 .work/rexglue-sdk
cd host/android && ./gradlew assembleDebug --no-daemon
```

The shell's Phase 4 probe flips from `game code absent` to
`recompiled game code present (libpgr4_recompiled.so)` — that is the Gate B
entry condition. Wiring the game boot loop (Gate B) is the next milestone.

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
