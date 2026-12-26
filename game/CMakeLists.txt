# libpgr4_recompiled.so — the recompiled PGR4 game code + the Android bridge.
#
# Gate B build (docs/CODEGEN.md). The generated code tree (game/generated/)
# comes from running rexglue codegen on YOUR OWN copy of PGR4; it is never
# committed. The bridge (pgr4_android_bridge.cpp) is the only hand-written
# source here.
#
# Requires an installed ReXGlue Android SDK package (rexglue CONFIG) built
# from the same runtime build the APK ships:
#
#   cmake --install .work/build-android --prefix .work/rexglue-install
#
# Configure and build (arm64-v8a):
#
#   cmake -S game -B game/build-android -G Ninja \
#     -DCMAKE_TOOLCHAIN_FILE="$ANDROID_HOME/ndk/29.0.14206865/build/cmake/android.toolchain.cmake" \
#     -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=28 -DANDROID_STL=c++_shared \
#     -DCMAKE_BUILD_TYPE=Release \
#     -DCMAKE_PREFIX_PATH="$PWD/.work/rexglue-install" \
#     -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=BOTH
#   cmake --build game/build-android --target pgr4_recompiled
#
# CI contract build (no game data): -DPGR4_ANDROID_STUB_INIT=ON compiles the
# bridge against a synthetic init header and links the real SDK, proving the
# target contract (entry export, rex::sdk linkage, host allocator forwarders)
# without any proprietary content.

cmake_minimum_required(VERSION 3.25)
project(pgr4_recompiled_android LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(PGR4_ANDROID_STUB_INIT
       "Build the bridge against a synthetic init header (CI contract test)"
       OFF)

find_package(rexglue 0.13.1 REQUIRED CONFIG)

if (PGR4_ANDROID_STUB_INIT)
  # Synthetic codegen output: the pch/init header contract only, no game data.
  set(_stub_dir "${CMAKE_CURRENT_BINARY_DIR}/stub-include/generated")
  file(MAKE_DIRECTORY "${_stub_dir}")
  file(WRITE "${_stub_dir}/pgr4_recompiled_pch.h" "\
// CI stub of the codegen PCH contract (docs/CODEGEN.md). No game data.
#pragma once
#include <rex/ppc/image.h>
#ifndef REX_PHYSICAL_OFFSET_IN_CODE
#error \"REX_PHYSICAL_OFFSET_IN_CODE comes from rex::base, link the target to rex::sdk\"
#endif
// The real pch only declares this (the generated init.cpp defines it); the
// stub both declares and defines it so the contract build links.
inline const rex::ppc::PPCImage kPPCImageConfig{};
")
  file(WRITE "${_stub_dir}/pgr4_recompiled_init.h" "\
// CI stub of the codegen init header contract (docs/CODEGEN.md). No game data.
#pragma once
#include \"pgr4_recompiled_pch.h\"
")

  add_library(pgr4_recompiled SHARED pgr4_android_bridge.cpp)
  target_include_directories(pgr4_recompiled PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/stub-include"
  )
  target_compile_definitions(pgr4_recompiled PRIVATE PGR4_ANDROID_STUB_INIT=1)
  target_link_libraries(pgr4_recompiled PRIVATE rex::sdk)
  rexglue_apply_target_settings(pgr4_recompiled)
  rexglue_link_host_allocator(pgr4_recompiled)
else ()
  if (NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/pgr4_recompiled_manifest.toml")
    message(FATAL_ERROR
      "game/pgr4_recompiled_manifest.toml not found. Run rexglue codegen from "
      "your own PGR4 copy first (docs/CODEGEN.md); the manifest is user "
      "provided and never committed.")
  endif ()

  # rexglue_project wires codegen (generated/sources.cmake), the recompiler
  # options and the pgr4_recompiled_codegen target. The generated sources are
  # produced by the host codegen run, so the Android-side imported rexglue
  # tool never executes unless codegen inputs change. The upstream manifest
  # writes the codegen output one level below generated/ (generated/default),
  # so the OUTPUT_DIR must match it or the source list would read empty.
  rexglue_project(pgr4_recompiled OUTPUT_DIR generated/default)

  add_library(pgr4_recompiled SHARED pgr4_android_bridge.cpp)
  rexglue_setup_target(pgr4_recompiled NO_COPY)
  # On x86_64 the large code model's GOTOFF64 relocations require
  # non-preemptible (hidden) guest symbols inside the shared library. The
  # bridge keeps its own explicit default-visibility exports above; Android
  # (aarch64) links fine either way, so the flag stays x86_64-only.
  if (CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    target_compile_options(pgr4_recompiled PRIVATE -fvisibility=hidden)
    if (TARGET pgr4_recompiled_recompiled)
      target_compile_options(pgr4_recompiled_recompiled PRIVATE -fvisibility=hidden)
    endif ()
  endif ()
endif ()

add_custom_command(TARGET pgr4_recompiled POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E echo "built: $<TARGET_FILE:pgr4_recompiled>"
  VERBATIM
)

# 0.9.2-gateb-tu: the bridge mirrors TitleApp errors and every lifecycle step
# through __android_log_print. liblog is not pulled in transitively by the
# SDK libraries (the contract link fails with "undefined symbol:
# __android_log_print" without this), so link it explicitly.
find_library(PGR4_ANDROID_LOG_LIB log REQUIRED)
target_link_libraries(pgr4_recompiled PRIVATE ${PGR4_ANDROID_LOG_LIB})
