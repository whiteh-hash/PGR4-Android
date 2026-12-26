# PGR4-Android architecture and gate plan

## Stack

```
+------------------------------------------------------------------+
|  Pgr4LauncherActivity (native Android UI, dev.whiteh.pgr4)       |
|    system status via JNI probes (NativeGate -> libpgr4_shell),   |
|    options (scale / FPS limit / half-res textures), in-app log   |
|    (gate_report.txt); INICIAR opens the SDL shell                |
+------------------------------------------------------------------+
|  Pgr4Activity (SDLActivity subclass, dev.whiteh.pgr4)            |
|    loads: libSDL3.so -> libpgr4_shell.so                         |
+------------------------------------------------------------------+
|  pgr4_shell (Gate A shell, C++20, -Wall -Wextra -Werror)         |
|    1. SDL3 providers (video/audio/gamepad inventory)             |
|    2. ReXGlue runtime load check (librexbase / librexkernel /    |
|       librexppc required; Xenos Vulkan GPU plugin required;      |
|       full librex* inventory logged from the app lib dir)        |
|    3. game code probe: dlopen("libpgr4_recompiled.so")           |
|       Gate B: dlsym("pgr4_recompiled_entry") and run the title   |
|       (no smoke window; the SDK's SDL3 UI driver owns the app)   |
|       Gate A (no game code): Vulkan Android surface via          |
|       SDL_Vulkan_CreateSurface, then a clean smoke shutdown      |
+------------------------------------------------------------------+
|  ReXGlue Android runtime (out/android-arm64, API 28, c++_shared) |
|    librexbase librexkernel librexppc librexfilesystem librexgpu  |
|    librexgpu-xenos-vulkan librexhid librexhid-sdl3 librexapu     |
|    librexui librexui-sdl3 librexxam librexapp librexglue ...     |
+------------------------------------------------------------------+
|  (Gate B) libpgr4_recompiled.so — generated from your own disc   |
|    codegen output (game/generated/) + game/pgr4_android_bridge   |
|    exports pgr4_recompiled_entry(argc, argv) for the shell       |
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
  `pgr4_shell` against it and packages the APK. On device the app opens into
  a native launcher (same pattern as the other ReXGlue Android ports): live
  system status rows (SDL3, Vulkan device, ReXGlue runtime, game code) from
  JNI probes, options, and the in-app log of the last run — no PC needed.
  INICIAR opens the SDL shell for the Vulkan surface smoke and returns; the
  launcher then shows the verdict. Full trace still in logcat:
  `adb logcat -s PGR4SMOKE` must end with
  `PGR4SMOKE: PASS clean shutdown after full Gate A`.
- **Gate B** — game boot. You generate the code locally from your own PGR4
  disc dump + Title Update #2 (docs/CODEGEN.md), build
  `libpgr4_recompiled.so` with `game/CMakeLists.txt`, and stage it into the
  APK with `build_libshell.sh <out> <sdk> <game-lib>`. The shell then hands
  the session to the title app and the game reaches the front-end menus.
  The host wiring is in place:
  - `game/pgr4_android_bridge.cpp` subclasses `rex::app::TitleApp` with the
    generated `kPPCImageConfig` and exports `pgr4_recompiled_entry(argc,
    argv)` (the SDK v0.13.1 codegen entry contract; the shell owns `main`).
  - The shell resolves the entry with `dlsym` and boots the title with
    `--gpu.driver=vulkan` and `--app.root=<SDL_GetPrefPath>`, exiting with
    the title's exit code.
  - CI proves the contract without game data: the `game-bridge-contract` job
    configures `game/` against the installed Android SDK package with
    `PGR4_ANDROID_STUB_INIT=ON` (a synthetic init header), links the real
    SDK and verifies the entry export.
- **Gate C** — playable. Data pipeline, touch overlay for driving, gamepad
  mapping, per-device GPU workarounds, optimized data packaging (language
  packs trimming, repacked assets) for size. First Gate C iteration shipped
  (0.8-controls): Gate B crash diagnostics (fatal signals land in the
  in-app report with module+offset backtrace), touch HUD v2 (analog drag
  steering with auto-center, A/B/X/Y menu cluster, HUD hide chip,
  keep-screen-on) and a report size cap so long sessions keep VER LOG fast.

## Device requirements

- arm64-v8a SoC with Vulkan 1.1 (Adreno 6xx+ class proven by the SRTT work)
- Android 9 (API 28) or newer
- Gamepad recommended for driving; touch overlay is planned for Gate C


## Android intro, startup cinematic and game-folder selection (0.4-cinematic)

- The app opens with the ORIGINAL PGR4 title cinematic when one is staged from
  the user's own game copy. The Xbox 360 disc stores its movies as XMO
  containers (WMV9/VC-1 video + XMA audio); the Android media stack cannot
  decode XMO, so a PC-side decode to MP4 (H.264 + AAC) is required first. The
  staged file is looked up in this order: `Android/data/dev.whiteh.pgr4/files/
  intro.mp4` (also `pgr4_intro.mp4`, `cinematic.mp4`, or `media|movies|video|
  videos/intro.mp4`), then an intro/attract/cinematic-named MP4 or WebM inside
  the imported game folder (tree URI cached by the import scan), then the
  cached URI alone. Playback is fullscreen with tap-to-skip plus a short
  "TOCA LA PANTALLA PARA OMITIR" toast; completion, error or tap advances to
  the animated intro below.
- Without a staged cinematic the app falls back to an original animated
  PGR4-themed intro screen with CONTINUAR / OMITIR, plus a one-line hint: it
  reports when the game folder already contains XMO movies (so the user knows
  a PC-side decode is all that is missing). It is a native presentation; no
  PGR4 video or game assets are bundled or distributed in the APK.
- IMPORTAR CARPETA DEL JUEGO uses Android's Storage Access Framework, persists
  the selected tree permission, and scans it (one bounded walk, 5000 nodes)
  for default.xex, likely Title Update files, and an intro-like MP4/WebM for
  the startup cinematic (cached as `intro_video_uri`). The selected folder is
  not copied into the APK.
- Important: XEX selection is not code generation. The current Gate B build
  still needs the user's generated game C++ and libpgr4_recompiled.so as
  described in CODEGEN.md. The button is labelled PRUEBA DEL RUNTIME so the
  Gate A smoke test is not misrepresented as a playable game.
- The app icon, launcher header and intro artwork come from the user's own
  PGR4 cover art: rounded launcher icons at `res/mipmap-*/ic_launcher.png`
  (`android:icon="@mipmap/ic_launcher"`) and the shared cover image at
  `res/drawable-nodpi/pgr4_cover.png` used by both the intro screen and the
  launcher header. The earlier vector placeholders (pgr4_logo.xml,
  pgr4_app_icon.xml) were removed.
- Touch HUD v2 (`Pgr4TouchHud`): a native overlay over the SDL session with
  an analog drag-steering pad (auto-centering, LEFTX plus LEFTY for menu
  navigation), an A/B/X/Y cluster (SDL gamepad buttons via `nativeSetButton`),
  gas/brake/handbrake/pause zones and a HUD hide chip; touches feed SDL's
  virtual gamepad through the `nativeSetSteer/SteerY/Throttle/Brake/
  Handbrake/Pause/Button` JNI hooks in `pgr4_shell.cpp`.
- GPU drivers: CONTROLADOR GRÁFICO imports a Turnip/AdrenoTools driver ZIP
  (validated as ARM64 ELF, size-capped, zip-slip protected) into private
  storage; the Vulkan loader is configured through AdrenoTools before SDL's
  native thread starts (`PGR4_GPU_DRIVER_DIR`/`PGR4_GPU_DRIVER_NAME` +
  `PGR4_NATIVE_LIB_DIR`).
- IMPORTAR JUEGO copies the selected game tree into the engine's private data
  root (default.xex + Title Update required), reports copied files/bytes, and
  gates the JUGAR button on both the imported data and the presence of
  `libpgr4_recompiled.so` (`NativeGate.gameStatus`).


## Gate B audit (0.7-gateb-prep): real state and pending limitations

Proven by CI today:

- The ReXGlue Android runtime builds for arm64-v8a (14 librex*.so modules)
  and the APK packages it with SDL3, the shell and the AdrenoTools driver
  hooks. The contract job links the real SDK against game/ and verifies the
  `pgr4_recompiled_entry` export contract.

What CI cannot produce (by design, without hiding it):

- `libpgr4_recompiled.so` does not exist in the repo. Static recompilation
  consumes the user's own PGR4 dump; nothing else can legally or technically
  generate it, and the upstream Windows recomp binaries are x86_64 PE modules
  that must NOT be used as Android libraries.
- codegen and the game module build run on the user's PC with
  `tools/prepare_game.py` + a host SDK build (docs/CODEGEN.md) — or
  end-to-end in the owner's PRIVATE pipeline (`whiteh-hash/pgr4-inbox`,
  workflow `codegen.yml`): verified release assets → codegen → NDK build of
  `libpgr4_recompiled.so` → Gate B APK as a private release. Until the game
  module is staged on the device, JUGAR stays disabled by
  `NativeGate.gameStatus`.

Verified upstream facts the pipeline builds on:

- The recompilation targets Title Update #2; upstream requires the STFS
  package `TU_16L61VP_0000004000000.00000000000G1` (its name code decodes to
  title id 4D5307F9). The dump's own copy is enough — no other ISO needed.
- The TU is signed with console keys, so public RSA verification applies to
  the XEX only; the decisive TU check is the delta-apply result (patched XEX
  version > base version) plus codegen's own validation. The Android import
  now reports the real Title ID and versions read from the user's files
  (XexValidator).
- The upstream manifest's `config/d3d_functions.toml` include belongs to the
  Windows D3D12 renderer and is dropped for Android.

Pending limitations:

1. On-device gameplay is unproven until a user builds and stages
   `libpgr4_recompiled.so`; the repo fakes nothing.
2. TU packages that carry the full patched XEX are now extracted
   automatically by `tools/prepare_game.py` (PC-side, with block SHA-1
   verification from the package's own hash tables). Delta-only TUs
   (`.xexp` entries) still need the upstream PC flow
   (pgr4_launcher / xextool) to produce TitleUpdate/default.xex. The
   on-device XexValidator reads the XEX's own header_size since 0.7.2 —
   the retail PGR4 disc XEX keeps its Execution Info at 0x1764, beyond the
   fixed 0x800-byte window that previously made every retail dump fail
   with "bloque Execution Info inesperado".
3. The upstream manifest was generated against SDK 0.10; the keys are
   validated against the 0.13.1 schema, but the first real codegen run may
   surface renames.
4. AdrenoTools driver selection still needs an app restart. The touch HUD
   now covers menu navigation (A/B/X/Y cluster, LEFTY drags) and analog
   steering; the driving feel (lock range, deadzone) stays provisional
   until real racing feedback on device.


## Gate B crash diagnostics (0.8-controls)

When the title session dies on a fatal signal (SIGSEGV / SIGBUS / SIGFPE /
SIGILL / SIGABRT), the shell's handler appends a `---- CRASH ----` block to
gate_report.txt and then restores the default disposition and re-raises, so
the Android tombstone still captures the full trace:

```
---- CRASH ----
PGR4SMOKE: CRASH signal 11 (SIGSEGV) si_code 1 fault addr 0x18
crash address inside libpgr4_recompiled.so +0x1a3c40
fault pc 0x7ab0123c40 in libpgr4_recompiled.so +0x1a3c40
backtrace (modulo + offset):
  #00 pc 0x7ab0123c40 libpgr4_recompiled.so +0x1a3c40
  #01 pc 0x7ab0012340 librexapp.so +0x12340
  ...
```

`VER LOG` shows the block on device; `module + offset` is symbolized on a
PC with `llvm-symbolizer --obj=libpgr4_recompiled.so 0x...` against the
exact .so shipped in the APK. The handler writes only through write(2) on a
pre-opened O_APPEND descriptor and matches addresses against an in-memory
snapshot of /proc/self/maps taken after the runtime and the game module are
loaded — nothing heavier happens inside the handler. The launcher shows a
visible warning when the last run ended this way (a crashed run never
writes its `title session ended` verdict). Long sessions keep the report
fast: past 2 MiB the file is trimmed to its last 512 KiB at launch.

## Gate B SIGABRT root cause and fix (0.9-gateb-alloc)

The first Gate B run with a real game image died with SIGABRT seconds
after the `game entry resolved — booting title` handover. Symbolizing the
0.8 crash block against the exact APK `.so` files
(all rexglue libraries keep `.symtab` + DWARF line tables even in Release)
resolved every frame:

| frame | symbol | source |
|---|---|---|
| #02 | `abort` | libc.so (fault addr was pid\|uid<<32 of the tgkill — self-raised) |
| #03 | `rex::memory::detail::DeleteBlock(void*, unsigned long, AllocType)+0x114` | `host_alloc.cpp:246` (abort inside `ReportError`) |
| #04/#05 | `rex::CLIArgList::Parse(span)` → `Parse(int, char**)` | `cli_arg_list.cpp` + libc++ `__new/allocate.h` inlines |
| #06 | `pgr4_recompiled_entry+0x64` | `pgr4_android_bridge.cpp:44` (`app.Init(rex::CLIArgList::Parse(argc, argv))`) |

Disassembly of `DeleteBlock` showed Release builds compile out the
`kChecks` guards (`kTypeMismatch` / `kSizeMismatch`), leaving only the
header check: pointer alignment and `magic == 0xA110C8ED`
(`BlockError::kForeignPointer`) → `fprintf(stderr, "host allocator: %p: ...")`
→ `rex::platform::Break()` → `abort()`.

Root cause — an allocator interposition asymmetry between the SDK's
`cmake/rexglue_host_alloc_stub.cpp` (added to every rexglue binary: each
module exports its own `operator new/delete` forwarding to
`NewBlock`/`DeleteBlock`, so "memory allocated in one binary can be freed in
another") and Android's shared libc++:

1. `pgr4_android_bridge.cpp` passes long argv strings (`--app.root=...`,
   `--game_data_root=...`). Copying them inside `rex::CLIArgList::Parse`
   constructs heap-backed `std::string`s through libc++'s **extern-template
   explicit instantiation** `basic_string::__init`, which lives in
   `libc++_shared.so` and therefore allocates with **libc++_shared's own
   weak `operator new` → plain `malloc()`, no allocator header**.
2. The string destructors are inlined into `librexbase`'s `Parse`, so the
   matching `operator delete(void*, size_t)` resolves to **librexbase's
   thunk → `DeleteBlock`**, which requires the `0xA110C8ED` header.
3. Header absent → `kForeignPointer` → abort. The first heap string freed
   inside any rexglue module is fatal; everything before `CLIArgList::Parse`
   happens to use C APIs only, which is why the process boots that far.

Fix, at build time, for every rexglue binary (runtime modules + the game
module): `apply_rexglue_android.py` now patches
`cmake/rexglue_target.cmake::rexglue_link_host_allocator` to also add
`_LIBCPP_DISABLE_EXTERN_TEMPLATE`. Each binary then compiles its own libc++
template instantiations, pairing construction and destruction of the same
object inside one module through the same forwarders. Cross-module string
passing stays correct because all rexglue binaries have both the stub and
the local instantiations.

Two hardening measures ride along (defense in depth for Gate C):

- **Allocator error handler**: the shell installs
  `rex::memory::detail::SetBlockErrorHandler` (dlsym by mangled name) after
  the runtime loads. Any later block-check failure logs the error kind and
  pointer into gate_report.txt (and logcat) and **leaks instead of
  aborting**, keeping the session alive long enough to diagnose it.
- **stderr mirror**: the shell redirects process stderr to
  `<files>/stderr.log` (unbuffered, appended, trimmed with the same
  2 MiB → 512 KiB policy as the report) before any runtime library loads,
  and the launcher's VER LOG appends its tail under
  `---- stderr del proceso (stderr.log) ----`. On Android app stderr is
  normally /dev/null, so C asserts, fortify checks and any other
  pre-abort `fprintf(stderr, ...)` were previously invisible on device.

## Host allocator unification (0.9.1-gateb-alloc2)

Run #16 (built with `_LIBCPP_DISABLE_EXTERN_TEMPLATE`) no longer aborts, but
the on-device report showed hundreds of
`host allocator check failure: ... kForeignPointer (leaking, session
continues)` events during title boot, and the session still ended with
`exit code 1`. The addresses (`0xb4000071...`) are bionic scudo pointers:
memory allocated by plain malloc and freed through `DeleteBlock`.

The remaining mismatch is the **non-template half of libc++**, which lives
compiled inside `libc++_shared.so` no matter what the rexglue modules do:

- `std::filesystem` — `librexfilesystem.so` imports 16 of its functions;
  every path operation (`parent_path`, `filename`, `extension`, ...)
  allocates its result strings inside `libc++_shared.so`;
- `std::locale` and the iostream machinery — imported by every rex module
  (`std::ifstream`/`stringstream` use pull a locale whose facets are
  allocated inside `libc++_shared.so`);
- exception types, `std::thread` internals and other compiled-in pieces.

Those allocations carry no allocator header, so every one of them freed by
a rexglue module tripped the check. The title boot is filesystem-heavy, so
they fired by the hundreds. Two consequences:

1. **The flood** buried the real failure line in VER LOG. The handler is
   now rate-limited (first 20 events + every 100th, plus a session-end
   summary line `N allocator check failures this session`), and VER LOG
   shows 400 lines instead of 120.
2. **`exit code 1`** is a genuine `TitleApp::Init`/`LaunchTitle` failure —
   the leaks themselves are far too small to matter this early — whose SDK
   error line was drowned by the flood. It becomes visible on the next run.

### The durable fix: one allocator for the whole process

Per-pointer ownership tracking (to safely forward foreign pointers to
`free()`) would cost real memory and CPU on every allocation, and
rebuilding `libc++_shared.so` with allocator hooks is out of scope, so the
Android build now **unifies the process on a single allocator**:
`apply_rexglue_android.py` rewrites `AllocBlock`/`DeleteBlock`/
`HostSize` in `src/base/host_alloc.cpp` under `#if !REX_PLATFORM_ANDROID`
(desktop builds keep the tagged allocator unchanged) into thin headerless
wrappers over `BackendAlloc`/`BackendFree` — bionic malloc/scudo:

- every pointer in the process — SDL3, `libc++_shared.so`, every rexglue
  module, the game — is a plain malloc pointer, and freeing from any
  module is correct by construction; the kForeignPointer class disappears
  entirely;
- scudo's own hardening (quarantine, double-free and invalid-free
  detection with clear abort messages) replaces the magic checks, and its
  aborts are visible through the crash handler and the stderr mirror;
- allocation counters survive (`CountAlloc` exact; `CountFree` exact for
  sized deletes); `HostSize` returns 0 (it has no callers in the SDK);
- `operator new` alignment and the failure-injection guards are preserved.

`_LIBCPP_DISABLE_EXTERN_TEMPLATE` stays: with one allocator it is no
longer required for correctness, but it keeps template code local to each
module and removes a whole class of cross-DSO template behavior.

### What this changes in the debugging story

- Allocator check failures from `SetBlockErrorHandler` (still installed)
  now mean genuine header-era issues only; on Android they are not
  expected at all.
- Real heap corruption surfaces as scudo aborts (`SIGABRT` from libc with
  `Abort message: ...` in the tombstone and stderr content in
  `stderr.log`) instead of `kForeignPointer` reports.

## Gate B "exit code 1" root cause and on-device Title Update staging
(0.9.2-gateb-tu)

With the allocator flood gone, the 12:59 run of 2026-12-26 still ended in a
silent `game: title session exit code: 1` — and this time with an EMPTY
`stderr.log` (the launcher appends its tail only when non-empty, and the
report shows no stderr section). Three SDK facts, read from
`include/rex/app/app.h` + `include/rex/logging/logger.h` (v0.13.1), explain
every previous silent exit:

1. `TitleApp::Shutdown()` returns *"the exit code passed to
   RequestShutdown if there was one, else 1 when a step failed, else 0"* —
   so exit 1 IS a failed `Init`/`LaunchTitle`, every time.
2. `TitleApp::LaunchTitle` returns `Result<void>` — *"Ok, or an error, which
   the app shows to the player"* — i.e. through `App::ReportError`, whose
   default sink is the SDK UI/console, not stderr and not `SDL_Log`.
3. The SDK logger writes its console sink to **stdout** (`REX_SETTING(bool,
   console, true, ...)`) and keeps a **log file** under
   `{app.root}/logs` (`REX_SETTING(std::filesystem::path, log_root,
   "{app.root}/logs", ...)`). On Android, before this change, stdout was
   /dev/null and the log file was never surfaced — so the failure line was
   written to two channels the launcher could not see.

The boot itself never had a chance: the 12:59 report booted **without**
`--update_data_root` (no `update data root:` line). Upstream is explicit
(`docs/CODEGEN.md`): the game does not launch without a Title Update.
`IMPORTAR JUEGO` copies the user's tree 1:1, so the update arrives as
whatever the dump happens to carry — a `TitleUpdate/` folder at some other
level, a loose already-patched XEX (`TitleUpdate_default.xex`), or the
`TU_*` STFS package that `tools/prepare_game.py` extracts on the PC but
nothing extracted on the phone.

### Fixes in 0.9.2

- **On-device Title Update staging** (`pgr4_shell.cpp` `EnsureTitleUpdate`,
  reader in `pgr4_stfs.h`): before booting, the shell stages
  `<game_data_root>/TitleUpdate/default.xex` from the best candidate found
  in the imported tree (bounded DFS, depth 3): a real `TitleUpdate/` folder
  is passed directly, a loose `*titleupdate*.xex` is copied (XEX2 magic
  checked), and a `TU_*` PIRS/CON/LIVE package is parsed as a full STFS
  volume — the same Xenia-derived offsets as `tools/stfs.py` — extracting
  `default.xex` with every block SHA-1 verified against the package's own
  hash tables (tmp + rename, so a failure never leaves a truncated XEX).
  When nothing is staged the boot fails HERE with a loud verdict and a
  toast instead of the silent exit 1. `--update_data_root` is now always
  passed. The reader is header-only and shared with
  `scripts/test_stfs_native.cpp`, which replays the synthetic fixtures of
  `tools/test_stfs.py` against the exact shipped code (extraction is
  byte-identical to the Python reference; tampered blocks and garbage
  headers are rejected).
- **The bridge logs every TitleApp step** (`game/pgr4_android_bridge.cpp`):
  `Init`/`LaunchTitle` results now print their `rex::Result` error
  description, `Run` and `Shutdown` are bracketed, and `App::ReportError`
  is overridden to mirror the SDK's own failure message to stderr (+
  logcat `PGR4SMOKE`). stderr lands in `stderr.log`, so VER LOG shows the
  real reason of any future failed step.
- **stdout mirror**: `stdout.log` next to `stderr.log` (same trim policy)
  captures the SDK's console sink; the launcher appends both tails and the
  tail of the newest SDK log file under `{app.root}/logs` (or
  `{app.root}/whiteh/pgr4-android/logs`) to VER LOG.
- **IMPORTAR JUEGO accepts `TU_*` packages** as a valid Title Update (the
  gate previously required a file named `*titleupdate*`); the shell's
  on-device extraction covers package-only dumps.
- **Report dedup**: verdicts and allocator events were written twice to
  `gate_report.txt` (once directly, once through the `SDL_Log` mirror);
  both paths now write logcat + report exactly once.

