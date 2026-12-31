#include <vine/graphics/Camera.hpp>

#include <cmath>
#include <stdexcept>

#include <vine/graphics/CameraSnapshot.hpp>

#include <vine/math/Transform3.hpp>

VN_GRAPHICS_NS_BEGIN

namespace
{

/// A vector the projection math can read: one NaN or infinity anywhere makes every row it touches NaN.
bool isFinite(const Vec3d& value) noexcept
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

} // namespace

Camera::Camera() = default;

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

void Camera::lookAt(const Vec3d& eye, const Vec3d& target, const Vec3d& up)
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
    if (!isFinite(eye) || !isFinite(target) || !isFinite(up)) {
        throw std::invalid_argument("Camera: lookAt takes finite vectors");
    }
    if (!((target - eye).length2() > 0.0)) {
        throw std::invalid_argument("Camera: the eye and the target must differ (a zero direction has no view)");
    }
    if (!(up.length2() > 0.0)) {
        throw std::invalid_argument("Camera: the up vector must have a length (a zero one cannot be stated back)");
    }
    eye_    = eye;
    target_ = target;
    up_     = up.normalized();
    // THE MATHS IS HANDED THE NORMALISED UP, NOT THE STATED ONE (`G4` / `G10`): viewMatrix() passes `up_` to
    // `vn::math::lookAt`, whose "up is parallel to the view" test asks `isZero((up x f).length2(), 1e-8)` - a SCALED
    // quantity - so with the raw vector a host's short up would be classified as parallel while `up()` reported the
    // direction it really has, and the picture came out rolled. With a unit up the test is the ANGLE between the two
    // (sin^2 <= 1e-8, about 0.006 degrees), which is what "parallel" means here, and the basis follows the direction
    // the host stated at any scale.
}

void Camera::setPerspective(double fovy, double zNear, double zFar)
{
    // A PROJECTION THAT CANNOT EXIST IS REFUSED HERE, NOT COMPILED INTO A BLACK FRAME (`G4`): the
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
    // THE SAME RULE AS setPerspective (`G4`): `vn::math::ortho` divides by `(right - left)`,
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
    projection_ = OrthographicWindow{ left, right, bottom, top };
    near_plane_ = zNear;
    far_plane_  = zFar;
}

Vec3d Camera::eye() const
{
    return eye_;
}

Vec3d Camera::target() const
{
    return target_;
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

std::optional<Camera::OrthographicWindow> Camera::orthographicWindow() const
{
    if (const auto* orthographic = std::get_if<OrthographicWindow>(&projection_)) {
        return *orthographic;
    }
    return std::nullopt;
}

double Camera::pictureAspect() const
{
    // A MIRRORED window (bottom > top, left > right) is legal and flips an axis without changing the picture's shape,
    // so the shape is the ratio of the extents' magnitudes - the projection divides by the signed extents, and only
    // their ratio shapes the picture.
    if (const auto* orthographic = std::get_if<OrthographicWindow>(&projection_)) {
        return std::abs(orthographic->width()) / std::abs(orthographic->height());
    }
    return aspect_;
}

Mat4d Camera::viewMatrix() const
{
    return vn::math::lookAt(vn::math::Point3d(eye_.x, eye_.y, eye_.z),
                            vn::math::Point3d(target_.x, target_.y, target_.z), up_);
}

double Camera::aspect() const
{
    return aspect_;
}

void Camera::setAspect(double aspect)
{
    // THE SAME RULE AS setPerspective (`G4`): a shape the projection cannot be built with is refused, not stored.
    // Zero divides the horizontal scale, a negative value flips the picture, NaN poisons every projection built
    // from it, and +infinity collapses the x scale to zero; the shape in force stays when a call is refused.
    if (!(aspect > 0.0) || !std::isfinite(aspect)) {
        throw std::invalid_argument("Camera: the aspect ratio must be finite and positive");
    }
    aspect_ = aspect;
}

Mat4d Camera::projectionMatrix() const
{
    // Rebuilt per call from the live projection. For an orthographic camera the window already carries the shape,
    // so the aspect is not read at all.
    if (const auto* orthographic = std::get_if<OrthographicWindow>(&projection_)) {
        return vn::math::ortho<double>(orthographic->left, orthographic->right, orthographic->bottom, orthographic->top,
                                       near_plane_, far_plane_);
    }
    return vn::math::perspective<double>(std::get<PerspectiveState>(projection_).fov * vn::math::DEG_TO_RAD, aspect_,
                                         near_plane_, far_plane_);
}

vn::geom::spatial::Rayd Camera::screenToWorldRay(const Vec2d& screenPos) const
{
    // ONE DEFINITION, ONE ANSWER: the snapshot's pixel ray is the single implementation; a camera's view and
    // projection are validated at their setters, so the snapshot is present and its projection cannot collapse.
    return CameraSnapshot::of(*this).screenRay(screenPos).value();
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

    // UNPROJECT IN VIEW SPACE, THEN PLACE THE RAY IN THE WORLD (`G10`): `projection` maps clip <-> view and carries
    // no world position, while `view` maps world <-> view as an orthonormal frame plus its translation. Inverting the
    // product `projection * view` as one 4x4 is numerically wrong: its last column is the camera's world position, so
    // a CAD model far from the origin (~1e18) makes that column dwarf the rest, the projection's depth term is lost
    // in the product's rounding before any inverse runs, and the math library's Hadamard test then refuses the
    // product as rank-deficient. The projection alone is well conditioned, so the ray is built in view space (small
    // camera-relative coordinates) and only its view-space direction and origin point are mapped to the world by the
    // affine inverse of `view`.
    Mat4d inverse_projection = projection;
    if (!inverse_projection.invert()) {
        return std::nullopt; // a projection without an inverse has no view-space pixel to unproject
    }
    const auto viewPoint = [&inverse_projection](double x, double y, double clip_z) {
        const double clip[4]{ x, y, clip_z, 1.0 };
        double       mapped[4]{ 0.0, 0.0, 0.0, 0.0 };
        for (int row = 0; row < 4; ++row) {
            for (int index = 0; index < 4; ++index) {
                mapped[row] += inverse_projection.element(row, index) * clip[index];
            }
        }
        const double w = mapped[3] != 0.0 ? mapped[3] : 1.0;
        return Vec3d(mapped[0] / w, mapped[1] / w, mapped[2] / w);
    };

    // BOTH ENDS OF THE PIXEL, unprojected at THE PROJECTION'S OWN TWO ENDS. A snapshot carries the SDK's clip-space
    // projection (see Camera): its near plane is clip z = -1 and its far plane is clip z = +1. Unprojecting there - and
    // nowhere else - is what makes the segment between the two points the pixel's whole ray for a PERSPECTIVE and an
    // ORTHOGRAPHIC camera alike. A clip depth of 0 is not an end: for an orthographic projection it is the MIDDLE of
    // the range, so a ray starting there puts everything nearer than half the frustum behind its own origin, and
    // `Ray::intersectTriangle` rejects `t < 0`.
    //
    // Nothing here reads the DEVICE convention (reverse-Z, near at 1): a snapshot never carries one - the backend
    // folds into it at the one boundary (see Camera::projectionMatrix's note). Which of the two points is NEAR is
    // still read from the view-space origin, so the answer stays the same if a snapshot ever carries another range.
    const Vec3d end_a = viewPoint(ndc_x, ndc_y, 1.0);
    const Vec3d end_b = viewPoint(ndc_x, ndc_y, -1.0);
    const auto  offset = [](const Vec3d& from, const Vec3d& to) { return Vec3d(to.x - from.x, to.y - from.y, to.z - from.z); };
    const auto  squared_length = [](const Vec3d& v) { return (v.x * v.x) + (v.y * v.y) + (v.z * v.z); };

    const bool   a_is_nearer  = squared_length(end_a) <= squared_length(end_b);
    const Vec3d  near_view    = a_is_nearer ? end_a : end_b;
    const Vec3d  far_view     = a_is_nearer ? end_b : end_a;
    const Vec3d  along_view   = offset(near_view, far_view);
    const double squared_segment = squared_length(along_view);
    if (!(squared_segment > 0.0) || !std::isfinite(squared_segment)) {
        return std::nullopt; // the projection collapsed the picture to a point: there is no ray to give
    }
    const double view_length = std::sqrt(squared_segment);
    const Vec3d  view_direction(along_view.x / view_length, along_view.y / view_length, along_view.z / view_length);

    // The view matrix is affine, so its inverse maps a direction through its linear part alone (homogeneous w = 0):
    // the camera's huge world translation never enters the direction. A world point is inverse_view * (point, 1).
    Mat4d inverse_view = view;
    if (!inverse_view.invert()) {
        return std::nullopt; // a view without an inverse has no world placement for the ray
    }
    const auto directionToWorld = [&inverse_view](const Vec3d& v) {
        return Vec3d(inverse_view.element(0, 0) * v.x + inverse_view.element(0, 1) * v.y + inverse_view.element(0, 2) * v.z,
                     inverse_view.element(1, 0) * v.x + inverse_view.element(1, 1) * v.y + inverse_view.element(1, 2) * v.z,
                     inverse_view.element(2, 0) * v.x + inverse_view.element(2, 1) * v.y + inverse_view.element(2, 2) * v.z);
    };
    const auto pointToWorld = [&inverse_view](const Vec3d& p) {
        const double x = inverse_view.element(0, 0) * p.x + inverse_view.element(0, 1) * p.y + inverse_view.element(0, 2) * p.z +
                         inverse_view.element(0, 3);
        const double y = inverse_view.element(1, 0) * p.x + inverse_view.element(1, 1) * p.y + inverse_view.element(1, 2) * p.z +
                         inverse_view.element(1, 3);
        const double z = inverse_view.element(2, 0) * p.x + inverse_view.element(2, 1) * p.y + inverse_view.element(2, 2) * p.z +
                         inverse_view.element(2, 3);
        const double w = inverse_view.element(3, 0) * p.x + inverse_view.element(3, 1) * p.y + inverse_view.element(3, 2) * p.z +
                         inverse_view.element(3, 3);
        const double scale = w != 0.0 ? 1.0 / w : 1.0;
        return Vec3d(x * scale, y * scale, z * scale);
    };

    const Vec3d  world_direction = directionToWorld(view_direction);
    const double world_length    = world_direction.length();
    if (!(world_length > 0.0) || !std::isfinite(world_length)) {
        return std::nullopt; // a view inverse that collapses every direction has no ray to give
    }
    const Vec3d unit(world_direction.x / world_length, world_direction.y / world_length, world_direction.z / world_length);

    // PERSPECTIVE OR ORTHOGRAPHIC: the projection's own bottom row says which. A perspective matrix projects to a
    // homogeneous depth (its (3,2) entry is non-zero), so every ray starts AT the eye; an orthographic projection is
    // affine (the (3,2) entry is zero), so every ray starts WHERE THE PIXEL CROSSES THE NEAR PLANE - including the
    // centre pixel, whose line happens to pass through the eye, which a geometric "is the eye on the ray" guess got
    // wrong and started clipped geometry behind the near plane.
    const bool  orthographic = std::abs(projection.element(3, 2)) <= 1e-12;
    const Vec3d origin       = orthographic ? pointToWorld(near_view) : eye;
    return vn::geom::spatial::Rayd(vn::math::Point3d(origin.x, origin.y, origin.z), unit);
}

VN_GRAPHICS_NS_END
