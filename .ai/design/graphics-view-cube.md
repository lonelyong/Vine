# graphics ViewCube: the interactive orientation display

> **Status**: living
> **Last verified**: 2026-12-28
> **Scope**: the top-right ViewCube HUD content, its 26-cell hit table, the view-attached navigation chrome (`ViewNavigationChrome` + `ViewInputRegion`) and the appfw Viewer composition. Navigation gestures themselves stay in `graphics-navigation.md`; the input-region protocol is in `graphics-interaction.md`.
> **Sources**: `ViewCube.hpp`, `ViewOrientation.hpp`, `ViewNavigationChrome.hpp`, `ViewInputRegion.hpp`, `InputRouter.hpp`, `SceneView.hpp`, `OrbitCameraManipulator.hpp`, `BuiltinPipeline.hpp`, `ViewerOptions.hpp`, `Viewer.cpp`; `tests/test_graphics/ViewCubeTest.cpp`, `tests/test_gui/RenderControlTest.cpp`.
> **Backlog**: `../backlog/graphics.md`

## 1. Overview

### 1.1 Problem and Background

A viewport needs a small, always-available orientation control in its top-right corner: it shows which way the world is
turned, highlights what the pointer is over, and lets a click jump to a world-aligned face, edge or corner without
disturbing the active product tool. The existing `AxisGizmo` proves the HUD path (own scene, own framing camera, overlay
pass, per-frame mirror) but is passive; the input route offers every press to the active tool first; and the camera
manipulator has no verb that states an exact view orientation. Putting a cube widget over the surface would create a
second input route and a second DPI/layout model.

### 1.2 Goals

- One owner for the viewpoint: the source camera/manipulator, never the cube. The cube only mirrors and requests.
- A clean parallel-presentation readout: an orthographic square framing camera and a normally shaded cube (pastel axis
  faces with stroke letters and the twelve cube edges drawn dark), where hovering a face/edge/corner block shows it
  as one whole piece by outlining its outer boundary and hiding the cube-edge segments inside it.
- One table for the 26 cells (6 faces, 12 edges, 8 corners) shared by geometry, hit testing and navigation targets.
- HUD presentation, input participation and navigation chrome as distinct roles: a passive overlay is not input
  chrome; a `ViewInputRegion` knows only input; `ViewNavigationChrome` adds view attachment and navigation commands;
  neither is a product `Tool` nor an input-router registration.
- One logical box layout converted once to the device-pixel HUD pass rectangle, so what is drawn and what is hit
  cannot disagree at any DPI.
- A per-view instance whose identity survives chain rebuilds and whose input registration follows the live picture.

### 1.3 Non-goals

- No compass ring, home button, minimap, projection toggle or snapping preference in this page.
- No smooth camera transition: `orientTo()` applies immediately; animation, if needed later, belongs to the navigation
  side and is not stored in the cube.
- No localized face names: the shipped labels are the language-neutral axis letters X / Y / Z; localized labels are a
  host presentation extension (backlog trigger: the first product that needs translated face names).
- No general HUD input framework or tool stack: `ViewNavigationChrome` exists for the one interactive chrome consumer.
- No change to `AxisGizmo`; a host chooses which orientation presenter a picture shows.

### 1.4 One-paragraph Conclusion

`ViewCube` is one `Object` with two roles: HUD content with its own scene, orthographic framing camera and top-right
box, and view navigation chrome (`ViewNavigationChrome`, which is a `ViewInputRegion`). `ViewInputRegion` is the
input-only participant the router sees; `ViewNavigationChrome` adds attachment and the `ViewNavigation` command
surface. `onFrame()` mirrors the source camera orientation (roll included); `cellAt()` maps the pointer through the
same orthographic framing camera and the same 26-cell table that the cube draws; clicking sends a `ViewOrientation`
through the view-owned navigation surface bound by `SceneView` to the current manipulator's `orientTo()`, which
preserves centre/distance/projection and derives the pole azimuth from the target up. `SceneView` owns attachment of the one
`ViewNavigationChrome` and offers only its `ViewInputRegion` half to `InputRouter` as the transient candidate of each
mouse event; the router keeps no registry and no navigation dependency, checks the candidate's rectangle before the
active tool and turns a release-claimed drag into navigation, so product tools need no ViewCube code. `Viewer` owns
at most one cube per view (created when a recipe first declares it), passes it to `BuiltinPipeline` as overlay content,
and attaches its chrome only while the live chain declares and enables the leaf pass.

## 2. Design Points

### 2.1 The source camera is the only orientation owner

- What it is: `ViewCube` holds a weak `source_camera_` and a private ORTHOGRAPHIC square framing camera whose window
  is wider than the cube's half diagonal (`sqrt(3)`) so every orientation fits without clipping. `onFrame()` mirrors
  the source forward and up (including roll) onto the framing camera through the shared
  `applyCameraMirror(MirrorMode::Orientation)` rule and points the key light from the eye toward the cube.
- Why: one orientation fact cannot drift between the scene picture and the cube when the cube has no second state.
  External camera edits, trackball roll, fits and home changes all appear automatically. The parallel projection
  keeps opposite faces to scale and free of perspective distortion, so the cube reads as a clean orientation
  diagram at any rotation.
- Boundary: the cube never writes the main camera. A click asks `ViewNavigation::orientTo()`; the hosting view
  forwards it to the current manipulator. The framing distance, square orthographic window and projection are the
  cube's own and are never copied from the scene camera. (`G1`, `G14`; pays for a per-frame read of the source camera
  and a projection-independent hit ray.)

### 2.2 One sign-triple table names every cell and its view

- What it is: `ViewCubeCell{ x, y, z }` is a triple in `{-1, 0, 1}³` except `(0,0,0)`. Its non-zero count is a face (1),
  edge (2) or corner (3); its normalized vector is both the outward direction of the geometry and the eye direction of
  the target view (`viewCubeOrientation`).
- Why: geometry highlight, hit classification and click target read the same value, and `up` has one rule (world `+Z`
  projected perpendicular to the direction; `+Y` at the two poles).
- Boundary: labels are presentation (the body geometry draws the axis letter X / Y / Z per face); a cell never carries
  UI text. (`G1`, `G4`)

### 2.3 HUD presentation, input region and navigation chrome are three concepts

- What it is: `ViewCube` implements the overlay content contract (`Object`, `FrameUpdate`) and
  `ViewNavigationChrome`. `ViewInputRegion` (`ViewInputRegion.hpp`) is the input-only protocol: `contains`, press,
  move, release, cancel, hover-leave; it carries no navigation command, attachment lifecycle, camera or pass knowledge.
  `ViewNavigationChrome` (`ViewNavigationChrome.hpp`) derives from `ViewInputRegion` and adds `onAttach(ViewNavigation&)`
  / `onDetach()`. `ViewNavigation` is the view-owned navigation surface, exposing only `orientTo(ViewOrientation)` and
  bound once for the attachment. `ViewCube` stores the navigation surface only while attached. There is no `Tool`
  activation lifecycle and no document result.
- Why: the three facts change for different reasons. Input routing depends only on the region; attachment and
  navigation commands belong to navigation chrome; HUD drawing belongs to the cube content. One object owns the
  cube's hover state and geometry, so there is no second controller duplicating the hit table.
- Boundary: `SceneView` owns the one attached `ViewNavigationChrome` and binds its `ViewNavigation`; `InputRouter`
  receives only the chrome's `ViewInputRegion` half as the transient candidate of each pointer event and never includes
  `ViewOrientation`. The router remembers a region only as the current hover target or as the owner of an in-flight
  gesture. This keeps view composition, navigation semantics and input arbitration in their own layers while preserving
  one capture authority. (`G1`, `G2`, `G8`, `G12`, `G14`)

### 2.4 View navigation chrome precedes the tool only inside its own cells

- What it is: `SceneView` offers its chrome's `ViewInputRegion` half as the transient candidate of each pointer event.
  With no gesture in flight, a pointer inside `contains()` gives the region hover and a press first. A left press arms
  `Claim::OnRelease`; release inside the slop submits the cell under the release point, while travel beyond the slop
  cancels the region click and replays press+move to the manipulator. Outside that area, and for buttons the region
  declines, the active tool and manipulator behave exactly as before. Other buttons and the wheel are not consumed.
- Why: navigation chrome floats above the picture; a scene pick under it is not what the user selected. Reusing the
  router's claim/slop/replay rule gives "click to orient, drag to orbit" with no second drag implementation.
- Boundary: a gesture already captured by a tool or region is unaffected by the pointer entering another area; one
  gesture at a time is shared by tool and region through one `GestureKind::Tool`/`Region` with
  `GesturePending`/`GestureCaptured` states, not two parallel state machines. When `SceneView` withdraws navigation
  chrome it calls `InputRouter::withdrawRegion()` on the region, which cancels an in-flight region gesture
  (`Deactivated`) or clears its hover while callbacks and navigation surface are still valid, then calls `onDetach()`.
  The precedence is recorded in `graphics-interaction.md` §2.11 and the ADR. (`G1`, `G2`, `G4`, `G10`; pays for a new
  arbitration precedence.)

### 2.5 One box layout serves drawing and hit testing

- What it is: `onSurfaceResized()` receives the host's logical surface size; the configured box side
  (`kViewCubeBoxSize` / `setBoxSize`) and the shared HUD margin (`detail::kHudMarginPixels`, 16 logical pixels) are
  logical lengths too, and the configured DPR converts surface, side and margin once through `detail::toDeviceLength`
  / `detail::toDeviceSize` to derive the top-right device-pixel `boxViewport()`. `AxisGizmo` and `FpsOverlay` state
  their box sides and the same margin constant in logical pixels and convert them through the same helpers, so all
  three HUD overlays share one box/margin rule. `cellAt()` takes pointer coordinates in the input unit, multiplies by
  the same ratio and normalises against that device box. When the box is zero (too small), both drawing and hit
  testing have no subject. The hit ray uses the framing camera, the one the HUD pass draws with.
- Why: a match between screen pixels and a separate logical rectangle drifts at fractional DPR and after rounding,
  and a box stated in device pixels shrinks physically on high-DPI displays and grows on low-DPI displays.
- Minimal stable framing: each HUD overlay's framing window is tight to its content's bounding extent. The rotating
  indicators (`ViewCube`, `AxisGizmo`) keep the window fixed and centred on the content origin: re-anchoring the
  window to the projected silhouette every frame made the visible cube/axes slide and wobble while orbiting, because
  their projected extents change with orientation. The minimal bounding extent is therefore the padding floor for a
  stable indicator. `FpsOverlay`'s digit row does not rotate, so its tight orthographic window is anchored to the
  row's right/bottom bounds and the shared margin is the visible gap to the corner.
- Boundary: the cube uses `detail::toDeviceSize` for the device conversion like the other HUDs; pointer events and
  `onSurfaceResized()` share the host's input unit. (`G4`, `G10`)

### 2.6 `ViewOrientation` is a navigation value; `orientTo` is its command

- What it is: `ViewOrientation::from(eye_direction, up)` normalises the direction, projects and normalises up, and
  refuses zero/non-finite/parallel inputs. `OrbitCameraManipulator::orientTo()` keeps centre, distance, projection and
  orthographic window, derives yaw/pitch/roll, reads the pole azimuth from the target up, and writes the view through
  `apply()`. The base `CameraManipulator::orientTo()` refuses.
- Why: an exact view command cannot be built from angle deltas; a mode-independent command keeps the cube usable in
  every navigation metaphor, and a refused invalid value leaves the camera untouched.
- Boundary: `orientTo()` is not a gesture and does not change `Mode`; in `FirstPerson` it is the same turntable result
  around the orbit centre as programmatic `orbit()`. (`G1`, `G4`; documented in `graphics-navigation.md` §2.14.)

### 2.7 The composer owns the interactive identity across chain rebuilds

- What it is: `BuiltinPipelineDesc::view_cube.cube` carries an existing `ViewCube`; `BuiltinPipelineBuilder` only
  registers its overlay pass (role `view_cube`, HUD order 20 by default, terminal depth-only clear). `Viewer` creates
  one cube lazily when a recipe first declares the overlay, reuses it on every rebuild, and calls
  `SceneView::setNavigationChrome()` only while the viewer owns the picture, the recipe declares the overlay, and the
  live chain's leaf pass is enabled. Setting a new chain withdraws the current chrome; a composer re-attaches it after
  adopting its chain.
- Why: an overlay rebuilt with its chain (the passive `AxisGizmo` pattern) would lose the chrome's identity on a
  recipe change. A hidden cube or a host-taken picture must not leave an invisible rectangle intercepting input.
- Boundary: low-level hosts own the cube, bind its source camera, pass it in `BuiltinPipelineDesc` and attach the
  chrome themselves; `BuiltinPipeline` never creates the object. (`G14`, `G2`, `G4`)

### 2.8 The HUD pass is terminal because `depthOnly()` clears the whole depth attachment

- What it is: the cube pass is a leaf pass at `PassStage::Overlay` with `AttachmentPolicy::depthOnly()` and
  `DepthPolicy::TestAndWrite`, so it keeps the scene colour, resets depth, and lets the cube occlude itself. The clear
  is an attachment load op over the whole attachment, not a rectangle-scoped clear.
- Why: a HUD overlay must not be hidden by scene depth, and the cube needs per-fragment self-occlusion.
- Boundary: no pass after the ViewCube pass may depend on the scene depth; the HUD stage is the terminal depth
  consumer. (`G10`; documented in `AttachmentPolicy.hpp` and `appfw-render-view.md` §2.5.)

## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | HUD cube and source mirror | top-right square box, orthographic square framing camera, six pastel shaded axis faces, twelve dark cube-edge bars, stroke axis letters, own lights, source orientation mirrored every frame including roll | landed |
| F2 | 26-cell hit test and hover block | face/edge/corner classification from one cell table and the drawing camera; hover fills the cell's face blocks amber, outlines their outer boundary and hides the cube-edge segments inside the block | landed |
| F3 | View-chrome input | view-attached chrome owns hover and left click inside cells; drag falls to navigation; outside area unchanged | landed |
| F4 | Exact orientation target | `ViewOrientation` + `OrbitCameraManipulator::orientTo` preserve centre/distance/projection, canonical pole up, invalid refused | landed |
| F5 | Viewer composition and lifecycle | one cube per viewer across rebuilds; chrome attachment follows live recipe/style/pass and is withdrawn on hide/release/destroy | landed |
| F6 | Terminal HUD declaration | `BuiltinPipeline` registers the supplied cube at the overlay stage with depth-only clear and layout callback | landed |

### 3.1.1 F1 HUD cube and source mirror

- **Behaviour**: `ViewCube` owns a scene with an orthographic square framing camera tight to the cube's bounding
  extent and a vertex-coloured unit-cube body:
  six pastel-shaded axis faces carrying three-stroke X/Y/Z letters, the twelve cube edges drawn as dark bars (each
  split into three segments at the hit band), and a light rig (ambient + camera-following directional key). No face
  grid is shown at rest. Back-facing faces and edge segments whose adjacent faces are both back-facing are withdrawn
  each frame. `onFrame()` mirrors the source camera's forward and up including roll onto its framing camera and
  publishes the scene.
- **Constraints** (C1, C2): the cube never owns the scene camera or its projection; the framing camera stays square,
  fixed-target-distance and orthographic with a window wider than the cube's half diagonal.
- **Requirements** (R1, R12): a source rotation or roll appears on the framing camera by the next frame; the cube is
  drawn in parallel projection as a normally shaded cube with dark cube edges and axis letters.
- **Acceptance** (T1, T10, T11): `ViewCubePipelineTest.TheBuilderRegistersTheSuppliedCubeAsATerminalHudOverlay` (the scene
  and framing camera are the own content/camera of the overlay row),
  `ViewCubeTest.FrameMirrorKeepsSourceForwardAndRollOnTheFramingCamera` (forward and roll reach the framing camera and
  mirroring preserves its orthographic window),
  `ViewCubeTest.FramingCameraIsAParallelProjectionThatContainsEveryCubeOrientation` (orthographic/fov/window checks),
  `ViewCubeTest.BodyHidesBackFacesAndCullsHiddenCubeEdgeSegmentsFromEveryView` (front faces and visible edge segments).
- **Caveats**: N4.

### 3.1.2 F2 26-cell hit test and hover block

- **Behaviour**: `cellAt(x, y)` returns no cell outside the box or off the cube, otherwise classifies the nearest
  cube-surface point by an edge/corner band (`0.62` of the half extent, the same boundary as the hover block) into a
  face, edge or corner sign triple. An input move sets the hovered cell: the cube-edge segments inside that block are
  hidden (the middle segment of an edge block, the corner segment of a corner block), the block is filled amber on
  every adjacent face it touches, and its outer boundary is outlined in dark ink on every side not lying on a
  cube-edge seam. `onHoverLeave()` clears the highlight and restores every segment.
- **Constraints** (C3, C4): hit testing and drawing use the same framing camera and the same device box; pointer units
  convert once through the pixel ratio; a cell's feature count is 1, 2 or 3.
- **Requirements** (R2, R3): all 26 cells have distinct valid orientations; face/edge/corner pointer positions resolve
  to the expected cell at DPR 1 and 1.5; the hover block and hidden edge segments match the hit cell.
- **Acceptance** (T2, T3, T12): `ViewCubeTest.TheCellTableCoversSixFacesTwelveEdgesAndEightCorners`,
  `ViewCubeTest.HitTestMapsTheVisibleFaceEdgeAndCornerToOneCell`,
  `ViewCubeTest.HitTestUsesTheSameNormalizedBoxAtAHigherPixelRatio`,
  `ViewCubeTest.HoverHidesCubeEdgeSegmentsInsideTheBlockAndOutlinesItsOuterBoundary`.
- **Caveats**: N1, N2.

### 3.1.3 F3 View-chrome input

- **Behaviour**: `SceneView::setNavigationChrome()` attaches/detaches the chrome, binds `ViewNavigation`, and offers
  only its `ViewInputRegion` half as the transient candidate of each pointer event. `contains()` is true only on a
  cell (not on empty box corners). `onPress()` returns `Claim::OnRelease` for the left button and `None` otherwise;
  pressing applies nothing. `onRelease()` submits the cell under the release point (or does nothing outside the cube)
  and clears hover. `onMove()` updates hover; `onCancel()` and `onDetach()` clear it. The router replays a dragged
  region click to navigation, not to the active tool.
- **Constraints** (C5, C6, C7, C14): one gesture at a time across tool and region; only the region's cell area
  precedes the tool; withdrawing the region clears hover and cancels its gesture with `Deactivated`; a held button
  stays owned by nobody after that. The router owns no registration and no navigation semantics; `SceneView` owns
  attach/detach and `ViewNavigation` binding.
- **Requirements** (R4, R5, R11): hover/press inside the region never reach the active tool; presses outside and right
  buttons reach the normal route unchanged; a drag beyond slop reaches navigation with no tool event; the router never
  holds a region after its gesture and hover are over.
- **Acceptance** (T4, T5): `ViewCubeTest.ClickSubmitsTheReleaseCellAndPressDoesNotApplyAnything`,
  `InputRouterViewRegionTest.HoverAndPressInsideTheRegionNeverReachTheToolOrNavigation`,
  `InputRouterViewRegionTest.ADragFromTheRegionBecomesNavigationNotTheTool`,
  `InputRouterViewRegionTest.WithdrawingRegionClearsHoverAndCancelsItsGesture`,
  `ViewNavigationChromeSceneTest.SceneViewOwnsAttachmentAndChainReplacementWithdrawsChrome`,
  `ViewCubeSceneTest.ClickThroughSceneViewOrientsTheCurrentManipulator`.
- **Caveats**: N3, N6.

### 3.1.4 F4 Exact orientation target

- **Behaviour**: `ViewOrientation::from()` produces a canonical pair; `viewCubeOrientation(cell)` maps a cell to it
  (world Z-up projected, +Y at poles). `OrbitCameraManipulator::orientTo()` applies it around the orbit centre,
  preserving centre, distance, projection type, field of view and orthographic window; invalid input returns false
  without touching the camera.
- **Constraints** (C8, C9, C10): unit perpendicular vectors; pole azimuth from target up; explicit command independent
  of `Mode`; base manipulator refuses unsupported orientation changes.
- **Requirements** (R6, R7): a rolled view is levelled by a canonical target; top/bottom views preserve +Y up;
  orthographic bounds are bit-identical after orientation.
- **Acceptance** (T6, T7): `ViewOrientationTest.TheFactoryNormalizesAndRefusesDegeneratePairs`,
  `OrbitCameraManipulatorTest.OrientToPreservesCentreDistanceAndProjection`,
  `OrbitCameraManipulatorTest.OrientToHandlesPolesRollAndOrthographicWindows`.
- **Caveats**: N5.

### 3.1.5 F5 Viewer composition and lifecycle

- **Behaviour**: `ViewerOptions`/`PipelineRecipe::view_cube_overlay` states existence; `ViewStyle::show_view_cube`
  states visibility. `Viewer` creates one `ViewCube` lazily on the first recipe that declares the overlay, keeps it
  across rebuilds, passes it into the built chain, and syncs its `SceneView` chrome attachment from `ownsPicture()`,
  the recipe and the live chain's enabled `view_cube` pass. `release(view)` and the viewer destructor withdraw the
  chrome if it is the viewer's.
- **Constraints** (C11, C12): chain rebuild reuses the same cube object; hidden/declined/host-owned pictures expose no
  chrome attachment; `ViewCube` outlives neither its chain borrow nor an active attachment.
- **Requirements** (R8, R9): hiding the cube withdraws its chrome and showing re-attaches the same one; a recipe
  rebuild keeps the cube instance; releasing the view clears the attachment.
- **Acceptance** (T8): `RenderControlTest.TheViewerKeepsOneViewCubeAndGatesItsControlByLiveVisibility` (rebuild identity,
  style hide/show, host chain takeover and release).
- **Caveats**: N7.

### 3.1.6 F6 Terminal HUD declaration

- **Behaviour**: `BuiltinPipelineDesc::view_cube.cube` (non-null) adds a `view_cube` overlay row with the cube's
  camera/content/box, `PassStage::Overlay`, order `overlay_base + order`, `AttachmentPolicy::depthOnly()`,
  `DepthPolicy::TestAndWrite`, and a layout callback that sets pixel ratio and surface size and returns the box.
- **Constraints** (C13): the builder borrows the cube; the cube instance is supplied by the composer.
- **Requirements** (R10): the overlay row and the cube's box agree after chain adoption/resizing; rebuilding keeps the
  same content identity.
- **Acceptance** (T9): `ViewCubePipelineTest.TheBuilderRegistersTheSuppliedCubeAsATerminalHudOverlay`.
- **Caveats**: N4.

## 4. Public Interface

### 4.1 `ViewCube`, `ViewCubeCell`, `ViewOrientation`

| Interface | Contract | Note |
|---|---|---|
| `ViewCube` | `Object` + `FrameUpdate` + `ViewNavigationChrome`: own content, orthographic framing camera, top-right box, cell hit test and hover highlight | per-view instance; owner withdraws chrome before destruction |
| `ViewCube::cellAt` / `hoveredCell` | pointer in input unit -> cell; hover is set only by input moves and toggles only the matching highlight block and hidden edge segments | cell band equals hover block boundary; zero box or miss answers no cell |
| `ViewCube::boxViewport` / `onSurfaceResized` | device-pixel pass rectangle; logical surface size, box side and margin in, DPR applied once | same numbers used by hits |
| `viewCubeCells` / `viewCubeOrientation` | 26-cell table and canonical orientation mapping | pure value helpers |
| `ViewCubeCell` | sign triple with `isValid`, `featureCount`, `direction` | one value for geometry, hit and target |
| `ViewOrientation::from` / `isValid` | normalise eye direction + up; refuse zero, non-finite or parallel | full contract in `ViewOrientation.hpp` |

### 4.2 Input region, navigation chrome and navigation

| Interface | Contract | Note |
|---|---|---|
| `ViewInputRegion` | input-only persistent region: `contains`, `onPress`, `onMove`, `onRelease`, `onCancel`, `onHoverLeave` | no context, attachment, navigation or document semantics; claim/slop vocabulary reuses `Tool`; `InputRouter` sees only this half |
| `ViewNavigationChrome` | `ViewInputRegion` + `onAttach(ViewNavigation&)` / `onDetach()` | persistent borrowed navigation chrome; owned/attached by `SceneView` |
| `ViewNavigation::orientTo` | forwards a `ViewOrientation` to the hosting view's current manipulator | view-owned navigation surface bound in `onAttach()`; only command navigation chrome gets |
| `InputRouter::pushEvent(event, region)` | offers the view's `ViewInputRegion` candidate for one pointer event | no registration; the router holds region only as current hover target or in-flight gesture owner |
| `InputRouter::withdrawRegion` / `isRegionGestureRunning` | forget hover/gesture state naming a region the view is withdrawing; query region gesture state | called by `SceneView::setNavigationChrome` before `onDetach()` |
| `SceneView::setNavigationChrome` / `navigationChrome` / `hasNavigationChrome` | owns the one attached navigation chrome and its adapter; attaches `ViewNavigation`, detaches on withdrawal or chain replacement | re-attach after adopting a rebuilt chain |
| `CameraManipulator::orientTo` | explicit view-orientation command; base refuses | full contract in `CameraManipulator.hpp` |
| `OrbitCameraManipulator::orientTo` | preserves centre/distance/projection/ortho window; pole up-derived; roll from target up | mode-independent |

### 4.3 Pipeline and viewer composition

| Interface | Contract | Note |
|---|---|---|
| `BuiltinPipelineDesc::view_cube` / `ViewCubeOptions` | supplied cube instance + HUD order (default 20) | empty cube adds no overlay |
| `BuiltinPipeline::kViewCubeRole` | role `view_cube` of the leaf HUD row | addressable for enable/disable |
| `PipelineRecipe::view_cube_overlay` / `ViewStyle::show_view_cube` | existence and live visibility fields | a style change restates one leaf row and syncs the chrome attachment |
| `Viewer` | owns one `ViewCube`, syncs chrome attachment with live pass/picture ownership | `Viewer.cpp` helper `syncViewCubeChrome` |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

| # | Constraint |
|---|---|
| C1 | The cube never stores or writes the scene camera; orientation reaches it only by mirroring the source camera. |
| C2 | The cube's framing camera stays its own square, fixed-target-distance orthographic camera with a window wider than the cube half diagonal; scene projection/zoom are never copied. |
| C3 | Hit testing and drawing use the same framing camera and the same device-pixel box. |
| C4 | Pointer units and the logical surface, box side and margin convert to device pixels once through `pixel_ratio_`; a zero box has no hits. |
| C5 | The view's `ViewInputRegion` is offered a press/hover only as the current transient candidate when its `contains()` is true; outside the route is unchanged. |
| C6 | One gesture exists across tool and region; a region release-click becomes navigation's drag, never the tool's. |
| C7 | Withdrawing the region cancels its gesture once (`Deactivated`) and clears hover; a held button remains nobody's. |
| C8 | `ViewOrientation` is two finite unit perpendicular vectors; construction and `orientTo` refuse anything else whole. |
| C9 | `orientTo` preserves orbit centre, distance, projection and orthographic window; it changes only the camera view. |
| C10 | `orientTo` is mode-independent; a base manipulator that does not implement it answers false and changes nothing. |
| C11 | One `ViewCube` identity is owned by the view composer and survives chain rebuilds; the builder never creates it. |
| C12 | View navigation chrome is attached only while the owning viewer owns the picture, the recipe declares the cube and the live pass is enabled. |
| C13 | The ViewCube pass is the terminal depth consumer: `depthOnly()` clears the whole depth attachment, so no later pass may read scene depth. |
| C14 | `SceneView` owns the one attached `ViewNavigationChrome` and binds `ViewNavigation` (`onAttach`/`onDetach`); `InputRouter` holds no registration, context or navigation dependency, only transient hover/gesture state for a `ViewInputRegion` candidate. |

### 5.2 Requirements (R#)

| # | Requirement |
|---|---|
| R1 | Source orientation changes, including roll, reach the cube framing camera on the next frame and the scene is published. |
| R2 | The 26 cells have 6 faces, 12 edges, 8 corners and 26 distinct valid orientations; top/bottom use +Y up. |
| R3 | Hit cells and the highlighted block are one value; leaving clears every highlight and restores every cube-edge segment. |
| R4 | Click applies only on release inside the cell area; press and cancel never change the camera. |
| R5 | A click on the cube through `SceneView` orients that view's current manipulator; drag beyond slop reaches navigation only. |
| R6 | Rolled cameras are levelled by a canonical target; pole views keep +Y up; orthographic bounds are unchanged by orientation. |
| R7 | Invalid orientation leaves the camera and manipulator state unchanged. |
| R8 | Viewer recipe rebuild keeps the same cube instance and re-attaches its chrome after the new chain is adopted. |
| R9 | Hiding/withdrawing/releasing removes the chrome; showing again restores the same chrome object. |
| R10 | The HUD pass declares the cube's own camera/content, overlays at the HUD order and tracks the cube's resized box. |
| R11 | Attaching/detaching calls `ViewNavigationChrome::onAttach`/`onDetach` exactly once; `InputRouter` sees only `ViewInputRegion`, drops region hover/gesture state before detach, holds no `ViewOrientation` dependency, and chain replacement withdraws the attached chrome. |
| R12 | The HUD cube uses a parallel (orthographic) projection and normal pastel shading with twelve dark cube edges and stroke axis letters; no face grid is shown at rest. Hovering a block fills and outlines its outer boundary and hides the cube-edge segments inside it. |

### 5.3 Invariants (N#)

| # | Invariant |
|---|---|
| N1 | `hoveredCell` is either empty or a valid cell; only its highlight block is visible, and only the cube-edge segments inside that block are hidden. |
| N2 | `cellAt` outside the box, in a zero box, or on a ray that misses the cube answers no value. |
| N3 | Hover over the cube's input region is never forwarded to the active tool; hover outside it is never forwarded to the region. |
| N4 | The ViewCube overlay content is borrowed by the chain; its layout closure keeps the cube alive while the chain exists. |
| N5 | `orientTo` reads only the requested orientation and current orbit state; it creates no persistent transition state. |
| N6 | `ViewCube::onPress` never changes camera, hover-independent state or the document. |
| N7 | `SceneView::setChain` withdrawing the chrome means a composer must re-attach it after adopting a chain. |

## 6. Caveats and Traps

### 6.1 N1: stale hover after a click changes the view

- How it fails: the release cell stays highlighted after the camera jumps, so the highlight sits on a different face
  than the pointer now sees.
- How to detect it: click a face, then move the pointer; the highlight must clear at release and appear only on the next
  move's cell.
- How to prevent it: `onRelease()` clears hover before submitting the orientation; `onMove()` is the only hover setter.

### 6.2 N2: pointer/box unit drift on high DPI

- How it fails: the HUD pass draws the box in device pixels but hit testing compares logical coordinates to it (or
  vice versa), so the click lands on the wrong corner or misses the cube at 1.5x/2x scaling.
- How to detect it: test `cellAt` at ratio 1.5 against the normalized centre of `boxViewport()`.
- How to prevent it: one `pixel_ratio_` converts the surface, the box side and margin, and pointer coordinates to
  device pixels; the box side is never pre-scaled by the caller, so the cube keeps its logical size at every DPR.

### 6.3 N3: hover swallowed while a button is down

- How it fails: pointer motion with a held button over the cube calls hover and leaves a highlight behind.
- How to detect it: press-drag-release through the cube; highlight must follow only uncaptured hover, and cancel must
  clear it.
- How to prevent it: the router only routes hover when no button is down; `onCancel`/`onHoverLeave` clear the cell.

### 6.4 N4: depth clear is whole-attachment

- How it fails: a pass after the ViewCube depends on scene depth and finds it cleared; or a reviewer assumes
  `depthOnly()` is scissored to the box.
- How to detect it: `AttachmentPolicy.hpp` states the clear covers the whole attachment; frame order shows the
  ViewCube at the terminal overlay stage.
- How to prevent it: keep the ViewCube row a terminal HUD pass; do not insert a scene-depth consumer after it.

### 6.5 N5: pole azimuth from target up

- How it fails: clicking the top face with a plain `yaw = 0` turns the picture 180 degrees relative to the user's +Y
  up; or accumulating deltas never reaches the exact target.
- How to detect it: orient to top/bottom and assert camera up is +Y; check orthographic bounds after orientation.
- How to prevent it: derive pole yaw from `orientation.up` in `OrbitCameraManipulator::orientTo`; test both poles and a
  rolled view.

### 6.6 N6: chain replacement loses the chrome

- How it fails: `Viewer::setRecipe` rebuilds the chain; if the cube/chrome were recreated with the chain, the old
  chrome pointer is withdrawn and the new cube is not attached (or the input router keeps a stale candidate).
- How to detect it: rebuild with `view_cube_overlay` true and compare `view->navigationChrome()` with the new chain's
  `overlayContent(kViewCubeRole)`.
- How to prevent it: the composer owns one cube and re-attaches the chrome after `setChain()`; the builder only
  borrows the supplied instance.

### 6.7 N7: hidden chrome still intercepting input

- How it fails: style hides the pass or a host takes the chain over, but the view chrome remains attached, so
  clicking the invisible corner changes the camera or blocks selection.
- How to detect it: `Viewer::setStyle({show_view_cube=false})`, `release(view)` and a host chain takeover must each
  leave `hasNavigationChrome() == false`.
- How to prevent it: `syncViewCubeChrome()` reads the live chain's row enable flag and `ownsPicture()`; `Viewer`'s
  destructor and `release()` withdraw while both sides are whole.

## 7. Rejected Options

| # | Option | Why not | ADR |
|---|---|---|---|
| D1 | Make the ViewCube an active `Tool` | takes the single active-tool slot from product selection/picking; a tool stack has no second consumer (`G1`, `G8`) | `../decisions/ADR-2026-12-27-view-cube-is-navigation-chrome.md` |
| D2 | Host-side Qt widget / event filter over the surface | second input route, separate DPI/layout and z-order, cannot be the HUD pass (`G1`, `G6`) | `../decisions/ADR-2026-12-27-view-cube-is-navigation-chrome.md` |
| D3 | Let the cube write the camera or keep its own orientation | duplicates the viewpoint owner; breaks ortho window/pole/mode invariants (`G1`) | `../decisions/ADR-2026-12-27-view-cube-is-navigation-chrome.md` |
| D4 | General HUD-input / ImGui-style layer | no second consumer; hides complexity in a toolkit (`G7`, `G8`) | `../decisions/ADR-2026-12-27-view-cube-is-navigation-chrome.md` |
| D5 | Accumulate `orbit(delta)` to a face | drift and ambiguous pole azimuth; inexact target (`G1`, `G4`) | `../decisions/ADR-2026-12-27-view-cube-is-navigation-chrome.md` |
| D6 | Create the cube in `BuiltinPipeline` per build (the `AxisGizmo` pattern) | loses chrome identity on chain rebuild and dangles attached-view references (`G14`) | `../decisions/ADR-2026-12-27-view-cube-is-navigation-chrome.md` |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
|---|---|---|
| T1 | The builder registers the supplied cube as a terminal HUD overlay at the cube's own camera/content/box and keeps its identity across rebuilds | `ViewCubePipelineTest.TheBuilderRegistersTheSuppliedCubeAsATerminalHudOverlay` |
| T2 | The 26 cells cover 6 faces, 12 edges, 8 corners; each maps to a distinct valid orientation; poles use +Y | `ViewCubeTest.TheCellTableCoversSixFacesTwelveEdgesAndEightCorners` |
| T3 | Hit testing resolves face/edge/corner from the drawing camera, clears on leave, and matches the normalized box at 1.5 DPR | `ViewCubeTest.HitTestMapsTheVisibleFaceEdgeAndCornerToOneCell`, `ViewCubeTest.HitTestUsesTheSameNormalizedBoxAtAHigherPixelRatio` |
| T4 | Press changes nothing; release submits the release cell; cancel clears hover | `ViewCubeTest.ClickSubmitsTheReleaseCellAndPressDoesNotApplyAnything` |
| T5 | The input region owns hover and clicks inside its area; drag beyond slop becomes navigation, not the active tool; SceneView owns navigation-chrome attach/detach and chain replacement withdraws it; withdrawal cancels and clears | `InputRouterViewRegionTest.HoverAndPressInsideTheRegionNeverReachTheToolOrNavigation`, `InputRouterViewRegionTest.ADragFromTheRegionBecomesNavigationNotTheTool`, `InputRouterViewRegionTest.WithdrawingRegionClearsHoverAndCancelsItsGesture`, `ViewNavigationChromeSceneTest.SceneViewOwnsAttachmentAndChainReplacementWithdrawsChrome`, `ViewCubeSceneTest.ClickThroughSceneViewOrientsTheCurrentManipulator` |
| T6 | Invalid orientation pair is refused; unit/orthogonality are normalised | `ViewOrientationTest.TheFactoryNormalizesAndRefusesDegeneratePairs` |
| T7 | `orientTo` preserves centre/distance/projection/orthographic window, levels pole/roll correctly, refuses invalid input | `OrbitCameraManipulatorTest.OrientToPreservesCentreDistanceAndProjection`, `OrbitCameraManipulatorTest.OrientToHandlesPolesRollAndOrthographicWindows` |
| T8 | Viewer keeps one cube over rebuilds and gates its chrome attachment by live recipe/style/pass and picture ownership | `RenderControlTest.TheViewerKeepsOneViewCubeAndGatesItsControlByLiveVisibility` |
| T9 | Box anchors top-right, fits or clears on a tiny surface | `ViewCubeTest.BoxAnchorsTopRightAndHidesWhenTheAreaIsTooSmall` |
| T10 | The cube framing camera mirrors the source forward and roll on the next frame and preserves its orthographic window | `ViewCubeTest.FrameMirrorKeepsSourceForwardAndRollOnTheFramingCamera` |
| T11 | The framing camera is orthographic with a square window containing every cube orientation; the shaded body draws only front faces and visible cube-edge segments | `ViewCubeTest.FramingCameraIsAParallelProjectionThatContainsEveryCubeOrientation`, `ViewCubeTest.BodyHidesBackFacesAndCullsHiddenCubeEdgeSegmentsFromEveryView` |
| T12 | Hovering a face/edge/corner block fills and outlines it, hides the cube-edge segments inside it and restores them on leave | `ViewCubeTest.HoverHidesCubeEdgeSegmentsInsideTheBlockAndOutlinesItsOuterBoundary` |

## 9. Status and Evolution

### 9.1 Current Status

Landed 2026-12-27: `ViewOrientation`, `CameraManipulator::orientTo` (orbit implementation), the two-layer interactive
chrome model (`ViewInputRegion` for input routing; `ViewNavigationChrome` + `ViewNavigation` for view attachment and
navigation commands), `SceneView` attaching navigation chrome and offering only the region half transiently to
`InputRouter` (which unifies tool/region gestures, keeps hover/gesture state only, and has no navigation dependency),
`ViewCube` HUD content in orthographic framing with normally shaded pastel faces, dark cube edges and axis letters,
26-cell hit testing, and hover blocks that fill/outline the active block while hiding the cube-edge segments inside
it; `BuiltinPipeline` overlay declaration, and `Viewer` per-view ownership/visibility/chrome sync. `AxisGizmo` is
unchanged; MeshStudio, BrepStudio and RobotStudio declare both the axis-gizmo and ViewCube overlays (and the
frame-rate readout).

### 9.2 Known Gaps and Backlog

- No home button, compass ring, animated transition or localized face names (triggers in §1.3; future items in
  `../backlog/graphics.md` when a product needs them).
- The hit test is cube-only; box corners outside the cube silhouette pass through to the scene. A larger square hit
  area would need a second explicit affordance.

### 9.3 Compatibility and Migration

- `CameraManipulator` gains a virtual `orientTo`; out-of-tree subclasses and plugins must rebuild, and a subclass that
  does not override it refuses orientation requests (the cube remains a valid indicator).
- `InputRouter` unifies tool/region gestures behind one `GestureKind` (`Tool`/`Region`) and `GesturePending`/`GestureCaptured` owner state;
  it gains the transient `pushEvent(event, region)` candidate, `withdrawRegion` and `isRegionGestureRunning`, and holds
  no registration, context or navigation dependency. Existing tool/navigation behavior with no candidate is unchanged.
- The interactive-chrome contract is split into `ViewInputRegion` (input only) and `ViewNavigationChrome` +
  `ViewNavigation` (attachment and navigation command surface); `SceneView` exposes `setNavigationChrome()` /
  `navigationChrome()` / `hasNavigationChrome()`.
- `PipelineRecipe`/`ViewStyle` gain `view_cube_overlay`/`show_view_cube` (defaults false/true); `BuiltinPipelineDesc`
  gains `view_cube`. Existing recipes that never touch them build the same chains. The `ViewerOptions` layout change
  moves `VN_APPFW_PLUGIN_ABI_VERSION` to 58u, so every appfw plugin is rebuilt.
- `kViewCubeBoxSize` / `ViewCube::setBoxSize()` state a LOGICAL side (not device pixels): the layout multiplies the
  side and margin by the configured pixel ratio, so a host that previously pre-scaled a `setBoxSize()` argument for
  high DPI should pass the logical size instead. The header layout did not change. `AxisGizmo::setBoxSize()`,
  `AxisGizmoOptions::box_size`, `FpsOverlay::setSize()`, `FpsOverlayOptions::width_px` / `height_px` now state
  LOGICAL lengths through the same pixel ratio (they used to be device pixels), and all three HUD overlays share
  `detail::kHudMarginPixels = 16` logical pixels (`FpsOverlay` used 8 device pixels); hosts that pre-scaled those
  arguments for high DPI should pass logical values instead. The default boxes are now tight to the visible content:
  `kViewCubeBoxSize = 88`, `kAxisGizmoBoxSize = 72`, FPS `56 x 27`; `AxisGizmo` and `FpsOverlay` use orthographic
  framing tight to their content bounds (fixed and centred for the rotating axis marker; anchored to the static digit
  row's right/bottom bounds for the readout), and the ViewCube window is tight to its half diagonal, so the margin is
  not inflated by oversized framing padding while the rotating indicators stay steady.

## 10. References

### 10.1 Code

- `src/viz/graphics/sdk/vine/graphics/ViewCube.hpp`
- `src/viz/graphics/sdk/vine/graphics/ViewOrientation.hpp`
- `src/viz/graphics/sdk/vine/graphics/ViewInputRegion.hpp`
- `src/viz/graphics/sdk/vine/graphics/ViewNavigationChrome.hpp`
- `src/viz/graphics/sdk/vine/graphics/InputRouter.hpp`
- `src/viz/graphics/sdk/vine/graphics/SceneView.hpp`
- `src/viz/graphics/sdk/vine/graphics/CameraManipulator.hpp`
- `src/viz/graphics/sdk/vine/graphics/OrbitCameraManipulator.hpp`
- `src/viz/graphics/sdk/vine/graphics/BuiltinPipeline.hpp`
- `src/fw/appfw/src/gui/Viewer.cpp`

### 10.2 Documents and ADRs

- `graphics-navigation.md` §2.14 (explicit orientation command)
- `graphics-interaction.md` §2.11 (view input-region precedence and transient candidate)
- `appfw-render-view.md` §2.11 (Viewer owns the ViewCube instance)
- `../decisions/ADR-2026-12-27-view-cube-is-navigation-chrome.md`

### 10.3 External Sources

- CAD view cubes (SolidWorks / Fusion 360 / Revit) for the face/edge/corner target interaction pattern; no external
  implementation is copied.
