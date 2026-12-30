#pragma once

#include <vine/geom/spatial/Aabb.hpp>
#include <vine/Ptr.hpp>

#include "CameraManipulator.hpp"

VN_GRAPHICS_NS_BEGIN

class Scene;

/**
 * @brief Orbit-style camera manipulator with anchor picking and projection-agnostic controls.
 *
 * @details
 * - ONE STATE, ONE PICTURE. The manipulator owns the VIEWPOINT - an orbit centre, the eye-to-centre distance and the
 *   three angles that place the eye on that sphere - and the camera owns the PICTURE its projection makes of it. The
 *   two meet in `apply()`, which writes the camera's view (`lookAt`) and nothing else; in particular the ORTHOGRAPHIC
 *   WINDOW belongs to the camera, so an authored off-centre window survives every gesture and the eye-to-centre
 *   distance is never a picture scale (see `.ai/design/graphics-navigation.md` 2.1 / 2.2).
 * - Left-drag in `Orbit` is a CAD TURNTABLE about the PRESS ANCHOR: the whole camera rig (eye, target, forward and
 *   up) turns rigidly about the picked point under the cursor, so that point stays pinned under the cursor. Yaw is
 *   about the world up through the anchor, pitch about the picture's right through the anchor, and the elevation is
 *   clamped to +/-90 deg. The horizon stays level, the view never rolls, and a horizontal drag can never reverse (its
 *   screen response is cos(pitch), never negative in the clamped range); at the pole a horizontal drag spins the
 *   picture around the anchor, which is what a turntable does, and the azimuth is read from the picture's up so a top
 *   view keeps its orientation. A rolled camera is first levelled about the view axis through the anchor, which keeps
 *   the anchor pinned while restoring the level horizon. `orbit()` is the same turntable about the orbit centre;
 *   `orbitAbout(pivot, ...)` is the general verb.
 * - In `Trackball` mode the same drag TUMBLES about the press anchor: the rig turns about the PICTURE's own up and
 *   right axes through the anchor, so the camera up is carried with the rotation - the picture may roll, and repeated
 *   steps may pass over the pole. The yaw axis follows the picture, so a horizontal drag stays screen-consistent after
 *   a roll. `tumble()` is the same tumble about the orbit centre; `tumbleAbout(pivot, ...)` is the general verb.
 * - In `FirstPerson` mode the drag looks ABOUT THE EYE instead and leaves the eye where it is.
 * - Middle/right-drag pans, scaled by the picture's OWN extent: the anchor depth for a perspective picture, the
 *   window's height for a parallel one, so a pixel is a pixel in both projections.
 * - The wheel is a ZOOM and it is exactly `dolly()`'s operation: the picture's scale changes by one factor. With
 *   `setDollyToCursor(true)` (the default) a perspective zoom is ABOUT THE PICKED POINT under the cursor: that point keeps
 *   its pixel and its depth scales by the factor (so one notch magnifies what the cursor names by the same factor at
 *   every depth, whatever else the scene holds), the eye scales about it - and a zoom-in that reaches the surface flies
 *   THROUGH it, so the wheel is never stopped by a surface - while the orbit centre follows the point. Without a picked
 *   point the perspective zoom multiplies the eye-to-centre distance about the orbit centre. An orthographic picture
 *   scales its window, because a parallel picture does not depend on where the eye sits along the view axis, and slides
 *   it so a picked point keeps its picture position.
 * - TRAVEL IS A VERB OF ITS OWN: `moveForward` / `moveRight` / `moveUp` (WASD, and Q/E for up/down, in FirstPerson) move
 *   the rig without changing the picture's scale: a step in world units, not a factor.
 * - A LOOK IS THE OTHER VERB, AND IT IS ONE VERB: `look` turns the view about the EYE and leaves the eye where it is.
 *   The left-drag in FirstPerson and the arrow keys both ask for it and neither implements it - a device only converts
 *   its own units into a `look()` step, so two devices in one mode cannot disagree about what looking means.
 * - On every button press / scroll the manipulator ray-picks the scene under the POINTER THE EVENT NAMES. A model hit
 *   becomes the anchor (the rotate pivot, the pan depth reference and the zoom target); nothing hit falls back to the
 *   scene bounding-box centre, or to the world origin when there is no scene.
 * - A press never applies the anchor (no jump). Both rotates turn the whole rig rigidly about the press anchor: in
 *   `Orbit` the left-drag is `orbitAbout()`'s level turntable (yaw / pitch about the world up), in `Trackball` it is
 *   `tumbleAbout()`'s picture-frame motion (the up is carried); pan / zoom keep the level frame. The world is
 *   right-handed and Z-up (`kWorldUp`), and the manipulator's horizon is that axis; the world unit is the content's.
 */
class VN_GRAPHICS_API OrbitCameraManipulator : public CameraManipulator {
  public:
    /** @brief Constructs an orbit manipulator bound to a camera.
     *
     * @details
     * - The orbit centre and distance are initialized from the camera's current view (centre = camera
     *   target, distance = distance from eye to target).
     *
     * @param camera Camera to manipulate. Must outlive the manipulator.
     * @param scene  Optional scene used for ray picking, anchor fallback and fitToScreen(). May be null
     *               (no picking / scene centre).
     */
    explicit OrbitCameraManipulator(rptr<Camera> camera, rptr<Scene> scene = nullptr);

    /** @brief Destroys the manipulator. */
    ~OrbitCameraManipulator() override;

  public:
    /** @brief Orbits the camera around the current centre (yaw/pitch): the `Orbit` (turntable) verb.
     *
     * @details
     * - Equivalent to `orbitAbout(orbitCenter(), deltaYaw, deltaPitch)`: the whole rig turns rigidly about the orbit
     *   centre, so the target stays fixed and the eye travels on the orbit sphere. Yaw is about the world up, pitch
     *   about the picture's right, the elevation is clamped to +/-90 deg and the horizon stays level. The `Orbit`
     *   left-drag reaches the same motion about the press anchor; a first-person gaze is `look()`, which leaves the
     *   eye where it is, and a free tumble is `tumble()`.
     *
     * @param deltaYaw   Yaw angle change of the EYE about the centre, in radians.
     * @param deltaPitch Pitch angle change of the eye about the centre, in radians.
     */
    void orbit(double deltaYaw, double deltaPitch);

    /** @brief Orbits the camera rigidly about @p pivot: the general `Orbit` (turntable) verb.
     *
     * @details
     * - The whole camera rig (eye, target, forward and up) turns rigidly about @p pivot, so the pivot keeps its
     *   picture position while the view turns. Yaw is about the world up through @p pivot, pitch about the picture's
     *   right through @p pivot, and the elevation is clamped to +/-90 deg. A rolled camera is first levelled about the
     *   view axis through @p pivot, which keeps the pivot pinned while restoring the level horizon.
     * - `orbit()` is this call with `orbitCenter()` as the pivot; the `Orbit` left-drag calls it with the press
     *   anchor. A view whose eye sits on @p pivot has no radius to turn, so such a step is refused whole.
     *
     * @param pivot      World point the rig turns about.
     * @param deltaYaw   Yaw angle change of the EYE about @p pivot, in radians.
     * @param deltaPitch Pitch angle change of the eye about @p pivot, in radians.
     */
    void orbitAbout(const Vec3d& pivot, double deltaYaw, double deltaPitch);

    /** @brief Tumbles the camera about the current centre in the picture's own frame: the `Trackball` verb.
     *
     * @details
     * - Equivalent to `tumbleAbout(orbitCenter(), deltaYaw, deltaPitch)`: the target stays fixed and the eye travels
     *   on the orbit sphere; unlike `orbit()`, the rotation axes are the PICTURE's own up and right, so the camera up
     *   is carried with the rotation: the picture may roll, and repeated steps may pass over the pole.
     * - The angles are the rotation APPLIED TO THE EYE, in the picture's frame: a positive yaw sends the eye towards
     *   the picture's left (the picture follows a drag to the right) and a positive pitch sends the eye towards the
     *   picture's up (the picture follows a drag downwards). `orbit()` states the same two directions about the WORLD
     *   up instead, clamps the elevation and drops the roll; this one uses the picture's axes and carries both.
     * - The state is folded back by `syncFromCamera()` and committed by `apply()`, so a later `orbit()` or `fitToBox()`
     *   starts from the picture the user sees. A view whose eye sits on the centre has no radius to turn, so such a
     *   step is refused whole.
     *
     * @param deltaYaw   Yaw change of the eye in the picture's frame, in radians; positive moves the eye towards the
     *                   picture's left (the picture follows a drag to the right).
     * @param deltaPitch Pitch change of the eye in the picture's frame, in radians; positive moves the eye towards the
     *                   picture's up (the picture follows a drag downwards).
     */
    void tumble(double deltaYaw, double deltaPitch);

    /** @brief Tumbles the camera rigidly about @p pivot in the picture's own frame: the general `Trackball` verb.
     *
     * @details
     * - The whole camera rig turns rigidly about @p pivot about the PICTURE's own up and right axes, so the pivot
     *   keeps its picture position, the camera up is carried with the rotation, and repeated steps may pass over the
     *   pole. `tumble()` is this call with `orbitCenter()` as the pivot; the `Trackball` left-drag calls it with the
     *   press anchor. A view whose eye sits on @p pivot has no radius to turn, so such a step is refused whole.
     *
     * @param pivot      World point the rig turns about.
     * @param deltaYaw   Yaw change of the eye in the picture's frame, in radians; positive moves the eye towards the
     *                   picture's left (the picture follows a drag to the right).
     * @param deltaPitch Pitch change of the eye in the picture's frame, in radians; positive moves the eye towards the
     *                   picture's up (the picture follows a drag downwards).
     */
    void tumbleAbout(const Vec3d& pivot, double deltaYaw, double deltaPitch);

    /** @brief Turns the view about the EYE: one look, whichever device asks for it, and the eye never moves.
     *
     * @details
     * - Yaws about the world-up axis through the eye, then pitches about the resulting picture-right axis, so the
     *   horizon stays level. The target follows the view at the same eye distance, which is what keeps the orbit state
     *   (centre / distance) meaningful after a look.
     * - The angles are the rotation APPLIED TO THE VIEW, not the eye's place on the orbit sphere: a positive yaw turns
     *   the view LEFT (counter-clockwise seen from the world up) and a positive pitch looks UP. `orbit()` states its
     *   deltas about the centre instead, because there the eye is what moves.
     * - This is the ONLY implementation of a look, and it is public because a host has the same need the built-in
     *   devices have: the left-drag in `FirstPerson` converts pixels with `drag_sensitivity_` and the arrow keys
     *   convert one key step with `rotate_step_`, and both call here. A host that wrote its own look would disagree
     *   with the drag - one mode cannot have two pictures of "look".
     * - Like the travel verbs it does not consult `mode()`: it states a motion of the viewpoint, and the EVENT HANDLER
     *   decides which verb a gesture means.
     * - A view pointing along the world up has no pitch axis, so such a step is refused WHOLE - nothing reaches the
     *   camera - rather than applied halfway.
     *
     * @param deltaYaw   Yaw change in radians; positive turns the view left, 0 leaves it.
     * @param deltaPitch Pitch change in radians; positive looks up, 0 leaves it.
     */
    void look(double deltaYaw, double deltaPitch);

    /** @brief Sets the orbit centre (target point). */
    void setOrbitCenter(const Vec3d& center);

    /** @brief Gets the orbit centre (target point). */
    Vec3d orbitCenter() const;

    /** @brief Gets the orbit distance (eye-to-centre).
     *
     * @return Distance from eye to orbit centre.
     */
    double orbitDistance() const;

    /** @brief Sets the orbit distance (eye-to-centre).
     *
     * @param distance Distance from eye to orbit centre.
     */
    void setOrbitDistance(double distance);

    /** @brief Pans the camera based on screen-space deltas.
     *
     * @details
     * - The pan is scaled by the picture's own extent at the grabbed point, so the world point under the cursor
     *   travels with it: a perspective picture reads the anchor depth and its field of view, a parallel picture reads
     *   the camera's window height, and the eye-to-centre distance is not consulted there - a parallel picture has one
     *   scale and it is the window.
     *
     * @param screenDx Horizontal screen delta in pixels.
     * @param screenDy Vertical screen delta in pixels.
     */
    void pan(double screenDx, double screenDy);

    /** @brief Zooms the picture by a multiplicative factor: the one operation the wheel also performs.
     *
     * @details
     * - A PERSPECTIVE camera with `dollyToCursor()` on and a picked anchor on the cursor ray zooms ABOUT THAT POINT:
     *   the anchor keeps its pixel and its depth is multiplied by the factor (so one notch magnifies it by 1 / factor
     *   at every depth), the eye scales about the anchor, and the orbit centre keeps the depth gap it has behind the
     *   picked point (or scales with the rig about the point when it lies in front of it, so a point beyond the centre
     *   can be reached). A zoom-in step that would carry the picked point into the near plane drops the pin and
     *   dollies on: the eye flies THROUGH the picked surface, and the minimum orbit distance is the only zoom-in floor.
     *   With no picked anchor (a miss or the switch off) the factor multiplies the eye-to-centre distance about the fixed
     *   orbit centre.
     * - An ORTHOGRAPHIC camera zooms by scaling its window - the picture's extent - and does not move the eye at all: a
     *   parallel picture does not depend on where the eye sits along the view axis. With `dollyToCursor()` on and a
     *   picked anchor, the window slides by the amount that keeps that point where it was on screen. The eye is still
     *   kept outside the content, because that is a CLIPPING placement, not a scale.
     *
     * @param factor Zoom factor; <1 zooms in (closer / narrower window), >1 zooms out.
     */
    void dolly(double factor);

    /** @brief Moves the camera forward/backward in first-person mode.
     *
     * @param distance Positive moves forward.
     */
    void moveForward(double distance);

    /** @brief Moves the camera right/left in first-person mode.
     *
     * @param distance Positive moves right.
     */
    void moveRight(double distance);

    /** @brief Moves the camera up/down in first-person mode.
     *
     * @param distance Positive moves up.
     */
    void moveUp(double distance);

    /** @brief Frames the whole scene into the view.
     *
     * @details
     * - Positions the orbit centre at the scene bounding-box centre and picks an eye-to-centre distance
     *   that fits the scene into the vertical/horizontal field of view (perspective) or the frustum
     *   height (orthographic).
     * - The camera's near/far planes are scaled with that distance (1% and 100x of it), because the camera's
     *   defaults stop at the unit scale: a millimetre-scale model would otherwise sit behind the far plane.
     * - It is `fitToBox()` with the scene's visible box; a caller that has its own box (one part of a model) calls
     *   that one instead of teaching the manipulator a second notion of "content".
     *
     * @return true when a scene with valid bounds was fitted.
     */
    bool fitToScreen() override;

    /** @brief Frames an explicit world-space box into the view.
     *
     * @details
     * - THE ONE FRAMING RULE: the orbit centre becomes the box centre, the eye-to-centre distance fits the box's
     *   bounding sphere into the field of view (perspective) or sizes the window (orthographic), and the near/far
     *   planes scale with that distance - exactly what `fitToScreen()` does for the scene.
     * - The camera's ORIENTATION IS PRESERVED: the fit moves the orbit centre and the eye distance, never the view
     *   direction or the up (a trackball's roll is the view the user left behind; `home()` is what levels it). At a
     *   pole the azimuth is read from the camera's up (see `syncFromCamera`), so a top view keeps its orientation
     *   instead of turning 180 degrees.
     *
     * @param box World-space box to frame.
     * @return true when the box had valid bounds; false leaves the view untouched.
     */
    bool fitToBox(const vn::geom::spatial::Aabbd& box);

    /** @brief Restores the view captured when the manipulator was constructed. */
    void home() override;

    /**
     * @brief Orients the camera rig to @p orientation around the current orbit centre.
     *
     * @details
     * - Preserves the orbit centre, orbit distance, projection and orthographic window; only the view orientation
     *   and the camera up change, through `apply()`.
     * - The target up vector carries the requested roll; the canonical ViewCube targets are level (no roll). At the
     *   world-up poles the azimuth is derived from the target up so a top or bottom view keeps its picture
     *   orientation instead of imposing yaw 0.
     * - The operation is mode-independent, like `fitToScreen()`: it is a turntable turn about the orbit centre in
     *   every mode. An invalid orientation leaves every field untouched and returns false.
     *
     * @param orientation Requested view orientation (see ViewOrientation).
     * @return true when the orientation was applied; false when it was invalid or no camera is bound.
     */
    bool orientTo(const ViewOrientation& orientation) override;

    /** @brief Sets whether a zoom targets the cursor anchor.
     *
     * @details
     * - When enabled (the default) a perspective zoom is about the picked point under the cursor: the point keeps its
     *   pixel and its depth scales by the factor, the eye scales about it (flying through the surface once the zoom
     *   reaches it), and the orbit centre follows towards the point. A parallel picture slides its window so the point
     *   keeps its picture position.
     * - When disabled the zoom changes the picture's scale directly - a dolly about the orbit centre, a window scale
     *   about the camera's axis - and the point under the cursor moves with it. Both readers of the switch (`dolly` and
     *   the wheel, which is the same operation) honour it, so a host gets one answer whichever route its input takes.
     *
     * @param enabled True to zoom about the cursor anchor.
     */
    void setDollyToCursor(bool enabled);

    /** @brief Returns whether a wheel dolly anchors to the cursor.
     *
     * @return true when the picked anchor stays under the cursor (see setDollyToCursor).
     */
    bool dollyToCursor() const;

    /** @brief Sets the minimum eye-to-centre distance.
     *
     * @details
     * - Distance 0 (the default) is the near-plane floor 1.2e-4: the perspective clip range follows the orbit distance
     *   (near = 1% of it, floored at 1e-4), so there is no floor tied to a fitted distance - the default minimum is
     *   the one distance at which the orbit centre still stands in front of that floored near plane. A positive value
     *   is the minimum in world units.
     *
     * @param distance Minimum orbit distance; <= 0 means the default floor.
     */
    void setMinOrbitDistance(double distance);

    /** @brief Gets the configured minimum orbit distance (0 = the default floor).
     *
     * @return Minimum distance; 0 means the default near-plane floor (see setMinOrbitDistance).
     */
    double minOrbitDistance() const;

    /** @brief Sets the scene used for picking / anchor / fitToScreen.
     *
     * @param scene Scene, or null to disable scene features.
     */
    void setScene(rptr<Scene> scene) override;

    /** @brief Gets the bound scene (may be null). */
    rptr<Scene> scene() const;

    /** @brief Ray-picks the scene under a screen point.
     *
     * @details
     * - The point is a PIXEL INDEX in the viewport's device pixels, and the ray is taken through that pixel's CENTRE
     *   (index + 0.5), because that is the sample the picture shows there. The picture's own centre is therefore
     *   `(width / 2 - 0.5, height / 2 - 0.5)` in this spelling.
     * - The query follows the PICTURE the host announced (see setPresentedCamera), not the live camera, when the two
     *   differ. It answers over the data's own topology and ignores the pass' view switches (clip planes, culling,
     *   a point/topology override) and a billboard's per-view rotation: a pick selects the CONTENT, not the current
     *   viewing of it (see RayIntersection and AutoTransform).
     *
     * @param screenX Screen x in device pixels.
     * @param screenY Screen y in device pixels.
     * @return The world-space hit point, or nullopt when no model was hit.
     */
    std::optional<Vec3d> pickAt(double screenX, double screenY) const;

    /** @brief Sets the orbit centre to the point under the cursor.
     *
     * @details
     * - Ray-picks the scene; on a hit the centre snaps to the hit point, on a miss it snaps to the
     *   scene bounding-box centre (or the world origin when there is no scene). The eye is left in
     *   place, so the view re-aims rather than teleports.
     *
     * @param screenX Screen x in device pixels.
     * @param screenY Screen y in device pixels.
     * @return true when a model was hit.
     */
    bool setCenterFromScreen(double screenX, double screenY);

    /** @brief Commits pending changes to the bound camera. */
    void apply() override;

  public:
    /** @brief Handles a mouse button press (see CameraManipulator). */
    void onMousePress(const vn::windowing::MouseEvent& event) override;

    /** @brief Handles mouse motion, applying the active drag interaction. */
    void onMouseMove(const vn::windowing::MouseEvent& event) override;

    /** @brief Handles a mouse button release, ending any drag interaction. */
    void onMouseRelease(const vn::windowing::MouseEvent& event) override;

    /** @brief Handles mouse wheel scroll, zooming the camera. */
    void onScroll(const vn::windowing::ScrollEvent& event) override;

    /** @brief Handles a key press: the keyboard's travel and look pairs in `FirstPerson`, and Home = fit in every mode.
     *
     * @details
     * - TRAVEL: W / S forward and back, A / D left and right, Q / E down and up, by one `move_step_` each.
     * - LOOK: Left / Right yaw and Up / Down pitch, by one `rotate_step_` each, through `look()` - the same verb the
     *   left-drag reaches. The arrows never travel; the two devices of one mode state one rule.
     * - Home fits the scene (or restores the construction view when there is nothing to fit) in EVERY mode. Outside
     *   `FirstPerson` the other keys do nothing: `Orbit` and `Trackball` have no keyboard gaze and no travel.
     *
     * @param event Key event; only `code` and the press itself are read (hold repeats arrive as further presses).
     */
    void onKeyDown(const vn::windowing::KeyEvent& event) override;

    /** @brief Handles a key release. */
    void onKeyUp(const vn::windowing::KeyEvent& event) override;

    /** @brief Updates viewport size and, for a parallel picture, the window's shape.
     *
     * @details
     * - A resize keeps the orthographic window's HEIGHT - that is the picture's scale, and a resize must not change
     *   what the user zoomed to - and gives it the camera's own shape (see Camera). A perspective picture needs
     *   nothing here: its shape lives in the camera.
     */
    void onResize(const vn::windowing::ResizeEvent& event) override;

  private:
    /** @brief Ray from the camera through a screen pixel. */
    void makeScreenRay(double screenX, double screenY, Vec3d& origin, Vec3d& direction) const;

    /** @brief Computes the anchor (pick point / scene centre / origin). */
    Vec3d resolveAnchor(double screenX, double screenY, bool& onRay) const;

    /** @brief Re-aims the view at a point without moving the eye. */
    void aimCenterAt(const Vec3d& point);

    /** @brief Converts the FirstPerson left-drag into a `look()` step and nothing else.
     *
     * @details
     * - A device's whole share of a look is this conversion: pixels times `drag_sensitivity_`, with the sign the drag
     *   means (dragging right turns right, dragging up looks up). The turning itself is `look()`, so the keyboard's
     *   look and this one cannot disagree.
     *
     * @param screenDx Horizontal screen delta in pixels.
     * @param screenDy Vertical screen delta in pixels.
     */
    void lookRotate(double screenDx, double screenDy);

    /** @brief The default Orbit drag: a CAD turntable about the press anchor.
     *
     * @details
     * - The drag's share is only the conversion: pixels times `drag_sensitivity_`, with the sign the drag
     *   means (a right drag turns the eye to the picture's left, a down drag lifts it). The turning itself
     *   is `orbitAbout()` about the press anchor, so the API and the drag cannot disagree about what a
     *   turntable means.
     * - `orbitAbout()` clamps the elevation to +/-90 deg and levels the horizon, so the view never rolls and
     *   a horizontal drag can never reverse (its screen response is cos(pitch), never negative in the clamped
     *   range). At the pole a horizontal drag spins the picture around the anchor - which is what a turntable
     *   does - and `syncFromCamera()` reads the azimuth from the picture's up, so a top view keeps its
     *   orientation.
     * - The press anchor IS the pivot: the whole rig turns rigidly about it, so the grabbed point stays pinned
     *   under the cursor. A rolled camera is levelled about the view axis through the anchor first, which keeps
     *   the anchor pinned too.
     *
     * @param screenDx Horizontal screen delta in pixels.
     * @param screenDy Vertical screen delta in pixels.
     */
    void orbitDrag(double screenDx, double screenDy);

    /** @brief The Trackball left-drag: pixels become a `tumbleAbout()` step about the press anchor.
     *
     * @details
     * - A device's share is the pixel-to-angle conversion with the same signs as the turntable drag: a right drag
     *   turns the picture right, a down drag turns it down. The turning itself is `tumbleAbout()`, so the API and
     *   the drag cannot disagree about what a trackball means.
     * - The rotation is about the PRESS ANCHOR in the picture's own frame: the whole rig turns rigidly about the
     *   grabbed point, so it stays pinned under the cursor while the picture may roll and cross the pole.
     *
     * @param screenDx Horizontal screen delta in pixels.
     * @param screenDy Vertical screen delta in pixels.
     */
    void trackballDrag(double screenDx, double screenDy);

    /** @brief Derives centre/distance/yaw/pitch/roll from the camera state. */
    void syncFromCamera();

    /** @brief Keeps the camera eye outside the scene bounds (orthographic). */
    void clampEyeOutsideBounds();

    /** @brief Gets the orbit-distance floor: the configured minimum or the constant default floor (1.2e-4). */
    double orbitFloor() const noexcept;

    /** @brief Zooms about the picked anchor; false when the pin releases for this step (the caller dollies plainly).
     *
     * @details
     * - The picked point keeps its pixel and its depth is multiplied by @p factor; the eye scales about it, and the
     *   orbit centre keeps its depth gap behind the point's plane (or scales with the eye about the point when it lies
     *   in front of it, so a point beyond the centre can be reached).
     * - False means the step would carry the picked point into the near plane - the zoom has reached the surface it
     *   aimed at - or there is no view direction to measure from: the caller's plain dolly moves the eye along the
     *   view axis through that surface.
     *
     * @param factor Zoom factor (<1 zooms in, >1 zooms out).
     * @param floor  Minimum orbit distance (see orbitFloor).
     * @return true when the step was handled here (applied, or nothing to change on the floor); false to dolly plainly.
     */
    bool zoomAboutAnchor(double factor, double floor);

    /** @brief Clamps distance to the allowed minimum. */
    double clampDistance(double distance) const;

    /** @brief Gives the orthographic window the camera's own shape, keeping its height (the scale) and its centre. */
    void fitOrthoWindowToAspect();

    /** @brief Scales the orthographic window by @p factor, pinning the picked anchor when the switch is on. */
    void zoomOrthoWindow(double factor);

    /** @brief Gets the aspect of the picture this manipulator's interaction works in.
     *
     * @details
     * - The interaction works in screen space - orbit gains, framing and the picking ray all resolve
     *   there - so it needs the shape of the picture the user is pointing at, which is the CAMERA's own
     *   (see Camera): one number, read by the projection, the culling and the ray alike, so the
     *   interaction cannot disagree with the picture. Its own last onResize() rectangle is the
     *   fallback, and the only answer there is for a manipulator with no camera.
     *
     * @return Width / height of the picture (1 when it is a manipulator with no camera and no size yet).
     */
    double viewportAspect() const;

  private:
    /// The scene ray picking, anchor fallback and fitToScreen() read; BORROWED, and null when the host gave none.
    rptr<Scene> scene_ = nullptr;

    Vec3d  center_{ 0.0, 0.0, 0.0 };
    double distance_ = 10.0;
    double yaw_      = 0.0;
    double pitch_    = 0.0;
    double roll_     = 0.0; // signed camera roll about its forward axis (-pi, pi].

    // Snapshot for home().
    Vec3d  home_center_{ 0.0, 0.0, 0.0 };
    double home_distance_ = 10.0;
    double home_yaw_      = 0.0;
    double home_pitch_    = 0.0;
    double home_roll_     = 0.0;

    bool   dolly_to_cursor_     = true;
    double min_orbit_distance_ = 0.0; // 0 => derive from the near plane.

    // Current interaction anchor (pick point, scene centre or origin): the
    // rotate pivot (turntable and trackball alike), the pan/dolly depth
    // reference and the dolly-to-cursor anchor.
    Vec3d anchor_{ 0.0, 0.0, 0.0 };
    bool  anchor_on_ray_ = false; // anchor was a geometry hit on the cursor ray.

    CameraManipulator::DragAction drag_   = CameraManipulator::DragAction::None;
    double                        last_x_ = 0.0;
    double                        last_y_ = 0.0;

    // Viewport size in device pixels (fed by onResize).
    int viewport_w_ = 800;
    int viewport_h_ = 600;

    // Sensitivity of drag-based interactions (radians / pixels).
    double drag_sensitivity_ = 0.01;
    // Dolly factor per wheel notch.
    double wheel_factor_     = 1.15;
    // First-person movement step per key event (world units).
    double move_step_        = 0.5;
    // First-person yaw/pitch rotation per key event (radians).
    double rotate_step_      = 0.05;
};

VN_GRAPHICS_NS_END
