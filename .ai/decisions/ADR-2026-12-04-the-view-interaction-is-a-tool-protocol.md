# ADR-2026-12-04: the view's interaction is a tool protocol, and picking is one mechanism

- Status: accepted (2026-12-04; implemented by `../design/graphics-interaction.md` P1 - `Tool`, `Picker`, the
  router's arbitration and the product's selection tool)
- Date: 2026-12-04
- Related: `../design/graphics-interaction.md`, `../design/graphics-navigation.md`, `../design/graphics-scene.md`,
  `../design/appfw-render-view.md`, `../design/appfw-userio.md`, `../design/meshstudio-editing.md`,
  `ADR-2026-12-03-the-view-ability-answers-the-picture-request.md`,
  `ADR-2026-12-01-parameter-collection-is-one-modeless-seam.md`

## Background

The view routes window events to one `CameraManipulator` (`InputRouter.hpp`), and a host that wants interaction
replaces the manipulator. That was enough for navigation and for the first click behaviour: MeshStudio's
`ModelPickManipulator` forwards every event to an inner orbit manipulator, measures the press/release distance
itself, normalizes the pixel against a viewport it learned in `onResize`, and calls back into business code.
`InputRouter`'s own note says the missing half out loud - tool selection "is the next thing a router grows - at
that point it is a rule table here, not a new branch in the view".

Four defects follow from the absence of a tool concept:

1. A second tool either adds a branch to `ModelPickManipulator` or copies its forwarding and slop logic.
2. There is no owner of a press. Navigation starts a drag on it, selection becomes a candidate on it, and the
   split happens afterwards inside business code - so a tool with a real drag gesture cannot be expressed.
3. There is no terminal. A view destroyed mid-drag, content replaced mid-drag, or one tool replacing another has
   no defined end, so a preview or draft can outlive its gesture.
4. Picking is written at the call site (`selectAt`: ray, `intersectScene`, overlay mask), and the second tool
   copies it - including the subtle half, aiming with the picture the user saw rather than the live camera.

At the same time `appfw::UserIO` is sometimes read as "the user interaction framework". It is a text channel:
one prompt, one answer, callable from any thread. It is not a pointer channel.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A - keep "replace the whole manipulator" | No new type; today's hosts unchanged | The second tool copies or branches; no press ownership, no terminal; picking stays at the call site |
| B - a `Tool` protocol, router arbitration and one `Picker` | One press owner, one slop, one picker; cancellation becomes expressible; a new tool is a new object | One more type; the router grows state; the product's picking manipulator is replaced; `InputRouter` / `SceneView` layouts change |
| C - a mode enum in the router (MeshLab's `TrackMode`) | Smallest change; one switch decides | No per-activation state (anchor, draft), no ownership of the press, no terminal call |
| D - put picking (and the tool) on `UserIO` | One "user" channel to learn | Wrong dependency direction, thread model and rate; the console backend cannot answer a pick; appfw's text I/O would depend on graphics |

## Decision

Adopt B, with the boundary stated in `../design/graphics-interaction.md`:

- The framework owns the **protocol**: `Tool` (activation, one gesture, exactly one commit or cancel, a `Claim`
  per press - `None` / `OnPress` / `OnRelease`), `ToolContext` (live camera, scene, device-pixel pixel extent,
  picker), `InputRouter` (the active tool and its lifecycle, press arbitration, capture until release, the
  standing manipulator as fallback), and `Picker` (device pixels to `RayIntersectionResult`, presented camera
  preferred, caller's layer mask).
- Pointer feedback is the same `MouseEvent` with no button: an uncaptured move is hover, offered to the tool and
  then to the manipulator. No second event type and no hover state.
- One activation path: the router holds the slot and calls `onActivate` / `onCancel` / `onDeactivate`; the view
  answers the live `ToolContext` and forwards. The router already owns the gesture, so it owns the slot too.
- Navigation stays a `CameraManipulator`; it is not a tool and is always available.
- The business view owns the **state**: the selection set, the highlight, the preview, the result channel and the
  undo entry. A tool may change view-owned presentation while it runs; it reports a result and a commit runs the
  command that already exists (which may be asynchronous).
- `UserIO` is unchanged and remains the text channel. A view pick is a separate request with the same shape
  (one outstanding, explicit cancel, `nullopt`), not a `UserIO` method and not a new command-parameter kind.

## Consequences

- Good: a press has one owner; one slop implementation; one pick implementation aimed at the presented picture;
  cancellation has a stated reason; a second tool touches no existing tool; a tool answers WHETHER and WHEN it
  claims per press, so a select-and-drag tool needs no second protocol shape.
- Bad / cost: `ModelPickManipulator` is replaced (a product refactor, backlog `M14`); `InputRouter` gains state
  and `SceneView` embeds it, so the graphics binary interface changes and an out-of-tree host must rebuild;
  a release-claiming tool cannot also own a drag, so a tool with a drag gesture changes which button navigates.
- Scope: an activation belongs to ONE view. A host with several 3D panes binds a tool to the focused pane; a tool
  that must span panes is the trigger to revisit that. A surface that loses focus cancels its gesture, because the
  capture is only as good as the host's pointer grab.
- Trigger to reopen: a tool that must run *inside* another (a stack), a pickable object that cannot be a
  `Geometry` (a pluggable pick provider), or a second product / a shell command that needs the transient
  request promoted from a view ability to `appfw` (backlog `T93` / `T94`). A **transform tool** (backlog `M15`)
  and a **plane cut** (backlog `M16`) do not reopen it: they use the protocol as it is, and their own gaps are
  the placement map of a shared model node, a screen-constant handle reach, a clip plane (`T88`) and a boolean /
  plane-split operation (`../backlog/brep.md`).

## Evidence

- `src/viz/graphics/sdk/vine/graphics/InputRouter.hpp` - the routing half, and its note that tool selection is
  the next rule to add there.
- `src/apps/meshstudio/plugins/meshstudio/src/ModelRenderView.hpp` - `ModelPickManipulator` (forwarding, slop,
  normalization, callback) and `selectAt` (ray, `intersectScene`, overlay layer mask).
- `src/viz/graphics/src/OrbitCameraManipulator.cpp` - `onMouseMove` reads absolute positions
  (`event.x - last_x_`) and does nothing with no drag action, which is why a replayed press reproduces the drag
  exactly and why a hover move forwarded after the tool is harmless.
- `src/viz/graphics/sdk/vine/graphics/SceneBuild.hpp` / `src/viz/graphics/src/SceneBuild.cpp` - `nodes` keeps the
  FIRST scene node of a model node referenced twice, and an identity transform builds a plain `Group` rather than
  a `MatrixTransform` (the two facts a transform preview must close).
- `src/viz/graphics/sdk/vine/graphics/MatrixTransform.hpp` - `setMatrix`, the scene-side write a preview uses
  without touching the document.
- `../backlog/brep.md` (booleans) and `../backlog/graphics.md` `T88` (a clip plane) - the two capabilities a
  section view / a plane cut need outside this protocol.
- `../design/graphics-scene.md` §2.6 / §3.5 and D2 - picking is a mechanism; selection is business; the
  presented snapshot is the second ray producer.
- `../design/appfw-render-view.md` §2.4 - the single input channel today.
- `../design/appfw-userio.md` §2.3 - one interactive wait, cancellable, callable from any thread (the shape
  the view request copies, and the reason it is a different channel).
- Industry: Blender's modal operator, Maya's `MPxContext`, VTK's interactor style plus a separate picker,
  MeshLab's single mode enum (the rejected shape), Qt's mouse grab, three.js `Controls` + `Raycaster`.
