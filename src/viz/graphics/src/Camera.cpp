#include <vine/graphics/Camera.hpp>

#include <cmath>
#include <stdexcept>

#include <vine/graphics/CameraSnapshot.hpp>

#include <vine/math/Transform3.hpp>

VN_GRAPHICS_NS_BEGIN

VN_OBJECT_META_IMPL(Camera, vn::Object);

namespace
{

/// A vector the projection math can read: one NaN or infinity anywhere makes every row it touches NaN.
bool isFinite(const Vec3d& value) noexcept
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

} // namespace

Camera::Camera()
{
    lookAt(eye_, center_, up_);
}

Camera::~Camera() = default;

String Camera::name() const
{
    return name_;
}

void Camera::setName(const String& name)
{
    name_ = name;
}

Camera::ProjectionType Camera::projectionType() const
{
    return std::holds_alternative<PerspectiveState>(projection_) ? ProjectionType::Perspective
                                                                 : ProjectionType::Orthographic;
}

void Camera::lookAt(const Vec3d& eye, const Vec3d& center, const Vec3d& up)
{
    // A VIEW THAT CANNOT EXIST IS REFUSED, NOT STORED (`G4`, the rule setPerspective states): `vn::math::lookAt`
    // normalises `eye - target`, and a zero vector normalises to zero - so a camera whose eye IS its target used to get
    // a ZERO view matrix, which collapses every draw into nothing with no report. An up vector of zero length is the
    // same kind of lie: the accessors promise the view that was stated, and zero cannot be stated back. A PARALLEL up
    // stays LEGAL - the view basis resolves it by picking the axis least parallel to the direction, which is what a
    // camera looking straight up needs (OrbitCameraManipulator does exactly that at the poles). NOTHING IS STORED
    // before every input is known to be usable.
    //
    // WHY `> 0` AND NOT A TOLERANCE (evaluated 2026-12-03): these two comparisons are the EXACT boundary of the
    // operation that fails, not sloppy approximations. `Vector3::normalize()` answers a zero vector iff `length()` is
    // zero, and `length()` is zero iff the squared length rounds to zero in double - so `length2() > 0` refuses exactly
    // the vectors that cannot be turned into a direction, and nothing else. A magnitude threshold (1e-9, 1e-6) would
    // be a different rule: a DIRECTION is scale-invariant, so a host that states (0, 1e-12, 0) states (0, 1, 0) and
    // gets a perfectly good view - refusing it would be a false refusal, and `G4` says the stated rule has to be the
    // real one. Where a tolerance IS right is a COMPUTED length (two world points that should coincide, a cross
    // product): that is what `CameraMirror` / `lightBasis` mean by 1e-9, and it is not this call.
    if (!isFinite(eye) || !isFinite(center) || !isFinite(up)) {
        throw std::invalid_argument("Camera: lookAt takes finite vectors");
    }
    if (!((center - eye).length2() > 0.0)) {
        throw std::invalid_argument("Camera: the eye and the target must differ (a zero direction has no view)");
    }
    if (!(up.length2() > 0.0)) {
        throw std::invalid_argument("Camera: the up vector must have a length (a zero one cannot be stated back)");
    }
    eye_    = eye;
    center_ = center;
    up_     = up.normalized();
    // THE MATHS IS HANDED THE NORMALISED UP, NOT THE STATED ONE (`G4` / `G10`): its "up is parallel to the view" test
    // asks `isZero((up x f).length2(), 1e-8)` - a SCALED quantity - so with the raw vector a host's short up would be
    // classified as parallel while `up()` reported the direction it really has, and the picture came out rolled. With
    // a unit up the test is the ANGLE between the two (sin^2 <= 1e-8, about 0.006 degrees), which is what "parallel"
    // means here, and the basis follows the direction the host stated at any scale.
    view_   = vn::math::lookAt(vn::math::Point3d(eye.x, eye.y, eye.z), vn::math::Point3d(center.x, center.y, center.z), up_);
}

void Camera::setPerspective(double fovy, double zNear, double zFar)
{
    // A PROJECTION THAT CANNOT EXIST IS REFUSED HERE, NOT COMPILED INTO A BLACK FRAME (`G4`, review 42 `F6`): the
    // matrix takes `1 / tan(fovy / 2)`, which is zero or infinite at 0 and 180 degrees, and divides by
    // `(z_near - z_far)`, which is zero when the planes meet - so each of those states produced a matrix of NaNs, and a
    // frame drew nothing at all without a report (a camera is a value; the throw is the `Texture` precedent).
    // NOTHING IS STORED BEFORE ALL THREE ARE KNOWN: a refused call leaves the camera it had, so a host correcting one
    // field never holds a half-stated projection.
    if (!(fovy > 0.0 && fovy < 180.0)) {
        throw std::invalid_argument("Camera: the vertical field of view must lie strictly inside (0, 180) degrees");
    }
    if (!(zNear > 0.0) || !std::isfinite(zNear)) {
        throw std::invalid_argument("Camera: the near plane must be finite and positive");
    }
    if (!(zFar > zNear) || !std::isfinite(zFar)) {
        throw std::invalid_argument("Camera: the far plane must be finite and beyond the near plane");
    }
    projection_ = PerspectiveState{ fovy };
    near_plane_ = zNear;
    far_plane_  = zFar;
}

void Camera::setOrthographic(double left, double right, double bottom, double top, double zNear, double zFar)
{
    // THE SAME RULE AS setPerspective (`G4`, review 42 `F6`): `vn::math::ortho` divides by `(right - left)`,
    // `(top - bottom)` and `(z_far - z_near)`, so a window with no width or height, or two planes that meet, builds an
    // infinite matrix that draws nothing with no report. A MIRRORED window (left > right, bottom > top) is LEGAL - it
    // flips that axis, which is how a flipped picture is stated - so the test is "not degenerate", not a range, and
    // zNear has no sign rule here (a parallel picture has no eye, and ChainPresets states a shadow frustum at 0).
    if (!std::isfinite(left) || !std::isfinite(right) || !std::isfinite(bottom) || !std::isfinite(top) || !std::isfinite(zNear) || !std::isfinite(zFar)) {
        throw std::invalid_argument("Camera: setOrthographic takes finite bounds");
    }
    if (right == left || top == bottom || zFar == zNear) {
        throw std::invalid_argument("Camera: the orthographic window and its depth range must not be degenerate");
    }
    // The window is kept whole (see the header): the height alone is enough for a query but not for a
    // consumer that rebuilds the projection, which would then render a centred frustum while the engine
    // culls with an off-centre one.
    projection_ = OrthographicState{ left, right, bottom, top };
    near_plane_ = zNear;
    far_plane_  = zFar;
}

Vec3d Camera::eye() const
{
    return eye_;
}

Vec3d Camera::target() const
{
    return center_;
}

Vec3d Camera::up() const
{
    return up_;
}

double Camera::nearPlane() const
{
    return near_plane_;
}

double Camera::farPlane() const
{
    return far_plane_;
}

std::optional<double> Camera::fieldOfView() const
{
    if (const auto* perspective = std::get_if<PerspectiveState>(&projection_)) {
        return perspective->fov;
    }
    return std::nullopt;
}

std::optional<double> Camera::orthographicHeight() const
{
    if (const auto* orthographic = std::get_if<OrthographicState>(&projection_)) {
        return orthographic->top - orthographic->bottom;
    }
    return std::nullopt;
}

std::optional<double> Camera::orthographicLeft() const
{
    if (const auto* orthographic = std::get_if<OrthographicState>(&projection_)) {
        return orthographic->left;
    }
    return std::nullopt;
}

std::optional<double> Camera::orthographicRight() const
{
    if (const auto* orthographic = std::get_if<OrthographicState>(&projection_)) {
        return orthographic->right;
    }
    return std::nullopt;
}

std::optional<double> Camera::orthographicBottom() const
{
    if (const auto* orthographic = std::get_if<OrthographicState>(&projection_)) {
        return orthographic->bottom;
    }
    return std::nullopt;
}

std::optional<double> Camera::orthographicTop() const
{
    if (const auto* orthographic = std::get_if<OrthographicState>(&projection_)) {
        return orthographic->top;
    }
    return std::nullopt;
}

Mat4d Camera::viewMatrix() const
{
    return view_;
}

double Camera::aspect() const
{
    return aspect_;
}

void Camera::setAspect(double aspect) noexcept
{
    if (aspect > 0.0) {
        aspect_ = aspect;
    }
}

Mat4d Camera::projectionMatrix() const
{
    // Rebuilt per call from the live projection. For an orthographic camera the window already carries the shape,
    // so the aspect is not read at all.
    if (const auto* orthographic = std::get_if<OrthographicState>(&projection_)) {
        return vn::math::ortho<double>(orthographic->left, orthographic->right, orthographic->bottom, orthographic->top,
                                       near_plane_, far_plane_);
    }
    return vn::math::perspective<double>(std::get<PerspectiveState>(projection_).fov * vn::math::DEG_TO_RAD, aspect_,
                                         near_plane_, far_plane_);
}

vn::geom::spatial::Rayd Camera::screenToWorldRay(const Vec2d& screenPos) const
{
    const double ndc_x = (2.0 * screenPos.x) - 1.0;
    const double ndc_y = 1.0 - (2.0 * screenPos.y);

    // The basis IS the view matrix's (its rows are right / up / backward — see vn::math::lookAt), so a
    // ray cannot aim anywhere the rendered picture is not: a second hand-rolled look-at would agree only
    // while the up vector happens to be perpendicular to the view direction, and divide by a length near
    // zero the moment it is not (lookAt resolves that case by picking a reference axis; a bare cross
    // product has nothing to fall back on and returns NaNs).
    const Vec3d right(view_.element(0, 0), view_.element(0, 1), view_.element(0, 2));
    const Vec3d up(view_.element(1, 0), view_.element(1, 1), view_.element(1, 2));
    const Vec3d backward(view_.element(2, 0), view_.element(2, 1), view_.element(2, 2));
    const Vec3d forward = -backward;

    if (const auto* orthographic = std::get_if<OrthographicState>(&projection_)) {
        // Orthographic: direction is the view direction, and the origin travels across the projection
        // WINDOW — all four bounds, so an off-centre window aims where it renders. Screen [0, 1] maps
        // onto the window linearly (the same linearity the projection has).
        const double x = orthographic->left + ((ndc_x + 1.0) * 0.5) * (orthographic->right - orthographic->left);
        const double y = orthographic->bottom + ((ndc_y + 1.0) * 0.5) * (orthographic->top - orthographic->bottom);
        const Vec3d  origin = eye_ + right * x + up * y;
        return vn::geom::spatial::Rayd(vn::math::Point3d(origin.x, origin.y, origin.z), forward);
    }
    // Perspective: unproject through the near plane.
    const double fov_rad  = std::get<PerspectiveState>(projection_).fov * vn::math::DEG_TO_RAD;
    const double tan_half = std::tan(fov_rad * 0.5);
    const double x        = ndc_x * tan_half * aspect_;
    const double y        = ndc_y * tan_half;
    const Vec3d  dir      = (forward + right * x + up * y).normalized();
    return vn::geom::spatial::Rayd(vn::math::Point3d(eye_.x, eye_.y, eye_.z), dir);
}

CameraSnapshot CameraSnapshot::of(const Camera& camera)
{
    // The ONE conversion from an authored camera to the value a frame carries: the same four numbers the pushed
    // projection, the culling and the picking ray read, taken together so one frame cannot see a camera that moved in between.
    CameraSnapshot snapshot;
    snapshot.present    = true;
    snapshot.view       = camera.viewMatrix();
    // The CAMERA's own shape is what the projection is built with (see Camera): the engine culls with the same
    // number, so the frustum culled against and the projection rendered with cannot drift.
    snapshot.projection = camera.projectionMatrix();
    snapshot.eye        = camera.eye();
    snapshot.target     = camera.target();
    snapshot.up         = camera.up();
    return snapshot;
}

std::optional<vn::geom::spatial::Rayd> CameraSnapshot::screenRay(const vn::math::Vec2d& screen01) const
{
    if (!present) {
        return std::nullopt;
    }
    // NDC first: a window pointer is x-right / y-DOWN over the picture, clip space is y-UP.
    const double ndc_x = (2.0 * screen01.x) - 1.0;
    const double ndc_y = 1.0 - (2.0 * screen01.y);

    // BOTH ENDS OF THE PIXEL, unprojected at THE PROJECTION'S OWN TWO ENDS. A snapshot carries the SDK's clip-space
    // projection (see Camera): its near plane is clip z = -1 and its far plane is clip z = +1. Unprojecting there - and
    // nowhere else - is what makes the segment between the two points the pixel's whole ray for a PERSPECTIVE and an
    // ORTHOGRAPHIC camera alike. A clip depth of 0 is not an end: for an orthographic projection it is the MIDDLE of
    // the range, so a ray starting there puts everything nearer than half the frustum behind its own origin, and
    // `Ray::intersectTriangle` rejects `t < 0` (review 17 W1).
    //
    // Nothing here reads the DEVICE convention (reverse-Z, near at 1): a snapshot never carries one - the backend
    // folds into it at the one boundary (see Camera::projectionMatrix's note). Which of the two points is NEAR is
    // still read from the eye below, so the answer stays the same if a snapshot ever carries another range.
    const Mat4d inverse = (projection * view).inverted();
    const auto  worldAt = [&inverse](double x, double y, double clip_z) {
        const double point[4]{ x, y, clip_z, 1.0 };
        double       mapped[4]{ 0.0, 0.0, 0.0, 0.0 };
        for (int row = 0; row < 4; ++row) {
            for (int index = 0; index < 4; ++index) {
                mapped[row] += inverse.element(row, index) * point[index];
            }
        }
        const double w = mapped[3] != 0.0 ? mapped[3] : 1.0;
        return Vec3d(mapped[0] / w, mapped[1] / w, mapped[2] / w);
    };

    const Vec3d end_a = worldAt(ndc_x, ndc_y, 1.0);
    const Vec3d end_b = worldAt(ndc_x, ndc_y, -1.0);
    const auto  offset = [](const Vec3d& from, const Vec3d& to) { return Vec3d(to.x - from.x, to.y - from.y, to.z - from.z); };
    const auto  squared_length = [](const Vec3d& v) { return (v.x * v.x) + (v.y * v.y) + (v.z * v.z); };
    const auto  dot = [](const Vec3d& lhs, const Vec3d& rhs) { return (lhs.x * rhs.x) + (lhs.y * rhs.y) + (lhs.z * rhs.z); };

    const Vec3d to_a = offset(eye, end_a);
    const Vec3d to_b = offset(eye, end_b);
    const bool  a_is_nearer = squared_length(to_a) <= squared_length(to_b);
    const Vec3d near_point = a_is_nearer ? end_a : end_b;
    const Vec3d far_point  = a_is_nearer ? end_b : end_a;

    const Vec3d  along          = offset(near_point, far_point);
    const double squared_length_of_segment = squared_length(along);
    if (squared_length_of_segment < 1e-24) {
        return std::nullopt; // the projection collapsed the picture to a point: there is no ray to give
    }
    const double length = std::sqrt(squared_length_of_segment);
    const Vec3d  unit(along.x / length, along.y / length, along.z / length);

    // PERSPECTIVE OR ORTHOGRAPHIC, answered by geometry rather than by a flag: a perspective's ray passes through the
    // eye (so it starts there), an orthographic one does not (so it starts where the pixel crosses the near plane).
    const Vec3d  to_near       = offset(eye, near_point);
    const double along_to_near = dot(to_near, unit);
    const Vec3d  perpendicular =
        Vec3d(to_near.x - (unit.x * along_to_near), to_near.y - (unit.y * along_to_near), to_near.z - (unit.z * along_to_near));
    const double scale        = std::max(1.0, std::sqrt(squared_length(to_near)));
    const bool   eye_on_the_ray = squared_length(perpendicular) <= (1e-18 * scale * scale);

    const Vec3d origin = eye_on_the_ray ? eye : near_point;
    return vn::geom::spatial::Rayd(vn::math::Point3d(origin.x, origin.y, origin.z), unit);
}

VN_GRAPHICS_NS_END
