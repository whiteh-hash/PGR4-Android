#!/usr/bin/env python3
"""Apply the pinned Android adaptations to a clean ReXGlue v0.13.1 checkout."""

from pathlib import Path
import re
import shutil
import sys

if len(sys.argv) != 3:
    raise SystemExit("usage: apply_rexglue_android.py PATH_TO_REXGLUE PATH_TO_LIBADRENOTOOLS")

root = Path(sys.argv[1]).resolve()
adreno_root = Path(sys.argv[2]).resolve()
if not (adreno_root / "CMakeLists.txt").is_file():
    raise SystemExit(f"Missing libadrenotools source tree: {adreno_root}")
repo = Path(__file__).resolve().parent.parent




def replace_once(relative_path: str, old: str, new: str) -> None:
    path = root / relative_path
    content = path.read_text(encoding="utf-8")
    count = content.count(old)
    if count != 1:
        raise SystemExit(
            f"{relative_path}: expected one exact upstream block, found {count}; "
            "the pinned SDK source may have changed"
        )
    path.write_text(content.replace(old, new, 1), encoding="utf-8")

replace_once(
    "CMakeLists.txt",
    """project(
  ReXGlue
  VERSION 0.13.0
  LANGUAGES ${REXGLUE_LANGUAGES}
  DESCRIPTION "Xbox 360 Recompilation SDK"
)
# Floor only. Bump MAJOR.MINOR for API changes. Patch is derived from git tags
# in cmake/rex_version.cmake. See docs/RELEASING.md.""",
    """project(
  ReXGlue
  VERSION 0.13.0
  LANGUAGES ${REXGLUE_LANGUAGES}
  DESCRIPTION "Xbox 360 Recompilation SDK"
)
set(PGR4_ADRENOTOOLS_ROOT "@PGR4_ADRENOTOOLS_ROOT@")
# Floor only. Bump MAJOR.MINOR for API changes. Patch is derived from git tags
# in cmake/rex_version.cmake. See docs/RELEASING.md.""".replace("@PGR4_ADRENOTOOLS_ROOT@", adreno_root.as_posix()),
)


# Platform identity: CMake treats Android as UNIX, so it must be tested first.
replace_once(
    "CMakeLists.txt",
    "elseif (UNIX AND NOT APPLE)\n",
    """elseif (ANDROID)
  if (CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a"
      OR REX_TARGET_PROCESSOR MATCHES "aarch64|ARM64|arm64")
    set(REX_PLATFORM "android-arm64")
  else ()
    message(FATAL_ERROR "ReXGlue Android builds currently require arm64-v8a (got ${CMAKE_ANDROID_ARCH_ABI})")
  endif ()
elseif (UNIX AND NOT APPLE)
""",
)
replace_once(
    "CMakeLists.txt",
    'message(FATAL_ERROR "Unsupported platform. ReXGlue supports Windows, Linux, and macOS only.")',
    'message(FATAL_ERROR "Unsupported platform. ReXGlue Android port currently targets arm64-v8a; other supported platforms are Windows, Linux, and macOS.")',
)

# Bionic does not expose glibc's execinfo backtrace API. Keep signal/context
# crash reporting on Android, but omit this optional native stack walk there.
replace_once(
    "src/base/crash_posix.cpp",
    "constexpr int kBacktraceFrames = 32;",
    "#if !REX_PLATFORM_ANDROID\nconstexpr int kBacktraceFrames = 32;\n#endif",
)
replace_once(
    "src/base/crash_posix.cpp",
    "#include <execinfo.h>\n",
    "#if !REX_PLATFORM_ANDROID\n#include <execinfo.h>\n#endif\n",
)
replace_once(
    "src/base/crash_posix.cpp",
    """void LogBacktrace() {
  void* frames[kBacktraceFrames] = {};
  const int count = backtrace(frames, kBacktraceFrames);
  for (int i = 0; i < count; ++i) {
    WriteBacktraceFrame(static_cast<u32>(i), reinterpret_cast<u64>(frames[i]));
  }
}""",
    """void LogBacktrace() {
#if !REX_PLATFORM_ANDROID
  void* frames[kBacktraceFrames] = {};
  const int count = backtrace(frames, kBacktraceFrames);
  for (int i = 0; i < count; ++i) {
    WriteBacktraceFrame(static_cast<u32>(i), reinterpret_cast<u64>(frames[i]));
  }
#endif
}""",
)
replace_once(
    "src/base/crash_posix.cpp",
    """  void* primed = nullptr;
  backtrace(&primed, 1);
  for (size_t i = 0; i < kReporterSignals.size(); ++i) {""",
    """#if !REX_PLATFORM_ANDROID
  void* primed = nullptr;
  backtrace(&primed, 1);
#endif
  for (size_t i = 0; i < kReporterSignals.size(); ++i) {""",
)

# ReXGlue v0.13.1 calls a GetAndroidAPILevel() helper that does not exist in
# this SDK. The Android port's minimum API is 28, so API-26 symbols are available;
# resolve them dynamically and retain the existing fallback if a symbol is absent.
replace_once(
    "src/base/memory_posix.cpp",
    "/** Builds a shm_open name from a path, hashing long names on macOS (31 character limit). */",
    "#if !REX_PLATFORM_ANDROID\n/** Builds a shm_open name from a path, hashing long names on macOS (31 character limit). */",
)
replace_once(
    "src/base/memory_posix.cpp",
    "  return name;\n}\n\n#if REX_PLATFORM_ANDROID",
    "  return name;\n}\n#endif  // !REX_PLATFORM_ANDROID\n\n#if REX_PLATFORM_ANDROID",
)

replace_once(
    "src/base/memory_posix.cpp",
    """void AndroidInitialize() {
  if (rex::GetAndroidAPILevel() >= 26) {
    libandroid_ = dlopen("libandroid.so", RTLD_NOW);
    REX_ASSERT(libandroid_ != nullptr);
    if (libandroid_) {
      android_ASharedMemory_create_ = reinterpret_cast<decltype(android_ASharedMemory_create_)>(
          dlsym(libandroid_, "ASharedMemory_create"));
      REX_ASSERT(android_ASharedMemory_create_ != nullptr);
    }
  }
}""",
    """void AndroidInitialize() {
  libandroid_ = dlopen("libandroid.so", RTLD_NOW);
  REX_ASSERT(libandroid_ != nullptr);
  if (libandroid_) {
    android_ASharedMemory_create_ = reinterpret_cast<decltype(android_ASharedMemory_create_)>(
        dlsym(libandroid_, "ASharedMemory_create"));
    REX_ASSERT(android_ASharedMemory_create_ != nullptr);
  }
}""",
)
# On Android the shared-memory creation path ignores the POSIX access bits and
# the close path ignores the mapping name; mark both to satisfy -Werror.
replace_once(
    "src/base/memory_posix.cpp",
    """FileMappingHandle CreateFileMappingHandle(const std::filesystem::path& path, size_t length,
                                          PageAccess access, [[maybe_unused]] bool commit) {""",
    """FileMappingHandle CreateFileMappingHandle(const std::filesystem::path& path, size_t length,
                                          [[maybe_unused]] PageAccess access,
                                          [[maybe_unused]] bool commit) {""",
)
replace_once(
    "src/base/memory_posix.cpp",
    "void CloseFileMappingHandle(FileMappingHandle handle, const std::filesystem::path& path) {",
    "void CloseFileMappingHandle(FileMappingHandle handle,\n                            [[maybe_unused]] const std::filesystem::path& path) {",
)

# core_settings.h and init.cpp reference GetPerfSettings() unconditionally, so the
# settings translation unit must always compile even with perf counters disabled;
# the counter call-site macros stay gated behind REXGLUE_ENABLE_PERF_COUNTERS.
replace_once(
    "src/base/CMakeLists.txt",
    """if (REXGLUE_ENABLE_PERF_COUNTERS)
  target_sources(rexbase PRIVATE perf/counter.cpp)
  target_compile_definitions(
    rexbase PUBLIC $<$<NOT:$<CONFIG:Release>>:REXGLUE_ENABLE_PERF_COUNTERS>
  )
endif ()""",
    """target_sources(rexbase PRIVATE perf/counter.cpp)
if (REXGLUE_ENABLE_PERF_COUNTERS)
  target_compile_definitions(
    rexbase PUBLIC $<$<NOT:$<CONFIG:Release>>:REXGLUE_ENABLE_PERF_COUNTERS>
  )
endif ()""",
)

# Bionic exposes renameat2 only from API 30 and this port targets API 28, so
# Android uses the portable no-replace move fallback instead of the Linux fast path.
replace_once(
    "src/filesystem/host_file_posix.cpp",
    "int MoveNoReplace(const std::filesystem::path& from, const std::filesystem::path& to) {\n#if defined(__linux__)",
    "int MoveNoReplace(const std::filesystem::path& from, const std::filesystem::path& to) {\n#if defined(__linux__) && !defined(__ANDROID__)",
)
replace_once(
    "src/filesystem/host_file_posix.cpp",
    "bool NoNativeExclusiveMove(int error) {",
    "[[maybe_unused]] bool NoNativeExclusiveMove(int error) {",
)

# Install the maintained Android implementation as a separate translation unit.
android_source = repo / "patches/rexglue/threading_android.cpp"
android_threading = root / "src/base/threading_android.cpp"
if android_threading.exists():
    raise SystemExit("src/base/threading_android.cpp already exists; refusing to overwrite")
if not android_source.is_file():
    raise SystemExit("Missing maintained source: patches/rexglue/threading_android.cpp")
shutil.copyfile(android_source, android_threading)
android_text = android_threading.read_text(encoding="utf-8")
if 'static_assert(REX_PLATFORM_ANDROID, "This file is Android-only");' not in android_text:
    raise SystemExit("threading_android.cpp is missing its Android-only platform assertion")
if "GetAndroidAPILevel" in android_text or "#include <rex/main_android.h>" in android_text:
    raise SystemExit("threading_android.cpp still depends on the unavailable Android API helper")
if android_text.count("g_android_pthread_getname_np") < 3:
    raise SystemExit("threading_android.cpp is missing the Android pthread-name fallback")


replace_once(
    "src/base/CMakeLists.txt",
    """if (APPLE)
  target_link_libraries(rexbase PRIVATE pthread)
elseif (UNIX)
  target_link_libraries(rexbase PRIVATE pthread rt dl)
endif ()""",
    """if (APPLE)
  target_link_libraries(rexbase PRIVATE pthread)
elseif (ANDROID)
  target_link_libraries(rexbase PRIVATE dl)
elseif (UNIX)
  target_link_libraries(rexbase PRIVATE pthread rt dl)
endif ()""",
)

# Bionic has no ucontext API. Give Android its own AArch64 callee-saved stack switch.
replace_once(
    "include/rex/platform/thread.h",
    """#if REX_PLATFORM_LINUX || REX_PLATFORM_MAC
#if REX_PLATFORM_MAC && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700
#endif
#include <ucontext.h>
#include <cstdint>
#include <vector>
#endif""",
    """#if REX_PLATFORM_ANDROID
#include <cstdint>
#include <vector>
#elif REX_PLATFORM_LINUX || REX_PLATFORM_MAC
#if REX_PLATFORM_MAC && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700
#endif
#include <ucontext.h>
#include <cstdint>
#include <vector>
#endif""",
)
replace_once(
    "include/rex/platform/thread.h",
    """#elif REX_PLATFORM_LINUX || REX_PLATFORM_MAC
  ucontext_t context_{};
  std::vector<u8> stack_;
  void (*entry_)(void*) = nullptr;
  void* arg_ = nullptr;
  bool is_thread_fiber_ = false;

  static void Trampoline();""",
    """#elif REX_PLATFORM_ANDROID
  void* sp_ = nullptr;
  std::vector<u8> stack_;
  void (*entry_)(void*) = nullptr;
  void* arg_ = nullptr;
  bool is_thread_fiber_ = false;
  static void Trampoline();
#elif REX_PLATFORM_LINUX || REX_PLATFORM_MAC
  ucontext_t context_{};
  std::vector<u8> stack_;
  void (*entry_)(void*) = nullptr;
  void* arg_ = nullptr;
  bool is_thread_fiber_ = false;

  static void Trampoline();""",
)
replace_once(
    "src/base/CMakeLists.txt",
    """            exception_handler_posix.cpp
            fiber_posix.cpp
            instance_lock_posix.cpp""",
    """            exception_handler_posix.cpp
            instance_lock_posix.cpp""",
)
replace_once(
    "src/base/CMakeLists.txt",
    """            system_posix.cpp
            threading_posix.cpp
            utf8_posix.cpp""",
    """            system_posix.cpp
            utf8_posix.cpp""",
)
replace_once(
    "src/base/CMakeLists.txt",
    """            utf8_posix.cpp
  )
  if (APPLE)""",
    """            utf8_posix.cpp
  )
  if (ANDROID)
    target_sources(rexbase PRIVATE threading_android.cpp fiber_android.cpp)
  else ()
    target_sources(rexbase PRIVATE threading_posix.cpp fiber_posix.cpp)
  endif ()
  if (APPLE)""",
)

replace_once(
    "src/base/CMakeLists.txt",
    "exception_handler_posix.cpp fiber_posix.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON",
    "exception_handler_posix.cpp fiber_posix.cpp fiber_android.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON",
)
replace_once(
    "src/base/fiber_posix.cpp",
    "#if REX_PLATFORM_LINUX || REX_PLATFORM_MAC",
    "#if (REX_PLATFORM_LINUX || REX_PLATFORM_MAC) && !REX_PLATFORM_ANDROID",
)
# Install the Android-only fiber implementation carried in the reviewed patch.
fiber_patch = (repo / "patches/rexglue/0003-android-aarch64-fibers.patch").read_text(
    encoding="utf-8"
)
fiber_marker = "+++ b/src/base/fiber_android.cpp\n"
marker_at = fiber_patch.find(fiber_marker)
hunk_marker = "@@ -0,0 +1,142 @@\n"
hunk_at = fiber_patch.find(hunk_marker, marker_at)
if marker_at < 0 or hunk_at < 0:
    raise SystemExit("Could not extract the Android fiber implementation from patch 0003")
fiber_lines = []
for line in fiber_patch[hunk_at + len(hunk_marker):].splitlines():
    if not line.startswith("+"):
        break
    fiber_lines.append(line[1:])
fiber_source = "\n".join(fiber_lines) + "\n"
fiber_source = fiber_source.replace(
    " * @license     BSD 3-Clause License",
    " * @copyright   Based on the BSD-licensed Android fiber adaptation in FableDroid.\n"
    " *              Original Xenia fiber work copyright Ben Vanik (2021).\n"
    " * @license     BSD 3-Clause License",
    1,
)
fiber_destination = root / "src/base/fiber_android.cpp"
if fiber_destination.exists():
    raise SystemExit("src/base/fiber_android.cpp already exists; refusing to overwrite")
fiber_destination.write_text(fiber_source, encoding="utf-8")

# Carry SDL's Android ANativeWindow into the Xenos Vulkan presenter.
replace_once(
    "include/rex/platform/native_window.h",
    "    kX11,     /**< window is an X11 Window id stored as an integer and display a Display pointer. */\n",
    "    kX11,     /**< window is an X11 Window id stored as an integer and display a Display pointer. */\n"
    "    kAndroid, /**< window is an ANativeWindow pointer. */\n",
)
replace_once(
    "src/gpu/xenos/host/surface.h",
    "    kTypeIndexCAMetalLayer, /**< Presented via MoltenVK with VK_EXT_metal_surface. */\n",
    "    kTypeIndexCAMetalLayer, /**< Presented via MoltenVK with VK_EXT_metal_surface. */\n"
    "    kTypeIndexAndroidNativeWindow, /**< Presented via SDL's ANativeWindow on Android. */\n",
)
replace_once(
    "src/gpu/xenos/host/surface.h",
    "    kTypeFlagCAMetalLayer = static_cast<TypeFlags>(1) << kTypeIndexCAMetalLayer,\n",
    "    kTypeFlagCAMetalLayer = static_cast<TypeFlags>(1) << kTypeIndexCAMetalLayer,\n"
    "    kTypeFlagAndroidNativeWindow = static_cast<TypeFlags>(1) << kTypeIndexAndroidNativeWindow,\n",
)
replace_once(
    "src/gpu/xenos/host/surface.cpp",
    """    case NativeWindow::Type::kCocoa:
      return kTypeIndexCAMetalLayer;
    default:""",
    """    case NativeWindow::Type::kCocoa:
      return kTypeIndexCAMetalLayer;
    case NativeWindow::Type::kAndroid:
      return kTypeIndexAndroidNativeWindow;
    default:""",
)

presenter_path = root / "src/gpu/xenos/host/vulkan/vulkan_presenter.cpp"
presenter_text = presenter_path.read_text(encoding="utf-8")
type_fn = "gpu::Surface::TypeFlags VulkanPresenter::GetSurfaceTypesSupportedByInstance("
type_start = presenter_text.index(type_fn)
type_end = presenter_text.index("  return type_flags;", type_start)
type_block = presenter_text[type_start:type_end]
type_old = "#endif\n#if REX_PLATFORM_WIN32"
if type_block.count(type_old) != 1:
    raise SystemExit("vulkan_presenter.cpp: cannot locate Android surface extension insertion point")
type_block = type_block.replace(
    type_old,
    """#endif
#if REX_PLATFORM_ANDROID
  if (instance_extensions.ext_KHR_android_surface) {
    type_flags |= gpu::Surface::kTypeFlagAndroidNativeWindow;
  }
#endif
#if REX_PLATFORM_WIN32""",
    1,
)
presenter_text = presenter_text[:type_start] + type_block + presenter_text[type_end:]

switch_start = presenter_text.index("switch (surface_type)")
switch_old = "#endif\n#if REX_PLATFORM_WIN32\n      case gpu::Surface::kTypeIndexWin32HWND"
switch_new = """#endif
#if REX_PLATFORM_ANDROID
      case gpu::Surface::kTypeIndexAndroidNativeWindow: {
        auto& android_surface = static_cast<const gpu::NativeSurface&>(new_surface);
        VkAndroidSurfaceCreateInfoKHR surface_create_info{};
        surface_create_info.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
        surface_create_info.window = static_cast<ANativeWindow*>(android_surface.GetHWND());
        vulkan_surface_create_result = ifn.vkCreateAndroidSurfaceKHR(
            instance, &surface_create_info, nullptr, &paint_context_.vulkan_surface);
      } break;
#endif
#if REX_PLATFORM_WIN32
      case gpu::Surface::kTypeIndexWin32HWND"""
switch_tail = presenter_text[switch_start:]
if switch_tail.count(switch_old) != 1:
    raise SystemExit("vulkan_presenter.cpp: cannot locate Android surface creation insertion point")
presenter_text = presenter_text[:switch_start] + switch_tail.replace(switch_old, switch_new, 1)
presenter_path.write_text(presenter_text, encoding="utf-8")

replace_once(
    "src/ui/sdl3/sdl3_ui_driver.cpp",
    "  const SDL_PropertiesID props = SDL_GetWindowProperties(s.window);\n",
    """  const SDL_PropertiesID props = SDL_GetWindowProperties(s.window);
  if (void* native_window =
          SDL_GetPointerProperty(props, SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, nullptr)) {
    result.type = NativeWindow::Type::kAndroid;
    result.window = native_window;
    return result;
  }
""",
)

# Android's process executable is app_process64; resolve the native library instead.
replace_once(
    "src/base/platform/file_posix.cpp",
    """#else
  std::error_code ec;
  std::filesystem::path path = std::filesystem::read_symlink("/proc/self/exe", ec);""",
    """#elif defined(__ANDROID__)
  Dl_info info{};
  if (dladdr(reinterpret_cast<const void*>(&GetExecutablePath), &info) != 0 &&
      info.dli_fname != nullptr) {
    return std::filesystem::path(info.dli_fname);
  }
  return {};
#else
  std::error_code ec;
  std::filesystem::path path = std::filesystem::read_symlink("/proc/self/exe", ec);""",
)

# The GPU module also pulls X11/Wayland development packages on non-Apple
# platforms; Android uses SDL's native Android window and Vulkan surface instead.
replace_once(
    "src/gpu/CMakeLists.txt",
    "target_link_libraries(rexgpu ${REX_GPU_SCOPE} rexbase)",
    "target_link_libraries(rexgpu ${REX_GPU_SCOPE} rexbase)\ntarget_link_libraries(rexgpu PRIVATE adrenotools)",
)

# vulkan_instance.cpp (which calls adrenotools_open_libvulkan) compiles inside
# the rexgpu-xenos-vulkan target, not rexgpu, so that target needs the
# AdrenoTools include path and the static library for the symbol.
replace_once(
    "src/gpu/xenos/CMakeLists.txt",
    "target_compile_definitions(rexgpu-xenos-vulkan PRIVATE REX_GPU_XENOS_STATIC)",
    """target_compile_definitions(rexgpu-xenos-vulkan PRIVATE REX_GPU_XENOS_STATIC)
if (TARGET adrenotools)
  target_include_directories(rexgpu-xenos-vulkan PRIVATE "${PGR4_ADRENOTOOLS_ROOT}/include")
  target_link_libraries(rexgpu-xenos-vulkan PRIVATE adrenotools)
endif ()""",
)

replace_once(
    "include/rex/platform/dynlib.h",
    """  bool Attach(const std::filesystem::path& path);

  /** Closes the library. Safe when nothing is loaded. */""",
    """  bool Attach(const std::filesystem::path& path);

  /** Takes ownership of a handle opened by an external loader such as adrenotools. */
  void Adopt(void* handle) {
    Close();
    handle_ = handle;
    last_error_.clear();
  }

  /** Closes the library. Safe when nothing is loaded. */""",
)

replace_once(
    "src/gpu/xenos/host/vulkan/vulkan_instance.cpp",
    """#include <rex/logging/log_category.h>""",
    """#include <rex/logging/log_category.h>
#if REX_PLATFORM_ANDROID
#include <adrenotools/driver.h>
#include <dlfcn.h>
#include <cstdlib>
#endif""",
)

replace_once(
    "src/gpu/xenos/host/vulkan/vulkan_instance.cpp",
    """#else
  loader_loaded = vulkan_instance->loader_.Load(kVulkanLoader);
  if (!loader_loaded) {
    REXUI_FAIL(nullptr, "Failed to load {}", kVulkanLoader);
  }
#endif""",
    """#elif REX_PLATFORM_ANDROID
  const char* hook_dir = std::getenv("PGR4_NATIVE_LIB_DIR");
  const char* custom_dir = std::getenv("PGR4_GPU_DRIVER_DIR");
  const char* custom_name = std::getenv("PGR4_GPU_DRIVER_NAME");
  if (hook_dir && custom_dir && custom_name) {
    void* custom_loader = adrenotools_open_libvulkan(
        RTLD_NOW, ADRENOTOOLS_DRIVER_CUSTOM, nullptr, hook_dir,
        custom_dir, custom_name, nullptr, nullptr);
    if (custom_loader) {
      vulkan_instance->loader_.Adopt(custom_loader);
      loader_loaded = true;
      REXUI_INFO("Loaded selected custom Vulkan driver: {}", custom_name);
    } else {
      REXUI_WARN("Custom Vulkan driver failed to load; falling back to system driver");
    }
  }
  if (!loader_loaded && hook_dir) {
    void* system_loader = adrenotools_open_libvulkan(
        RTLD_NOW, 0, nullptr, hook_dir, nullptr, nullptr, nullptr, nullptr);
    if (system_loader) {
      vulkan_instance->loader_.Adopt(system_loader);
      loader_loaded = true;
      REXUI_INFO("Loaded system Vulkan driver through AdrenoTools");
    }
  }
  if (!loader_loaded) {
    loader_loaded = vulkan_instance->loader_.Load(kVulkanLoader);
  }
  if (!loader_loaded) {
    REXUI_FAIL(nullptr, "Failed to load Vulkan through AdrenoTools or {}", kVulkanLoader);
  }
#else
  loader_loaded = vulkan_instance->loader_.Load(kVulkanLoader);
  if (!loader_loaded) {
    REXUI_FAIL(nullptr, "Failed to load {}", kVulkanLoader);
  }
#endif""",
)

replace_once(
    "src/gpu/CMakeLists.txt",
    """if (NOT WIN32 AND NOT APPLE)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(X11_XCB REQUIRED x11-xcb)
  pkg_check_modules(WAYLAND REQUIRED wayland-client)
  target_include_directories(
    rexgpu ${REX_GPU_SCOPE} ${X11_XCB_INCLUDE_DIRS} ${WAYLAND_INCLUDE_DIRS}
  )
  target_link_libraries(rexgpu ${REX_GPU_SCOPE} ${X11_XCB_LIBRARIES} ${WAYLAND_LIBRARIES})
endif ()""",
    """if (NOT WIN32 AND NOT APPLE AND NOT ANDROID)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(X11_XCB REQUIRED x11-xcb)
  pkg_check_modules(WAYLAND REQUIRED wayland-client)
  target_include_directories(
    rexgpu ${REX_GPU_SCOPE} ${X11_XCB_INCLUDE_DIRS} ${WAYLAND_INCLUDE_DIRS}
  )
  target_link_libraries(rexgpu ${REX_GPU_SCOPE} ${X11_XCB_LIBRARIES} ${WAYLAND_LIBRARIES})
endif ()""",
)

# The SDK's host-allocator forwarders route every operator new/delete in a
# rexglue binary through NewBlock/DeleteBlock (librexbase), whose free path
# validates a per-block header. On Android that invariant is broken by the
# shared libc++: the extern-template explicit instantiations of std::string
# and std::vector live in libc++_shared.so, so buffers created by
# basic_string::__init & friends are allocated with libc++'s own operator
# new (plain malloc, no header), while the module-inlined destructors free
# them through the module's operator delete -> DeleteBlock. The first heap
# string freed inside any rexglue module then aborts the process
# (BlockError::kForeignPointer -> Break() -> abort(), SIGABRT). Observed at
# Gate B boot: rex::CLIArgList::Parse freeing the long --app.root /
# --game_data_root argv strings (librexbase DeleteBlock+0x114, called from
# pgr4_recompiled_entry). Compiling the libc++ template instantiations into
# every target restores the pairing: construction and destruction of the
# same std object happen in the same binary, through the same forwarders.
replace_once(
    "cmake/rexglue_target.cmake",
    """    target_sources(
      ${target_name} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/rexglue_host_alloc_stub.cpp"
    )
  endif ()
endfunction ()""",
    """    target_sources(
      ${target_name} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/rexglue_host_alloc_stub.cpp"
    )
    # Android: keep libc++ template instantiations local to each binary. With
    # the shared libc++_shared the explicit instantiations of std::string/std::vector
    # live in libc++_shared.so and allocate with its operator new (plain
    # malloc), which DeleteBlock cannot recognize on free -> kForeignPointer
    # abort. Local instantiations pair new/delete inside this target.
    target_compile_definitions(${target_name} PRIVATE _LIBCPP_DISABLE_EXTERN_TEMPLATE)
  endif ()
endfunction ()""",
)

# ---------------------------------------------------------------------------
# Host allocator unification (0.9.1-gateb-alloc2, local Android patch).
#
# Run #16 fixed the SIGABRT by compiling libc++ template instantiations into
# every rexglue binary, but hundreds of kForeignPointer check failures
# remained during title boot: the NON-template half of libc++ lives compiled
# inside libc++_shared.so (std::filesystem — librexfilesystem imports 16 of
# its symbols — plus std::locale and the iostream machinery), so objects
# built by that code are allocated with libc++'s own operator new (plain
# malloc, scudo pointers) and are still freed through the modules' operator
# delete -> DeleteBlock, whose per-block header check cannot recognize them.
#
# Rebuilding libc++ is not an option and per-pointer ownership tracking
# would cost real memory on every allocation, so the Android build
# unifies the process on ONE allocator instead: AllocBlock/DeleteBlock
# become thin, headerless wrappers over BackendAlloc/BackendFree
# (bionic malloc/scudo). Every pointer in the process is then a plain
# malloc pointer — SDL3, libc++_shared, all rexglue modules and the game —
# and freeing from any module is correct. Scudo's own hardening (quarantine,
# double-free and invalid-free detection with clear abort messages, visible
# through the crash handler and the stderr mirror) replaces the magic
# checks. Counters survive (CountAlloc exact, CountFree exact for sized
# deletes); HostSize returns 0 (it has no callers in the SDK).
replace_once(
    "src/base/host_alloc.cpp",
    """u64 Pack(u64 size, Tag tag, detail::AllocType type) noexcept {
  return size | (static_cast<u64>(tag) << kSizeBits) | (static_cast<u64>(type) << 56);
}""",
    """#if !REX_PLATFORM_ANDROID
u64 Pack(u64 size, Tag tag, detail::AllocType type) noexcept {
  return size | (static_cast<u64>(tag) << kSizeBits) | (static_cast<u64>(type) << 56);
}
#endif  // !REX_PLATFORM_ANDROID""",
)
replace_once(
    "src/base/host_alloc.cpp",
    """Header* HeaderOf(void* ptr) noexcept {
  return reinterpret_cast<Header*>(static_cast<u8*>(ptr) - kHeaderSize);
}""",
    """#if !REX_PLATFORM_ANDROID
Header* HeaderOf(void* ptr) noexcept {
  return reinterpret_cast<Header*>(static_cast<u8*>(ptr) - kHeaderSize);
}
#endif  // !REX_PLATFORM_ANDROID""",
)
replace_once(
    "src/base/host_alloc.cpp",
    """void ReportError(detail::BlockError error, const void* ptr) noexcept {""",
    """#if !REX_PLATFORM_ANDROID
void ReportError(detail::BlockError error, const void* ptr) noexcept {""",
)
replace_once(
    "src/base/host_alloc.cpp",
    """  std::fprintf(stderr, "host allocator: %p: %s\\n", ptr, kText[static_cast<size_t>(error)]);
  rex::platform::Break();
  std::abort();
}""",
    """  std::fprintf(stderr, "host allocator: %p: %s\\n", ptr, kText[static_cast<size_t>(error)]);
  rex::platform::Break();
  std::abort();
}
#endif  // !REX_PLATFORM_ANDROID""",
)
replace_once(
    "src/base/host_alloc.cpp",
    """size_t HostSize(const void* ptr) noexcept {
  const Header* header = reinterpret_cast<const Header*>(static_cast<const u8*>(ptr) - kHeaderSize);
  return static_cast<size_t>(header->packed & kSizeMask);
}""",
    """size_t HostSize(const void* ptr) noexcept {
#if !REX_PLATFORM_ANDROID
  const Header* header = reinterpret_cast<const Header*>(static_cast<const u8*>(ptr) - kHeaderSize);
  return static_cast<size_t>(header->packed & kSizeMask);
#else
  (void)ptr;
  return 0;
#endif
}""",
)
replace_once(
    "src/base/host_alloc.cpp",
    """void* AllocBlock(size_t size, size_t align, detail::AllocType type) noexcept {
  if (g_fail_count.load(std::memory_order_relaxed) != 0 &&
      g_fail_count.fetch_sub(1, std::memory_order_relaxed) != 0) {
    return nullptr;
  }
  if (align != 0 && !std::has_single_bit(align)) {
    return nullptr;
  }
  const size_t effective = align > kHeaderSize ? align : kHeaderSize;
  if (size > kSizeMask || size > SIZE_MAX - effective - kHeaderSize) {
    return nullptr;
  }
  const size_t offset = effective;
  void* base = BackendAlloc(offset + size, effective);
  if (!base) {
    return nullptr;
  }
  u8* user = static_cast<u8*>(base) + offset;
  const Tag tag = t_thread.tag;
  Header* header = HeaderOf(user);
  header->magic = kLiveMagic;
  header->base_offset = static_cast<u32>(offset);
  header->packed = Pack(size, tag, type);
  if constexpr (kChecks) {
    std::memset(user, kNewFill, size);
  }
#ifdef REXGLUE_ENABLE_PROFILING
  if (ReportAlloc(user, size, tag)) {
    header->packed |= kReportedBit;
  }
#endif
  CountAlloc(tag, size);
  return user;
}""",
    """void* AllocBlock(size_t size, size_t align, detail::AllocType type) noexcept {
#if !REX_PLATFORM_ANDROID
  if (g_fail_count.load(std::memory_order_relaxed) != 0 &&
      g_fail_count.fetch_sub(1, std::memory_order_relaxed) != 0) {
    return nullptr;
  }
  if (align != 0 && !std::has_single_bit(align)) {
    return nullptr;
  }
  const size_t effective = align > kHeaderSize ? align : kHeaderSize;
  if (size > kSizeMask || size > SIZE_MAX - effective - kHeaderSize) {
    return nullptr;
  }
  const size_t offset = effective;
  void* base = BackendAlloc(offset + size, effective);
  if (!base) {
    return nullptr;
  }
  u8* user = static_cast<u8*>(base) + offset;
  const Tag tag = t_thread.tag;
  Header* header = HeaderOf(user);
  header->magic = kLiveMagic;
  header->base_offset = static_cast<u32>(offset);
  header->packed = Pack(size, tag, type);
  if constexpr (kChecks) {
    std::memset(user, kNewFill, size);
  }
#ifdef REXGLUE_ENABLE_PROFILING
  if (ReportAlloc(user, size, tag)) {
    header->packed |= kReportedBit;
  }
#endif
  CountAlloc(tag, size);
  return user;
#else
  // PGR4 Android: headerless pass-through — see the block comment above.
  // Guards kept: failure injection (tests) and alignment validation.
  (void)type;
  if (g_fail_count.load(std::memory_order_relaxed) != 0 &&
      g_fail_count.fetch_sub(1, std::memory_order_relaxed) != 0) {
    return nullptr;
  }
  if (align != 0 && !std::has_single_bit(align)) {
    return nullptr;
  }
  if (size > kSizeMask) {
    return nullptr;
  }
  void* user = BackendAlloc(size, align);
  if (!user) {
    return nullptr;
  }
  CountAlloc(t_thread.tag, size);
  return user;
#endif
}""",
)
replace_once(
    "src/base/host_alloc.cpp",
    """void DeleteBlock(void* ptr, size_t size, AllocType type) noexcept {
  if (!ptr) {
    return;
  }
  Header* header = HeaderOf(ptr);
  if (reinterpret_cast<uintptr_t>(ptr) % kHeaderSize != 0 || header->magic != kLiveMagic) {
    ReportError(BlockError::kForeignPointer, ptr);
    return;
  }
  if constexpr (kChecks) {
    const AllocType made = static_cast<AllocType>((header->packed >> 56) & 0x7F);
    if (made != type && made != AllocType::kRaw && type != AllocType::kRaw) {
      ReportError(BlockError::kTypeMismatch, ptr);
      return;
    }
    if (size != 0 && size != (header->packed & kSizeMask)) {
      ReportError(BlockError::kSizeMismatch, ptr);
      return;
    }
  }
  const size_t block_size = static_cast<size_t>(header->packed & kSizeMask);
  const Tag tag = static_cast<Tag>((header->packed >> kSizeBits) & 0xFF);
  const size_t offset = header->base_offset;
#ifdef REXGLUE_ENABLE_PROFILING
  if (header->packed & kReportedBit) {
    ReportFree(ptr, tag);
  }
#endif
  header->magic = kFreedMagic;
  if constexpr (kChecks) {
    std::memset(ptr, kFreedFill, block_size);
  }
  CountFree(tag, block_size);
  BackendFree(static_cast<u8*>(ptr) - offset, offset > kHeaderSize);
}""",
    """void DeleteBlock(void* ptr, size_t size, AllocType type) noexcept {
#if !REX_PLATFORM_ANDROID
  if (!ptr) {
    return;
  }
  Header* header = HeaderOf(ptr);
  if (reinterpret_cast<uintptr_t>(ptr) % kHeaderSize != 0 || header->magic != kLiveMagic) {
    ReportError(BlockError::kForeignPointer, ptr);
    return;
  }
  if constexpr (kChecks) {
    const AllocType made = static_cast<AllocType>((header->packed >> 56) & 0x7F);
    if (made != type && made != AllocType::kRaw && type != AllocType::kRaw) {
      ReportError(BlockError::kTypeMismatch, ptr);
      return;
    }
    if (size != 0 && size != (header->packed & kSizeMask)) {
      ReportError(BlockError::kSizeMismatch, ptr);
      return;
    }
  }
  const size_t block_size = static_cast<size_t>(header->packed & kSizeMask);
  const Tag tag = static_cast<Tag>((header->packed >> kSizeBits) & 0xFF);
  const size_t offset = header->base_offset;
#ifdef REXGLUE_ENABLE_PROFILING
  if (header->packed & kReportedBit) {
    ReportFree(ptr, tag);
  }
#endif
  header->magic = kFreedMagic;
  if constexpr (kChecks) {
    std::memset(ptr, kFreedFill, block_size);
  }
  CountFree(tag, block_size);
  BackendFree(static_cast<u8*>(ptr) - offset, offset > kHeaderSize);
#else
  // PGR4 Android: headerless pass-through — see the block comment above.
  // A foreign pointer here is impossible by construction: every allocation
  // in the process is a plain malloc pointer, so BackendFree is always the
  // correct free. Double frees are caught by scudo with a clear message.
  (void)type;
  if (!ptr) {
    return;
  }
  CountFree(t_thread.tag, size);
  BackendFree(ptr, false);
#endif
}""",
)

replace_once(
    "src/base/host_alloc.cpp",
    """#ifdef NDEBUG
constexpr bool kChecks = false;
#else
constexpr bool kChecks = true;
#endif

constexpr size_t kHeaderSize = 16;""",
    """#if !REX_PLATFORM_ANDROID
#ifdef NDEBUG
constexpr bool kChecks = false;
#else
constexpr bool kChecks = true;
#endif
#endif  // !REX_PLATFORM_ANDROID

constexpr size_t kHeaderSize = 16;""",
)
replace_once(
    "src/base/host_alloc.cpp",
    """constexpr u32 kLiveMagic = 0xA110C8ED;
constexpr u32 kFreedMagic = 0xDEADF00D;
constexpr u8 kNewFill = 0xCD;
constexpr u8 kFreedFill = 0xDD;""",
    """#if !REX_PLATFORM_ANDROID
constexpr u32 kLiveMagic = 0xA110C8ED;
constexpr u32 kFreedMagic = 0xDEADF00D;
constexpr u8 kNewFill = 0xCD;
constexpr u8 kFreedFill = 0xDD;
#endif  // !REX_PLATFORM_ANDROID""",
)

# Do not ask the Android NDK for desktop Linux window and audio development packages.
replace_once(
    "thirdparty/CMakeLists.txt",
    "if (UNIX AND NOT APPLE)\n  set(SDL_X11 ON)",
    "if (UNIX AND NOT APPLE AND NOT ANDROID)\n  set(SDL_X11 ON)",
)

# Register AdrenoTools from inside ReXGlue's thirdparty directory. The SDK's
# host-allocator audit exempts only targets created beneath this directory;
# adding this external project from the SDK root incorrectly audits its hooks.
thirdparty_cmake = root / "thirdparty/CMakeLists.txt"
thirdparty_text = thirdparty_cmake.read_text(encoding="utf-8")
adreno_subdir = 'add_subdirectory("${PGR4_ADRENOTOOLS_ROOT}" "${CMAKE_BINARY_DIR}/adrenotools")'
if adreno_subdir in thirdparty_text:
    raise SystemExit("AdrenoTools is already registered in thirdparty/CMakeLists.txt")
thirdparty_text += (
    "\n# PGR4 Android Vulkan driver loader and linker hooks.\n"
    + adreno_subdir
    + "\n"
)
thirdparty_cmake.write_text(thirdparty_text, encoding="utf-8")

# The SDK's third-party audit (rexglue_check_third_party_rows) fails the build
# when a folder under thirdparty/ has no row in the appendix table. AdrenoTools
# is fetched by the Android CI instead of shipped as an SDK submodule, so its
# row is appended as the last row of the 'Folders in thirdparty' table.
appendix_path = root / "docs/site/pages/appendix/third-party.md"
appendix_text = appendix_path.read_text(encoding="utf-8")
if "| libadrenotools |" in appendix_text:
    raise SystemExit("libadrenotools already has a third-party appendix row")
heading_at = appendix_text.find("## Folders in `thirdparty`")
if heading_at < 0:
    raise SystemExit("third-party.md is missing the 'Folders in thirdparty' section")
next_heading_at = appendix_text.find("\n## ", heading_at + 1)
section_end = next_heading_at + 1 if next_heading_at >= 0 else len(appendix_text)
section = appendix_text[heading_at:section_end]
section_rows = list(re.finditer(r"^\|[^\n]*\|$", section, re.MULTILINE))
adreno_row = (
    "| libadrenotools | fetched by the Android port CI | "
    "[bylaws/libadrenotools](https://github.com/bylaws/libadrenotools) | BSD-2-Clause | "
    "`libadrenotools/LICENSE` | `rexgpu` (Android Vulkan driver loader) | "
    "license text, library source, relinking allowed |"
)
if section_rows:
    insert_at = heading_at + section_rows[-1].end()
    appendix_text = appendix_text[:insert_at] + "\n" + adreno_row + appendix_text[insert_at:]
else:
    heading_line_end = appendix_text.index("\n", heading_at)
    appendix_text = (appendix_text[:heading_line_end + 1] + "\n" + adreno_row
                     + appendix_text[heading_line_end + 1:])
appendix_path.write_text(appendix_text, encoding="utf-8")

checks = {
    root / "CMakeLists.txt": 'set(REX_PLATFORM "android-arm64")',
    root / "src/base/CMakeLists.txt": "fiber_android.cpp",
    root / "src/base/crash_posix.cpp": "#if !REX_PLATFORM_ANDROID",
    root / "src/base/threading_android.cpp": "REX_PLATFORM_ANDROID",
    root / "src/gpu/xenos/host/surface.h": "kTypeIndexAndroidNativeWindow",
    root / "src/gpu/xenos/host/vulkan/vulkan_presenter.cpp": "vkCreateAndroidSurfaceKHR",
    root / "src/ui/sdl3/sdl3_ui_driver.cpp": "SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER",
    root / "src/base/platform/file_posix.cpp": "defined(__ANDROID__)",
    root / "src/base/memory_posix.cpp": "android_ASharedMemory_create_",
    root / "src/base/memory_posix.cpp": "#if !REX_PLATFORM_ANDROID",
    root / "src/base/threading_android.cpp": "g_android_pthread_getname_np",
    root / "src/gpu/CMakeLists.txt": "NOT WIN32 AND NOT APPLE AND NOT ANDROID",
    root / "thirdparty/CMakeLists.txt": "UNIX AND NOT APPLE AND NOT ANDROID",
    root / "cmake/rexglue_target.cmake": "_LIBCPP_DISABLE_EXTERN_TEMPLATE",
    root / "src/base/host_alloc.cpp": "headerless pass-through — see the block comment above",
    root / "docs/site/pages/appendix/third-party.md": "| libadrenotools |",
}
for path, needle in checks.items():
    if needle not in path.read_text(encoding="utf-8"):
        raise SystemExit(f"Android patch verification failed: {path.relative_to(root)} lacks {needle!r}")

for relative_path in ("src/base/memory_posix.cpp", "src/base/threading_android.cpp"):
    if "GetAndroidAPILevel" in (root / relative_path).read_text(encoding="utf-8"):
        raise SystemExit(f"Android patch verification failed: unresolved GetAndroidAPILevel remains in {relative_path}")

if not (root / "src/base/threading_android.cpp").is_file():
    raise SystemExit("Android threading backend was not created")
print("Applied and verified Android ARM64 adaptations with an independent threading backend.")
