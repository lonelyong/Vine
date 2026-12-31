#pragma once
#include "graphics_global.hpp"

#include <cstdint>
#include <optional>
#include <variant>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/geom/spatial/Ray.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/math/Vector2.hpp>
#include <vine/math/Vector3.hpp>

VN_GRAPHICS_NS_BEGIN

using vn::math::Mat4d;
using vn::math::Vec2d;
using vn::math::Vec3d;

/**
 * @brief Camera: the VIEWING (eye / target / up), the PROJECTION PARAMETERS (fov, planes, ortho window) and the
 *        SHAPE of the picture it projects (the aspect for perspective; the window's extent ratio for orthographic).
 *
 * @details
 * - ONE CAMERA, ONE PICTURE SHAPE: the shape lives here because the projection is what needs it, and every
 *   reader then reads the SAME answer from the same place - `pictureAspect()`, which is the stated aspect for a
 *   perspective camera and the window's extent ratio for an orthographic one: the projection, the culling that
 *   decides what is worth projecting, the push range a pass carries it in (VinePushRange) and the picking ray.
 *   A host that wants the same eye at two shapes uses two cameras.
 * - A camera whose shape differs from the picture a pass draws it into projects a STRETCHED picture; the
 *   engine REPORTS that while compiling the frame (see RenderEngine's frame-plan problems) instead of
 *   letting the picture be quietly wrong. What this replaced derived the aspect from the pass' rectangle at
 *   render time - a shape only the BACKEND could answer, depending on what had been announced before it
 *   (see `.ai/design/graphics-architecture.md`).
 * - THE PROJECTION IS ONE VALUE, in one of two forms: perspective with its field of view, or
 *   orthographic with its whole window (see setOrthographic); near / far and the aspect are common state.
 *   The off-form getters answer nullopt rather than a stale parameter from the other form, and the
 *   projection is rebuilt per call (an orthographic one ignores the aspect, because its window already
 *   carries a shape).
 *
 * - THREAD [CONTENT THREAD] (default): camera edits and live reads belong to the content thread that owns the
 *   view or pass (the thread driving `RenderEngine::frame()` / `prepare()`); the value another thread reads is
 *   the `CameraSnapshot` copied into a `View` or a published frame result.
 *
 * @note
 * - projectionMatrix() is the CPU-side matrix: a right-handed view looking down -Z with clip space z in
 *   [-1, 1] (the classic OpenGL range). A backend may render under another convention - reverse-Z with
 *   the near plane at 1, far at 0, and Y flipped is the usual one on Vulkan - and that is expected: which
 *   clip space a GPU wants is a property of the API, not of the camera. So this matrix serves the engine's own
 *   uses (frustum culling, view-dependent size, CPU-side math) and does NOT predict the picture's clip
 *   space.
 */
class VN_GRAPHICS_API Camera {
  public:
    enum class ProjectionType : std::uint8_t
    {
        Perspective,  // Perspective projection.
        Orthographic, // Orthographic projection.
    };

    /**
     * @brief The whole orthographic window in view space: the parallel picture's four frustum bounds.
     *
     * @details
     * - ONE VALUE for the whole window: `setOrthographic` states the four bounds together and a projection is
     *   only defined by all four, so a reader gets them together instead of four independent optional answers
     *   that could suggest a half-stated window.
     * - A MIRRORED window (`left > right` or `bottom > top`) is legal and flips that axis; `width()` and
     *   `height()` therefore answer the SIGNED extents (`right - left`, `top - bottom`) the projection maths uses.
     */
    struct OrthographicWindow
    {
        double left{ 0.0 };   ///< Left bound in view space.
        double right{ 0.0 };  ///< Right bound in view space.
        double bottom{ 0.0 }; ///< Bottom bound in view space.
        double top{ 0.0 };    ///< Top bound in view space.

        /** @brief Gets the signed window width (`right - left`; negative for a mirrored x axis).
         *
         * @return The horizontal extent in view space.
         */
        double width() const noexcept { return right - left; }

        /** @brief Gets the signed window height (`top - bottom`; negative for a mirrored y axis).
         *
         * @return The vertical extent in view space.
         */
        double height() const noexcept { return top - bottom; }
    };

  public:
    /** @brief Constructs a camera with the default view and a 1.0 aspect.
     *
     * @details
     * - Default state: eye (0, 0, 5), target (0, 0, 0), up +Y, perspective 45 deg, near 0.1, far 1000,
     *   aspect 1.0 (a square picture for a headless test).
     */
    Camera();
    ~Camera();

  public:
    /** @brief Gets the camera name.
     *
     * @return The name (empty when never set).
     */
    String name() const;

    /** @brief Sets the camera name.
     *
     * @param name New camera name.
     */
    void setName(const String& name);

    /** @brief Gets the current projection type.
     *
     * @return Perspective or Orthographic.
     */
    ProjectionType projectionType() const;

    /** @brief Points the camera at @p target from @p eye, keeping @p up as its up direction.
     *
     * @details
     * - This states the VIEW, not a matrix: eye and target are kept as given and up is stored NORMALISED (the view
     *   basis needs a direction, not a length), so the three accessors answer the view that was stated, a later
     *   lookAt overrides all three, and the view matrix is rebuilt from them on demand (see viewMatrix).
     *
     * @param eye    Camera eye position (world space).
     * @param target Point the camera looks at (world space).
     * @param up     Up vector (does not need to be orthogonal).
     *
     * @throws std::invalid_argument when a vector is not finite, when @p eye and @p target coincide (the direction is
     *         zero, and a zero direction has no view), or when @p up has no length (it is stored normalised, and a
     *         zero one states a direction the camera does not have). A refused call changes NOTHING.
     */
    void lookAt(const Vec3d& eye, const Vec3d& target, const Vec3d& up);

    /** @brief Makes this a perspective camera with the given frustum parameters.
     *
     * @details
     * - The picture's SHAPE is not among them: it is the camera's own state (see setAspect), because it is
     *   what the projection is built with and the same number must be read by everything that projects or
     *   culls.
     * - A PROJECTION THAT CANNOT EXIST IS REFUSED, NOT STORED (`G4`): at 0 or 180 degrees the tangent is zero or
     *   infinite, and planes that meet divide by zero, so each of those states builds a matrix of NaNs that a frame
     *   draws as nothing at all - with nothing to report, because a camera is a value (the same rule `Texture`
     *   states). A refused call changes NOTHING: the projection in force stays in force, so a host that corrects
     *   one field keeps the camera it had.
     *
     * @param fovy    Vertical field of view in degrees, strictly inside (0, 180).
     * @param zNear   Near clipping plane distance (finite, > 0).
     * @param zFar    Far clipping plane distance (finite, > @p zNear).
     *
     * @throws std::invalid_argument when any range above is violated - a non-finite value violates it too, because
     *         it cannot lie in the range.
     */
    void setPerspective(double fovy, double zNear, double zFar);

    /** @brief Gets the shape a perspective camera is projected for (width / height).
     *
     * @details
     * - The shape parameter a PERSPECTIVE projection is built with (see setPerspective). An orthographic camera's
     *   picture is shaped by its window instead (see setOrthographic) and never reads this value.
     * - `pictureAspect()` answers the shape of the picture the camera projects whichever projection form is live.
     *
     * @return The aspect ratio; 1.0 until a host states one (see setAspect).
     */
    double aspect() const;

    /** @brief States the shape of the picture this camera is projected for.
     *
     * @details
     * - The ONE number a perspective projection, the culling and the picking ray are built from: setting it is how
     *   a view says "this is the rectangle I am being drawn into" (SceneView does it from its own rectangle on
     *   every geometry change). Read it back rather than keeping a second copy: a camera whose aspect disagrees
     *   with the picture it is drawn into projects a stretched picture, and the engine reports that while compiling
     *   the frame. An orthographic camera is shaped by its window instead (see pictureAspect).
     * - A SHAPE THAT CANNOT EXIST IS REFUSED, NOT STORED (`G4`, the rule setPerspective states): width / height
     *   must be finite and positive - zero divides the horizontal scale by zero, a negative shape flips the
     *   picture, NaN poisons every projection built from it, and +infinity collapses the horizontal scale to
     *   zero. A refused call changes NOTHING.
     *
     * @param aspect Width / height of the picture (finite and > 0); 1.0 is the state a camera is born with,
     *               which is right for the square pictures a headless test draws.
     *
     * @throws std::invalid_argument when @p aspect is not finite or not positive.
     */
    void setAspect(double aspect);

    /** @brief Makes this an orthographic camera with the given window.
     *
     * @details
     * - NO aspect: an orthographic window is a rectangle in view space, not a frustum fitted to a picture, so
     *   its shape is already stated by the window itself (projectionMatrix ignores the aspect it is handed).
     * - All four window bounds are kept (what the projection uses and what a backend that rebuilds it from
     *   parameters must take, see the class note), so an off-centre window - a tiled view, one eye of a
     *   stereo pair, a shifted shadow frustum - survives the round trip instead of being silently centred.
     * - A WINDOW THAT CANNOT EXIST IS REFUSED, NOT STORED (`G4`, the rule `setPerspective` states): a window with no
     *   width or height, or a depth range whose two planes coincide, divides by zero and builds an infinite matrix
     *   that draws nothing. A MIRRORED window (`left > right`, `bottom > top`) is LEGAL - it is how a flipped axis is
     *   stated - and `zNear` has no sign rule: a parallel picture has no eye, and a shadow frustum legitimately
     *   starts at 0 (`ChainPresets`). A mirror flips the picture without changing its shape: `pictureAspect()`
     *   answers the ratio of the window's extent magnitudes. A refused call changes NOTHING.
     *
     * @param left   Left clipping plane.
     * @param right  Right clipping plane (must differ from @p left).
     * @param bottom Bottom clipping plane.
     * @param top    Top clipping plane (must differ from @p bottom).
     * @param zNear  Near clipping plane distance (must differ from @p zFar).
     * @param zFar   Far clipping plane distance.
     *
     * @throws std::invalid_argument when a bound is not finite, or when @p right equals @p left, @p top equals
     *         @p bottom, or @p zFar equals @p zNear.
     */
    void setOrthographic(double left, double right, double bottom, double top, double zNear, double zFar);

    /** @brief Gets the camera eye position (last set via lookAt).
     *
     * @return The eye point (world space).
     */
    Vec3d eye() const;

    /** @brief Gets the camera target/center point (last set via lookAt).
     *
     * @return The target point (world space).
     */
    Vec3d target() const;

    /** @brief Gets the up direction (last set via lookAt, stored normalised).
     *
     * @return The unit up vector.
     */
    Vec3d up() const;

    /** @brief Gets the near clipping plane distance.
     *
     * @return The near plane distance.
     */
    double nearPlane() const;

    /** @brief Gets the far clipping plane distance.
     *
     * @return The far plane distance.
     */
    double farPlane() const;

    /** @brief Gets the field of view in degrees when this camera is perspective.
     *
     * @return The vertical field of view, or nullopt when the camera is orthographic (a parallel picture has
     *         no field of view).
     */
    std::optional<double> fieldOfView() const;

    /** @brief Gets the whole orthographic window when this camera is orthographic.
     *
     * @details
     * - ONE VALUE (see OrthographicWindow): the four bounds `setOrthographic` stated, returned together. A
     *   perspective camera has no window, so the answer is absent; `projectionType()` still names the form.
     * - A mirrored window is returned as stated; `OrthographicWindow::width()` / `height()` are signed extents.
     *
     * @return The window in view space, or nullopt when the camera is perspective.
     */
    std::optional<OrthographicWindow> orthographicWindow() const;

    /** @brief Gets the aspect of the picture this camera projects in its live projection form.
     *
     * @details
     * - THE ONE ANSWER to "what shape is this camera's picture" (the class note's one camera, one picture shape):
     *   a perspective camera answers `aspect()`, an orthographic camera answers the ratio of its window's extents.
     *   A pass' rectangle is measured against this number (the engine reports a mismatch while compiling the frame).
     * - A MIRRORED orthographic window flips an axis without changing the shape of the picture (see setOrthographic),
     *   so the extents are read as magnitudes: `|right - left| / |top - bottom|`.
     *
     * @return Width / height of the projected picture: `aspect()` for a perspective camera, the orthographic
     *         window's extent ratio for an orthographic one.
     */
    double pictureAspect() const;

    /** @brief Gets the world-to-view matrix built from the stated view.
     *
     * @details
     * - Rebuilt per call from the eye / target / up this camera states - like projectionMatrix(), there is no
     *   cache to invalidate, and a refused lookAt changes nothing because it stores nothing.
     *
     * @return The world -> view matrix.
     */
    Mat4d viewMatrix() const;

    /** @brief Gets the projection matrix for the shape this camera states (see setAspect).
     *
     * The engine's CPU-side projection (clip space with z in [-1, 1]); a backend may render with another
     * convention, so this is the matrix the ENGINE culls and measures with, not a prediction of the picture's
     * clip space (see the class note).
     *
     * Rebuilt per call from the parameters above - there is no cache to invalidate. An orthographic camera
     * ignores the aspect, whose window carries its own shape (see setOrthographic).
     *
     * @return The view -> clip matrix.
     */
    Mat4d projectionMatrix() const;

    /** @brief Converts a point of the picture in normalised coordinates to a world-space picking ray.
     *
     * @details
     * - ONE IMPLEMENTATION WITH THE ANSWERED FRAME: this is `CameraSnapshot::of(*this).screenRay(screenPos)`, so
     *   the live camera and the frame it produced cannot disagree about a pixel. The snapshot's rule is the rule
     *   here - both ends of the pixel unprojected at the projection's own near / far ends, the line oriented away
     *   from the eye, and a parallel picture's ray starting where the pixel crosses the NEAR plane (a perspective's
     *   ray starts at the eye).
     * - The view and projection are validated at their setters (lookAt / setPerspective / setOrthographic /
     *   setAspect), so a camera's projection cannot collapse the picture to a point and the snapshot always answers.
     *
     * @param screenPos Normalized screen coordinates in [0, 1] (pixel / viewport dimension), x right, y down.
     * @return Ray in world space.
     */
    vn::geom::spatial::Rayd screenToWorldRay(const Vec2d& screenPos) const;

  private:
    /// The live projection form's own parameter(s); near / far and the aspect are common state below.
    struct PerspectiveState
    {
        double fov{ 45.0 };
    };

  private:
    String name_;
    // THE STATED VIEW: eye / target / up are the state and viewMatrix() builds the matrix from them per call (there
    // is no stored matrix to keep in step). The DEFAULTS are a Z-up TOP VIEW - the eye on the world's up axis, a +Y
    // picture up - which is Vine's convention and not a Y-up one
    // (`.ai/design/graphics-navigation.md` §2.9; the engine converts no axis, so Y-up content is turned by the host).
    Vec3d  eye_{ 0.0, 0.0, 5.0 };
    Vec3d  target_{ 0.0, 0.0, 0.0 };
    Vec3d  up_{ 0.0, 1.0, 0.0 };
    // ONE LIVE PROJECTION (see the class note): the variant's alternative is the form in force, so a
    // perspective field of view and an orthographic window can never both be live. OrthographicWindow is the
    // public value itself, so storage and the getter share one definition of the four bounds. In-place
    // construction keeps the private PerspectiveState out of the trait a plain `{}` would evaluate.
    std::variant<PerspectiveState, OrthographicWindow> projection_{ std::in_place_type<PerspectiveState> };
    // The projection parameters common to both forms (no matrix: it is rebuilt per call). The aspect is here
    // because the projection cannot be built without it and every reader must read the same number.
    double near_plane_ = 0.1;
    double far_plane_  = 1000.0;
    double aspect_     = 1.0;
};

VN_GRAPHICS_NS_END
