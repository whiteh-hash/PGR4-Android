# PGR4 Android — Touch HUD design handoff

**Selected design: Type 2 — Competitive Immersive.** This is the approved layout. Do not replace it with a generic gamepad, floating joystick, portrait layout, or large opaque button panels.

## Target presentation

- Android landscape, 16:9 composition; adapt to safe insets and other landscape aspect ratios.
- Game view remains the dominant surface. HUD is a transparent overlay, not a separate menu.
- Visual language: dark translucent graphite panels, thin light borders, restrained PGR4 red accent, white labels and large readable digits.
- Controls must remain independently touchable and support simultaneous multi-touch.
- Keep the control layout stable while driving. Do not make the HUD cover the centre road / vehicle view.

## Approved screen composition

```
┌──────────────────────────────────────────────────────────────────────────────┐
│ POS  -- / --       LAP  -- / --          SPEED  000 km/h   GEAR --  [MINIMAP] │
│                                                                              │
│                                                                              │
│                                                                              │
│                                                                              │
│                                                                              │
│  [ STEER LEFT ] [ STEER RIGHT ]                  [HANDBRAKE] [ BRAKE ] [GAS]│
│                                               (inside)            (edge)     │
│                                                                              │
└──────────────────────────────────────────────────────────────────────────────┘
```

### HUD zones (normalized to the usable landscape viewport)

| Element | Approximate zone | Behaviour |
|---|---|---|
| Position | top-left, x 3–17%, y 3–16% | Show current position / field size only when real race telemetry exists. |
| Lap | top-left beside position | Current lap / total laps; no fabricated values. |
| Speedometer | upper centre, x 39–61%, y 2–20% | Largest numeric element; digital km/h. Use -- until real vehicle speed is exposed. |
| Gear | beside speedometer | Current gear / reverse only from actual game state. |
| Minimap | upper-right, x 82–97%, y 3–23% | Actual track map and player marker when available. Never substitute a decorative fake map. |
| Pause | top-right corner, separate from minimap | Opens pause/menu; must be a tap action, not held steering input. |
| Steer left | lower-left, x 4–19%, y 67–94% | Hold = full left; release = neutral. |
| Steer right | beside left, x 20–35%, y 67–94% | Hold = full right; release = neutral. |
| Handbrake | lower-right inner, x 68–83%, y 58–75% | Hold = handbrake. |
| Brake | lower-right inner, x 68–83%, y 78–94% | Hold = brake. |
| Accelerator | far lower-right, x 85–98%, y 60–94% | Hold = throttle. |

The diagram is a composition guide, not a requirement to draw literal boxes at every percentage. Preserve the separation and thumb reach of the three right-side actions.

## Input contract

The current implementation path is:

- Java overlay: host/android/app/src/main/java/dev/whiteh/pgr4/Pgr4TouchHud.java
- Activity attachment and JNI declarations: host/android/app/src/main/java/dev/whiteh/pgr4/Pgr4Activity.java
- SDL virtual gamepad and JNI receivers: host/android/app/src/main/jni/pgr4_shell.cpp

Keep or repair this mapping; do not leave decorative controls disconnected:

| HUD action | Native receiver | SDL virtual gamepad |
|---|---|---|
| Left / right steering | nativeSetSteer(float) | LEFTX: -32767 / +32767; neutral 0 |
| Accelerator | nativeSetThrottle(float) | RIGHT_TRIGGER: 0…32767 |
| Brake | nativeSetBrake(float) | LEFT_TRIGGER: 0…32767 |
| Handbrake | nativeSetHandbrake(boolean) | WEST button |
| Pause | nativeSetPause(boolean) | START button |

### Touch behaviour requirements

1. Use pointer IDs, not only the primary finger. A player must steer and accelerate or brake at the same time.
2. Each finger owns the control it pressed until it leaves that control or is released. Releasing one finger must not cancel another finger's input.
3. ACTION_CANCEL, app pause, focus loss and activity destruction must release every virtual axis/button to neutral.
4. A finger moving between zones must update safely; no stuck throttle, brake, steering or handbrake.
5. Pause is edge-triggered (tap); it must not remain pressed while the user holds a finger.
6. Use a dead/neutral zone between left and right steering. Pressing both directions means neutral.
7. Provide visible pressed feedback, but do not make active controls opaque enough to hide the road.
8. Keep touch targets large enough for phone use and avoid overlap between gas, brake and handbrake.
9. Respect display cutouts / system gesture insets. Recalculate geometry after rotation or viewport resize.
10. Do not consume touches in the central game area; let SDL/game input continue there.

## Visual detail

- Speed digits: bold condensed type, high contrast, largest HUD text; unit smaller below or beside.
- Position/lap: compact labels and clear values, aligned in a single small information strip.
- Minimap: thin red route/player marker on a subdued dark surface; no invented track geometry.
- Buttons: rounded rectangles or softly chamfered panels, dark translucent fill, thin border, short label/icon, clear pressed state.
- Steering buttons use directional arrows. Accelerator is the largest right-side target; brake and handbrake are smaller but still thumb-sized.
- Keep a small safe margin from screen edges. Never place a control over the speedometer or minimap.
- No decorative telemetry values. Display -- or hide an unavailable field until the game exposes it.

## Known limitations — do not claim these are finished

- Current overlay draws a compact speed placeholder (--), not live speed.
- Position, lap, gear and minimap are not connected to game telemetry yet.
- The current overlay is fixed-layout; there is no drag-to-reposition editor.
- The SDL virtual joystick/JNI path exists in source but has not been validated on a successful Android build or on a phone.
- The current CMake/CI failure is separate from the visual design and must be resolved before APK validation.

## Acceptance checklist for the agent

- [ ] Keep Type 2 Competitive Immersive layout and landscape orientation.
- [ ] Make the HUD scale from viewport dimensions and safe insets; test 16:9 and a taller phone landscape ratio.
- [ ] Verify each visible control's hitbox matches its drawn bounds.
- [ ] Verify simultaneous steering + throttle, steering + brake, and steering + handbrake.
- [ ] Verify all controls return to neutral after ACTION_CANCEL, focus loss and app backgrounding.
- [ ] Verify SDL actually receives the virtual gamepad axes/buttons (log or in-game input test).
- [ ] Add real telemetry only after locating a reliable game-side source; otherwise retain --.
- [ ] Build the APK successfully, install it on a physical Android device, and report what was actually tested.

**Do not redesign the selected HUD without asking the project owner.** The task is to complete and validate this design, not choose another one.
