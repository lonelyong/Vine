# graphics interaction: one press owner, one picker, and a text channel that is not this one

> **Status**: living (P1 landed: `Tool` / `ToolContext` / `Picker`, the router's press arbitration, the view-attached
> `ViewInputRegion` rectangle precedence, and the product's selection tool; P2's first press-claiming tool and region
> query landed with MeshStudio box selection; P3 stays in the backlog)
> **Last verified**: 2026-12-31
> **Scope**: How window input reaches a view-attached `ViewInputRegion` or the active interaction tool - which press
> belongs to whom, the capture that follows it, the activation and cancellation lifecycle, and the one
> pointer-to-element query. It also fixes the boundary between this protocol and `appfw::UserIO`. It does not design a
> keymap, a command binding, selection state, undo, navigation-chrome commands, or any concrete tool.
> **Sources**: `src/viz/graphics/sdk/vine/graphics/Tool.hpp`, `src/viz/graphics/sdk/vine/graphics/ViewInputRegion.hpp`, `src/viz/graphics/sdk/vine/graphics/Picker.hpp`, `src/viz/graphics/src/Picker.cpp`,
> `src/viz/graphics/sdk/vine/graphics/InputRouter.hpp`, `src/viz/graphics/sdk/vine/graphics/CameraManipulator.hpp`,
> `src/viz/graphics/sdk/vine/graphics/SceneView.hpp`, `src/viz/graphics/sdk/vine/graphics/ResizeParticipant.hpp`,
> `src/viz/graphics/sdk/vine/graphics/RayIntersection.hpp`, `src/viz/graphics/src/InputRouter.cpp`,
> `src/viz/graphics/src/Picker.cpp`, `src/viz/graphics/src/OrbitCameraManipulator.cpp`,
> `src/base/windowing/sdk/vine/windowing/InputEvent.hpp`, `src/fw/appfw/sdk/vine/appfw/UserIO.hpp`,
> `src/fw/appfw/sdk/vine/appfw/gui/View3D.hpp`, `src/fw/appfw/src/gui/SurfaceWindow.cpp`,
> `src/apps/meshstudio/plugins/meshstudio/src/MeshRenderView.hpp`
> **Backlog**: `../backlog/graphics.md` (`T94`)

## 1. Overview

### 1.1 Problem and background

The view had one input channel: `SceneView` pushes window events to a `CameraManipulator` through `InputRouter`
(`appfw-render-view.md` §2.4). That is enough for navigation, and it was enough for a first click-like behaviour,
because a host can replace the whole manipulator. MeshStudio did exactly that: a picking manipulator forwarded every
event to an inner orbit manipulator, measured the press/release distance itself, normalized the pixel against a
viewport it learned in `onResize`, and called back into business code (`MeshRenderView.hpp`).

Three consequences were visible in that one class:

- A second tool had two bad options: another modifier branch inside it, or a copy of its forwarding, slop and
  normalization. Both make the next tool touch a class that does not own it (`G1` / `G9`).
- There was no notion of "this press is mine". Navigation started a drag on the press; selection became a
  candidate on the same press; the two were separated afterwards by a distance test the business class owned.
  A tool with a real drag gesture could not be expressed at all.
- There was no way to say "this gesture is cancelled". A view torn down mid-drag, a document whose content was
  replaced mid-drag, or one tool replacing another had no defined terminal, so a preview, an anchor or a draft
  could outlive the gesture that created it.

Picking - the one query every tool needs - was also written at that call site: the click handler built the ray,
called `RayIntersection::intersectScene`, and remembered to exclude the highlight's own layer. A second tool copies
it, and the copy is where the next "why did I pick my own overlay" bug comes from.

Finally the vocabulary. "User I/O" in this repository is `appfw::UserIO`: a text channel with one prompt and one
answer, callable from any thread. It is not a user-interaction framework, and reading it as one leads to asking
it for scene picks - a request its console backend cannot answer.

### 1.2 Goals

- One answer to "which handler receives this press", with capture until the release.
- A tool lifecycle with a stated end: activate, one gesture, commit or cancel, deactivate.
- One pointer-to-element query and one screen-region query, aimed at the picture the user actually saw.
- The text channel and the view channel stated as two channels that share a protocol shape and nothing else.
- Nothing in the protocol assumes a selection, an outline, a document or an undo stack.

### 1.3 Non-goals

- No tool stack or nested activations, no tool registry keyed by name, no keymap, no cursor or status-bar
  ownership (the pointer's shape is the host's).
- No application-wide tool session: an activation belongs to ONE view; the first host with several 3D panes is
  the trigger to state how one tool follows the focused pane.
- No selection set, outline pass, rubber band or multi-select in `graphics` (`graphics-scene.md` §2.6); domain-
  agnostic selection mechanics live in `appfw` (`appfw-selection.md`) and the tool protocol carries no selection.
- No new way to mutate the model: a tool reports, a command applies.
- No pick parameter kind: a view pick produces the value a command parameter already carries
  (`ADR-2026-12-01-parameter-collection-is-one-modeless-seam`).
- No change to navigation's semantics (`graphics-navigation.md` §2.1).

### 1.4 One-paragraph conclusion

> Window input has four owners: `base/window` states the events, `InputRouter` decides which handler a press
> belongs to and owns the capture until the release, a `Tool` says what a gesture means and ends in exactly one
> commit or cancel, and `Picker` answers what is under this pixel or which drawn triangles touch this screen
> rectangle, aimed at the picture the user saw. Navigation stays the standing fallback and keeps its own type;
> selection, results and undo stay with the view that activated the tool.

## 2. Design Points

### 2.1 **Four facts, four owners** (`G1` `G2`)

- What: the event vocabulary (`base/window`), routing and arbitration (`InputRouter`), what a gesture means
  (`Tool`), and pointer-to-element (`Picker`). The business view owns the result and any selection.
- Why: today the middle three live in one product class; each changes for a different reason, and only one of
  them is product-specific. Splitting them is what lets a second tool exist without touching the first.
- Boundary: the framework gains no fifth kind. A camera manipulator is not a tool (`2.2`), a tool is not a
  selection model (`2.7`), and a picker is not a scene query language (one ray, one answer).

### 2.2 **A tool is an activation; navigation is the standing fallback** (`G1` `G8` `G12`)

- What: `Tool` has `onActivate(ToolContext&)`, `onDeactivate()`, one gesture (`onPress` / `onMove` /
  `onRelease`), `onCancel(reason)`, and the window's other event kinds (wheel, keys) so that nothing the platform
  can state has no way in. `onPress` returns a `Claim`: `None` (navigation's), `OnPress` (capture now - a drag),
  or `OnRelease` (provisional until the slop - a click). The claim is per press, not a static policy, which is
  what a select-and-drag tool needs. `CameraManipulator` is unchanged and is always available.
- Why: a tool is an activation with a result that can be abandoned; navigation is a standing interpretation of
  a drag with no result and nothing to cancel. They answer different questions - "what does this gesture
  produce" versus "where does the viewpoint go" - and the camera manipulator already carries `Mode` /
  `DragAction`, a vocabulary a tool has no use for. `G8`: no consumer exists for merging them, and merging
  would force every tool to know navigation.
- Boundary: the router holds at most one active tool and exactly one fallback, and an activation belongs to ONE
  view - a host with several 3D panes binds a tool to the focused pane (the trigger to promote it is a tool that
  must span panes). A PAGE SWITCH is that focus change stated by the host: the hidden view ends the gesture in
  flight (`FocusLost`, nothing committed) and keeps its activation - a document view is hidden and shown again
  many times without its tool being re-activated, and a gesture never spans a hidden page (the release may land on
  the page that replaced it). `ToolContext` exposes the camera for READING (rays, projection); it offers no
  viewpoint verb, because navigation remains the only writer of the viewpoint (`graphics-navigation.md` §2.1).

### 2.3 **The press decides the owner, per button, and the router owns the capture** (`G1` `G4` `G10` `G12`)

- What: a press inside a view input region's area is offered to that transient region first, otherwise to the
  active tool; `onPress` answers with a `Claim`, which includes the BUTTON
  - a tool that claims a press of a button it does not handle takes a drag away from navigation. The claim decides
  the owner OF THAT BUTTON for the whole press:
  - `Claim::OnPress`: the button is captured. The handler (tool or region) receives every move and the release while
    it is captured, and a captured tool also gets the wheel; navigation receives nothing until the gesture ends
    (a tool that ignores the wheel means no zoom mid-gesture - the gesture has one owner).
  - `Claim::OnRelease`: the button is provisional. A release within the slop is the handler's click; the first move
    beyond the slop cancels the pending gesture (`onCancel(Abandoned)`) and hands the drag to navigation,
    replayed from the press pixel.
  - `Claim::None`: the button is navigation's immediately - `Nobody`'s when no manipulator is installed, because
    a held button is a drag either way.
- **OWNERSHIP IS PER BUTTON, NOT PER ROUTER**: the router records, for every held button, who was told about its
  press (`Up` / `Nobody` / `Navigation` / `GesturePending` / `GestureCaptured`), and a release returns to that owner.
  A navigation drag on one button and a tool/region gesture on another therefore run at the same time without either
  swallowing the other's release - the defect that made a right-drag orbit keep steering after it was let go
  because a left click was armed meanwhile. A press of another button while a tool or region holds a gesture belongs
  to `Nobody` (one gesture at a time across tool and region; navigation is not owed a drag nobody asked for), and a
  held button is never hover. At most one button is the gesture's.
- `cancelGesture(reason)` is the one door that ends every drag: the active tool or region gesture (with the reason)
  and every navigation drag (synthetic release at the last pointer position). A host that lost the pointer does not
  leave one half steering.
- Why: "a drag is not a click" is a routing rule, not a business rule, and it is the same rule for every
  click-like tool. `OrbitCameraManipulator` reads absolute positions (`event.x - last_x_`), so replaying the
  press and then the current move reproduces exactly the drag the user made - no synthetic delta is invented.
- Boundary: the slop is one constant in the router (`InputRouter::kClickSlopPixels`). A tool never
  sees an event before the router, and never calls the router from inside a callback: a gesture ends by
  returning, not by re-entering. The arbitration is one small ownership table (one owner per held button) with no
  camera, scene or tool that the router applies - which is what lets T1-T5 run without a view.

```mermaid
stateDiagram-v2
    state "one button" as Button {
        Up --> Pending: press, Claim::OnRelease
        Up --> Captured: press, Claim::OnPress
        Up --> Navigation: press, Claim::None (manipulator installed)
        Up --> Nobody: press, Claim::None (no manipulator)
        Pending --> Up: release within the slop (commit)
        Pending --> Navigation: move beyond the slop (cancel, then replay)
        Captured --> Up: release (commit) / Escape / cancel reason
        Navigation --> Up: release / cancelGesture (synthetic release)
        Nobody --> Up: release / cancelGesture
    }
    note right of Captured
        At most one button is Pending/Captured:
        the tool holds one gesture. A navigation
        drag on another button runs beside it.
    end note
```

### 2.4 **A gesture ends exactly once, and cancel never commits** (`G3` `G4`)

- What: every gesture has exactly one terminal call - `onRelease` (the commit) or `onCancel(reason)`. The reasons
  are `Abandoned` (a release-claimed press became a drag), `Escape`, `FocusLost` (the surface lost focus - the
  window or the page it belongs to - so the release may never arrive), `Replaced` (another tool activated),
  `Deactivated`, and `ContentChanged`.
  `onCancel` states that nothing happened. `onRelease` is synchronous and only STATES the result; the owner runs
  the command, which may be asynchronous (a heavy edit with progress).
- Why: without a terminal rule, a preview, an anchor or a draft can outlive its gesture, and the next gesture
  starts from dirty state. The rule is also what makes teardown safe: the owner knows which call ends the
  activation, and a cancel is the one call that cannot surprise it with a document change.
- Boundary: activation is a separate, longer lifecycle - `onActivate` / `onDeactivate`, with `onCancel` between
  them only when a gesture was running. Deactivating without a gesture does not invent one. The router holds the
  slot and calls all three (it already owns the gesture); the view supplies the live context and forwards, so
  there is ONE activation path. A key is offered to the tool first (`onKey` answers consumed); an unconsumed
  Escape cancels the gesture, which lets a multi-step tool step back before it ends. A tool and a command never
  write the document at the same time: a commit ends the gesture before its command runs, and a content change
  cancels any running gesture.

### 2.5 **Picking is one query, aimed at the picture the user saw** (`G1` `G6` `G13`)

- What: `Picker` is a VALUE built from four facts - a camera, a scene, the pixel extent the pointer's coordinates
  are expressed in, and the presented camera snapshot - with three generic queries: `pick(x, y, layer_mask)` returns
  the existing `RayIntersectionResult`; `pickLine(x, y, tolerance_pixels, layer_mask)` returns a
  `LineIntersectionResult` carrying `(geometry, primitiveIndex, segmentIndex)` from the generic line/segment query;
  and `pickRegion(rect, layer_mask)` returns `RegionGeometryResult` values carrying the geometry leaf, its
  intersecting `RegionTriangleResult` entries `(primitiveIndex, instanceIndex, triangleIndex, contained)` and
  `fullyContained`. The ray/line queries convert the pixel with the extent, sampling the pixel's centre (`x + 0.5` -
  the rule `graphics-navigation.md` §2.6 states), and use `CameraSnapshot::screenRay` when a snapshot is present,
  `Camera::screenToWorldRay` otherwise - both are the one implementation `graphics-scene.md` §3.5 states. The line
  query converts the pixel tolerance to a world radius at the closest ray point (angular for perspective, constant
  for orthographic) and leaves visibility/layers/instances to `RayIntersection::intersectSceneLine`. The region query
  takes a normalized rectangle in the events' own pixel unit (no second DPR conversion), maps its corners with the
  same `(x + 0.5) / extent` sampling convention, clips triangles crossing the near plane in homogeneous clip space,
  treats boundaries as inclusive and a zero-axis rectangle as a closed line, and matches against the same presented
  snapshot, scene visibility, layers, transforms and active instances; back faces, depth occlusion and line
  primitives do not participate. It uses the scene's live rows and derived bounds cache for deterministic subtree
  pruning and triangle order, and reports per-triangle `contained` (whole original triangle in front of the near
  plane and inside the rectangle) plus per-leaf `fullyContained` (at least one drawn triangle and all contained).
- Why: the product writes the same three steps today, and the camera half is the subtle one - a pick aimed with
  the live camera is one frame off whenever the engine half runs elsewhere (`graphics-threading.md` N17;
  `CameraManipulator::setPresentedCamera` exists for the same reason). Building the picker per call from the
  view's live facts also means there is no stored copy to keep in step with the camera, the scene or the size.
- Boundary: `Picker` owns no selection, no highlight and no business identity. The caller maps a hit to its own
  element (MeshStudio: `SceneBuild::leaf_entries`). The layer mask is a parameter because the caller knows what
  it must not pick (its own overlay), not because the framework has a layers policy.
- The CONTEXT states the same four facts: `ToolContext` answers the camera, the scene, the pixel extent and the
  presented picture, and offers `picker()` built from them. A tool that wants its own picker (another mask, a
  handle query first) can therefore state all four - which is what keeps a second picker from silently aiming with a
  picture nobody saw (`G4`).
- THE QUERY IS A DERIVED VALUE, NOT A FIFTH VIRTUAL: `picker()` is one non-virtual method on `ToolContext` that
  constructs `Picker` from the four virtuals, so an implementation overrides facts only and cannot turn one picture
  into two answers. The defect the old member `picker()` allowed - a context whose own picker ignored the presented
  snapshot or the extent - cannot be expressed (`G1`, working example: `SceneView`'s adapter and the test context both
  dropped their overrides).
- The pick ORDER is the tool's, not the framework's: a tool that draws handles picks them first with its own mask
  and falls back to the content mask. A handle is geometry because `RayIntersection` hits triangles only
  (`graphics-scene.md` §3.5); a tool that needs a line/edge pick uses the generic `pickLine` query with its own pixel
  tolerance (or `pickRegion()` for a rectangle) instead of a screen-space test beside the picker.

### 2.6 **The text channel and the view channel share a shape, not an interface** (`G1` `G2` `G4`)

- What: a command that needs something from the user has two possible sources, and they are different channels:

  | | `UserIO` (text) | View interaction request |
  |---|---|---|
  | Medium | console or panel line | pointer and keys on a surface |
  | Thread | any; the implementation marshals | UI thread |
  | Rate | one ask | every move of a gesture |
  | Lifetime | awaited by a coroutine | owned by the view's activation |
  | Cancel | `cancelPendingInput()` | `onCancel(reason)` / a `nullopt` answer |
  | Headless | exists (`ConsoleUserIO`) | no surface, so no request |
  | Answer | `optional<T>` | a value (`Point3d`, an element) or `nullopt` |

  The shared rules - one outstanding request, explicit cancel, exactly one answer, `nullopt` when cancelled -
  are stated once here. The interfaces are not merged.
- Why: a 3D pick inside `UserIO` would put a graphics dependency under appfw's text I/O (`G2`), give the console
  backend a request it cannot answer, and send per-move gestures through a coroutine slot (`G10`).
  `UserIO::askPoint3dAsync` is a typed text read and does not become "pick a point".
- Boundary: today no command needs a pick - the editing commands read the view's selection - so only the shape
  is designed (F5; trigger in the backlog). When one appears it produces the value the command parameter already
  has, not a new parameter kind.

### 2.7 **The protocol carries no state; the result and the selection belong to the owner** (`G13` `G14`)

- What: `Tool` has no result type in its interface. The owner that creates a tool injects its result channel and
- Why: a generic `Tool` cannot know whether its result is a triangle set, a point, a rectangle or a transform;
  a variant of every product's vocabulary inside the SDK would be a second, worse model (`G1`). Keeping
  selection content in the product view also keeps `graphics-scene.md` D2 true; the shared mode/domain mechanics
  live in `appfw` (`appfw-selection.md`).
- Boundary: a tool may change VIEW-OWNED presentation while it runs - an overlay, a scene-side transform of the
  dragged subtree, a section parameter - as long as the document is untouched, the change is reversible, and it
  is dropped on cancel or `ContentChanged`. It may add or remove only the presentation nodes it owns (its overlay,
  a preview wrapper); it must not change a content node's geometry, material or topology, and it reaches the
  document through its owner, never through `ToolContext::scene()` (`G13`: the scene is the picture, the model is
  the data).

### 2.8 **Modifiers are the tool's vocabulary; shortcuts are the command layer's** (`G1` `G6`)

- What: `MouseEvent::modifiers` is forwarded unchanged; a tool decides what Ctrl or Shift mean inside its
  gesture. The router interprets none of them. Escape is the one key the router owns, because it terminates a
  gesture it is holding. Global shortcuts stay with appfw's command binding.
- Why: modifier meaning is per tool (Ctrl toggles a triangle today), and a router with a chord table becomes a
  second keymap beside `CommandManager`.
- Boundary: a tool that needs a chord its platform does not deliver states another one (Alt+left is the window
  manager's on Linux - `meshstudio-editing.md` §2.2); the protocol reserves none.

### 2.9 **The route stays one-way** (`G2`)

- What: `base/window` is below `graphics` (`Picker`, `Tool`, `InputRouter`), which is below `appfw/gui` (a
  request ability, when one exists), which is below the product. No edge points back.
- Why: a graphics type that names a command, a document or `UserIO` would invert the layering, and the
  framework would start deciding product policy.
- Boundary: a host that only wants picking uses `Picker` and never creates a tool; a host that only navigates
  uses the router with no tool - today's behaviour, unchanged.

### 2.10 **Hover is the same move event without a button** (`G1` `G8`)

- What: a `MouseEvent` whose button is `None` is not a gesture. While NO POINTER BUTTON IS DOWN, the router offers
  the move to the active tool and then to the manipulator; a tool that does not care ignores it. There is no hover
  state, no terminal and no second event type.
- Why: a tool that draws handles (a transform gizmo, a plane handle) must say what the cursor is over BEFORE the
  press, and the window already states that fact. A separate `HoverEvent` would be a second vocabulary for one
  event, and the existing route already receives it (`InputRouter::pushEvent` maps no button to a move).
- Boundary: hover never mutates the document and is never cancelled; it stops the moment a gesture captures the
  pointer, and with no button the manipulator has nothing to do (its drag action is `None`), so forwarding after
  the tool is harmless. The cursor shape stays the host's. A tool that PICKS on every hover pays a scene query
  per move - the picker is a value, not a cache, and that cost is the tool's choice.

### 2.11 **View chrome owns its area; the view owns the chrome; the router owns only the press** (`G1` `G4` `G10` `G14`)

- What: `ViewInputRegion` (`ViewInputRegion.hpp`) is the input-layer participant: `contains(x, y)`,
  press/move/release/cancel and `onHoverLeave`. It carries no navigation command, attachment lifecycle, camera, pass
  or overlay knowledge. The view/composer owns a region; `SceneView::pushEvent()` offers the attached region (for
  navigation chrome, the `ViewInputRegion` half of `ViewNavigationChrome`, see `graphics-view-cube.md` §2.3) to
  `InputRouter` as the transient candidate of each mouse event (`pushEvent(event, region)`). The router has no
  registration or context and holds a region only as the current hover target or as the owner of an in-flight
  gesture. With no gesture in flight, a pointer inside the candidate's area receives hover and a press before the
  active tool; a left press claimed with `Claim::OnRelease` is a click within the slop and becomes navigation's drag
  (cancelled with `Abandoned`, replayed from the press) once it travels beyond it. Outside that area, and for buttons
  the region declines, the route is unchanged. Other buttons and the wheel are not consumed; a gesture already
  captured by a tool or region is not disturbed by moving over the other area.
- Why: interactive chrome must remain usable while a product selection/picking tool is active. Making it a `Tool`
  would consume the single active slot or require a tool stack with no second consumer (`G8`); a host-side event
  filter would be a second input route and a second layout/DPI model. Input participation and navigation commands are
  different concepts: the region protocol depends only on input vocabulary, while navigation chrome adds its
  attachment and command surface in the navigation layer. Press ownership, slop, capture and replay are routing facts
  and stay in the router. Tool and region share ONE gesture state (`GestureKind::Tool` / `Region` with
  `GesturePending` / `GestureCaptured` owners) rather than duplicating the router's state machine.
- Boundary: a passive HUD (`AxisGizmo`, FPS readout) is not a region and attaches nowhere. A region has no document
  result and no activate/deactivate lifecycle. When `SceneView` withdraws or replaces its navigation chrome
  (including through a chain replacement) it calls `InputRouter::withdrawRegion()` first - cancelling a running region
  gesture once (`Deactivated`) and clearing hover while both sides are whole - and then
  `ViewNavigationChrome::onDetach()`. `withdrawRegion()` cleans routing state only; it is not a registration door.
  The ViewCube and navigation chrome details are in `graphics-view-cube.md` §2.4.

## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
|---|---|---|---|
| F1 | Press arbitration and capture | one owner per press; a captured tool receives every move and the release | landed |
| F2 | Tool activation and cancellation | activate / deactivate, plus exactly one terminal per gesture | landed |
| F3 | One pointer-to-element query | `Picker` in the events' own unit, presented camera, explicit layer mask; triangle `pick` and generic line `pickLine` with its own segment-ordinal result | landed |
| F4 | A click tool beside navigation | within the slop the tool commits; beyond it the drag is navigation's | landed |
| F5 | A transient pick request | same shape as `UserIO`, answered by a view, not by `UserIO` | protocol only |
| F6 | Pointer feedback without a gesture | an uncaptured move reaches the active tool as hover, then the manipulator | landed |
| F7 | View input region beside the active tool | view offers one attached region as a transient candidate; inside its area it owns hover/presses before the tool; a dragged click becomes navigation; withdrawal clears it | landed |

### 3.1.1 F1 Press arbitration and capture

- **Behaviour**: the router holds one active tool and one fallback manipulator; a press is offered to the tool,
  and its `Claim` decides who receives the gesture (`2.3`).
- **Constraints** (C2, C3): a claimed gesture is exclusive until its release; a release-claimed (`Claim::OnRelease`)
  gesture becomes navigation's at the first move beyond the slop, and the tool is cancelled before navigation
  starts.
- **Requirements** (R1, R2): a declined press reaches navigation unchanged; a press-claimed (`Claim::OnPress`)
  gesture leaves navigation untouched.
- **Acceptance** (T1, T2): a claimed drag never reaches the manipulator; a declined press orbits as today.
- **Caveats** (N2, P2): a press must not mutate (it may become a drag); the tool is borrowed, not owned, by the
  router.

### 3.1.2 F2 Tool activation and cancellation

- **Behaviour**: the view forwards activation to the router with a live context; activating another one first
  cancels a running gesture on the old one (`Replaced`), then deactivates it; deactivating sends `Deactivated`
  when a gesture is running. Every gesture has exactly one terminal call.
- **Constraints** (C1, C4, C5): one active tool; `onCancel` never mutates the document; activation and
  deactivation are reported once each.
- **Requirements** (R3, R4): a view with no tool navigates exactly as today; a tool is never called after its
  terminal call or during view teardown.
- **Acceptance** (T3, T4, T7): replacing a tool ends its gesture first; Escape cancels and changes nothing; a
  destroyed view calls no tool method.
- **Caveats** (N1, N3, P3): the hit a tool kept is valid only until the content changes; the owner deactivates
  while every participant is whole (the callback-lifetime rule - a destructor never calls client code).

### 3.1.3 F3 One pointer-to-element query and one screen-region query

- **Behaviour**: `Picker` converts the pixel (in the extent's own unit) with its extent, chooses the presented snapshot when
  one is present, and returns the scene hit plus the triangle index the ray query already reports. `pickLine` does
  the same for line/segment primitives and returns `LineIntersectionResult` with `segmentIndex` and screen-space
  tolerance; it never reuses `triangleIndex`. `pickRegion` answers a normalized screen rectangle in the same event
  unit and returns geometry-indexed triangle facts (`RegionGeometryResult` / `RegionTriangleResult`): intersecting
  triangles, per-triangle `contained`, and per-leaf `fullyContained`; it clips the near plane before perspective
  division, includes boundaries, treats a zero-axis rectangle as a closed line, and never emits a contained triangle
  from behind the camera.
- **Constraints** (C6): the events' own unit; presented snapshot preferred; the caller's mask is used verbatim; the
  region rectangle is normalized once at the product boundary and the query applies no DPR conversion; a region
  result carries geometry facts, not product selection identities.
- **Requirements** (R5, R6, R13): a pick hits what the picture shows at that pixel; the framework adds no mask bits; a
  region query reports deterministic intersecting/contained facts aimed at the presented picture.
- **Acceptance** (T8, T9, T10, T19, T23): the triangle under the pixel is hit; the overlay's layer is excluded; a
  presented picture and the live camera disagree and the presented one wins; a line pick returns its segment
  ordinal within pixel tolerance and supports line strips; a region query reports the intersecting/contained facts
  for perspective, orthographic, near-plane, zero-axis and instanced cases.
- **Caveats** (P1, P4, N4): the extent must use the event's own unit; a pick and a region query are not selections.

### 3.1.4 F4 A click tool beside navigation

- **Behaviour**: a release-claiming tool (`Claim::OnRelease`) records its anchor on the press, commits on a release
  within the slop, and is cancelled when the gesture becomes a drag - which is then navigation's, replayed from
  the press pixel.
- **Constraints** (C2, C3): the camera does not move for a click; the tool does not see the moves that turned the
  gesture into a drag.
- **Requirements** (R2, R7): a click within the slop commits without moving the camera; a drag orbits.
- **Acceptance** (T2, T5): the click/drag split; Escape leaves the document unchanged.
- **Caveats** (P5): a tool that needs a real drag claims on the press (`Claim::OnPress`), and its claimed button
  no longer navigates - the UI has to say so. The first such tool is MeshStudio's one-shot armed box gesture
  (`meshstudio-box-selection.md` §2.6): while unarmed, left-drag still orbits; while its gesture is captured, the left
  button belongs to the box and a navigation drag already running on another button continues per the router's
  per-button rule; arming is one-shot and disarms on every terminal.

### 3.1.5 F5 A transient pick request

- **Behaviour**: a command asks a view for one pick (a point or an element) and receives a value or `nullopt`;
  one request outstanding; cancellation is a value. No request is built today.
- **Constraints** (C8): one outstanding answer; a headless host refuses it the way a non-interactive `UserIO`
  refuses a prompt.
- **Requirements** (R8): a cancelled request leaves the command's state unchanged.
- **Acceptance** (T11): a cancelled pick leaves the command unchanged (when the feature lands).
- **Caveats** (N6, P6): the request is a view ability, not a `UserIO` method and not a parameter kind.

### 3.1.6 F6 Pointer feedback without a gesture

- **Behaviour**: a move with no button is offered to the active tool while no gesture is captured, then to the
  manipulator (`2.10`). A handle-based tool highlights what is under the cursor and reports its own cursor wish to
  the host.
- **Constraints** (C10): hover never mutates the document and never ends a gesture.
- **Requirements** (R9): hover reaches the tool when no gesture is captured; with a drag active the captured
  handler has the pointer.
- **Acceptance** (T12): an uncaptured move reaches the tool and the camera does not move.
- **Caveats** (N7, P9): the tool ignores hover if it does not care; a handle's reach must be screen-constant.

### 3.1.7 F7 View input region beside the active tool

- **Behaviour**: `SceneView` attaches navigation chrome (`setNavigationChrome()`, binding the view-owned
  `ViewNavigation`) and offers its `ViewInputRegion` half to the router as the transient candidate of each mouse
  event; the router checks the candidate's `contains()` inside its area before the active tool for hover and presses.
  A press claimed as `OnRelease` commits on release within the slop, cancels with `Abandoned` and replays to
  navigation beyond it, and never reaches the active tool. `setNavigationChrome(nullptr)` (or a chain replacement)
  calls `InputRouter::withdrawRegion()` - cancelling a running region gesture (`Deactivated`) and clearing hover -
  then `onDetach()` on the chrome. `InputRouter::withdrawRegion()` is runtime cleanup, not a registry.
- **Constraints** (C13, C14): the view owns at most one attached navigation chrome; tool and region share one
  gesture; outside the region area the route is unchanged; the router stores no registration, navigation surface or
  `ViewOrientation` dependency.
- **Requirements** (R11, R12): hover/press inside the area never reach the active tool; drag beyond slop reaches
  navigation only; the router holds no region reference after its hover/gesture ends; attaching/detaching calls
  `onAttach`/`onDetach` exactly once.
- **Acceptance** (T20, T21, T22): `InputRouterViewRegionTest.HoverAndPressInsideTheRegionNeverReachTheToolOrNavigation`,
  `InputRouterViewRegionTest.ADragFromTheRegionBecomesNavigationNotTheTool`,
  `InputRouterViewRegionTest.WithdrawingRegionClearsHoverAndCancelsItsGesture`,
  `ViewNavigationChromeSceneTest.SceneViewOwnsAttachmentAndChainReplacementWithdrawsChrome`,
  `ViewCubeSceneTest.ClickThroughSceneViewOrientsTheCurrentManipulator`.
- **Caveats** (P13, P14, N9).

## 4. Public Interface

### 4.1 The interaction types (`sdk/vine/graphics/Tool.hpp`, `Picker.hpp`, `ViewInputRegion.hpp`)

The contract of each type lives in its header; this table is the index a reader starts from.

| Interface | Contract | Note |
|---|---|---|
| `Tool` | activation, one gesture, one terminal; a `Claim` per press (`None` / `OnPress` / `OnRelease`); no result type | the owner injects the result channel and the redraw; hover arrives on `onMove` with no button |
| `ToolContext` | live facts: camera, scene, pixel extent, presented picture; `picker()` is the one derived, non-virtual query built from them | answered by `SceneView`'s private adapter; no stored copy |
| `Picker` | value; `pick(x, y, layer_mask)` to `RayIntersectionResult`, `pickLine(x, y, tolerance_pixels, layer_mask)` to `LineIntersectionResult`, `pickRegion(rect, layer_mask)` to `std::vector<RegionGeometryResult>` (`RegionTriangleResult` hits with `contained` and per-leaf `fullyContained`) | built per call; the presented snapshot wins when present; line tolerance converts from picture pixels; region rectangle is normalized event pixels and returns geometry facts only |
| `ViewInputRegion` | input-only persistent region: `contains`, press/move/release/cancel, `onHoverLeave` | no context, attachment, navigation or document semantics (`ViewNavigationChrome` adds attachment/command in `graphics-view-cube.md` §4.2) |
| `InputRouter::pushEvent(event, region)` | offers the view's region as the transient candidate of one mouse event | no registration or context; the router stores a region only as hover target or in-flight gesture owner |
| `InputRouter::withdrawRegion` / `isRegionGestureRunning` | forget runtime hover/gesture state naming a withdrawn region; query region gesture state | called by `SceneView` before detach; clears with `Deactivated` |
| `SceneView::setNavigationChrome` / `navigationChrome` / `hasNavigationChrome` | attaches navigation chrome, binds its `ViewNavigation`, offers its region half transiently, withdraws routing state then detaches | chain replacement withdraws the chrome; composer re-attaches after adopting a rebuilt chain |

### 4.2 Existing types this page changes or relies on

The two rows below are the parts of the old route a reader should re-read after this page; the rest arrive through
the types above.

| Interface | Contract | Note |
|---|---|---|
| `InputRouter::pushEvent(event)` | routes one event to the tool or the manipulator when no region candidate is supplied | the view is still the only channel; the overload with a region candidate is the view's path |
| `InputRouter::activateTool(tool, context)` / `SceneView::activateTool(tool)` | `void` activation commands: null tool deactivates; a non-null tool with null context throws `std::invalid_argument` leaving the previous activation live; the already-active pair is a no-op | `SceneView` supplies its live adapter, so the view form has no context parameter; `deactivateTool` / `cancelGesture` are the other two |
| `SceneView::setNavigationChrome` | the view's navigation-chrome attachment door; binds the live `ViewNavigation` | withdraws on `setChain`; a composer re-attaches after adopting a rebuilt chain |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

| # | Constraint |
|---|---|
| C1 | One active tool per view; activating another deactivates the previous one first, after cancelling its gesture. |
| C2 | A press belongs to exactly one handler; a captured gesture gives the tool every move and the release. |
| C3 | Under `Claim::OnRelease`, the gesture becomes navigation's at the first move beyond the slop; the tool is cancelled first. |
| C4 | A gesture has exactly one terminal call; `onCancel` never mutates the document. |
| C5 | Activation and deactivation are reported once per activation; deactivation without a gesture is not a cancel. |
| C6 | `Picker` takes the pixel in the unit the events are stated in - the extent the manipulator is given - and uses the presented snapshot when one is present; a line pick tolerance and a region rectangle are stated in those same picture pixels; the region query adds no DPR conversion and returns geometry facts, not product selections. |
| C7 | The protocol carries no selection, no document and no undo. |
| C8 | A view request has one outstanding answer; cancellation is a value (`nullopt`), never an exception. |
| C9 | The router interprets no modifier; an unconsumed Escape cancels the gesture. |
| C10 | Hover is a move while no pointer button is down: it never mutates and never ends a gesture. |
| C11 | A tool changes only the presentation nodes it owns; a content node's geometry, material and topology are the document's. |
| C12 | A surface that loses focus cancels its running gesture (`FocusLost`); the host states it - a window focus loss and a document view going off screen are both that statement - because the event vocabulary has no focus event. |
| C13 | The view's attached `ViewInputRegion` is offered hover and presses before the active tool only while the pointer is inside its `contains()` area; outside it the route (tool then manipulator) is unchanged. |
| C14 | `SceneView` owns the one navigation-chrome attachment and its `ViewNavigation` binding; `InputRouter` receives only a transient `ViewInputRegion` candidate and holds no registration, context or navigation dependency. Tool and region share one gesture at a time and one terminal rule; withdrawing the region through `withdrawRegion()` cancels its gesture with `Deactivated` and clears hover before detach. |

### 5.2 Requirements (R#)

| # | Requirement |
|---|---|
| R1 | A press the tool declines reaches navigation unchanged. |
| R2 | A press-claiming tool's capture leaves navigation untouched for the whole gesture. |
| R3 | A view with no active tool navigates exactly as it does today. |
| R4 | A tool is not called after its terminal call, and not called during view teardown. |
| R5 | A pick at a pixel hits the element the picture shows at that pixel; a region query at a rectangle reports the triangles the presented picture shows intersecting and contained in it. |
| R6 | A pick's layer mask is the caller's; the framework adds no bits. |
| R7 | A release-claiming tool that commits within the slop does not move the camera. |
| R8 | A cancelled request answers `nullopt` and leaves the command's state unchanged. |
| R9 | Hover reaches the active tool when no gesture is captured. |
| R10 | A tool and a command never write the document concurrently: a commit ends the gesture before its command runs. |
| R11 | Hover and presses inside an attached view input region never reach the active tool; outside the area the active tool and manipulator behave as if no region existed; the router keeps no region reference after its hover/gesture ends. |
| R12 | A region release-claimed press that travels beyond the slop becomes navigation's drag only; attaching/detaching navigation chrome calls `onAttach`/`onDetach` once and the router clears hover/gesture state before detach. |
| R13 | A region query returns deterministic `RegionGeometryResult` facts with per-triangle `contained` and per-leaf `fullyContained`, clips the near plane before perspective division, honors zero-axis rectangles as closed lines, and never marks a triangle behind the camera contained. |

### 5.3 Invariants (N#)

| # | Invariant |
|---|---|
| N1 | A hit's borrowed geometry is valid until the view's content changes; a tool that keeps one across a change must be cancelled first. |
| N2 | The active tool outlives its activation: it is deactivated before it is destroyed. |
| N3 | The fallback manipulator is borrowed and may be null (no navigation). |
| N4 | The picker is a value built per call; there is no stored picker that can disagree with the camera, scene or size. |
| N5 | The tool's result channel and redraw are injected by its owner; the protocol never invents one. |
| N6 | A view request exists only where a surface can answer it; a headless host refuses it the way a non-interactive `UserIO` refuses a prompt. |
| N7 | A `ToolContext&` is live for the whole activation, not a snapshot; the view owns it and outlives the tool's use. |
| N8 | The result channel a tool was given outlives the tool; the owner deactivates before either dies (the callback-lifetime rule). |
| N9 | A view input region is borrowed: its owner withdraws it before the region or view dies, and `InputRouter` stores it only as its current hover target or in-flight gesture owner. Navigation chrome attaches through `SceneView`, which calls `onAttach`/`onDetach` around the attachment. |
| N10 | Hover only exists while no button is down (a press clears the region hover target); with a button held, the region receives `onMove` only if it captured the press. |

## 6. Caveats and Traps

### 6.1 The traps

| # | What it is | How it fails | How to detect or prevent it |
|---|---|---|---|
| P1 | The picker's extent and the event's unit drift apart | A pick lands off the cursor's element wherever a host mixes units - device pixels for one and logical for the other - and the highlight appears beside the pointer | State the unit at the boundary (the extent is the number the manipulator is given) and let the view supply it, so the picker never derives one; test an extent that is not the logical size (`T9`) |
| P2 | A tool mutates on press | Under `Claim::OnRelease` the press can become a navigation drag, so a mutation made on the press happened for a gesture the tool never owned | A press-then-drag test asserts the document is unchanged; a press records an anchor only (`C3`, `T2`) |
| P3 | A terminal call is skipped on teardown or replacement | A preview stays in the scene, or a draft survives into the next tool | Activate B while A is mid-gesture, and destroy the view mid-gesture (`T7`); the owner deactivates before the view dies |
| P4 | A pick aimed with the live camera | At low frame rate the selection is one frame off, and it picks what the previous picture showed | Use the presented snapshot when one is present (`C6`, `T10`) |
| P5 | A release-claiming tool that also wants a drag | The user expects left-drag to orbit and the tool to select; one gesture cannot be both | A release-claiming tool hands the drag to navigation; a tool that needs a real drag claims on the press, and the UI says the claimed button no longer navigates |
| P6 | Selection creep | Convenience verbs (select all, grow, outline) appear on `Tool` or `ToolContext`, and the framework starts owning selection | Review against `graphics-scene.md` §2.6 and `C7` |
| P7 | Two routers | A host constructs its own `InputRouter` beside `SceneView::inputRouter()`, so one event has two routes | The view's router is the view's channel (`appfw-render-view.md` §2.4); a host swaps the manipulator or activates a tool, not the router |
| P8 | A tool registry keyed by name | A name outlives its object, or two registrations shadow each other | Activation takes an object; discovery is a product UI problem, not the protocol's (`D3`) |
| P9 | A handle built at a fixed world size | It is unhittable at distance and huge up close, so the axis can only be grabbed near the object | Pick the arrow tip at 1x and 10x distance (`T12` region); size the handle from the camera distance per frame, or add a picker screen radius when a handle cannot be made thick enough |
| P10 | `SceneBuild` gives a transform preview no writable node per model node | Two facts: a model node referenced twice keeps only its FIRST scene node in `nodes`, and a node whose transform is identity is built as a plain `Group`, not a `MatrixTransform` (`SceneBuild.cpp`). A preview that writes `setMatrix` therefore misses a placement or has nowhere to write | A shared part moves in one place, or an identity part cannot be previewed at all; drag a model with a shared node and one with an identity node (`T14`, `T15`). Give the preview its own wrapper (reparent under a view-owned `MatrixTransform` for the drag, drop it on cancel), or add a placement/transform row to `SceneBuild`; the first transform tool chooses |
| P11 | "Section" and "cut" are different capabilities | A section view is a shading fact (a clip plane, backlog `T88`); a geometric cut is a plane split / boolean (backlog `brep.md`). Building one because the other is blocked produces a picture that cannot be exported | Name which one the command edits; a view-only section must not dirty the document, and a cut must not be mistaken for it |
| P12 | The capture is only as good as the host's pointer grab | A release outside the surface or on a focus change never arrives, so the tool waits forever and the next press starts a second gesture | Drag out of the window and release; Alt-Tab mid-drag (`T16`); the Qt host already holds an implicit grab while a button is down, and a host cancels on focus loss (`FocusLost`) |
| P13 | Navigation chrome left attached after its HUD pass is hidden | The invisible rectangle still takes hover and clicks from the scene, blocking selection or moving the camera from a corner that shows nothing | Hide/disable the pass and drop the view attachment in one sync (`graphics-view-cube.md` N7); assert `hasNavigationChrome()` after hide/release/host takeover |
| P14 | Hover swallowed by a region with no leave event | Moving off the region leaves its highlight painted, or the tool never sees hover again | `ViewInputRegion::onHoverLeave` is called once on leaving the area, on a press, and on withdrawal/cancel; test hover in, out, and re-enter |

## 7. Rejected Options

| # | Option | Why it is not the design | ADR |
|---|---|---|---|
| D1 | Unify `Tool` and `CameraManipulator`, or make navigation a tool | They answer different questions; navigation is a result-less standing behaviour that must stay usable with no tool, and its `Mode` / `DragAction` vocabulary belongs to the viewpoint (`G1`, `G8`) | `../decisions/ADR-2026-12-04-the-view-interaction-is-a-tool-protocol.md` |
| D2 | A mode enum in the router (MeshLab's `TrackMode`) | No per-activation state (anchor, draft), no ownership of the press, no terminal call - the enum only says which branch to run (`G1`, `G4`) | `../decisions/ADR-2026-12-04-the-view-interaction-is-a-tool-protocol.md` |
| D3 | A tool registry keyed by name | A second identity beside the object, with lifetime rules nobody needs; `gui::View3D`'s ability pattern is the repository's counter-example (`G1`, `G4`) | `../decisions/ADR-2026-12-04-the-view-interaction-is-a-tool-protocol.md` |
| D4 | Selection state, highlight or rubber band in `graphics`/`Tool` | The renderer and tool protocol carry only the pick; selection content is product view state and the shared mechanics live in `appfw` (`appfw-selection.md`; `G13`, `graphics-scene.md` §2.6) | `../decisions/ADR-2026-12-04-the-view-interaction-is-a-tool-protocol.md` |
| D5 | Picking through `UserIO` | Wrong dependency direction, thread model and rate; the console backend cannot answer (`G2`, `G4`, `G10`) | `../decisions/ADR-2026-12-04-the-view-interaction-is-a-tool-protocol.md` |
| D6 | A tool stack (nested activations) | No consumer; a tool that must run inside another is the trigger (`G8`) | `../decisions/ADR-2026-12-04-the-view-interaction-is-a-tool-protocol.md` |
| D7 | Pluggable pick providers or a global pick-callback registry | Two answers to "what is under the cursor", plus order and priority; a custom hit test is a different `Picker`, and a custom pickable is a `Geometry` in the scene (`G1`, `G8`) | `../decisions/ADR-2026-12-04-the-view-interaction-is-a-tool-protocol.md` |
| D8 | A keymap or modifier interpretation in the router | A second keymap beside `CommandManager`, and modifier meaning is per tool (`G1`, `G6`) | `../decisions/ADR-2026-12-04-the-view-interaction-is-a-tool-protocol.md` |
| D9 | A distinct hover event kind | A button-less `MouseEvent` already states it; a second type would be a second vocabulary for one fact (`G1`) | `../decisions/ADR-2026-12-04-the-view-interaction-is-a-tool-protocol.md` |
| D10 | A transform gizmo (or a clip plane) inside the framework | No consumer today and no owner: a gizmo is scene content plus a tool, and its drag math is the product's; the framework carries the protocol, not the widget (`G8`, `G12`) | `../decisions/ADR-2026-12-04-the-view-interaction-is-a-tool-protocol.md` |
| D11 | An editor mode above the tool (a viewport HUD that owns several tools) | No consumer; the tool is the unit, and a mode that changes which tools exist states itself when one exists (`G8`) | `../decisions/ADR-2026-12-04-the-view-interaction-is-a-tool-protocol.md` |
| D12 | Make interactive chrome a `Tool`, register a chrome/region persistently on `InputRouter`, or build a general HUD-input layer | A tool grants only one active slot and document semantics; router registration gives the router persistent view composition and navigation context; a general layer has no second consumer. The view offers one `ViewInputRegion` transiently, and drags fall back to navigation (`G1`, `G8`, `G14`) | `../decisions/ADR-2026-12-27-view-cube-is-navigation-chrome.md` |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
|---|---|---|
| T1 | A press-claimed press captures; every move and the release reach the tool and the camera does not move | `InputRouterTest.AClaimedDragNeverReachesNavigation` |
| T2 | A declined press orbits exactly as today | `InputRouterTest.ADeclinedPressOrbits` |
| T3 | A release-claiming tool commits within the slop and the camera does not move | `InputRouterTest.AClickWithinTheSlopCommitsWithoutMoving` |
| T4 | A release-claimed gesture that becomes a drag is cancelled once, and the drag orbits from the press pixel | `InputRouterTest.AClickThatBecomesADragCancelsAndOrbits` |
| T5 | Escape cancels a gesture and the document is unchanged | `InputRouterTest.EscapeCancelsAndChangesNothing` |
| T6 | Activating B mid-gesture gives A `onCancel(Replaced)` then `onDeactivate`, and B `onActivate`; a null context throws without replacing the active tool, and null tool deactivates | `SceneViewToolTest.ReplacingAToolEndsItsGestureFirst`, `InputRouterTest.AContextIsRequiredForAnActivation` |
| T7 | Destroying the view mid-gesture calls no tool method; an owner that deactivates first gets cancel + deactivate | `SceneViewToolTest.TeardownNeverCallsTheTool`, `SceneViewToolTest.DeactivatingBeforeTeardownReportsCancelAndDeactivate` |
| T8 | A pick at a triangle's centre hits it, and the overlay's layer is excluded by the mask | `PickerTest.APickHitsTheTriangleUnderThePixel`, `PickerTest.TheMaskExcludesTheOverlay` |
| T9 | The extent is the events' own unit: the same element is hit when both the extent and the pixel are doubled | `PickerTest.ThePixelExtentIsTheEventsOwnUnit` |
| T10 | A pick with a presented snapshot aims at the presented picture, not the live camera | `PickerTest.APickUsesThePresentedPicture` |
| T11 | A cancelled request answers `nullopt` and leaves the command unchanged | `ViewRequestTest.ACancelledPickLeavesTheCommandUnchanged` (when F5 lands) |
| T12 | An uncaptured move reaches the active tool as hover and the camera does not move | `InputRouterTest.AnUncapturedMoveReachesTheToolAsHover` |
| T13 | A cancelled tool drops its preview and the document is unchanged | `MoveToolTest.ACancelledDragLeavesTheModelUntouched` (when the first transform tool lands) |
| T14 | A shared model node's preview writes every placement | `MoveToolTest.ASharedNodePreviewsEveryPlacement` (when the first transform tool lands) |
| T15 | A node built as a plain `Group` can be previewed without a rebuild and the document stays unchanged | `MoveToolTest.AnIdentityNodePreviewsWithoutARebuild` (when the first transform tool lands) |
| T16 | A surface that loses focus cancels its running gesture | `InputRouterTest.FocusLossCancelsTheGesture` |
| T17 | A held button is never hover, even when no handler owns the press | `InputRouterTest.AButtonDownIsNeverHover` |
| T18 | Switching documents ends the hidden view's gesture (`FocusLost`) and keeps its activation; each document has its own tool | `MeshStudioTest.SwitchingDocumentsCancelsTheGestureTheHiddenViewWasHolding` |
| T19 | A line pick returns the segment ordinal through its own result channel, applies pixel tolerance, supports line strips while ignoring triangle primitives, and preserves the exact contract through conformal, non-uniform and singular placements | `PickerTest.ALinePickReturnsTheSegmentOrdinalWithinPixelTolerance`, `PickerTest.ALinePickSupportsLineStripsAndIgnoresTrianglePrimitives`, `PickerTest.ALinePickHonorsConformalAndNonUniformPlacements` |
| T20 | A view input region owns hover and presses inside its area; outside and right-button routes are unchanged | `InputRouterViewRegionTest.HoverAndPressInsideTheRegionNeverReachTheToolOrNavigation` |
| T21 | A release-claimed region drag becomes navigation's, never the active tool's | `InputRouterViewRegionTest.ADragFromTheRegionBecomesNavigationNotTheTool`, `ViewCubeSceneTest.ClickThroughSceneViewOrientsTheCurrentManipulator` |
| T22 | SceneView owns navigation-chrome attachment (`onAttach`/`onDetach`) and withdraws it on chain replacement; withdrawal clears hover, cancels its region gesture once and drops its release | `InputRouterViewRegionTest.WithdrawingRegionClearsHoverAndCancelsItsGesture`, `ViewNavigationChromeSceneTest.SceneViewOwnsAttachmentAndChainReplacementWithdrawsChrome` |
| T23 | A region query reports intersecting/contained triangle facts in deterministic order, clips the near plane, supports perspective/orthographic pictures, and follows the presented snapshot, event extent, layer mask, visibility and instances | `RegionPickerTest.*` |

## 9. Status and Evolution

### 9.1 Current Status

2026-12-27: the interactive ViewCube added one narrow exception ahead of the active tool - a view-attached
`ViewInputRegion`, offered to the router as a transient event candidate (`pushEvent(event, region)`) and given hover
and presses only inside its own rectangle (`2.11`, F7). The region protocol is input-only; `SceneView` owns the
navigation-chrome attachment (`ViewNavigationChrome` in `graphics-view-cube.md` §2.3) and binds the `ViewNavigation`
that carries the only viewpoint command, `CameraManipulator::orientTo()`. The router unifies tool and region gestures
rather than keeping a second registry; `SceneView::setChain` withdraws the navigation chrome and the composer
re-attaches after a rebuild. No tool protocol or selection semantics changed.

2026-12-31: MeshStudio box selection landed the first press-claiming tool and the screen-region query
(`meshstudio-box-selection.md`). `Picker::pickRegion()` answers geometry-indexed triangle facts from the same four
facts and snapshot/visibility/layer/instance rules as `pick()`, and `MeshPickTool` keeps its one tool slot while
adding a one-shot armed box gesture beside its release-claiming click: unarmed left-drag still orbits, a captured box
claims only the left button for its one gesture, and a navigation drag on another button continues beside it (`2.3`).
No protocol type was added for box selection.

Living, 2026-12-04. P1 is in the tree: `Tool` / `ToolContext` (`Tool.hpp`), `Picker` (`Picker.hpp`), the router's
arbitration state and activation lifecycle (`InputRouter`), the view's tool slot and live adapter (`SceneView`), and
MeshStudio's selection rebuilt as one release-claiming tool (`MeshPickTool`) on the shared `Picker` - its click
behaviour unchanged (a click still selects, Ctrl+click still toggles a triangle, left-drag still orbits). The one
product-side simplification: the part and triangle behaviours are ONE tool that reads the Ctrl chord (`2.8`), not two
objects, because a router holds one active tool and the product has no mode switch. The tool is named for what it
DOES (it reports a pick); "selection" stays the view's word (`selectedNode` / `selectionChanged` / the "selection
tool" of the UI in `meshstudio-editing.md`), because one word with two owners is two concepts.

### 9.2 Known Gaps and Backlog

- P2 (the first `Drag` tool and the navigation statement for its claimed button) is answered by MeshStudio's one-shot
  armed box selection (`meshstudio-box-selection.md` §2.6) and removed from the graphics backlog.
- P3 (the transient request as a view ability, once a command or a shell needs it): `../backlog/graphics.md` `T94`.
- Selection content stays product-owned and domain-agnostic selection mechanics live in `appfw` (`appfw-selection.md`);
  MeshStudio's box selection composes `Picker::pickRegion()` with a product resolver and gesture
  (`meshstudio-box-selection.md`), and a keymap stays absent by `1.3`.
- The first transform tool and the first cut are sized in `9.4`: `../backlog/meshstudio.md` `M15` / `M16`.

### 9.3 Compatibility and Migration

- `ModelPickManipulator` is gone; the product's selection is one release-claiming `MeshPickTool`, and the view
  keeps the selection set, the overlay, the commands and the pick's element mapping.
- A host that installs its own manipulator keeps working: it is the standing fallback. A host that had installed a
  picking manipulator (only MeshStudio did) moves to a tool.
- `InputRouter` gained a tool slot, the arbitration state and `activateTool` / `deactivateTool` / `cancelGesture`, and
  `SceneView` embeds the adapter that answers `ToolContext`: source-compatible for a host that only navigates,
  binary-incompatible for an out-of-tree host, so the graphics release notes must state the rebuild.
- `ToolContext::picker()` is now a NON-VIRTUAL derivation of the four facts (one virtual fewer). A context
  implementation deletes its own `picker()` override; the four facts are the whole contract, and a host that built
  its own context must rebuild (the vtable shrank, so this is binary-incompatible beside the `InputRouter` rebuild).
- Behaviour change: with a press-claiming tool active, its claimed button no longer navigates. With the
  release-claiming tool (today's UX), left-drag still orbits.
- `SurfaceWindow` reports focus loss (`focusOutEvent`) so a gesture whose release will never arrive is cancelled
  (`C12`); the release still ends navigation's own drag.

### 9.4 The first two tools this protocol is sized for

The protocol is not sized for an abstract future: two concrete tools are the test. Both are ordinary users of
it, and neither adds a protocol type.

| Tool | What it takes from this protocol | What it needs outside it | State |
|---|---|---|---|
| Visual move (a transform gizmo) | hover (F6); a press claim (F1); camera + picker (F3); a view-owned preview transform (`2.7`); a commit that STATES the transform | gizmo content in the scene; a screen-constant handle reach (`P9`); every scene placement AND a writable transform per previewed model node (`P10`); the selection it moves and the command / undo (`M5`) | the protocol is ready; the product gaps are named (`P9`, `P10`) |
| Section view (visual cut for inspection) | a `Drag` tool that changes VIEW state; hover | a clip-plane mechanism (backlog `T88`), and a cap if the section must read as solid | blocked on `T88`, not on this protocol |
| Plane cut (geometric split) | the same drag + preview; a synchronous commit that starts an ASYNC command with progress | a plane split or boolean (`../backlog/brep.md`), a contour preview, undo (`M5`) | the protocol is ready; the operation is missing |

What this protocol deliberately does not add for them: no gizmo type, no handle hit-test mode, no clip plane, no
preview scene. Each has an owner outside it, which is what keeps the protocol one screen of vocabulary.

A box selection is a different QUERY, not a different protocol: MeshStudio's box selection is the first
press-claiming product tool (`meshstudio-box-selection.md` §2.6) and its region test is `Picker::pickRegion()`: the
tool claims the left button only for its one-shot gesture, routes the release through the live `ToolContext` picker to
the product resolver and selection owner, and keeps default left-drag orbit while unarmed and other-button navigation
beside the gesture. No protocol type was needed for the region query or the gesture.

The owner also supplies what the protocol deliberately does not name: the tool's settings (snap, constraint) from
the product's UI, the cursor and status prompt, the preview content, the selection it acts on, and the command
its commit runs. Each differs per product, so each stays outside the SDK (`G8`).

## 10. References

### 10.1 Code

- `src/viz/graphics/sdk/vine/graphics/Tool.hpp` - the activation, the per-press claim and the one terminal.
- `src/viz/graphics/sdk/vine/graphics/ViewInputRegion.hpp` - the input-only interactive-region protocol.
- `src/viz/graphics/sdk/vine/graphics/ViewNavigationChrome.hpp` - the view-attached navigation chrome subtype (detailed in `graphics-view-cube.md`).
- `src/viz/graphics/sdk/vine/graphics/ViewCube.hpp` - the shipped navigation chrome and its HUD content.
- `src/viz/graphics/sdk/vine/graphics/Picker.hpp`, `src/viz/graphics/src/Picker.cpp` - the pointer-to-element and
  screen-region value.
- `tests/test_graphics/ViewCubeTest.cpp` - the view-region routing and ViewCube acceptance cases.
- `tests/test_graphics/RegionPickerTest.cpp` - the screen-region query acceptance cases.
- `src/viz/graphics/sdk/vine/graphics/InputRouter.hpp` - the arbitration, the capture and the standing fallback.
- `src/viz/graphics/sdk/vine/graphics/CameraManipulator.hpp` - the standing fallback, `Mode` / `DragAction`,
  `setPresentedCamera`.
- `src/viz/graphics/sdk/vine/graphics/SceneView.hpp` - the view that owns camera, scene, manipulator, the tool slot
  and the live context a tool reads.
- `src/viz/graphics/sdk/vine/graphics/RayIntersection.hpp` - the hit a pick returns.
- `src/viz/graphics/sdk/vine/graphics/MatrixTransform.hpp` - `setMatrix`, the scene-side transform a preview writes.
- `src/viz/graphics/sdk/vine/graphics/SceneBuild.hpp` - `nodes` (first placement) and `leaf_entries`.
- `src/apps/meshstudio/plugins/meshstudio/src/MeshRenderView.hpp` - `MeshPickTool` and `selectAt`, the two
  call sites this design replaced.
- `src/fw/appfw/src/gui/SurfaceWindow.cpp` - the host that states focus loss (`focusOutEvent`).
- `src/base/windowing/sdk/vine/windowing/InputEvent.hpp` - the event vocabulary.
- `src/fw/appfw/sdk/vine/appfw/UserIO.hpp` - the text channel.
- `src/fw/appfw/sdk/vine/appfw/gui/View3D.hpp` - the ability pattern a request would follow.

### 10.2 Documents and ADRs

- `graphics-navigation.md` §2.1 - the manipulator owns the viewpoint.
- `graphics-navigation.md` §2.6 - the pointer is the pixel the event names.
- `graphics-scene.md` §2.6 - picking is a mechanism; selection is not.
- `graphics-scene.md` §3.5 - the two ray producers and the pick result.
- `graphics-threading.md` N17 - a query aims at the presented picture.
- `appfw-render-view.md` §2.4 - the view's input route, updated to the tool slot.
- `appfw-userio.md` §2.3 - one interactive wait, cancellable.
- `meshstudio-editing.md` §2.2 - selection chords and the Linux Alt trap.
- `meshstudio-box-selection.md` - MeshStudio's box gesture, region query use, selection path and HUD overlay.
- `brep-operations.md` - booleans are a later operation; the backend switch is `BOOLEANS`.
- `../backlog/brep.md` - the boolean trigger; `../backlog/graphics.md` `T88` - the clip-plane gap.
- `ADR-2026-12-04-the-view-interaction-is-a-tool-protocol.md` - the decision and its rejected options.
- `ADR-2026-12-27-view-cube-is-navigation-chrome.md` - why interactive chrome is view-attached `ViewNavigationChrome` offered transiently to the router, and why navigation keeps `orientTo`.
- `ADR-2026-12-01-parameter-collection-is-one-modeless-seam.md` - a view pick produces a value, not a kind.

### 10.3 External Sources

- Blender: modal operators (`invoke` / `modal` / `finish` / `cancel`), one active modal handler per window.
- Maya: `MPxContext` tool contexts (`doPress` / `doDrag` / `doRelease`, `completeAction` / `abortAction`).
- VTK: `vtkInteractorStyle` beside an independent picker, with explicit start/end-interaction methods.
- MeshLab: one interaction-mode enum in the widget - the shape this page does not copy.
- Qt: `grabMouse` and accept/ignore, the platform spelling of a capture.
- three.js: `Controls` with `connect` / `disconnect`, and `Raycaster` with an object list.
