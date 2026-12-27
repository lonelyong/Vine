#pragma once
#include "graphics_global.hpp"

#include <cstdint>
#include <optional>

#include <vine/Signal.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/Ptr.hpp>
#include <vine/windowing/InputEvent.hpp>
#include <vine/windowing/KeyCode.hpp>
#include <vine/windowing/MouseButton.hpp>

#include "CameraSnapshot.hpp"
#include "ViewOrientation.hpp"

VN_GRAPHICS_NS_BEGIN

using vn::math::Vec3d;

class Camera;
class Scene;

/**
 * @brief Abstract camera manipulator handling user interaction to update a camera.
 *
 * @details
 * - CameraManipulator defines the interface shared by all camera manipulators: interaction mode,
 *   window input callbacks, and apply(). Concrete subclasses (e.g. OrbitCameraManipulator) implement
 *   a specific camera control scheme and are driven either directly through their motion methods or
 *   through the window input callbacks (onMousePress/onMouseMove/onScroll/onKeyDown...). A SceneView
 *   typically forwards vn::windowing events to these callbacks.
 * - CameraManipulator is shared through `sptr<CameraManipulator>`: the SceneView that drives
 *   it keeps an sptr so the manipulator stays alive as long as it is attached. The camera
 *   must outlive the manipulator.
 */
class VN_GRAPHICS_API CameraManipulator {
  public:
    /**
     * @brief The navigation METAPHOR a manipulator is in: which way a drag moves the view, never which button pans.
     *
     * @details
     * - The metaphors are distinct voyages of the viewpoint, so a mode is a fact about the view, not about a gesture:
     *   a drag pans in every one of them, and which button a drag uses belongs to `DragAction`.
     * - `Orbit` is the CAD TURNTABLE: the rig turns in the world's frame about the pointer anchor (or the orbit centre
     *   for the programmatic verb), so the horizon stays level and the elevation is clamped at the poles.
     * - `FirstPerson` looks about the eye and travels with the keyboard (a walkthrough); the eye does not orbit.
     * - `Trackball` is the FREE TUMBLE: the rig turns about the PICTURE's own axes about the pointer anchor (or the
     *   orbit centre for the programmatic verb), so the up is carried with the rotation - the picture may roll, and
     *   repeated steps may pass over the pole.
     * - THE VALUES ARE PLUGIN ABI: they are spelled out, never renumbered, and a new metaphor takes the next value
     *   (`Trackball` was appended after the first two shipped).
     */
    enum class Mode : std::uint8_t
    {
        Orbit       = 0, // Turn in the world's frame (a CAD turntable: level horizon, clamped poles).
        FirstPerson = 1, // Look about the eye; WASD travels (a walkthrough).
        Trackball   = 2, // Tumble in the picture's frame (free: rolls, may cross the poles).
    };

    // THE VALUES ARE PLUGIN ABI: a build fails here before a moved value can reach a stored preference or a plugin.
    static_assert(static_cast<int>(Mode::Orbit) == 0);
    static_assert(static_cast<int>(Mode::FirstPerson) == 1);
    static_assert(static_cast<int>(Mode::Trackball) == 2);

    /** @brief Mouse button that drives the current drag interaction. */
    enum class DragAction : std::uint8_t
    {
        None,   // No drag in progress.
        Rotate, // Left button: orbit (rotate).
        Pan,    // Middle/right button: pan (translate).
    };

  public:
    /** @brief Destroys the manipulator. */
    virtual ~CameraManipulator();

    /** @brief Gets the camera being manipulated. */
    rptr<Camera> camera() const;

    /**
     * @brief The mode this manipulator is in right now: its own value, which follows the preference.
     *
     * @return The mode the next gesture is read with.
     */
    Mode mode() const;

    /**
     * @brief Sets the mode of THIS manipulator.
     *
     * @details
     * - It is an explicit act for one picture, not a second preference: the preference is the owner, so the next
     *   `setPreferredMode()` replaces what this call stated.
     *
     * @param m Mode the next gesture uses.
     */
    void setMode(Mode m);

    /**
     * @brief The application's navigation preference: the mode every manipulator STARTS in and then FOLLOWS.
     *
     * @details
     * - ONE VALUE FOR THE PROCESS, because a preference is the user's habit, not a property of a document: Blender and
     *   Fusion 360 keep "turntable or trackball" in Preferences for the same reason. A manipulator reads it when it is
     *   constructed and takes every later change, so a picture opened before the pick follows it too.
     * - `Orbit` is what an application that states nothing gets. The value is NOT per view: two open documents cannot
     *   disagree about what a drag means.
     * - PERSISTENCE IS THE APPLICATION'S BUSINESS: this class states the live value; a host stores it and restores it
     *   through `setPreferredMode()`. `preferredModeChanged()` is the seam that lets the two stay in step.
     *
     * @warning Main thread only: the setter raises the change, and every live manipulator takes the new mode.
     *
     * @return The mode a new manipulator starts in.
     */
    static Mode preferredMode();

    /**
     * @brief Sets the navigation preference every manipulator follows.
     *
     * @details
     * - Writing the value the process already has is a no-op: no signal, nothing touched. That is what keeps a two-way
     *   persistence link from echoing.
     *
     * @param mode Mode new and live manipulators use.
     */
    static void setPreferredMode(Mode mode);
    /**
     * @brief Raised with the new preference after `setPreferredMode()` changed it.
     *
     * @return The process-wide signal, borrowed; it lives as long as the process.
     */
    static vn::Signal<Mode>& preferredModeChanged();

    /** @brief Commits pending changes to the bound camera. */
    virtual void apply() = 0;

    /** @brief Frames the scene into the view, leaving the camera's orientation untouched.
     *
     * @details
     * - A FIT IS FRAMING, NOT A VIEW: it moves the orbit centre and the eye distance; the direction and up stay where
     *   the user left them. Restoring the construction view is `home()`.
     * - The base implementation does nothing and reports that nothing was fitted; subclasses with scene awareness
     *   (e.g. an orbit manipulator) override it.
     *
     * @return true when a scene with valid bounds was fitted.
     */
    virtual bool fitToScreen();

    /** @brief Restores the view captured as home.
     *
     * The base implementation does nothing; subclasses override it with their
     * home snapshot (e.g. the view captured at construction).
     */
    virtual void home();

    /**
     * @brief Orients the view to @p orientation: an explicit view command, not a drag gesture.
     *
     * @details
     * - This is the one navigation verb view chrome (the ViewCube) asks for; it is independent of the drag mode
     *   (`Mode`), like `fitToScreen()`: the orbit manipulator turns the rig about its orbit centre to the requested
     *   orientation, preserving the orbit centre, distance, projection and orthographic window, and writes only the
     *   camera view through `lookAt`.
     * - An invalid @p orientation is refused whole: nothing is stored and the view is unchanged. The base
     *   implementation refuses by returning false, so a custom manipulator without view orientation stays usable as
     *   an orientation indicator target without pretending the click worked.
     *
     * @param orientation Requested eye direction and up (see ViewOrientation).
     * @return true when the manipulator accepted and applied the orientation; false when refused.
     */
    virtual bool orientTo(const ViewOrientation& orientation);

  public:
    /** @brief Handles a mouse button press (typically delivered by a SceneView).
     *
     * Starts a drag interaction (rotate for the left button, pan for the
     * middle/right button).
     *
     * @param event Mouse event describing the pressed button and position.
     */
    virtual void onMousePress(const vn::windowing::MouseEvent& event) = 0;

    /** @brief Handles mouse motion, applying the active drag interaction.
     *
     * @param event Mouse event describing the new position.
     */
    virtual void onMouseMove(const vn::windowing::MouseEvent& event) = 0;

    /** @brief Handles a mouse button release, ending any drag interaction.
     *
     * @param event Mouse event describing the released button.
     */
    virtual void onMouseRelease(const vn::windowing::MouseEvent& event) = 0;

    /** @brief Handles mouse wheel scroll.
     *
     * @param event Scroll event; positive deltaY zooms in.
     */
    virtual void onScroll(const vn::windowing::ScrollEvent& event) = 0;

    /** @brief Handles a key press.
     *
     * @param event Key event describing the pressed key.
     */
    virtual void onKeyDown(const vn::windowing::KeyEvent& event) = 0;

    /** @brief Handles a key release.
     *
     * @param event Key event describing the released key.
     */
    virtual void onKeyUp(const vn::windowing::KeyEvent& event) = 0;

    /** @brief Handles a viewport resize: the pixel extent the interaction math converts with.
     *
     * @details
     * - What a resize refreshes here is the rectangle, not the picture's shape: a manipulator turns a pointer or a
     *   wheel step into world units with the PIXEL extent, so that is the number it keeps.
     * - The camera owns the shape of its picture and the view that owns the camera writes it there (see Camera),
     *   which is why OrbitCameraManipulator leaves a perspective projection alone. An orthographic camera's window
     *   IS its picture, so a new shape does reach the window.
     *
     * @param event Resize event carrying the new surface size in pixels.
     */
    virtual void onResize(const vn::windowing::ResizeEvent& event) = 0;

    /** @brief Binds the scene this manipulator may query for picking, anchoring or fitting.
     *
     * @details
     * - A manipulator that uses scene content overrides this (an orbit manipulator's ray pick, centre anchor and
     *   fit); one that only transforms the camera keeps the default no-op. The view calls it when a manipulator is
     *   attached and whenever its content scene changes, so a custom manipulator gets the same current scene as the
     *   built-in one without the view knowing its concrete type.
     *
     * @param scene Scene to query, or null when the view has no content to offer.
     */
    virtual void setScene(rptr<Scene> scene)
    {
        (void)scene;
    }

  public:
    /** @brief Sets the camera the PICTURE the user is looking at was taken with, if that is not the live one.
     *
     * @details
     * - WHY THIS EXISTS (design graphics-threading.md N17): the camera moves on the frame's CONTENT side and takes
     *   effect immediately, while the picture on screen is the frame that was answered last - one frame behind when the
     *   engine half runs elsewhere. A query that turns a pointer into a world point must use the picture the user is
     *   aiming at, or it answers about a pose nobody has seen yet: at low frame rate a press resolves an anchor (or a
     *   selection ray) off by exactly that frame's camera delta.
     * - WHO SETS IT: the host, from the frame's own value - `RenderEngine::presentedCamera()` is the snapshot of the
     *   last ANSWERED frame (see RenderEngine::presentRecord). A host that never sets one keeps today's behaviour:
     *   queries use the live camera, which is right whenever the picture and the camera are the same moment (inline
     *   mode, or a still picture).
     * - It is a VALUE (see CameraSnapshot), so a stale picture can never make a derived manipulator read a camera that
     *   moved in between.
     *
     * @param picture The camera snapshot of the frame the user can see (its `present` flag decides whether it is used).
     */
    void setPresentedCamera(const CameraSnapshot& picture);

    /** @brief Forgets the presented camera: queries answer with the live one again (the default). */
    void clearPresentedCamera();

    /**
     * @brief Gets the camera snapshot queries should aim with, or nullopt when the live camera is the right answer.
     *
     * @return The camera snapshot queries should aim with, or `std::nullopt` when the live camera is the right answer.
     */
    const std::optional<CameraSnapshot>& presentedCamera() const;

  protected:
    /** @brief Constructs a manipulator bound to a camera.
     *
     * @param camera Camera to manipulate. Must outlive the manipulator.
     */
    explicit CameraManipulator(rptr<Camera> camera);

    /// The camera this manipulator drives; BORROWED, and it outlives the manipulator (see the constructor).
    rptr<Camera> camera_ = nullptr;
    /// The metaphor a gesture is read with; the constructor takes it from the preference (see preferredMode).
    Mode mode_;
    /// The process-wide navigation preference this manipulator follows; disconnects when the manipulator dies.
    vn::Connection preferred_mode_connection_;
    /// The picture the user sees, when it is not the live camera (see setPresentedCamera).
    std::optional<CameraSnapshot> presented_camera_;
};

VN_GRAPHICS_NS_END
