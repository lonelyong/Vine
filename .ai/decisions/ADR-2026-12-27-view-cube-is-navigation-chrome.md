# ADR-2026-12-27: the ViewCube is navigation chrome over a view input region

- Status: accepted
- Date: 2026-12-27
- Related: `../design/graphics-view-cube.md`, `../design/graphics-navigation.md`, `../design/graphics-interaction.md`, `../design/appfw-render-view.md`

## Background

The top-right orientation cube is navigation chrome: it is always available while a product tool (selection, picking) is
active, it draws over the scene as a HUD, and clicking a face/edge/corner must move the viewpoint to an exact
world-aligned orientation. The existing input route offered every press to the active `Tool` first and then to the
`CameraManipulator`; a view had one active tool, and the manipulator had no verb that sets an orientation (only
incremental `orbit()` / `tumble()` moves and `home()` / `fit`). A HUD overlay (`AxisGizmo`) was passive and rebuilt with
its chain.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Make the ViewCube a `Tool` | reuses the gesture protocol and its single active slot | every product with a pick/selection tool must compose or replace its active tool around the cube; a second active tool becomes a tool-stack problem that has no other consumer (`G1` / `G8`) |
| B. Host-side Qt widget / event filter over the render surface | no graphics input change | a second input route, separate layout/DPI and z-order; contradicts the one-route rule of `graphics-interaction.md` and cannot render as the HUD pass |
| C. Let the ViewCube write the camera's view or project directly | fewest moving parts | the viewpoint gets a second writer, bypassing the manipulator's orthographic window/clamp/mode invariants; the cube becomes true state instead of a presenter (`G1`) |
| D. Register a persistent region/chrome slot on `InputRouter` | one object sees every event and can arbitrate chrome against the tool | the router becomes the owner of view composition and visibility lifecycle; it duplicates tool/chrome gesture states, stores the view-owned command surface and exposes a second registration door beside `SceneView` (`G1` / `G12` / `G14`) |
| E. One `ViewChrome` protocol carrying both input callbacks and the navigation command surface | fewer public types than the split | the name means visual decoration while the contract means interactive navigation; `InputRouter` would include `ViewOrientation` through the chrome header, and a non-navigation interactive overlay would be forced through a navigation command surface (`G1` / `G2` / `G4`) |
| F. Split input participation (`ViewInputRegion`) from navigation chrome (`ViewNavigationChrome` + `ViewNavigation`), with the view attaching chrome and offering only its input-region half transiently to `InputRouter`, plus `CameraManipulator::orientTo(ViewOrientation)` | each concept names one fact; the input layer depends on no navigation type; the view owns attachment and navigation binding; the router owns only press ownership and stores a region only for hover/an in-flight gesture; tools stay untouched; navigation keeps the only viewpoint writer | two small protocols instead of one and a documented precedence inside the region rectangle; the router still knows the region's gesture shape (the minimal price for one capture authority) |
| G. A general HUD input framework / ImGui-style layer | would serve many future overlays | no second consumer today, and it would turn the view into a widget toolkit (`G7` / `G8`) |
| H. Reach a face by accumulating `orbit(deltaYaw, deltaPitch)` calls | no new manipulator verb | accumulated angles drift and the pole azimuth is ambiguous; a top/bottom target would twist the picture (`G1` / `G4`) |

## Decision

Adopt option F:

- `ViewInputRegion` (`ViewInputRegion.hpp`) is the input-layer participant: `contains`, `onPress`, `onMove`, `onRelease`,
  `onCancel`, `onHoverLeave`. It has no context, attach/detach, camera, pass, overlay or navigation semantics.
  `InputRouter::pushEvent(event, region)` receives the view's current region as a transient candidate; the router has
  no registration, context or slot and stores a region only as the current hover target or as the owner of an
  in-flight gesture. `withdrawRegion()` is the runtime cleanup the view calls before detaching a region. Tool and region
  share one gesture state (`GestureKind::Tool` / `Region` plus `GesturePending` / `GestureCaptured`), one
  slop/cancel/replay path and one terminal rule. Inside the candidate's `contains()` area the region gets hover and
  presses before the active tool; a release-claimed click that becomes a drag is cancelled and replayed to navigation,
  never to the active tool. A press clears the current region hover target.
- `ViewNavigation` (`ViewNavigationChrome.hpp`) is the view-owned navigation command surface and exposes only
  `orientTo(ViewOrientation)`. `ViewNavigationChrome` derives from `ViewInputRegion` and adds `onAttach(ViewNavigation&)`
  / `onDetach()`. `SceneView::setNavigationChrome()` owns the one attachment: it attaches the view's live
  `ViewNavigation` surface before events reach the chrome, offers only the chrome's `ViewInputRegion` half to the
  router per mouse event, and on withdrawal or chain replacement calls `InputRouter::withdrawRegion()` (cancelling a
  running region gesture with `Deactivated` and clearing hover) before `onDetach()`. `InputRouter` has no include of
  `ViewOrientation` or `ViewNavigationChrome`.
- `ViewCube` is one `Object` that supplies HUD content (`FrameUpdate`, own scene/camera/box) and the navigation-chrome
  input side (`ViewNavigationChrome`). It mirrors the source camera each frame and never stores a second orientation.
- `ViewCubeCell` is a sign triple in `{-1, 0, 1}³ \ {(0,0,0)}`; 26 cells (6 faces, 12 edges, 8 corners) are the single
  table behind geometry, hit testing and click targets. `viewCubeOrientation(cell)` derives the view orientation from the
  same sign vector.
- `ViewOrientation` is a navigation value (eye direction from target + up, both unit and perpendicular). `orientTo()` is an
  explicit, mode-independent view command on `CameraManipulator`, implemented by `OrbitCameraManipulator`; it preserves
  the orbit centre, distance, projection and orthographic window, derives the pole azimuth from the target up, and
  refuses an invalid target whole. The base implementation refuses, so a custom manipulator without orientation support
  leaves the cube a valid orientation indicator whose click does nothing.
- `ViewCube` is supplied to `BuiltinPipeline` through `ViewCubeOptions`; the builder declares its HUD pass over the
  existing instance and never creates the interactive object. `Viewer` owns one cube per view, keeps its identity across
  chain rebuilds, and attaches its navigation chrome only while this viewer owns the picture, the recipe declares the
  overlay, and the live chain's leaf pass is enabled. Replacing the view's chain withdraws the chrome; a composer that
  rebuilds re-attaches it after `setChain()`.

## Consequences

- Good: each subject owns one fact - `ViewInputRegion` input participation, `ViewNavigationChrome` view attachment,
  `ViewNavigation` navigation commands, `SceneView` composition, `InputRouter` press ownership, `ViewCube` presentation
  and hit geometry, `CameraManipulator` the viewpoint. The input layer depends on no navigation type and holds no
  registry. The ViewCube works alongside every product tool without changing tool code. A hidden/foreign chain cannot
  leave invisible chrome intercepting input, and presentation, attachment, routing and navigation remain separately
  testable.
- Bad / cost: two small protocols and one extra file layer instead of a single "chrome" type; `graphics-interaction.md`'s
  "active tool first" rule gains one narrow exception for view-attached input regions inside their rectangle;
  `CameraManipulator` gains a new virtual with an existing-plugin rebuild. `InputRouter` still knows the region callback
  shape as a transient participant, and `withdrawRegion()` must be called before detach to clear runtime state. The
  ViewCube HUD pass uses `AttachmentPolicy::depthOnly()`, which clears the whole depth attachment; it is safe only as a
  terminal HUD pass. No smooth camera transition is part of this decision: `orientTo()` is immediate; if animation is
  added later, its state belongs to the manipulator/view, not the cube.
- Trigger (when to reopen): a second interactive region needs the same rectangle precedence, a second navigation chrome
  needs another view command (extend `ViewNavigation`), a non-navigation interactive overlay needs first claim (it
  implements `ViewInputRegion` directly), or a product needs eased orientation transitions.

## Evidence

- Design: `../design/graphics-view-cube.md`, `graphics-navigation.md` §2.14, `graphics-interaction.md` §2.11.
- Tests: `tests/test_graphics/ViewCubeTest.cpp` (`ViewOrientationTest`, `ViewCubeTest`, `OrbitCameraManipulatorTest`,
  `InputRouterViewRegionTest`, `ViewNavigationChromeSceneTest`, `ViewCubeSceneTest`, `ViewCubePipelineTest`), and
  `tests/test_gui/RenderControlTest.cpp` (`RenderControlTest.TheViewerKeepsOneViewCubeAndGatesItsControlByLiveVisibility`).
- Code: `src/viz/graphics/sdk/vine/graphics/{ViewOrientation,ViewInputRegion,ViewNavigationChrome,ViewCube,InputRouter,SceneView,OrbitCameraManipulator,BuiltinPipeline}.hpp`,
  `src/fw/appfw/src/gui/Viewer.cpp`, `src/fw/appfw/sdk/vine/appfw/gui/ViewerOptions.hpp`.
