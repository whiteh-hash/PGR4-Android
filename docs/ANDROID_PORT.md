# PGR4-Android architecture and gate plan

## Stack

```
+------------------------------------------------------------------+
|  Pgr4Activity (SDLActivity subclass, dev.whiteh.pgr4)            |
|    loads: libSDL3.so -> libpgr4_shell.so                         |
+------------------------------------------------------------------+
|  pgr4_shell (Gate A shell, C++20, -Wall -Wextra -Werror)         |
|    1. SDL3 providers (video/audio/gamepad inventory)             |
|    2. Vulkan Android surface via SDL_Vulkan_CreateSurface        |
|       (loader dlopen("libvulkan.so"), same kVulkanLoader pattern |
|        as the ReXGlue Xenos provider)                            |
|    3. ReXGlue runtime load check (librexbase / librexkernel /    |
|       librexppc required; Xenos Vulkan GPU plugin required;      |
|       full librex* inventory logged from the app lib dir)        |
|    4. game code probe: dlopen("libpgr4_recompiled.so")           |
+------------------------------------------------------------------+
|  ReXGlue Android runtime (out/android-arm64, API 28, c++_shared) |
|    librexbase librexkernel librexppc librexfilesystem librexgpu  |
|    librexgpu-xenos-vulkan librexhid librexhid-sdl3 librexapu     |
|    librexui librexui-sdl3 librexxam librexapp librexglue ...     |
+------------------------------------------------------------------+
|  (Gate B) libpgr4_recompiled.so — generated from your own disc   |
+------------------------------------------------------------------+
```

## Why this shape

- **Same SDK, same patches**: the six patches in `patches/rexglue/` (CMake
  platform identity, Bionic system libraries, aarch64 fibers, Vulkan surface,
  library path, SDL Android backends) are the ones proven on the SRTT port
  (whiteh-hash/Saint-row, CI green). They apply to SDK v0.13.1 cleanly and
  were verified to apply to v0.15.0 needles as well.
- **Renderer via the SDK Xenos plugin** (`rexgpu-xenos`): the runtime builds
  `librexgpu-xenos-vulkan.so` on Android already; the PC forks' native D3D12
  renderer is Windows-only and the Vulkan native renderer tree is not
  integrated yet. Switching renderers later is a CMake option flip
  (`PGR4_NATIVE_RENDERER`), not an architecture change.
- **Shell first, game code second**: everything before Gate B is game-data
  free, so the whole toolchain is exercised in CI without touching any
  proprietary content.

## Gates

- **Gate A** — toolchain + shell. CI builds the runtime, compiles
  `pgr4_shell` against it and packages the APK. On device,
  `adb logcat -s PGR4SMOKE` must end with
  `PGR4SMOKE: PASS clean shutdown after full Gate A`.
- **Gate B** — game boot. You generate `libpgr4_recompiled.so` locally from
  your own PGR4 disc dump + Title Update #2 (docs/CODEGEN.md), drop it into
  the build, and the game reaches the front-end menus.
- **Gate C** — playable. Data pipeline, touch overlay for driving, gamepad
  mapping, per-device GPU workarounds, optimized data packaging (language
  packs trimming, repacked assets) for size.

## Device requirements

- arm64-v8a SoC with Vulkan 1.1 (Adreno 6xx+ class proven by the SRTT work)
- Android 9 (API 28) or newer
- Gamepad recommended for driving; touch overlay is planned for Gate C
