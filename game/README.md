# game/ — the recompiled PGR4 title (Gate B)

This folder builds `libpgr4_recompiled.so`, the recompiled game code plus the
Android app bridge (`pgr4_android_bridge.cpp`).

Committed here:

- `CMakeLists.txt` — the Android build of the title shared library, on the SDK
  `find_package(rexglue CONFIG)` contract.
- `pgr4_android_bridge.cpp` — the `rex::app::TitleApp` bridge that exports
  `pgr4_recompiled_entry(argc, argv)` for the host shell.

Provided locally by you and **never committed** (git-ignored upstream):

- `pgr4_recompiled_manifest.toml` — your codegen manifest.
- `generated/` — the generated C++ tree from your own disc dump.
- `gw/` — optional Geometry Wars title tree (`gw/gw_manifest.toml`).

See docs/CODEGEN.md for the full bring-your-own-disc flow and
docs/ANDROID_PORT.md for the gate plan.
