# graphics navigation: the viewpoint, the picture, and the pointer

> **Status**: current (the navigation redesign; the explicit orientation command and the interactive ViewCube consumer are
> current as of 2026-12-27; the pointed zoom and the view-scaled perspective clip range as of 2026-12-29)
> **Last verified**: 2026-12-31
> **Scope**: the camera manipulator's state model, what each projection calls "scale", the gestures (turntable, trackball, pan, zoom,
> look, travel), the explicit orientation command, the pointer-to-world route and the world conventions a host reads.
> **Sources**: `src/viz/graphics/sdk/vine/graphics/{CameraManipulator,OrbitCameraManipulator,Camera,ViewOrientation}.hpp`,
> `src/viz/graphics/src/OrbitCameraManipulator.cpp`, `tests/test_graphics/GraphicsTest.cpp` (`CameraManipulatorTest`), `tests/test_graphics/ViewCubeTest.cpp`;
> picking is `graphics-scene.md` §3.5 and the input route is `appfw-render-view.md` §2.4.
> **Backlog**: `../backlog/graphics.md`

## 1. Overview

### 1.1 Problem and background

Navigation had no owner: no design page stated what a gesture means, and the code said several things at once. The
orthographic window was derived from `distance * tan(fieldOfView / 2)` although `fieldOfView` is documented "perspective
only", so the eye's distance was also the parallel picture's scale; `apply()` rewrote the window on every gesture, wiping
an authored off-centre one; `pan` divided by a field of view an orthographic camera does not have; the wheel and
`dolly()` were two different models of "zoom", one of which read the `dollyToCursor` switch the other ignored; and a
first-person drag called `orbit()`, carrying the eye around an arc of the orbit radius while the user "looked".

The conceptual error was one fact without an owner. "How big the picture is" belongs to the camera's projection; "where
the viewpoint is" belongs to the manipulator. With both written into `distance`, every fix was a formula that could
disagree with another formula.

### 1.2 Goals

- One owner per fact: the manipulator owns the viewpoint and writes only the camera's view; the camera owns the picture.
- One zoom operation, of which the wheel is one caller, so the switch, the step and the anchor policy exist once.
- Each projection's scale named once and readable (`Camera::orthographicWindow()->height()` for the parallel picture).
- A vocabulary that cannot lie: a `Mode` states a metaphor, a `DragAction` states a gesture.
- A rotate drag pivots about the pointer anchor (the picked point under the cursor), so the grabbed point stays pinned
  while the model turns around it.
- The conventions a host must know (handedness, up axis, world unit) stated where a host reads them.

### 1.3 Non-goals

- The three metaphors in §2.5 are the whole vocabulary: no inertia, no animation, no snapping, no touch gestures.
- No up-axis generalisation of the spherical model, and no import-time axis conversion (see §9.2 for the trigger).
- No change to the projection maths, the picking maths or the input route.

### 1.4 One-paragraph conclusion

> The manipulator owns the viewpoint - orbit centre, eye-to-centre distance and three angles - and `apply()` writes
> `lookAt` and nothing else. The camera owns the picture, so an orthographic window's height is the parallel picture's
> scale and it survives every gesture. The wheel, `dolly()` and an orthographic window's zoom are one operation with one
> anchor policy; travel is a separate verb; and every pointer-driven target comes from the pixel the event names.

## 2. Design Points

2.1 **Two owners: the viewpoint and the picture** (`G1` `G4` `G12`). The manipulator keeps `center`, `distance`, `yaw`,
`pitch`, `roll` and writes the camera's view; the camera keeps the projection, including the field of view, the picture's
shape and all four orthographic bounds. The two meet in `apply()`, which writes `lookAt` and - for a perspective
camera - the CLIP RANGE that goes with the view scale (`2.3`): the near plane is 1% of the orbit distance and the far
plane at least 100× it; the field of view, the aspect and the orthographic window are never written there. Why: while
both could write the picture, "what a gesture does" had to be argued per formula, and every new gesture risked a third
opinion. Boundary: a host may write either (its own camera, its own manipulator); the engine only guarantees that the
manipulator does not overwrite the projection's SCALE nobody asked it to change - the perspective clip range is part of
the view's scale, the orthographic window is the picture.

2.2 **A parallel picture's scale is its window** (`G1` `G6`). In an orthographic camera the picture's extent is the
window; the eye's position along the view axis changes nothing but clipping, so it may not be the scale. The manipulator
zooms by scaling all four bounds about the camera's own axis, which preserves the window's shape and an authored
off-centre offset. Why: the old derivation made a zoom-in impossible wherever the eye had to stay outside the content
(`clampEyeOutsideBounds` raised the distance, the window grew, the picture zoomed out), and it erased authored windows.
Boundary: reshaping stays with the fit and the resize (§2.4, F8), never with a pan or an orbit. The window also
carries the parallel picture's SHAPE: `Camera::pictureAspect()` answers the shape the live projection produces - the
stated aspect for a perspective camera, the ratio of the orthographic window's extent magnitudes for an orthographic
one (a mirrored window flips an axis without changing the shape) - and that one number is what the engine measures a
pass' rectangle against.

2.3 **One zoom operation, and the wheel is a factor of it** (`G1` `G5` `G7`). `dolly(factor)` is the only zoom. For a
perspective picture with a picked point (`dollyToCursor` on), the zoom is about that POINT: its pixel stays and its depth
is multiplied by the factor - so one notch magnifies what the cursor names by the same factor at every depth, single
model or assembly - the eye scales about the point, and the orbit centre keeps the depth gap it has behind the point's
plane (room for the eye to fly THROUGH the point). A zoom-in step that would carry the picked point into the near plane
drops the pin and runs as a plain dolly: the eye crosses the surface, the next event picks what is in front again, and
the minimum orbit distance is the only zoom-in floor. When the picked point lies beyond the orbit centre, the centre
scales with the eye about the point, so the rig converges on it and the zoom reaches it. Without a picked anchor the
factor multiplies the eye-to-centre distance about the orbit centre; a parallel picture scales its window. The
perspective clip range follows the orbit distance (near 1% of it, far at least 100× it), so what the zoom approaches
stays in front of the near plane at every depth. `onScroll` resolves the anchor from the event and calls `dolly` with
one factor per notch. Why: the old rule tied the picked point's depth change to the ORBIT distance (its magnification
depended on where the centre happened to be) and refused the step when the anchor reached the near plane, so the wheel
dead-ended on any model the cursor rested on. Boundary: the factor's default lives in one member (`wheel_factor_`); a
host that wants another rate changes `dolly`, not the wheel.

2.4 **A pan reads the picture's own extent** (`G1` `G4`). A parallel picture moves one window-height per picture-height of
drag; a perspective picture moves `2 * depth * tan(fov / 2)` per picture-height at the anchor's depth. Why: the old
orthographic branch read `fieldOfView`, a parameter the camera documents as perspective-only, and `distance`, which is not
the picture's scale, so a pan on an off-centre window moved at twice the grabbed point's speed. Boundary: the depth used
is the anchor's when the press hit something and the orbit distance otherwise.

2.5 **The mode names the metaphor; the button names the gesture** (`G1` `G6`). `Mode` has three entries - `Orbit`
(turntable) turns the rig in the world's frame with the horizon level, `Trackball` tumbles it in the picture's own
frame, and `FirstPerson` looks about the eye and travels with the keyboard - and `DragAction` says which button a drag
uses. Both rotate drags pivot about the press anchor; `orbit()` and `tumble()` are the same verbs about the orbit
centre. A `Pan` or `Zoom` mode is not a feature: every drag pans on one button and orbits on another, and a
mode that says otherwise describes nothing. Boundary: a host that wants a different mapping writes its own manipulator;
the base class' `Mode` is a statement about the viewpoint, not a router.

2.6 **The pointer is the pixel the event names** (`G4`). A press, a move and a wheel all carry the position they happened
at, and the position is a pixel index whose sample is its centre (`index + 0.5`). The manipulator resolves every anchor
from the event it is handling. Why: the wheel used the last pointer event or the picture centre, so a host that forwarded
a wheel without a move zoomed at the wrong point, and the two answers could be seconds apart. Boundary: what a ray does
with the pixel is `graphics-scene.md` §3.5; this page only fixes where the pixel comes from.

2.7 **Travel is a verb of its own** (`G1` `G3`). `moveForward`, `moveRight`, `moveUp` (and WASD in `FirstPerson`) move
the rig without changing the picture's scale: a step in world units, not a factor. The wheel zooms toward the picked
point (`2.3`) and, a zoom-in reaching the surface, dollies through it into the model; that is still the zoom - the point
and the orbit centre leading the eye - not a travel move. Why: one gesture cannot be both "zoom" and "travel", and an
early fly-through made the orbit centre a point `distance` ahead of the eye rather than a place in the world, so a
rotate after a wheel orbited something the user never chose. Boundary: travel is driven by keys and `FirstPerson`; the
wheel never adopts travel's step.

2.8 **The eye is kept outside the content, and that is a clipping rule** (`G10`). For a parallel picture the eye still
has to stand outside the content, because geometry between the eye and the near plane is cut; the clamp may move the eye
freely and may not touch the window. Why: the clamp and the zoom wrote the same number, so each undid the other.
Boundary: the rule is orthographic-only - a perspective eye may enter the model (a zoom through a picked surface does,
`2.3`), and nothing clamps it outside.

2.9 **The world conventions are the SDK's, stated once** (`G1` `G12`). The world is right-handed, Z-up (robotics: X
forward, Z up), and the world unit is the content's - no unit is imposed. The manipulator's horizon is that up axis, the
default directional light shines down it and the default billboard axis is it. Why: five defaults and one private
constant already said Z-up while no page, header or guide did, so a Y-up host met a horizon it could not name.
Boundary: the engine CONVERTS NOTHING and takes no up-axis parameter - neither a conversion at the import boundary nor a
`setWorldUp` on the manipulator (§7 `D5` `D6`). A source that states another up axis (glTF states +Y) is brought into
the world by the HOST, as one placed transform: a `MatrixTransform` over the imported subtree that turns +Y onto +Z
(+90 deg about X, `y -> z`), so the fact stays visible in the tree, picking and bounds answer in world coordinates, and
no number the host wrote ends up silently in a second frame (`G13`).

2.10 **A look is one verb, and a device only converts itself into it** (`G1` `G4` `G6` `G12`). `look(deltaYaw,
deltaPitch)` turns the view about the EYE - yaw about the world up through the eye, then pitch about the resulting
picture-right axis - and the eye does not move; the target follows at the same eye distance so the orbit state stays
meaningful (`C2`). Two devices ask for it and neither implements it: the left-drag converts pixels with
`drag_sensitivity_`, an arrow key converts one key step (`rotate_step_`). The angles are the rotation applied to the
VIEW, so a positive yaw turns left (counter-clockwise seen from the world up) and a positive pitch looks up - a device
states the direction it means and nothing else. Why: the arrows called `orbit()`, the TURNTABLE's verb, so the keyboard
carried the eye round an arc of the orbit radius while the mouse in the same mode turned about it, and `F5` said a
third thing (review 19 `Z8` / `Z10`). Travel already had its own verbs (`moveForward` / `moveRight` / `moveUp`) while
the gaze had none, so the nearest verb was borrowed from the other metaphor. Boundary: `orbit()` still turns the rig
about the centre and remains the programmatic turntable verb; `look()` writes the camera's view only and never the orbit
centre or the distance; the MODE decides which verb a drag means (`onMouseMove`), never what a verb does.

2.11 **The orbit drag is a level turntable about the pointer anchor** (`G1` `G4` `G12`). A left-drag turns the whole
camera rig (eye, target, forward and up) rigidly about the press anchor - the picked point under the cursor, or the
scene centre / world origin on a miss - so the grabbed point stays pinned under the cursor. Yaw is about the world up
through the anchor, pitch about the picture's right through the anchor, and the elevation is clamped to +/-90 deg. Why:
a user grabs a point on the model and expects that point to stay under the cursor while the model turns around it; a
turntable about the orbit centre moves the grabbed point away and reads as the model sliding under the mouse. The clamp
keeps the horizontal response `cos(pitch)` non-negative, so a horizontal drag never reverses; the horizon stays level
and the view never rolls. A rolled camera (for example after `Trackball`) is first levelled by rotating the rig about
the view axis through the anchor, which keeps the anchor pinned while restoring the level horizon. At the pole a
horizontal drag spins the picture around the anchor, and `syncFromCamera()` reads the azimuth from the picture's up so
a top view keeps its orientation. `orbit()` is the same turntable about the orbit centre; `orbitAbout(pivot, ...)` is
the general verb. Boundary: the anchor is resolved on press and never applied on press (no jump); pan and zoom keep
using it as the depth reference; `look()` keeps its world-up yaw about the eye (§2.10).

2.12 **The trackball is the same pivot rotation in the picture's own frame** (`G1` `G4` `G6`). A `Trackball` left-drag
turns the whole rig rigidly about the press anchor about the PICTURE's up and right axes instead of the world up: the
anchor stays pinned under the cursor, the up is carried with the rotation, so the picture may roll and repeated steps
may cross the pole. The yaw axis follows the picture, so a horizontal drag stays screen-consistent after a roll - a
world-up yaw would reverse once the picture is upside down. Why: this is the other default the industry offers beside
the turntable (Blender's Trackball orbit style, Maya's Tumble, MeshLab): both keep the grabbed point pinned and the
eye-to-target distance, and they differ only in the axes the rig turns about. Making it a `Mode` rather than a second
switch on the turntable keeps one statement of "what a drag means" (`§2.5`, `N3`): a mode is a voyage of the viewpoint,
and `FirstPerson` is a third one, so a style axis beside `Mode` would split the same question over two fields.
Boundary: `tumbleAbout()` and `orbitAbout()` share the same two positive directions (the eye moves towards the picture's
left / up, so the picture follows a right / downward drag); they differ only in which axes those directions are measured
about. `tumble()` is `tumbleAbout(orbitCenter(), ...)`; neither is a "look", which turns the gaze with the eye fixed.

2.13 **The metaphor is an APPLICATION PREFERENCE, not one picture's state** (`G1` `G14`). `Mode` states what a gesture
means; WHICH metaphor the user wants is a habit that outlives a document, so `CameraManipulator` holds it once per
process: `preferredMode()` is the value, `setPreferredMode()` states it, and every manipulator STARTS in it and
FOLLOWS `preferredModeChanged()` while it lives. Why: the industry puts this choice in preferences for the same reason
(Blender: Preferences -> Navigation -> Orbit Method; Fusion 360: Preferences -> Navigation) - a user who navigates by
trackball navigates that way in every picture, and a per-view or per-document copy answers one question twice
(`G1`). `G14` decides the home on the other axis too: the value describes a HABIT, not a document and not a frame, so
it lives where the habit lives and costs nothing per frame. Boundary: the SDK holds the LIVE value and nothing else;
PERSISTENCE is the application's (`app_shell` stores it as the `general.behavior.navigation_mode` configuration item
and keeps the two in step through an owning link object). A picture that wants a different metaphor for its own
lifetime calls `setMode()` on that manipulator - an explicit act, not a second stored preference - and the next
preference change still reaches it, because the preference is the owner. The value is atomic (a loader may build a
view while the window's thread picks a mode); the signal and the reaction to it stay on the main thread.
WHERE IT IS STATED: the configuration window (`General / Behavior`), not the ribbon - a picker control was built and
removed again because a preference is not a ribbon state and the shell's render page keeps only commands (D8).

2.14 **An exact orientation change is an explicit view command, not a drag** (`G1` `G4` `G14`). `ViewOrientation` is a
navigation value: a unit eye direction from the target plus a unit perpendicular up, built through `from()` (which
normalises and refuses zero, non-finite or parallel inputs). `CameraManipulator::orientTo(ViewOrientation)` is the
command; `OrbitCameraManipulator` implements it by deriving yaw/pitch/roll, preserving the orbit centre, distance,
projection and orthographic window, reading the pole azimuth from the target up, and writing only the camera view via
`apply()`. A mode is a statement about a drag, not about an explicit command, so `orientTo()` is mode-independent like
`fitToScreen()` (a turntable result around the orbit centre, including in `FirstPerson`); the base implementation refuses.
Why: the ViewCube's click needs an exact world-aligned orientation, while accumulating `orbit()` deltas drifts and cannot
resolve the pole; a second writer of the camera would break the single viewpoint owner. Boundary: no animation or
transition state lives here; the command applies immediately. Invalid input changes nothing. The ViewCube page
(`graphics-view-cube.md` §2.6) owns the cube-to-orientation mapping.

## 3. Features

### 3.1 Gestures

| # | Feature | Notes |
|---|---|---|
| F1 | Orbit drag | Left button: the whole rig turns rigidly about the press anchor - yaw about the world up through the anchor, pitch about the picture's right through the anchor, elevation clamped to +/-90 deg - so the grabbed point stays pinned, the horizon stays level, the view never rolls, and the horizontal direction never reverses (`C1`, `R1`, `T1`, `T13`). |
| F2 | First-person look | Left button in `FirstPerson`, or an arrow key: yaw about the world up through the eye, then pitch about the picture's right axis; the eye does not move (`C2`, `R5`, `T2`, `T11`). |
| F3 | Pan | Middle/right button: scaled by the picture's own extent at the grabbed point (`C3`, `R2`, `T3`). |
| F4 | Wheel zoom | One notch = one factor through `dolly`; a positive `deltaY` zooms in; the anchor is the pixel the event names, pinned at its pixel with its depth scaled by the factor, and passed through when the zoom reaches the surface (`C4`, `R3`, `T4`, `T21`). |
| F5 | Travel | `moveForward` / `moveRight` / `moveUp`; in `FirstPerson` WASD travels horizontally and Q/E vertically, and it never rescales the picture (`N1`, `T5`). |

### 3.2 The picture

| # | Feature | Notes |
|---|---|---|
| F6 | Parallel scale | `Camera::orthographicWindow()->height()` is the scale; a zoom scales all four bounds, a resize reshapes only the width (`C5`, `T6`). |
| F7 | Zoom to the anchor | With `dollyToCursor` on, the picked point keeps its picture position and scales its depth by the wheel factor (the eye scales about it; the orbit centre follows); the window slides for a parallel one (`C6`, `T7`, `T21`). |
| F8 | Framing | `fitToBox` centres the orbit and sizes the picture for one explicit world box; `fitToScreen` is the same call with the scene's visible box, so a host that frames a part (a selected node) and a host that frames everything cannot drift apart. Both scale the clip planes with the content (`N2`, `T8`, `T14`) and leave the camera's direction and up untouched. |

### 3.3 Vocabulary

| # | Feature | Notes |
|---|---|---|
| F9 | Mode | `Orbit` (turntable) / `Trackball` / `FirstPerson`; a mode states the metaphor, a `DragAction` states the gesture (`N3`, `T9`). |
| F10 | Anchor | A press or a wheel resolves the anchor by picking at its own pixel; a miss falls back to the scene centre, then the origin. The press anchor is the rotate pivot and the pan/zoom depth reference (`N4`, `T10`). |
| F11 | Trackball drag | Left button in `Trackball`: the rig turns rigidly about the press anchor about the picture's own up and right, carrying the camera up - the grabbed point stays pinned, the picture may roll and cross the pole (`C8`, `R6`, `T15`, `T16`, `P8`). |
| F12 | Navigation preference | `preferredMode()` / `setPreferredMode()` / `preferredModeChanged()`: one value per process; a manipulator starts in it and follows it (`R7`, `N5`, `T18`). |
| F13 | Exact orientation command | `ViewOrientation` + `orientTo()`: preserves centre/distance/projection/orthographic window, canonical pole up, invalid refused (`C9`, `R9`, `N6`, `T19`, `T20`). |

## 4. Public Interface

| Interface | Purpose |
|---|---|
| `CameraManipulator::Mode` | `Orbit` (turntable) / `Trackball` / `FirstPerson`: the navigation metaphor. |
| `setMode` / `mode` | State and read the metaphor of ONE manipulator; a mode set here is replaced by the next change of the preference. |
| `preferredMode` / `setPreferredMode` / `preferredModeChanged` | The application's navigation preference: the mode every manipulator starts in and follows. Writing the value the process already has raises nothing. |
| `orbit` | Turn the rig about the orbit centre by angle deltas in the world frame - the turntable's verb; the eye travels, the horizon stays level. |
| `orbitAbout` | Turn the rig rigidly about an explicit pivot by angle deltas in the world frame - the general turntable verb; the pivot stays pinned, the horizon stays level. |
| `tumble` | Turn the rig about the orbit centre by angle deltas in the picture's frame - the trackball's verb; the eye travels, the up is carried. |
| `tumbleAbout` | Turn the rig rigidly about an explicit pivot by angle deltas in the picture's frame - the general trackball verb; the pivot stays pinned, the up is carried. |
| `look` | Turn the view about the eye by angle deltas - the gaze's one verb; the eye does not move. |
| `pan` | Move the picture by screen deltas, at the picture's own scale. |
| `dolly` | The one zoom: a multiplicative factor, `<1` in, `>1` out. |
| `setDollyToCursor` / `dollyToCursor` | Whether a zoom holds the picked point where it was. |
| `onScroll` | The wheel: resolve the anchor from the event, one factor, then `dolly`. |
| `onMousePress` / `onMouseMove` / `onMouseRelease` | The drag route; the anchor is resolved on press, never applied, and is the rotate pivot plus the pan/zoom depth reference. |
| `ViewOrientation::from` / `isValid` | Build/validate a canonical eye-direction + up pair; invalid pairs are refused. |
| `CameraManipulator::orientTo` | Explicit view-orientation command; base refuses, the orbit manipulator preserves centre/distance/projection and writes only the view. |
| `moveForward` / `moveRight` / `moveUp` | Travel the eye without rescaling. |
| `orbitCenter` / `setOrbitCenter` | The world point the camera aims at. |
| `orbitDistance` / `setOrbitDistance` | Eye-to-centre: the perspective scale and the orbit radius (a clipping placement for a parallel picture). |
| `setMinOrbitDistance` | The nearest a perspective zoom may come to the centre. |
| `CameraManipulator::setScene(scene)` / `OrbitCameraManipulator::scene()` | The view binds the current content scene to every manipulator (the base hook is a default no-op; an orbit manipulator overrides it for picking, anchoring and fitting). |
| `fitToBox` | Frame one world box: centre, distance and clip planes as `fitToScreen` does for the scene. |
| `fitToScreen` / `home` | Fit the content; restore the construction view. |
| `pickAt` / `setCenterFromScreen` | The pointer-to-world route as a public query and a command. |
| `orthographicWindow` / `setOrthographic` | The camera side: the parallel picture's extent is one value a host reads (`Camera::OrthographicWindow`) and states. |
| `aspect` / `setAspect` / `pictureAspect` | The camera side of the picture's shape: the aspect a perspective camera is projected with, and `pictureAspect()` - the shape the live projection produces (`aspect()` for a perspective camera; the orthographic window's extent ratio for an orthographic one, mirrored windows included). |
| `onResize` | Keeps the parallel picture's height and gives it the camera's shape. |

## 5. Constraints, Requirements and Invariants

| # | Statement |
|---|---|
| C1 | An orbit drag turns the rig rigidly about the press anchor, keeps the anchor pinned on screen and the eye-to-target distance, keeps the horizon level, and clamps the elevation to +/-90 deg so the view never crosses the pole; a press itself changes nothing, and a step whose eye sits on the pivot is refused whole. |
| C2 | A first-person look leaves the eye where it is and keeps the target at the same eye distance, so the orbit state stays meaningful. |
| C3 | A pan is scaled by the picture's own extent and never changes the picture's scale. |
| C4 | A wheel notch changes the picture's scale by one factor: a picked point keeps its pixel and its depth scales by the factor (a plain dolly or a parallel window scales by it directly). A perspective zoom is never refused for its anchor - while the picked point stays in front of the near plane it is pinned, a zoom-in step that would carry it into the near plane is a dolly through the surface, and the minimum orbit distance is the only zoom-in floor. The perspective clip range follows the orbit distance. |
| C5 | A parallel picture's window is written only by a zoom, a resize's reshape and `fitToScreen`, each of which preserves the other three bounds' meaning. |
| C6 | The anchor's picture offset (lateral over depth for perspective, window offset for parallel) is unchanged by a pinned zoom; a pinned perspective step scales the picked depth by the wheel factor, so its local magnification is the factor's inverse at every depth. |
| C7 | **A projection's parameters are its DOMAIN, and a state outside it is refused, not stored** (`G4`): `Camera::setAspect` requires a finite positive width / height (zero divides the horizontal scale, a negative shape flips the picture, infinity collapses it); `Camera::setPerspective` requires a field of view strictly inside (0, 180) degrees and `0 < zNear < zFar`, all finite; `Camera::setOrthographic` requires a window with width and height and a depth range whose planes differ (a MIRRORED window and a zero near plane stay legal - a parallel picture has no eye); `Camera::lookAt` requires finite vectors, an eye that differs from its target, and an up with a length. Each test is the EXACT boundary of the operation that fails - `1 / tan(fovy / 2)` at 0 or 180 degrees, `(a - b)` over a zero difference, `normalize()` of a zero vector - and NEVER a magnitude threshold, because a direction is scale-invariant (a host that states `(0, 1e-12, 0)` states `(0, 1, 0)`). A refused call throws `std::invalid_argument` (the `Texture` rule) and changes NOTHING, so a host correcting one field keeps the camera it had. A PARALLEL up is not a mistake: the view basis picks the axis least parallel to the direction, and the maths is handed the NORMALISED up so that test is the angle between the two rather than the vector's scale (with the raw vector a short up was misread as parallel and the picture came out rolled). |
| C8 | A trackball drag turns the rig rigidly about the press anchor, keeps the anchor pinned on screen and the eye-to-target distance, carries the camera up with the rotation, and never clamps the elevation: the picture may roll and cross the pole. A step whose eye sits on the anchor is refused whole. |
| C9 | An orientation command accepts only a `ViewOrientation` whose eye direction and up are finite unit perpendicular vectors; it preserves orbit centre, distance, projection and orthographic window, derives the pole azimuth from the target up, and is refused whole when invalid. |
| R1 | `apply()` writes the camera's view and never its projection. |
| R2 | The viewport used by the interaction is the pixel extent a resize stated; the picture's shape is the camera's. |
| R3 | One zoom implementation: the wheel calls `dolly`, and `dollyToCursor` is read there and nowhere else. |
| R4 | The manipulator never invents a scale: pseudocode such as `distance * tan(fov / 2)` has no place in this module. |
| R5 | One look implementation: `look()` is it, and the drag and the keyboard both call it; a device converts its own units (pixels, one key step) and nothing else. |
| R6 | One trackball implementation: `tumbleAbout()` is it, `tumble()` is `tumbleAbout(orbitCenter(), ...)`, and the `Trackball` drag only converts pixels into its angles and passes the press anchor. `orbitAbout()` and `tumbleAbout()` differ in their axes, not in their state: both keep the pivot pinned and the eye-to-target distance. |
| R7 | One navigation preference per process, held by `CameraManipulator`: a manipulator reads it at construction and follows it while it lives, so no view, document or window keeps a second copy. |
| R8 | One turntable implementation: `orbitAbout()` is it, `orbit()` is `orbitAbout(orbitCenter(), ...)`, and the `Orbit` drag only converts pixels into its angles and passes the press anchor. |
| R9 | One orientation mapping: `ViewCube` targets use `ViewOrientation::from()` and `orientTo()`; no consumer accumulates `orbit()` deltas to reach a named view. |
| N1 | Travel is not undoable by a wheel notch; a host that offers "fly through" offers `moveForward`, not a factor. |
| N2 | `fitToScreen` preserves the camera's orientation (direction and up, including a trackball's roll) and scales the clip planes with the fitted distance. It is MODE-BLIND: the metaphor states what a drag does (`P8`), never what a fit does. |
| N3 | `Mode` is a statement about the viewpoint and the button mapping is `DragAction`; a press an active tool claims never reaches the manipulator (`graphics-interaction.md` §2.3). |
| N4 | An anchor is a WORLD point from the frame the user saw when the view announced one (`graphics-threading.md` N17); a miss falls back to the scene centre, then the world origin. |
| N5 | The navigation preference is not per view: `setMode()` on one manipulator is an explicit act for that picture, and the next `setPreferredMode()` still reaches it. Nothing stores a second copy of the preference. |
| N6 | `orientTo()` is a command, not a gesture: it does not read or change `Mode`, keeps no transition state, and in every mode turns the orbit rig around its centre to the requested orientation. |

## 6. Caveats and Traps

| # | What it is | How it fails | How to detect or prevent it |
|---|---|---|---|
| P1 | A parallel picture has no eye depth to speak of | A zoom written as an eye move changes nothing a user can see, and a window derived from the eye cannot zoom in while the eye is clamped outside the content | Write the projection, not the eye: `camera-orthographic-zoom` is the operation, `clampEyeOutsideBounds` is clipping only |
| P2 | An off-centre window is legal | Deriving the window from the aspect and the distance silently centres it, which breaks a tiled view or one eye of a stereo pair | `CameraTest` and `CameraManipulatorTest.AnAuthoredOffCentreOrthographicWindowSurvivesGestures` assert the bounds verbatim |
| P3 | A picked anchor nearer than the zoom step | The anchor would cross the eye; its "picture position" mathematically mirrors to the wrong side and the rig slides the wrong way | The picked point is pinned only while it stays in front of the near plane (its depth after the step is `factor × depth`); a zoom-in step that would take it into the near plane drops the pin and dollies through the surface (`C4`, `T21`) |
| P4 | The wheel factor is a ratio, not a length | A step in world units does not ease: it is too fast close up and too slow far out, and it cannot be retuned by a factor | `WheelZoomsByARatioAndNotByALength` compares two orbit distances |
| P5 | `ScrollEvent` may carry an unfilled position | A host that leaves `x`/`y` at zero anchors the zoom at the picture's top-left corner | The Qt host fills it; a different host states the centre itself |
| P6 | A degenerate direction | A camera looking along the world up has no pitch axis, and a camera whose up is parallel to its view has no right axis | `lookRotate` refuses the pitch step, `pan` falls back to the manipulator's own basis |
| P7 | A gaze borrowed from the orbit | The keyboard called `orbit()` in `FirstPerson`, so one mode looked two ways - the drag turned about the eye while the arrows carried the eye round an arc of the orbit radius - and the page said a third thing | A gaze step goes through `look()`; `orbit()` moves the eye and belongs to the turntable (`R5`, `T11`) |
| P8 | A trackball's roll outlives the mode | `syncFromCamera()` folds the tumble into `yaw`/`pitch`/`roll`, so the picture stays exactly as tumbled; the next `Orbit` drag levels the horizon about the anchor (a turntable is level), which reads as a sudden un-roll if the user expected the tumble to persist | `ATrackballCrossesThePoleWithoutFlippingItsUp` pins the carried up; `OrbitDragLevelsARolledCameraWithoutMovingThePivot` pins the leveling about the anchor; a user who wants to keep the roll stays in `Trackball` - switching to `Orbit` is the statement that the horizon should be level again |
| P9 | A preference that changes mid-drag | The drag's meaning is read per move, so switching from `Orbit` to `Trackball` while the button is held makes the rest of THAT drag tumble - the gesture changes meaning under the hand | `setPreferredMode()` ignores a write of the value it already has, so the ordinary pick does not fire at all; a host that switches automatically during a drag accepts this, and a user's pick needs a second press on the ribbon |
| P10 | A top/bottom target with yaw fixed to 0 | A pole view has no horizontal direction in the eye vector, so a fixed yaw turns the picture 180 degrees relative to the requested up | Derive the pole yaw from `ViewOrientation::up` as `syncFromCamera()` does; `OrbitCameraManipulatorTest.OrientToHandlesPolesRollAndOrthographicWindows` pins both poles |

## 7. Rejected Options

| # | Option | Why it is not the design |
|---|---|---|
| D1 | The wheel flies the eye through the scene (both eye and centre move) | It made the orbit centre a point `distance` ahead of the eye instead of a place in the world, so the next rotation orbited a point the user never chose, and the step could not ease (`P4`). Travel stays available as `moveForward` (`N1`). |
| D2 | The orthographic window derived from `fieldOfView` and the eye distance | `fieldOfView` is a perspective parameter, and the derivation made the eye distance both the scale and the clip placement, so the clamp fought every zoom (`P1`). |
| D3 | A `Pan` / `Zoom` entry in `Mode` | A mode that no comparison reads describes nothing, and it competes with `DragAction` for "what a drag does" (`N3`). |
| D4 | A `Camera::setOrthographicZoom` | A second way to state the same window would let the two disagree; the four bounds with `orthographicWindow()` already name the quantity, and one writer sequence (scale, reshape, fit) is enough. |
| D5 | An automatic axis conversion at the import boundary | The engine would rotate a host's content behind its back: the numbers the host wrote (a camera, a light direction, a pick result's coordinates) would live in a different frame from the tree, and a second convention would have to reach every default - the sun, the billboard axis, the shadow camera (`G1` `G7` `G13`). The host's one `MatrixTransform` is visible, testable and reversible (§2.9). |
| D6 | `OrbitCameraManipulator::setWorldUp` (the up axis as a per-host parameter) | One world, one up (§2.9). Once the horizon is a parameter, every default beside it - the sun's direction, the billboard's default axis, the shadow camera's reference axis - is a second place that can disagree, and a Y-up host ends up half-converted: a Z horizon with a Y-up sun (`G1` `G6`). |
| D7 | The arrows travel and the look stays on the mouse | It gives `moveForward` two sets of keys and the gaze none, and the buttons that natively read "turn / look up" would do neither; a walkthrough driven from the keyboard alone loses its look. The arrows look; a host that wants them to travel maps its own events (`C2`, `N3`). |
| D8 | A `Navigation` group with a mode picker on the shell's View page | A preference is not a ribbon state: it needs no document, it outlives every page, and it made the View page something the product's command policy could not take away. It is stated in the configuration window (`General / Behavior`), which is where the industry puts it (`2.13`). |
| D9 | Rotate about the orbit centre only, leaving the press anchor as a pan/zoom reference | The grabbed point slides away under the cursor, which reads as the model moving under the mouse instead of turning about the point the user grabbed; the pivot rotation keeps the anchor pinned while preserving the level horizon and elevation clamp (`2.11`). |
| D10 | Level a rolled camera about the eye while pivoting about an off-centre anchor | Rotating the camera up about the eye moves an off-centre anchor on screen; levelling the whole rig about the view axis through the anchor keeps the anchor pinned while restoring the level horizon (`2.11`). |
| D11 | Build an orientation target by accumulating `orbit()` deltas | Accumulated angles drift, and the pole has no horizontal eye vector to fix the azimuth; keep the exact `ViewOrientation` value and set it in `orientTo()` (`2.14`, `P10`). | `../decisions/ADR-2026-12-27-view-cube-is-navigation-chrome.md` |
| D12 | Stop the perspective zoom at the picked surface, or make stop-versus-pass-through an option/mode | It dead-ends the wheel with the cursor resting on a model (`C4`) and turns a camera scale into a collision rule; no mainstream tool offers that switch, and the standard preferences (anchor on cursor, step, minimum distance) are already here (`2.3`, `G8`). |

## 8. Tests and Acceptance

| # | Criterion | Witness |
|---|---|---|
| T1 | A press never moves the camera; a drag pivots about the press anchor, keeps the anchor pinned and the eye-to-target distance, keeps the horizon level, and clamps the elevation | `CameraManipulatorTest.PressOnGeometryKeepsCentre`, `OrbitDragPivotsAboutThePickedPointUnderTheCursor`, `OrbitDragPivotsAboutTheSceneCentreOnEmptySpace`, `OrbitDragLevelsARolledCameraWithoutMovingThePivot`, `RotateDragOrbitsAboutTheCentre`, `OrbitDragStopsAtThePoleAndKeepsTheHorizonLevel` |
| T2 | A first-person look turns about the eye | `CameraManipulatorTest.AFirstPersonLookTurnsAboutTheEye` |
| T3 | A pan of one picture height moves the centre by the window's height | `CameraManipulatorTest.AnOrthographicPanMovesThePictureAtTheWindowsOwnScale` |
| T4 | One notch is one ratio, and the same ratio in both projections | `WheelZoomsByARatioAndNotByALength`, `TheWheelIsOneFactorInBothProjections` |
| T5 | Travel moves the eye without rescaling | `CameraManipulatorTest.HomeRestoresInitialView` (dolly then home), `DollyClampsAtMinOrbitDistance` |
| T6 | An authored off-centre window survives gestures; a resize keeps its height | `CameraManipulatorTest.AnAuthoredOffCentreOrthographicWindowSurvivesGestures`, `TheInteractionShapeIsTheCameraPictureNotThePane` |
| T7 | A pinned zoom keeps the picked point's picture position; the switch turns it off | `CameraManipulatorTest.WheelKeepsThePickedPointWhereItWasUnlessDollyToCursorIsOff` |
| T8 | A fit frames the content in both projections, keeps the eye outside it, and leaves the camera's direction and up unchanged in every mode | `CameraManipulatorTest.AnOrthographicFitToScreenSizesTheWindowToTheScene`, `FitToScreenFramesScene`, `AFitKeepsTheCamerasDirectionAndRoll`, `AFitFramesTheSameWayInEveryModeAndOnlyTheTurntableLevels` |
| T9 | `Mode` is settable and changes the drag's meaning (`FirstPerson` looks about the eye, `Trackball` tumbles about the press anchor) | `CameraManipulatorTest.AFirstPersonLookTurnsAboutTheEye`, `CameraManipulatorTest.ATrackballCrossesThePoleWithoutFlippingItsUp`, `CameraManipulatorTest.TrackballDragPivotsAboutThePickedPointUnderTheCursor` |
| T10 | A pick names a pixel's centre and a miss falls back to the scene centre; the press anchor is the rotate pivot | `CameraManipulatorTest.SetCenterFromScreenRecentersOnPick`, `PressOnEmptyKeepsCentre`, `OrbitDragPivotsAboutTheSceneCentreOnEmptySpace` |
| T11 | An arrow key looks about the eye and does not travel it; the opposite key undoes the step | `CameraManipulatorTest.AFirstPersonArrowKeyLooksAboutTheEyeWithoutTravelling` |
| T12 | A projection or a view that cannot exist is refused and nothing is stored; the edges of the range stay legal (a mirrored orthographic window, a zero near plane, an up parallel to the view, an up stated a factor 1e12 short) | `CameraTest.AnAspectThatCannotExistIsRefusedInsteadOfStretchingThePicture` / `CameraTest.AProjectionThatCannotExistIsRefusedInsteadOfDrawn` / `CameraTest.AViewThatCannotExistIsRefusedInsteadOfDrawingNothing` / `CameraTest.AnOrthographicWindowThatCannotExistIsRefusedInsteadOfDrawingNothing` |
| T13 | A horizontal drag follows the cursor at every elevation and never reverses at the pole; the horizon stays level and the grabbed point stays pinned | `CameraManipulatorTest.AHorizontalDragFollowsTheCursorAtEveryElevation`, `OrbitDragStopsAtThePoleAndKeepsTheHorizonLevel`, `OrbitDragPivotsAboutThePickedPointUnderTheCursor` |
| T14 | A top view handed to a fit keeps its up (the pole's azimuth is read from the picture, not forced to yaw 0) | `CameraManipulatorTest.ATopViewFitPreservesTheCamerasUp` |
| T15 | A trackball drag keeps the press anchor pinned and the eye-to-target distance, moves the eye to the picture's left on a right drag, and carries the up | `CameraManipulatorTest.ATrackballDragTumblesAboutTheCentreAndFollowsTheCursor`, `CameraManipulatorTest.TrackballDragPivotsAboutThePickedPointUnderTheCursor` |
| T16 | A trackball passes over the pole without a 180 deg flip in its up; `setMode(Trackball)` changes what the same drag means | `CameraManipulatorTest.ATrackballCrossesThePoleWithoutFlippingItsUp` |
| T17 | `Mode` values keep their published numbers (`Orbit` 0, `FirstPerson` 1, `Trackball` 2) | compile-time `static_assert`s in `CameraManipulator.hpp` |
| T18 | A manipulator starts in the preference and follows it while it lives; a write of the value the process already has raises nothing | `CameraManipulatorTest.ThePreferenceSeedsEveryManipulatorAndIsFollowedWhileItLives` |
| T19 | Orientation targets are canonicalised, invalid pairs are refused, and `orientTo` preserves centre, distance, projection and orthographic window | `ViewOrientationTest.TheFactoryNormalizesAndRefusesDegeneratePairs`, `OrbitCameraManipulatorTest.OrientToPreservesCentreDistanceAndProjection`, `OrbitCameraManipulatorTest.OrientToHandlesPolesRollAndOrthographicWindows` |
| T20 | A rolled camera is levelled by a canonical target; both poles keep +Y up; the command is mode-independent | `OrbitCameraManipulatorTest.OrientToHandlesPolesRollAndOrthographicWindows` |
| T21 | A perspective wheel zoom is about the picked point: its pixel stays and its depth scales by the factor at any depth (before or beyond the orbit centre), a zoom-in reaching the surface dollies through it and stops only at the minimum orbit distance, zoom-out retraces the steps, the perspective clip range follows the orbit distance, and the default floor is one constant | `CameraManipulatorTest.WheelZoomAboutThePickedPointNeverStopsAtTheSurface`, `CameraManipulatorTest.WheelZoomReachesAPickedPointBeyondTheOrbitCentre`, `CameraManipulatorTest.WheelKeepsThePickedPointWhereItWasUnlessDollyToCursorIsOff`, `CameraManipulatorTest.WheelZoomsByARatioAndNotByALength`, `CameraManipulatorTest.TheDefaultOrbitFloorIsAConstant` |
| T22 | The picture's shape is one answer of the camera (`Camera::pictureAspect()`): the aspect for a perspective camera, the orthographic window's extent ratio for an orthographic one (a mirrored window by the magnitudes of its extents); a pass rectangle that disagrees with it is reported, a mirrored overlay whose window matches its rectangle is not | `CameraTest.ThePictureAspectIsTheShapeTheLiveProjectionProduces`, `RenderEngineTest.AMirroredOrthographicWindowHasTheShapeOfItsExtentsAndIsNotReported`, `RenderEngineTest.ACameraWhoseShapeIsNotThePassRectangleIsReportedOnce` |

## 9. Status and Evolution

9.1 **Status**: landed 2026-11-27 - the viewpoint/picture split, the one zoom (wheel = factor), the window as the
parallel picture's scale, the pan's extent, the first-person look, and the two-entry `Mode`. `test_graphics` and the
shader sites are unchanged by it: no shader and no ABI was touched.

2026-12-05: the metaphor became the APPLICATION's preference (§2.13) - `preferredMode()` / `setPreferredMode()` /
`preferredModeChanged()` on `CameraManipulator`, seeded at construction and followed while a manipulator lives. The
per-view memory a host kept is gone: `Mode` still states what a gesture means, and `setMode()` still changes one
manipulator. `CameraManipulator` gained a member (a connection to that signal), so an out-of-tree subclass built
against the previous header must be rebuilt - the enumerator values are unchanged (`T17`).

2026-12-04: the left-drag is the clamped turntable (§2.11) - the free-roll pivot was removed because a world-up yaw
reverses its horizontal drag after a roll or a pole crossing. No ABI changed; `pivotRotate` became `orbitDrag`, and the
press anchor is now the pan / zoom reference only.

2026-12-26: the rotate drags pivot about the press anchor again, now as a level, clamped turntable (`orbitAbout()`) and
a free picture-frame tumble (`tumbleAbout()`); `orbit()` and `tumble()` delegate with the orbit centre as pivot. A
rolled camera is levelled about the view axis through the anchor, so the grabbed point stays pinned. The two methods are
additive (no existing signature or layout changed).

2026-12-27: `ViewOrientation` and `CameraManipulator::orientTo()` landed as the explicit orientation command behind the
interactive ViewCube (`graphics-view-cube.md`); the base manipulator refuses, while `OrbitCameraManipulator` preserves
the viewpoint and derives pole azimuth from the target up. The virtual added to `CameraManipulator` rebuilds external
subclasses.

2026-12-29: the wheel's zoom-to-cursor is a zoom ABOUT THE PICKED POINT: the point keeps its pixel and its depth scales
by the notch factor (one magnification at every depth, single or multi-model), the eye scales about it, the orbit centre
keeps its gap behind the point - or scales about it when the point lies beyond the centre - and a zoom-in reaching the
surface drops the pin and dollies through it, so the wheel no longer dead-ends at the near plane. The perspective clip
range follows the orbit distance (near 1% of it, far at least 100× it and never nearer), so a zoom-in is not cut by the
fitted near plane; a parallel picture's window and clip range stay the camera's. No public signature changed (`T21`);
an explicit `setMinOrbitDistance` is unchanged, the default floor is the constant 1.2e-4 (the near plane's own floor at
1% of the distance), and `fitToBox` / `apply()` state the perspective clip range from one rule (`clipRangeFor`).

2026-12-04: `Mode` gained `Trackball` (§2.12) - the free tumble as a mode of the same orbit sphere, with `tumble()`
as its one verb. `Orbit` remains the default; the enumerator was appended, so existing values and binaries keep their
meaning, and the press anchor is still the pan / zoom reference in every mode.

2026-12-31: `Camera::pictureAspect()` is the one answer to the shape the live projection produces (§2.2, §4) -
`aspect()` for a perspective camera, the ratio of the orthographic window's extent magnitudes for an orthographic one
(a mirrored window is a flip, not a stretch). The engine's picture-shape check measures a pass' rectangle against it.
An addition: no existing signature or layout changed, and the backend ABI is unchanged.

9.2 **Known gaps**:

- **No importer reports a source's stated up axis.** The world is Z-up (§2.9) and the engine converts nothing (`D5`,
  `D6`), so a Y-up source arrives exactly as authored - lying on its back until the host turns it, with no diagnostic
  saying why. A loader that reads a format which STATES its axis (glTF: +Y) should report it once. Trigger: the first
  such asset in a Z-up scene. Owned by backlog `T90`.
- **No orthographic host in the tree.** The parallel picture's contract is now exact and tested, but no shipped host
  switches a camera's projection at run time. Trigger: the first host that offers an orthographic view.
- **`ScrollEvent` has no "position known" bit.** A host that cannot state where the wheel turned leaves `x`/`y` at zero
  and gets a corner anchor (`P5`). Trigger: a second host that routes wheels without positions.

9.3 **Compatibility**: `CameraManipulator::Mode` lost `Pan` and `Zoom` (§2.5) - a source-breaking change to a public
enum whose two entries no code compared and no gesture used. `dolly` changed meaning for an orthographic camera from "move
the eye, which used to rescale the picture" to "scale the window", which is the same user-visible zoom with the eye left
where clipping wants it. The wheel no longer flies through the scene as a travel move (`D1`); a zoom-in at a picked
surface crosses that surface instead (`2.3`).

2026-12-29: a perspective zoom with a picked point no longer multiplies the eye-to-centre distance: the picked point's
depth scales by the factor and the eye scales about the point (`2.3`, `C4`); the parallel zoom and the un-anchored
dolly are unchanged. A host that reads `orbitDistance()` after a pinned zoom sees the distance the new rule produced,
and the manipulator now writes the perspective clip range on every `apply()` (near 1% of the orbit distance, far never
nearer than it was). `fitToScreen` / `fitToBox` still state the same numbers for the fitted distance.
2026-12-04: the left-drag no longer pins an off-centre press point; it orbits about the orbit centre (the CAD turntable),
and the press anchor is the pan / zoom reference. (Superseded 2026-12-26: the drag pivots about the press anchor again
as a level, clamped turntable; see 9.1 and 2.11.)

2026-12-04: `Mode` gained `Trackball` as an appended enumerator - `Orbit` stays 0 and `FirstPerson` stays 1, so an
existing stored value or binary keeps its meaning - and `OrbitCameraManipulator` gained `tumble()` (an addition - no
existing signature changed). A host that stored or compared only `Orbit` / `FirstPerson` keeps its meaning; `Orbit` is
still the default. (At that time the press anchor was the pan / zoom reference only; superseded 2026-12-26: both rotate
drags pivot about the press anchor.)

`OrbitCameraManipulator` gained `look()` (an addition - no existing signature changed and no layout moved), and the arrow
keys in `FirstPerson` now LOOK where they orbited: the same turn direction, a different path, because the eye no longer
travels (`2.10`). A host that relied on the arrows orbiting had the one mode's metaphor broken anyway - it reaches
`orbit()` directly for a turntable, or maps its own keys.

2026-12-24: `CameraManipulator` gained a virtual `setScene(rptr<Scene>)` hook (default no-op; `OrbitCameraManipulator`
overrides it). Existing subclasses inherit the no-op, so they compile unchanged; the class's vtable changed, so a
prebuilt external subclass must be rebuilt. The view no longer downcasts to `OrbitCameraManipulator` when its scene
changes.

## 10. References

- Code: `src/viz/graphics/src/OrbitCameraManipulator.cpp`, `src/viz/graphics/sdk/vine/graphics/{Camera,CameraManipulator,OrbitCameraManipulator,ViewOrientation}.hpp`,
  `src/viz/graphics/src/Camera.cpp`.
- Design: `graphics-architecture.md` (view and view context), `graphics-scene.md` §3.5 (picking) and §2.13 (face
  orientation), `graphics-threading.md` N17 (the presented camera), `appfw-render-view.md` §2.4 (the input route),
  `graphics-view-cube.md` §2.6 (the ViewCube consumer).
- Tests: `tests/test_graphics/GraphicsTest.cpp`, suite `CameraManipulatorTest`, and `tests/test_graphics/ViewCubeTest.cpp` (`ViewOrientationTest`, `OrbitCameraManipulatorTest`).
- Peers read for the arithmetic, not copied: three.js `OrbitControls` (`_getZoomScale`, `update`) for "the wheel is a
  ratio and an orthographic wheel is a zoom"; OSG's `OrbitManipulator` for the wheel direction this engine already had.
