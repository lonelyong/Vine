# GameDemo — procedural first-person walking demo

> **Status**: working demo — one GUI product, one pure gameplay kit, one content plugin, a generated dusk town with a
> walkable two-storey pavilion, stairs, jumping and floor collision, and a built-in pipeline benchmark driver.
> **Last verified**: 2026-12-31
> **Scope**: the `gamedemo` product: its kit (`gamedemo::Kit`), the generated level and player state, the procedural
> material and sky generator, the batched/instanced scene builder, the walking camera manipulator, the view and the
> plugin that registers the document type and opens the scene. It excludes the framework modules it consumes
> (`graphics-navigation.md`, `graphics-interaction.md`, `graphics-rendering.md`, `appfw-render-view.md`).
> **Sources**: `src/apps/gamedemo/`, `tests/test_gamedemo/`, `src/viz/graphics/sdk/vine/graphics/CameraManipulator.hpp`,
> `src/viz/graphics/sdk/vine/graphics/FrameUpdate.hpp`, `src/fw/appfw/sdk/vine/appfw/gui/RenderControl.hpp`.

## 1. Overview

### 1.1 Problem and background

The framework owns a 3D scene graph, PBR materials, forward and deferred Vulkan rendering, shadows and a first-person
camera mode, but its built-in first-person mode is a fly camera: each key event moves one fixed step with no floor
collision, stairs or jumping. A real demo needs a small, readable game loop around those pieces, a visually rich
generated environment to show the renderer, and a way to measure the underlying frame cost without turning the
framework into a game engine.

### 1.2 Goals

- A standalone `gamedemo` GUI product that opens a rich dusk plaza immediately on launch.
- Continuous first-person walking and jumping: WASD held axes, acceleration/deceleration, gravity, fixed body height,
  step-up stairs, floor/ceiling/ledge collision, left-drag look and Space jump.
- A multi-storey world with an indoor pavilion, staircase, upper gallery, balcony and a walkable town around it.
- One source of truth for the level: the same block list feeds the scene graph and the collision model.
- Visually rich but self-contained: procedural PBR textures, a procedural sky cube map, emissive windows/lamps/orb,
  reflective water, additive glow sprites and animated rings with no external asset files.
- High rendering performance: static material batches, instanced repeated props, one geometry per material, dynamic
  point buffers only for the small firefly field.
- A pure gameplay kit with no appfw, graphics or windowing dependency covered by headless tests, and environment
  switches plus a benchmark mode for measuring the graphics layer.

### 1.3 Non-goals

- No audio, physics engine, crouch, swimming, moving platforms, skeletal animation or network play.
- No asset loading pipeline or saved level format; the demo world and its textures are generated from code.
- No HDR tone mapping, bloom post-process, IBL/environment probes or point-light shadows.
- No second camera metaphor, zoom gesture or game HUD beyond the controls/status bar.

### 1.4 One-paragraph conclusion

> `gamedemo` is a thin GUI product over a headless `gamedemo::Kit`: the kit owns the block list, round-or-box
> colliders and the player's walking, jumping and vertical collision state; the plugin generates procedural PBR
> materials, a sky map and a batched/instanced dusk scene from those same blocks, drives the camera through one
> custom manipulator and one `FrameUpdate` hook, and exposes environment switches plus a benchmark driver so the
> cost of the graphics layer can be measured directly.

## 2. Design Points

### 2.1 A pure kit beside a thin content plugin (G1, G2, G5)

- **What**: `src/apps/gamedemo/kit/` holds `Level` and `Player` and links only `vn::Math`. `src/apps/gamedemo/plugins/gamedemo/`
  owns the Qt/Qt-free composition: document type, procedural assets, scene builder, manipulator, view and plugin
  registration.
- **Why**: walking, jumping and collision can be tested without a window or render device, and the graphics layer
  consumes the kit's level instead of inventing a second collision layout.

### 2.2 One block list drives visuals and collision (G13)

- **What**: `Level` owns `Block` records (name, kind, style variant, centre, half extent). `GameScene` turns every
  block into batched or instanced geometry; `Level::moveCharacter()` collides against the same records. `variant` is a
  scene-builder style hint (facade set, wood/stone floor, foliage tint) that gameplay ignores.
- **Why**: a visual-only collider or collision-only box would drift from what the player sees. Round kinds (`Column`,
  `Tree`, `Lamp`, `Monument`) collide as circular prisms matching their cylindrical scene geometry; solid box kinds
  collide as AABBs matching their box geometry.

### 2.3 The player is pose and motion state, not a camera (G1, G4)

- **What**: `Player` owns feet position, horizontal velocity, vertical velocity, yaw, pitch, ground state, eye height,
  body height and walk speed. It exposes `eye()`, `forward()`, `right()` and `isGrounded()`; it never names a `Camera`
  or a window event.
- **Why**: input mapping and camera writing belong to the view/plugin side, so the gameplay model stays reusable and
  testable.

### 2.4 Walking and jumping are frame-driven (G3, G10)

- **What**: input handlers only state held WASD axes and queue jump requests. `GameView::onFrame()` calls
  `Player::advance(elapsed_seconds)` once per rendered frame, then `WalkCameraManipulator::apply()` writes the camera.
  `advance()` clamps the step to 0.1 s, integrates acceleration/gravity/jump and resolves the move through
  `Level::moveCharacter()`.
- **Why**: OS key repeat is uneven and frame-rate dependent; constant-time velocity integration gives predictable
  motion at any frame rate, and the kit tests can advance the same state without a window.

### 2.5 Vertical collision in the kit, not a physics engine (G8)

- **What**: `Level::moveCharacter()` moves an upright cylinder against solid blocks and an implicit floor plane at
  `floorHeight()`. Horizontal movement substeps by at most half the body radius, vertical movement by at most 0.15 m;
  four relaxation passes resolve corner contacts. While grounded the body ignores obstacles at or below `step_height`,
  climbs onto a support with headroom, steps down ledges within `step_height`, and clears ground state on higher drops.
  Rising stops at the lowest ceiling underside; falling lands on the highest support top.
- **Why**: the demo needs flat-floor walking, stairs, jumping and one indoor upper floor; a framework physics layer
  would have no second consumer.

### 2.6 Procedural assets generated from code (G1, G8)

- **What**: `GameAssets` generates every texture (pavers, tiles, brick, wood, stone, plaster, slate, bark, foliage,
  four facade sets with lit-window emissive maps) and the six-face sky cube map with deterministic noise; `GameMesh`
  builds the box/cylinder/sphere/torus triangle data. The material palette is keyed by role, not by node.
- **Why**: the demo stays self-contained (no staged files or working-directory dependency) and visually rich without
  adding an asset pipeline; base-colour/emissive maps are sRGB, metallic-roughness/normal maps are linear, matching the
  material slot contract.

### 2.7 Batched and instanced scene construction (G7, G10)

- **What**: `GameScene` accumulates all axis-aligned static geometry (ground, paths, buildings, walls, floors, stairs,
  roofs, window frames, railings, benches, columns, monument, water and pendant lamps) into one mesh per material;
  trees, lamps and the stress lantern field are drawn as instanced unit meshes; glazing, lamp halos, monument glow
  and fireflies live in one transparent companion scene drawn by a forward pass after the lit scene.
- **Why**: hundreds of blocks cost about seventy draw calls per frame including the shadow pass instead of hundreds,
  while sharing one pipeline state per material and keeping material count small. The transparent scene composites
  correctly over both forward and deferred pictures.

### 2.8 Light scene animation published at the frame boundary (G3, G10)

- **What**: `GameScene::update(delta_seconds)` rotates two halo rings around the monument orb and rewrites the small
  firefly position buffer in place. `GameView::onFrame()` calls `view_->publishContent()` after these edits (and after
  camera/player updates) so the current frame draws the new state.
- **Why**: the animated rings and fireflies exercise transform edits and a dynamic stream without rebuilding geometry
  or materials each frame; the publication boundary is the framework's supported content-edit point.

### 2.9 The manipulator is the single camera writer (G4)

- **What**: `WalkCameraManipulator::apply()` is the only code that calls `Camera::lookAt` for the walking view. Both
  look changes and frame movement go through it.
- **Why**: the framework's navigation design assigns the viewpoint to one owner; two writers would make drag look and
  walking fight over the camera.

### 2.10 Measurement switches belong to the view, not the kit (G1, G8)

- **What**: the view reads environment variables `GAMEDEMO_PATH` (`forward`/`deferred`), `GAMEDEMO_SAMPLES`
  (1/2/4/8), `GAMEDEMO_SHADOWS` (`0`/`1`), `GAMEDEMO_STRESS` (lantern multiplier 0..256) and
  `GAMEDEMO_BENCH_FRAMES` (plus optional `GAMEDEMO_BENCH_WARMUP`) to select the rendering path, quality and a frame
  benchmark that logs steady frame-time percentiles and the engine's per-frame counters/GPU timing.
- **Why**: the underlying graphics layer can be measured with the same content, and the pure kit stays unaware of
  rendering options. The bottom label shows a live FPS/frame-time/draw-count/GPU-time summary.

## 3. Features

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | Generated town level | 160 m ground slab, perimeter walls, two avenues, 32×32 m plaza with a fountain monument, 24 varied buildings, a two-storey pavilion with 18-step staircase, upper gallery, balcony, side room and furniture, 12 columns, 32 trees, 18 lamps, 13 benches and 17 crates including jumpable stacks; south spawn facing +Y | landed |
| F2 | Continuous walking and jumping | WASD axes, normalised diagonals, acceleration/deceleration, 4.5 m/s top speed, Space jump, gravity, 0.45 m step-up, 1.8 m body height, velocity projection off blocking axes | landed |
| F3 | Vertical collision | Cylinder vs AABB/round colliders, substepped horizontal and vertical resolution, relaxation passes, ceiling/ledge handling, wall sliding, floor plane | landed |
| F4 | First-person look | Left-drag mouse look, arrow-key look steps, pitch clamped to +/-85 degrees | landed |
| F5 | Procedural materials and sky | Generated PBR maps with mips, 31-role material palette, emissive windows/lamps/orb, reflective water, procedural twilight sky cube map (cool blue anti-solar side, sun-side violet-to-ember band, 3D-noise clouds, sun disc/stars) | landed |
| F6 | Dusk lighting and atmosphere | Ambient + shadow-casting warm sun (2048 map) + cool fill + two plaza lamps + monument glow + three pavilion lights (8 typed lights); additive halos, fireflies, rotating monument rings | landed |
| F7 | Batched/instanced scene | One static geometry per material, instanced trees/lamps/lanterns, shared unit meshes, transparent glass/glow companion scene | landed |
| F8 | Pipeline, HUD and benchmark switches | BuiltinPipeline chain with sky background, shadows, optional 4× forward MSAA or deferred path, FPS/gizmo overlays, live stats label, `GAMEDEMO_*` benchmark driver | landed |
| F9 | Demo document and view | Auto-opened `gamedemo.world` document, controls/status hint bar, continuous render loop | landed |

## 4. Public Interface

| Interface | Purpose |
|---|---|
| `Block` / `BlockKind` / `isSolidKind` / `isRoundKind` | Level block value, visual/gameplay role and collision classification |
| `CharacterShape` / `CharacterMove` | Body dimensions and resolved move result |
| `Level` | Block list, floor height, spawn pose and `moveCharacter()` collision query |
| `makeDemoLevel` | Builds the deterministic town + pavilion level |
| `Player` | First-person feet/eye/gaze/velocity state, input axes, jump request and `advance()` |
| `GameAssets` | Procedural PBR materials, textures and sky cube map |
| `GameMesh` | Mesh builders (box/cylinder/ellipsoid/torus) and geometry/instanced geometry creation |
| `GameScene` | Builds the opaque/transparent scenes and lighting from the level; updates rings and fireflies |
| `WalkCameraManipulator` | Translates key/mouse input into player state and writes the camera |
| `GameView` | Document view, render control owner, frame update, stats label and benchmark driver |
| `GameDocument` / `GameDemoPlugin` | Demo document type, view registration and default document creation |

## 5. Constraints, Requirements and Invariants

| # | Statement |
|---|---|
| C1 | `Level::moveCharacter()` resolves horizontal and vertical displacement with substeps (horizontal <= radius/2, vertical <= 0.15 m); the result Z is never below `floorHeight()`. |
| C2 | `Player::advance()` ignores non-positive or non-finite time steps and clamps steps above 0.1 s; gravity is 22 m/s², jump speed 6.5 m/s, body height 1.8 m, step height 0.45 m. |
| C3 | `Player` pitch stays within +/-85 degrees and yaw is wrapped to [-pi, pi]; a jump request is consumed by the next advance and never buffered while airborne. |
| C4 | `isSolidKind()` excludes Ground, Path, Plaza and Window; every other kind is solid. `isRoundKind()` marks Column, Tree, Lamp and Monument. |
| C5 | The kit links no appfw, graphics, windowing or Qt target; `GAMEDEMO_KIT_ABI_VERSION` is 2u. |
| C6 | All demo textures, meshes and sky faces are generated at runtime; no file or working-directory lookup is performed. |
| C7 | The opaque scene uses one geometry per material for static boxes and instanced draws for repeated props; the transparent scene owns all Blend-material glazing and additive point sprites. |
| C8 | Exactly eight typed lights fill the shading ABI slots; only the opaque scene's sun requests the shadow map. |
| R1 | Holding W walks forward along the horizontal view direction; releasing input decelerates to a stop. |
| R2 | The player climbs steps up to step height, is blocked by taller steps, jumps onto low crates, lands on upper floors and cannot tunnel through walls, floors or ceilings. |
| R3 | The player can walk from the south spawn around the monument, through the pavilion entrance, up the staircase onto the upper gallery and out to the balcony, where the railing stops them. |
| R4 | Focus loss clears held movement input and pending jump so the player cannot keep walking after Alt-Tab. |
| R5 | The view's camera is written only by `WalkCameraManipulator::apply()`; the frame update also advances scene animations and publishes content once per frame. |
| R6 | The opaque and transparent scenes share the same generated asset set and material palette; changing a block changes both its rendering and its collision. |
| N1 | Collision bodies are upright cylinders; there is no crouch, swimming, sliding, moving platform or per-triangle collision. |
| N2 | The scene is static except for the camera, two halo rings and the firefly point buffer; character models/audio are out of scope. |

## 6. Caveats and Traps

| # | What it is | How it fails | How to detect or prevent it |
|---|---|---|---|
| P1 | Alt-Tab while a movement key is held | Key release is swallowed and the player keeps walking | `GameView` connects `QGuiApplication::focusWindowChanged` to `WalkCameraManipulator::resetInput()` and disconnects the connection in its destructor (the captured view dies before the host-owned page widget). |
| P2 | A long stalled frame | Large `elapsed_seconds` would jump the player or the animation | `Player::advance()` clamps the step to 0.1 s and collision subdivides displacement; `GameScene::update()` clamps its animation step too. |
| P3 | A blocked axis keeps its velocity | Pushing into a wall and then turning away feels sticky | `Player` derives horizontal velocity from the resolved displacement each frame, so blocked components are removed and sliding keeps the tangential speed. |
| P4 | First frame reports zero elapsed time | A camera update with zero delta would be a no-op or invalid | `advance()` ignores non-positive delta and the spawn pose is applied during scene build; `GameScene::update(0)` still writes initial ring matrices. |
| P5 | Jump pressed in mid-air | A buffered request would jump unexpectedly on landing | The request flag is consumed by the next `advance()` whether or not the player was grounded. |
| P6 | Custom point-sprite program on `Topology::Points` | A point pipeline without a static `gl_PointSize` write is invalid; custom channels must not collide with canonical locations | The program writes `gl_PointSize` from the perspective-scaled custom size attribute (location 3); colour uses canonical location 2. |
| P7 | Deferred path refuses MSAA | Asking a deferred chain for samples above one refuses the build | `GameView` forces one sample for the deferred path and falls back to one sample, then no shadows, when `BuiltinPipeline::build` refuses the requested chain. |
| P8 | A fullscreen/deferred chain with a sky or transparent scene needs a composite target | Drawing forward-only content directly into a deferred MRT would mis-light it | Both forward and deferred chains receive the sky background and the transparent scene through `BuiltinPipelineDesc`; the pipeline owns the composite ordering. |
| P9 | Procedural texture colour space | Writing sRGB bytes into a linear slot (or the reverse) silently changes brightness | Base-colour/emissive images use `Rgba8Srgb`; metallic-roughness/normal images use `Rgba8Unorm`; one helper builds and mip-chains each map. |
| P10 | Sky cube-map face orientation | Flipping the vertical axis on the +Z or -Z face makes adjacent faces disagree at their shared edges; the sky jumps and the sun disappears when the camera rotates across the seam | `skyDirection()` in `SkyMap.hpp` follows Vulkan's +X/-X/+Y/-Y/+Z/-Z face-selection table; `SkyCubeMapTest` checks every face round-trips through the sampler rule and all adjacent edges agree. |

## 7. Rejected Options

| # | Option | Why it is not the design |
|---|---|---|
| D1 | Use `CameraManipulator::Mode::FirstPerson` unchanged | Its WASD is per-key-event travel with no held state, collision, stairs or jumping (G4) |
| D2 | Write the camera from both the manipulator and a timer | Two viewpoint writers can disagree and break drag look (G1) |
| D3 | Put collision boxes in the plugin beside the scene | A second level description drifts from what is drawn (G13) |
| D4 | Add a physics module to the framework | The demo needs simple flat-floor/step/ceiling sliding; a framework physics layer has no second consumer (G8) |
| D5 | Load textures and sky maps from disked assets | Makes the demo depend on staged files and an import path for content that noise functions can generate directly (G8) |
| D6 | One scene node per block | Hundreds of nodes become hundreds of draw calls; batching by material and instancing repeated props keeps the same block list at ~70 draws (G10) |
| D7 | Add a post-process bloom/tonemap pass | No framework pass has a second consumer today; emissive materials plus additive glow sprites cover the demo look (G8) |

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
| T9 | Jump rises and lands back on the floor; non-positive dt is ignored | `PlayerTest.NonPositiveTimeStepChangesNothing`, `PlayerMotionTest.JumpRisesAndLandsBackOnTheFloor` |
| T10 | Mid-air jump requests are dropped; ceiling stops an upward jump | `PlayerMotionTest.JumpRequestMidAirIsDroppedInsteadOfBuffered`, `PlayerMotionTest.CeilingStopsAnUpwardJump` |
| T11 | Low steps are climbed; taller steps block; stairs reach an upper floor and walking off lands below | `PlayerMotionTest.WalksUpALowStepWithoutJumping`, `PlayerMotionTest.StepTallerThanStepHeightBlocksWalking`, `PlayerMotionTest.ClimbsAStaircaseOntoAnUpperFloorAndFallsOffTheEdge` |
| T12 | Jumping lands on a crate and walking off lands on the floor | `PlayerMotionTest.JumpsOntoACrateAndWalksOffIt` |
| T13 | Round column footprints do not block like box corners | `PlayerMotionTest.RoundColumnColliderDoesNotBlockLikeABoxCorner` |
| T14 | The pavilion is reachable through its door, staircase, upper gallery and balcony; the railing stops a fall | `PlayerMotionTest.DemoPavilionIsReachableThroughTheDoorAndUpTheStairs` |
| T15 | The central monument blocks the direct line across the plaza | `PlayerMotionTest.DemoMonumentBlocksTheDirectLineAcrossThePlaza` |
| T16 | Architectural block kinds classify as solid/visual and box/round footprints | `PlayerMotionTest.ArchitecturalKindsClassifyCollisionAndFootprint` |
| T17 | The scene builds and renders on both forward and deferred chains; benchmark driver reports frames, passes and draw counts | `gamedemo` with `GAMEDEMO_BENCH_FRAMES` on `GAMEDEMO_PATH=forward` and `deferred` (logged warm-up: 6/7 passes, ~71 draws; no diagnostics) |
| T18 | Every sky cube-map face round-trips through the sampler's face selection and adjacent faces agree along every shared edge | `SkyCubeMapTest.SkyDirectionRoundTripsThroughCubeSampling`, `SkyCubeMapTest.AdjacentSkyFacesAgreeAlongEverySharedEdge` |

## 9. Status and Evolution

9.1 **Status**: the product builds as `gamedemo`, loads `plugins/vine/gamedemo/gamedemod.dll`, opens the demo
document on launch and renders the procedural dusk town with continuous walking, jumping, stairs and indoor/balcony
exploration. `test_gamedemo` covers the pure kit and the sky-map direction table with 22 passing tests; both forward
(4× MSAA) and deferred chains build, warm up and run the benchmark driver.

9.2 **Known gaps**: no audio, crouch or moving platforms; no pointer lock; no imported assets or skeletal animation;
no HDR tone mapping/bloom or image-based lighting; point/spot lights do not cast shadows (one shadow-map slot per
chain); each floor of the pavilion shares the single omni-directional shadow of the sun.

9.3 **Compatibility**: the kit is at `GAMEDEMO_KIT_ABI_VERSION 2u`; revision 2 added vertical collision/step/jump
support, round collider footprints, the `Block::variant` field and the architectural block kinds. Changing a kit
signature, struct layout or enum width bumps it.

## 10. References

- `src/apps/gamedemo/kit/sdk/gamedemo/kit/Level.hpp`
- `src/apps/gamedemo/kit/sdk/gamedemo/kit/Player.hpp`
- `src/apps/gamedemo/plugins/gamedemo/src/GameAssets.cpp`
- `src/apps/gamedemo/plugins/gamedemo/src/SkyMap.hpp`
- `src/apps/gamedemo/plugins/gamedemo/src/GameMesh.cpp`
- `src/apps/gamedemo/plugins/gamedemo/src/GameScene.cpp`
- `src/apps/gamedemo/plugins/gamedemo/src/GameView.cpp`
- `src/apps/gamedemo/plugins/gamedemo/src/WalkCameraManipulator.cpp`
- `tests/test_gamedemo/GameDemoKitTest.cpp`
- `tests/test_gamedemo/PlayerMotionTest.cpp`
- `tests/test_gamedemo/SkyCubeMapTest.cpp`
- `graphics-navigation.md`, `graphics-interaction.md`, `graphics-rendering.md`, `appfw-render-view.md`,
  `apps-product-template.md`
