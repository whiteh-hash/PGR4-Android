#!/usr/bin/env bash
# Builds libpgr4_shell.so (arm64-v8a) for the PGR4 Android host Gate A against
# a prebuilt ReXGlue Android runtime tree, and stages every shared library the
# APK needs into app/src/main/jniLibs/arm64-v8a: the shell, the whole ReXGlue
# runtime set (out/*.so), libSDL3.so and the NDK's libc++_shared.so.
#
# Usage:
#   ./build_libshell.sh <rexglue-out-dir> <rexglue-sdk-source-root> [game-lib]
#     <rexglue-out-dir>         e.g. .work/rexglue-sdk/out/android-arm64
#                               (must contain libSDL3.so and the librex* set)
#     <rexglue-sdk-source-root> e.g. .work/rexglue-sdk
#                               (provides thirdparty/sdl3/include headers)
#     [game-lib]                optional path to libpgr4_recompiled.so built
#                               from game/CMakeLists.txt (Gate B, see
#                               docs/CODEGEN.md); also settable as $GAME_LIB.
#                               When staged, the shell boots the title (Gate
#                               B) instead of running the Gate A smoke run.
#
# Environment:
#   NDK  path to the Android NDK (r29 pinned by the project workflows)
#   API  target Android API level (default 28, matches the runtime build)

set -euo pipefail

OUT_DIR="${1:?usage: build_libshell.sh <rexglue-out-dir> <rexglue-sdk-source-root>}"
SDK_ROOT="${2:?usage: build_libshell.sh <rexglue-out-dir> <rexglue-sdk-source-root>}"
NDK="${NDK:?set NDK to the Android NDK root, e.g. /opt/android-ndk-r29}"
API="${API:-28}"

HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
JNILIBS="$HERE/app/src/main/jniLibs/arm64-v8a"
TOOLCHAIN="$NDK/toolchains/llvm/prebuilt/linux-x86_64"

for required in "$OUT_DIR/libSDL3.so" "$SDK_ROOT/thirdparty/sdl3/include/SDL3/SDL.h" \
                "$HERE/app/src/main/jni/pgr4_shell.cpp" "$TOOLCHAIN/bin/clang++"; do
  [[ -e "$required" ]] || { echo "missing: $required" >&2; exit 1; }
done

REX_LIBS=$(find "$OUT_DIR" -maxdepth 1 -name 'librex*.so' | wc -l)
[[ "$REX_LIBS" -ge 8 ]] || {
  echo "runtime tree incomplete: only $REX_LIBS librex*.so in $OUT_DIR" >&2
  exit 1
}

mkdir -p "$JNILIBS"

TARGET="--target=aarch64-none-linux-android$API"
SYSROOT="--sysroot=$TOOLCHAIN/sysroot"

"$TOOLCHAIN/bin/clang++" $TARGET $SYSROOT \
  -DVK_USE_PLATFORM_ANDROID_KHR \
  -I"$SDK_ROOT/thirdparty/sdl3/include" \
  -std=c++20 -stdlib=libc++ \
  -Oz -fPIC -shared \
  -Wall -Wextra -Werror \
  "$HERE/app/src/main/jni/pgr4_shell.cpp" \
  -L"$OUT_DIR" -lSDL3 -llog -ldl -lc++_shared \
  -Wl,--no-undefined \
  -o "$JNILIBS/libpgr4_shell.so"

# The whole runtime set ships in the APK: Gate A proves on-device that every
# library the recompiled game will need loads from the app lib dir.
for so in "$OUT_DIR"/*.so; do
  install -m 0644 "$so" "$JNILIBS/$(basename "$so")"
done

# libSDL3.so was built with ANDROID_STL=c++_shared, so the runtime libc++ is
# required inside the APK; take the exact one from the NDK the runtime used.
STL="$TOOLCHAIN/sysroot/usr/lib/aarch64-linux-android/libc++_shared.so"
[[ -e "$STL" ]] && install -m 0644 "$STL" "$JNILIBS/libc++_shared.so"

# Gate B: optionally stage the recompiled game code. The shell's Phase 4
# dlopen picks it up and hands the session over to the title app.
GAME_LIB="${3:-${GAME_LIB:-}}"
if [[ -n "$GAME_LIB" ]]; then
  [[ -f "$GAME_LIB" ]] || { echo "game lib not found: $GAME_LIB" >&2; exit 1; }
  NM="$TOOLCHAIN/bin/llvm-nm"
  # grep -q exits on the first match and SIGPIPEs llvm-nm once the symbol
  # table is large (a real game module exports thousands of symbols, well
  # beyond the 64K pipe buffer); under `set -o pipefail` that makes this if
  # evaluate false even though the symbol IS exported. Capture to a file.
  NM_OUT="$(mktemp)"
  trap 'rm -f "$NM_OUT"' EXIT
  "$NM" -D --defined-only "$GAME_LIB" > "$NM_OUT"
  if grep -q "pgr4_recompiled_entry" "$NM_OUT"; then
    echo "game lib exports pgr4_recompiled_entry: $GAME_LIB"
    echo "defined dynamic symbols: $(wc -l < "$NM_OUT")"
  else
    echo "ERROR: $GAME_LIB does not export pgr4_recompiled_entry." >&2
    echo "       Build it from game/CMakeLists.txt (docs/CODEGEN.md); the" >&2
    echo "       symbol is exported by game/pgr4_android_bridge.cpp." >&2
    exit 1
  fi
  install -m 0644 "$GAME_LIB" "$JNILIBS/libpgr4_recompiled.so"
fi

echo "staged jniLibs:"
ls -l "$JNILIBS"
STAGED_REX=$(ls "$JNILIBS" | grep -c '^librex.*\.so$')
echo "runtime libraries staged: $STAGED_REX"
