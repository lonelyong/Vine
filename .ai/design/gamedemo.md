# GameDemo — first-person walking demo

> **Status**: working demo — one GUI product, one pure gameplay kit, one content plugin, a generated 3D plaza and a
> first-person walking controller with simple floor collision.
> **Last verified**: 2026-12-31
> **Scope**: the `gamedemo` product: its kit (`gamedemo::Kit`), the generated level and player state, the scene builder,
> the walking camera manipulator, the view and the plugin that registers the document type and opens the scene. It
> excludes the framework modules it consumes (`graphics-navigation.md`, `graphics-interaction.md`, `appfw-render-view.md`).
> **Sources**: `src/apps/gamedemo/`, `tests/test_gamedemo/`, `src/viz/graphics/sdk/vine/graphics/CameraManipulator.hpp`,
> `src/viz/graphics/sdk/vine/graphics/FrameUpdate.hpp`, `src/fw/appfw/sdk/vine/appfw/gui/RenderControl.hpp`.

## 1. Overview

### 1.1 Problem and background

The framework has a 3D scene graph, Vulkan rendering and a first-person camera mode, but its built-in first-person
mode is a fly camera: each key event moves one fixed step and there is no floor collision or continuous walking.
A real demo needs a small, readable game loop around those pieces without turning the framework into a game engine.

### 1.2 Goals

- A standalone `gamedemo` GUI product that opens a 3D plaza immediately on launch.
- Continuous first-person walking: WASD held axes, smooth acceleration and deceleration, fixed eye height, floor
  collision against level blocks, and left-drag look.
- One source of truth for the level: the same block list feeds the scene graph and the collision model.
- A pure gameplay kit with no appfw, graphics or windowing dependency, covered by headless tests.

### 1.3 Non-goals

- No audio, physics engine, gravity, jump, step-up, skeletal animation or network play.
- No asset loading pipeline; the demo level is generated from code.
- No second camera metaphor, zoom gesture or game UI beyond a one-line controls hint.

### 1.4 One-paragraph conclusion

> `gamedemo` is a thin GUI product over a headless `gamedemo::Kit`: the kit owns the level blocks and the player's
> continuous walking state, the plugin builds scene geometry and lighting from those blocks, and a custom camera
> manipulator plus a `FrameUpdate` hook turn held keys and mouse drag into camera motion through the framework's
> one-viewpoint-writer rule.

## 2. Design Points

### 2.1 A pure kit beside a thin content plugin (G1, G2, G5)

- **What**: `src/apps/gamedemo/kit/` holds `Level` and `Player` and links only `vn::Math`. `src/apps/gamedemo/plugins/gamedemo/`
  owns the Qt/Qt-free composition: document type, scene builder, manipulator, view and plugin registration.
- **Why**: walking logic can be tested without a window or render device, and the graphics layer consumes the kit's
  level instead of inventing a second collision layout.

### 2.2 One block list drives visuals and collision (G13)

- **What**: `Level` owns `Block` records (name, kind, centre, half extent). `buildSceneRoot()` turns every block into a
  placed box node; `Level::moveOnFloor()` collides only against non-`Ground` blocks.
- **Why**: a visual-only collider or collision-only box would drift from what the player sees.

### 2.3 The player is pose state, not a camera (G1, G4)

- **What**: `Player` owns feet position, velocity, yaw, pitch, eye height and walk speed. It exposes `eye()`,
  `forward()` and `right()`; it never names a `Camera` or a window event.
- **Why**: input mapping and camera writing belong to the view/plugin side, so the gameplay model stays reusable and
  testable.

### 2.4 Walking is frame-driven, not key-event-driven (G3, G10)

- **What**: `WalkCameraManipulator::onKeyDown/onKeyUp` only record held WASD keys and push axes into `Player`. The
  view implements `FrameUpdate::onFrame(const FrameContext&)` and calls `Player::advance(elapsed_seconds)` once per
  rendered frame, then `apply()` writes the camera.
- **Why**: OS key repeat is uneven and frame-rate dependent; continuous velocity integration with clamped delta time
  gives predictable walking at any frame rate.

### 2.5 The manipulator is the single camera writer (G4)

- **What**: `WalkCameraManipulator::apply()` is the only code that calls `Camera::lookAt` for the walking view. Both
  look changes and frame movement go through it.
- **Why**: the framework's navigation design assigns the viewpoint to one owner; two writers would make drag look and
  walking fight over the camera.

### 2.6 Continuous rendering while active (G3, G8)

- **What**: `GameView::activate()` starts `RenderControl::setContinuousRendering(true, 16)` and `deactivate()` stops
  it. The frame update stays registered for the view's lifetime and is removed in the destructor.
- **Why**: the framework renders on demand by default; a walking demo needs a steady tick for the simulation, and
  stopping on deactivate keeps a hidden page free.

## 3. Features

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | Generated town level | 160 m ground slab, perimeter walls, two avenues into a central plaza with a monument, 24 varied buildings, 8 columns, 32 trees, 16 lamps, 8 benches, 12 crates and a south spawn facing +Y | landed |
| F2 | Continuous walking | WASD axes, normalised diagonals, acceleration/deceleration, 4.5 m/s top speed | landed |
| F3 | Floor collision | Circle footprint vs. solid block AABBs with substepping, relaxation passes and wall sliding | landed |
| F4 | First-person look | Left-drag mouse look, arrow-key look steps, pitch clamped to +/-85 degrees | landed |
| F5 | Scene and lighting | Block-kind geometry (boxes, cylinders, spheres, building roofs, emissive lamp globes and monument orb), fixed ambient + shadow-casting sun + cool fill + two plaza point lights | landed |
| F6 | Demo document and view | Auto-opened `gamedemo.world` document, controls hint bar, FPS readout overlay, continuous render loop | landed |

## 4. Public Interface

| Interface | Purpose |
|---|---|
| `Level` | Block list, floor height, spawn pose and `moveOnFloor()` horizontal collision query |
| `Block` / `BlockKind` / `isSolidKind` | Level block value, its visual/gameplay role and whether it collides |
| `makeDemoLevel` | Builds the deterministic demo plaza level |
| `Player` | First-person feet/eye/gaze state, held axes, look clamping and `advance()` |
| `buildSceneRoot` | Converts level blocks into placed `MatrixTransform` + `Geometry` nodes |
| `addSceneLighting` | Adds the ambient, sun and fill lights to a scene |
| `WalkCameraManipulator` | Translates key/mouse input into player state and writes the camera |
| `GameView` | Document view, render control owner, frame update and continuous-render driver |
| `GameDocument` / `GameDemoPlugin` | Demo document type, view registration and default document creation |

## 5. Constraints, Requirements and Invariants

| # | Statement |
|---|---|
| C1 | `Level::moveOnFloor()` moves only on the horizontal plane; result Z is always `Level::floorHeight()`. |
| C2 | `Player::advance()` ignores non-positive or non-finite time steps and clamps steps above 0.1 s. |
| C3 | `Player` pitch stays within +/-85 degrees and yaw is wrapped to [-pi, pi]. |
| C4 | `isSolidKind()` decides collision: Ground, Path and Plaza are visual only; every other kind blocks horizontally from the floor up. |
| C5 | The kit links no appfw, graphics, windowing or Qt target. |
| R1 | Holding W walks forward along the horizontal view direction at the configured speed. |
| R2 | Releasing all movement input decelerates the player to a stop. |
| R3 | The player cannot tunnel through a wall in one frame or pass through the level perimeter. |
| R4 | Focus loss clears held movement input so the player cannot keep walking with no key down. |
| R5 | The view's camera is written only by `WalkCameraManipulator::apply()`. |
| N1 | Walking is flat-floor only: there is no gravity, jump, crouch or step-up. |
| N2 | The scene is static; only the camera moves per frame. |

## 6. Caveats and Traps

| # | What it is | How it fails | How to detect or prevent it |
|---|---|---|---|
| P1 | Alt-Tab while a movement key is held | Key release is swallowed and the player keeps walking | `GameView` connects `QGuiApplication::focusWindowChanged` to `WalkCameraManipulator::resetInput()` |
| P2 | A long stalled frame | Large `elapsed_seconds` would jump the player across the level | `Player::advance()` clamps the step to 0.1 s and collision subdivides displacement |
| P3 | A blocked axis keeps its velocity | Pushing into a wall and then turning away feels slightly sticky | The collision resolver pushes out each substep; input release still decelerates normally |
| P4 | First frame reports zero elapsed time | A camera update with zero delta would be a no-op or invalid | `advance()` ignores non-positive delta and the first frame still applies the spawn pose |

## 7. Rejected Options

| # | Option | Why it is not the design |
|---|---|---|
| D1 | Use `CameraManipulator::Mode::FirstPerson` unchanged | Its WASD is per-key-event travel with no held state, collision or continuous velocity (G4) |
| D2 | Write the camera from both the manipulator and a timer | Two viewpoint writers can disagree and break drag look (G1) |
| D3 | Put collision boxes in the plugin beside the scene | A second level description drifts from what is drawn (G13) |
| D4 | Add a physics module to the framework | The demo needs only flat-floor sliding; a framework physics layer has no second consumer (G8) |

## 8. Tests and Acceptance

| # | Criterion | Witness |
|---|---|---|
| T1 | Holding forward walks along yaw and keeps the eye height | `PlayerTest.WalksForwardAlongYaw` |
| T2 | Turning changes the forward walking direction | `PlayerTest.WalksAlongFacingDirectionAfterTurning` |
| T3 | Right strafing follows the facing direction | `PlayerTest.StrafesRightOfFacingDirection` |
| T4 | Releasing input decelerates to a stop | `PlayerTest.ReleasesVelocityWhenInputClears` |
| T5 | A wall stops the footprint and sliding continues along it | `PlayerTest.StopsAtWallAndSlidesAlongIt` |
| T6 | Pitch clamps at +/-85 degrees | `PlayerTest.PitchIsClamped` |
| T7 | The demo spawn is clear and the perimeter bounds walking | `LevelTest.DemoLevelSpawnIsClearAndWalledIn` |
| T8 | Visual path and plaza slabs do not block walking | `LevelTest.VisualPathsAndPlazaDoNotBlockWalking` |

## 9. Status and Evolution

9.1 **Status**: the product builds as `gamedemo`, loads `plugins/vine/gamedemo/gamedemod.so`, opens the demo document
on launch and renders the plaza with continuous walking and collision. `test_gamedemo` covers the pure kit.

9.2 **Known gaps**: no jump/gravity, no stepping onto crates, no pointer lock, no imported assets or skeletal animation,
and no game HUD beyond the controls hint. Each is a future demo extension, not a framework gap.

9.3 **Compatibility**: the kit starts at `GAMEDEMO_KIT_ABI_VERSION 1u`; changing a kit signature, struct layout or
enum width bumps it.

## 10. References

- `src/apps/gamedemo/kit/sdk/gamedemo/kit/Level.hpp`
- `src/apps/gamedemo/kit/sdk/gamedemo/kit/Player.hpp`
- `src/apps/gamedemo/plugins/gamedemo/src/GameView.cpp`
- `src/apps/gamedemo/plugins/gamedemo/src/WalkCameraManipulator.cpp`
- `src/apps/gamedemo/plugins/gamedemo/src/GameScene.cpp`
- `tests/test_gamedemo/GameDemoKitTest.cpp`
- `graphics-navigation.md`, `graphics-interaction.md`, `appfw-render-view.md`, `apps-product-template.md`
