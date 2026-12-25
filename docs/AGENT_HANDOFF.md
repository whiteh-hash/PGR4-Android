# Agent handoff — PGR4 Android

## Owner-approved direction

- The selected touch layout is **Type 2 — Competitive Immersive**.
- Read and follow docs/TOUCH_HUD_DESIGN.md before changing touch controls.
- Do not redesign the HUD, switch to portrait, or replace the separate steering / accelerator / brake / handbrake controls with a generic joystick.
- The owner asked that the control design be left documented for the agent to finish and validate. The owner did not ask for another round of speculative CI patches.

## Current CI failure to investigate

Latest inspected run: **#52**, run ID **51820168265**, commit **32c24b21a01bb1abd0923e31cff6889ee83ae645**.

The ReXGlue Android ARM64 runtime job fails during **Configure Android runtime**. Exact CMake diagnostic:

```
CMake Error at cmake/rexglue_third_party.cmake:51 (message):
  third party: these folders have no row in
  .work/rexglue-sdk/docs/site/pages/appendix/third-party.md

    thirdparty/libadrenotools
```

The runtime build, linker-hook staging, verification and install steps are skipped. The host APK and Gate B contract jobs are skipped as a consequence. The later artifact-upload failure for the install tree is secondary: CMake never created that install tree.

Do not treat this as the old host-allocator audit error. The current blocker is the SDK third-party inventory check. Inspect the pinned ReXGlue v0.13.1 third-party registration rules and make the smallest correct change. Do not suppress or disable the SDK audit.

Run #52: https://github.com/whiteh-hash/PGR4-Android/actions/runs/51820168265

## Existing touch implementation to preserve and complete

- host/android/app/src/main/java/dev/whiteh/pgr4/Pgr4TouchHud.java
- host/android/app/src/main/java/dev/whiteh/pgr4/Pgr4Activity.java
- host/android/app/src/main/jni/pgr4_shell.cpp

The Java overlay currently sends steering, throttle, brake, handbrake and pause through JNI into an SDL virtual gamepad. This path is source-level work only; it has not yet been proven by a green APK build or a physical-device test.

Important truthfulness constraints:
- Speed is currently a placeholder; do not invent live km/h.
- Position, lap, gear and minimap are not yet connected to game telemetry.
- There is no drag-to-reposition HUD editor.
- Do not report controls as working until SDL input is verified in-game on a built APK.

## Required finish sequence

1. Fix the third-party inventory registration correctly against the pinned SDK.
2. Run CI and inspect the actual failing step/logs until the complete workflow is green.
3. Confirm the APK contains the runtime and all required ARM64 linker-hook libraries.
4. Validate the HUD hitboxes against the drawn buttons and test multi-touch combinations.
5. Verify cancel/focus-loss/background transitions release all controls to neutral.
6. Test the APK on a physical Android phone; distinguish CI verification from phone verification in the report.
7. Preserve the approved layout in docs/TOUCH_HUD_DESIGN.md.
