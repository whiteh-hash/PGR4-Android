#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
SDK_URL="https://github.com/rexglue/rexglue-sdk.git"
SDK_REF="v0.13.1"
DEST="${1:-$ROOT/.work/rexglue-sdk}"

if [[ -e "$DEST" ]]; then
  echo "ERROR: destination already exists: $DEST" >&2
  echo "Remove it explicitly or pass a new destination path." >&2
  exit 2
fi

mkdir -p "$(dirname -- "$DEST")"
git clone --depth 1 --shallow-submodules --branch "$SDK_REF" --recurse-submodules "$SDK_URL" "$DEST"

python3 "$ROOT/scripts/apply_rexglue_android.py" "$DEST"
grep -q 'set(REX_PLATFORM "android-arm64")' "$DEST/CMakeLists.txt"
grep -q 'VK_USE_PLATFORM_ANDROID_KHR' "$DEST/src/gpu/xenos/host/vulkan/api.h"
grep -q 'elseif (ANDROID)' "$DEST/src/base/CMakeLists.txt"
grep -q 'fiber_android.cpp' "$DEST/src/base/CMakeLists.txt"
grep -q 'REX_PLATFORM_ANDROID' "$DEST/src/base/threading_android.cpp"
grep -q 'threading_android.cpp' "$DEST/src/base/CMakeLists.txt"
git -C "$DEST" diff --quiet -- src/base/threading_posix.cpp
grep -q 'kTypeIndexAndroidNativeWindow' "$DEST/src/gpu/xenos/host/surface.h"
grep -q 'vkCreateAndroidSurfaceKHR' "$DEST/src/gpu/xenos/host/vulkan/vulkan_presenter.cpp"
grep -q 'SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER' "$DEST/src/ui/sdl3/sdl3_ui_driver.cpp"
grep -q 'defined(__ANDROID__)' "$DEST/src/base/platform/file_posix.cpp"
grep -q 'UNIX AND NOT APPLE AND NOT ANDROID' "$DEST/thirdparty/CMakeLists.txt"

echo "Prepared ReXGlue $SDK_REF with Android ARM64, Bionic, maintained Android threading and fiber backends, Vulkan surface, library path and SDL backend patches."
echo "Source: $DEST"
echo "This preparation step does not prove the full SDK builds for Android; run the Android runtime workflow to verify it."
