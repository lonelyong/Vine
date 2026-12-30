#include <vine/graphics/OrbitCameraManipulator.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

#include <vine/graphics/Camera.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/RayIntersection.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/math/Math.hpp>
#include <vine/math/Point3.hpp>

VN_GRAPHICS_NS_BEGIN

namespace
{

constexpr double kDegToRad = vn::math::DEG_TO_RAD;
constexpr double kTiny     = 1e-6;

// THE PERSPECTIVE CLIP RANGE IS PART OF THE VIEW'S SCALE. The near plane is kClipNearRatio of the orbit distance - the
// ratio `fitToBox` gives the content - and the far plane at least kClipFarRatio times it; the near plane does not
// shrink below kClipNearFloor, so a distance approaching zero still gives a legal frustum. Following the distance is
// what keeps what a zoom-in approaches in front of the near plane at every depth, instead of stopping the zoom at the
// fitted near plane.
constexpr double kClipNearRatio = 0.01;
constexpr double kClipFarRatio  = 100.0;
constexpr double kClipNearFloor = 1e-4;

// THE DEFAULT ORBIT FLOOR: the near plane stops shrinking at kClipNearFloor, so the one distance at which the orbit
// centre still keeps its 1.2x clearance in front of the near plane is a constant - not a fraction of the same view's
// distance, which would let the floor move with every zoom step.
constexpr double kDefaultOrbitFloor = kClipNearFloor * 1.2;

/**
 * @brief The perspective clip range that goes with an orbit distance.
 *
 * @details
 * - ONE HOME for the numbers: `fitToBox` and `apply()` both state the range, so a fit and a gesture cannot disagree.
 * - The far plane is at least kClipFarRatio times the distance and 1000x the near plane (the depth ratio the camera's
 *   own defaults use).
 */
struct ClipRange
{
    double near_plane{ 0.0 };
    double far_plane{ 0.0 };
};

ClipRange clipRangeFor(const double distance)
{
    const double near_plane = std::max(distance * kClipNearRatio, kClipNearFloor);
    return ClipRange{ near_plane, std::max(distance * kClipFarRatio, near_plane * 1000.0) };
}

// Elevation policy for the TURNTABLE (the left-drag, the programmatic orbit
// and the keyboard): pitch is clamped to a full +/-90 deg (a true top-down /
// bottom-up view). The clamp is what keeps the drag direction fixed: a
// horizontal drag's screen response is proportional to cos(pitch), so it
// reaches zero at the pole and would reverse past it. At exactly +/-90 deg the
// eye is on the pole and the azimuth is read from the picture's up
// (syncFromCamera), which keeps a top view's orientation well defined.
constexpr double kMaxElevationRad = vn::math::PI_HALF;

// The world-up axis of the spherical model (eyeDirection / viewUp) and of the
// turntable yaw. Vine scenes are Z-up (robotics convention: X forward, Z up).
const Vec3d kWorldUp{ 0.0, 0.0, 1.0 };

/** @brief Rotates a vector around a unit axis (Rodrigues' formula).
 *
 * @param v     Vector to rotate.
 * @param axis  Unit rotation axis.
 * @param angle Rotation angle in radians.
 * @return The rotated vector.
 */
Vec3d rotateAround(const Vec3d& v, const Vec3d& axis, double angle)
{
    const double c = std::cos(angle);
    const double s = std::sin(angle);
    return v * c + axis.cross(v) * s + axis * (axis.dot(v) * (1.0 - c));
}

/** @brief Unit direction from the orbit centre towards the eye (yaw/pitch).
 *
 * Z-up world: the pole is +Z, so pitch is the elevation out of the horizontal
 * XY plane and yaw sweeps around Z. At pitch 0 the eye lies in the XY plane
 * at azimuth (sin yaw, cos yaw).
 */
Vec3d eyeDirection(double yaw, double pitch)
{
    const double cp = std::cos(pitch);
    const double sp = std::sin(pitch);
    return Vec3d{ cp * std::sin(yaw), cp * std::cos(yaw), sp };
}

/** @brief Unit camera up for lookAt(), matching eyeDirection() and extended
 * continuously to the poles.
 *
 * Away from the poles this is the no-roll up (the projection of the world-up
 * +Z onto the plane perpendicular to the view). As |pitch| approaches 90 deg
 * the projection shrinks to zero, so its continuous limit - a horizontal
 * vector that follows the azimuth - is used instead. This keeps the up well
 * defined and free of 180-degree flips over a full 90 deg orbit.
 *
 * @param yaw   Azimuth in radians.
 * @param pitch Signed elevation in radians, within +/-PI_HALF.
 * @return Unit up vector perpendicular to eyeDirection(yaw, pitch).
 */
Vec3d viewUp(double yaw, double pitch)
{
    const double sp = std::sin(pitch);
    const double cp = std::cos(pitch);
    return Vec3d{ -sp * std::sin(yaw), -sp * std::cos(yaw), cp };
}

/** @brief Extracts the yaw/pitch matching eyeDirection() from a unit vector.
 *
 * @param dir   Unit direction from the orbit centre towards the eye.
 * @param yaw   Receives the yaw.
 * @param pitch Receives the pitch.
 */
void sphericalFromDirection(const Vec3d& dir, double& yaw, double& pitch)
{
    pitch = std::asin(std::clamp(dir.z, -1.0, 1.0));
    yaw   = std::atan2(dir.x, dir.y);
}

/**
 * @brief Returns the azimuth that places the level up along @p up at a world-up pole.
 *
 * @param eye_direction Unit direction from the orbit centre towards the eye.
 * @param up            Camera up at that pole.
 * @return The pole azimuth in radians.
 */
double poleAzimuthYaw(const Vec3d& eye_direction, const Vec3d& up) noexcept
{
    return eye_direction.z >= 0.0 ? std::atan2(-up.x, -up.y) : std::atan2(up.x, up.y);
}

/**
 * @brief Returns the roll about the view axis that turns the level up into @p up.
 *
 * @param eye_direction Unit direction from the orbit centre towards the eye.
 * @param yaw           Yaw matching @p eye_direction.
 * @param pitch         Pitch matching @p eye_direction.
 * @param up            Unit camera up.
 * @return The signed roll in radians.
 */
double rollTowardUp(const Vec3d& eye_direction, double yaw, double pitch, const Vec3d& up) noexcept
{
    const Vec3d level_up = viewUp(yaw, pitch);
    const Vec3d view_fwd = -eye_direction;
    return std::atan2(level_up.cross(up).dot(view_fwd), level_up.dot(up));
}

/**
 * @brief Returns the camera up direction perpendicular to @p forward.
 *
 * @details
 * - `Camera::lookAt` accepts a non-orthogonal up and projects it in the view basis; the manipulator's rotations need
 *   the same effective up, because rotating a vector with a component along the view axis cannot level or roll it.
 * - When the stated up is parallel to the view, the level up from the world up is used when it exists; at a pole
 *   (view along the world up) a horizontal axis least parallel to the view is chosen so the basis stays defined.
 *
 * @param forward Unit view direction.
 * @param up      Camera up direction (may be non-orthogonal or parallel to @p forward).
 * @return Unit up perpendicular to @p forward.
 */
Vec3d effectiveUp(const Vec3d& forward, const Vec3d& up)
{
    Vec3d result = up - forward * up.dot(forward);
    if (result.length() >= kTiny) {
        return result.normalized();
    }
    result = kWorldUp - forward * forward.dot(kWorldUp);
    if (result.length() >= kTiny) {
        return result.normalized();
    }
    const Vec3d fallback = std::abs(forward.x) < 0.9 ? Vec3d(1.0, 0.0, 0.0) : Vec3d(0.0, 1.0, 0.0);
    return (fallback - forward * fallback.dot(forward)).normalized();
}

/**
 * @brief Rotates a point rigidly about @p pivot around @p axis by @p angle.
 *
 * @param point Point to rotate.
 * @param pivot Fixed world point.
 * @param axis  Unit rotation axis.
 * @param angle Rotation angle in radians.
 * @return The rotated point.
 */
Vec3d rotatePointAbout(const Vec3d& point, const Vec3d& pivot, const Vec3d& axis, double angle)
{
    return pivot + rotateAround(point - pivot, axis, angle);
}

/**
 * @brief The camera's pose as one rigid body: eye, target, forward and the effective up frame.
 *
 * @details
 * - Every pivot rotation moves these four values together; keeping them in one value makes it impossible to rotate
 *   the eye and target without turning the picture frame with them, or to forget the effective up normalisation.
 */
struct CameraRig {
    Vec3d eye;
    Vec3d target;
    Vec3d forward;
    Vec3d up;
};

/**
 * @brief Reads a usable camera rig around @p pivot.
 *
 * @param camera Camera to read.
 * @param pivot  World point that must differ from the eye for a pivot rotation.
 * @return The rig, or no value when the view or pivot is degenerate.
 */
[[nodiscard]] std::optional<CameraRig> readCameraRig(const Camera& camera, const Vec3d& pivot)
{
    CameraRig  rig;
    rig.eye    = camera.eye();
    rig.target = camera.target();
    const Vec3d direction = rig.target - rig.eye;
    const double length   = direction.length();
    if (length < kTiny || (rig.eye - pivot).length() < kTiny) {
        return std::nullopt;
    }
    rig.forward = direction / length;
    rig.up      = effectiveUp(rig.forward, camera.up().normalized());
    return rig;
}

/**
 * @brief Turns a camera rig rigidly about @p pivot around @p axis by @p angle.
 *
 * @param rig   Rig to turn in place.
 * @param pivot Fixed world point.
 * @param axis  Unit rotation axis, copied so it may name a field of @p rig.
 * @param angle Rotation angle in radians.
 */
void rotateRig(CameraRig& rig, const Vec3d& pivot, Vec3d axis, const double angle)
{
    rig.eye     = rotatePointAbout(rig.eye, pivot, axis, angle);
    rig.target  = rotatePointAbout(rig.target, pivot, axis, angle);
    rig.forward = rotateAround(rig.forward, axis, angle).normalized();
    rig.up      = rotateAround(rig.up, axis, angle).normalized();
}

} // namespace

OrbitCameraManipulator::OrbitCameraManipulator(rptr<Camera> camera, rptr<Scene> scene)
  : CameraManipulator(camera)
  , scene_(scene)
{
    syncFromCamera();
    home_center_   = center_;
    home_distance_ = distance_;
    home_yaw_      = yaw_;
    home_pitch_    = pitch_;
    home_roll_     = roll_;
}

OrbitCameraManipulator::~OrbitCameraManipulator() = default;

void OrbitCameraManipulator::orbit(double deltaYaw, double deltaPitch)
{
    orbitAbout(center_, deltaYaw, deltaPitch);
}

void OrbitCameraManipulator::orbitAbout(const Vec3d& pivot, double deltaYaw, double deltaPitch)
{
    Camera* cam = camera_;
    if (cam == nullptr) {
        return;
    }
    std::optional<CameraRig> rig = readCameraRig(*cam, pivot);
    if (!rig.has_value()) {
        return; // Degenerate view or eye on the pivot: no rigid rotation exists.
    }

    // A turntable is level. If the camera arrives rolled (for example from Trackball), level the whole rig about the
    // view axis THROUGH THE PIVOT: a rigid rotation about the pivot keeps the grabbed point pinned on screen, while
    // rotating only the camera up about the eye would move an off-centre point.
    const Vec3d level = kWorldUp - rig->forward * rig->forward.dot(kWorldUp);
    if (level.length() >= kTiny) {
        const Vec3d  level_up = level.normalized();
        const double angle    = std::atan2(rig->forward.cross(rig->up).dot(level_up), rig->up.dot(level_up));
        if (std::abs(angle) > 1e-12) {
            rotateRig(*rig, pivot, rig->forward, angle);
        }
    }

    // Yaw about the world up through the pivot: the eye, target and picture frame turn together, so the pivot keeps
    // its picture position and the horizon stays level.
    const double yaw_angle = -deltaYaw;
    if (std::abs(yaw_angle) > 1e-12) {
        rotateRig(*rig, pivot, kWorldUp, yaw_angle);
    }

    // Pitch about the picture's right axis through the pivot, clamped to +/-90 deg. The elevation is the forward
    // direction's height above the horizon; a positive deltaPitch looks down (the eye rises), matching orbit()'s
    // historical sign.
    const double elevation   = std::asin(std::clamp(rig->forward.z, -1.0, 1.0));
    const double target_elev = std::clamp(elevation - deltaPitch, -kMaxElevationRad, kMaxElevationRad);
    const double pitch_angle = target_elev - elevation;
    if (std::abs(pitch_angle) > 1e-12) {
        const Vec3d right = rig->forward.cross(rig->up).normalized();
        if (right.length() < kTiny) {
            return;
        }
        rotateRig(*rig, pivot, right, pitch_angle);
    }

    cam->lookAt(rig->eye, rig->target, rig->up);
    // Fold the rigid result back into the spherical state and commit it through the one apply() path (which also
    // keeps a parallel picture's eye outside the content as a clipping rule).
    syncFromCamera();
    apply();
}

void OrbitCameraManipulator::tumble(double deltaYaw, double deltaPitch)
{
    tumbleAbout(center_, deltaYaw, deltaPitch);
}

void OrbitCameraManipulator::tumbleAbout(const Vec3d& pivot, double deltaYaw, double deltaPitch)
{
    Camera* cam = camera_;
    if (cam == nullptr) {
        return;
    }
    if (std::abs(deltaYaw) < 1e-12 && std::abs(deltaPitch) < 1e-12) {
        return;
    }
    std::optional<CameraRig> rig = readCameraRig(*cam, pivot);
    if (!rig.has_value()) {
        return; // Degenerate view or eye on the pivot: no rigid rotation exists.
    }

    // The angles are the rotation applied to the EYE in the PICTURE's frame: a positive yaw sends the eye towards the
    // picture's left (a right drag moves the picture right) and a positive pitch towards the picture's up (a downward
    // drag moves the picture down). A right-handed rotation about the picture's up / right runs the other way, hence
    // the negated angles. The up turns with the eye, which is what lets the picture roll and cross the pole.
    if (std::abs(deltaYaw) > 1e-12) {
        rotateRig(*rig, pivot, rig->up, -deltaYaw);
    }

    const Vec3d right = rig->forward.cross(rig->up).normalized();
    if (right.length() < kTiny) {
        return; // The picture's up is parallel to the view: no pitch axis to turn about.
    }
    if (std::abs(deltaPitch) > 1e-12) {
        rotateRig(*rig, pivot, right, -deltaPitch);
    }

    // Rotate the whole rig rigidly about the pivot: the eye moves on the sphere around the pivot, the target keeps
    // the eye-to-target distance along the new forward, and the pivot stays pinned at its picture position.
    cam->lookAt(rig->eye, rig->target, rig->up);
    // Fold the rigid result back into the spherical state (elevation inside +/-90 deg, the rest carried as roll), then
    // let `apply()` commit it: the commit also keeps a parallel picture's eye outside the content (a clipping rule).
    syncFromCamera();
    apply();
}

void OrbitCameraManipulator::look(double deltaYaw, double deltaPitch)
{
    Camera* cam = camera_;
    if (cam == nullptr) {
        return;
    }
    if (std::abs(deltaYaw) < 1e-12 && std::abs(deltaPitch) < 1e-12) {
        return;
    }
    const Vec3d eye = cam->eye();
    Vec3d       fwd = (cam->target() - eye).normalized();
    Vec3d       up  = cam->up().normalized();
    if (fwd.length() < kTiny || up.length() < kTiny) {
        return;
    }
    // Yaw about the WORLD UP through the eye keeps the horizon level, which is what a look means in a Z-up world; the
    // camera up turns with it, so the pitch below is about the picture's own right axis. The eye does not move - only
    // the direction does - so the target follows at the same eye distance and the orbit state stays meaningful.
    fwd               = rotateAround(fwd, kWorldUp, deltaYaw);
    up                = rotateAround(up, kWorldUp, deltaYaw);
    const Vec3d right = fwd.cross(up).normalized();
    if (right.length() < kTiny) {
        return; // Looking along the world up: the pitch axis is undefined, so the step is refused rather than guessed.
    }
    fwd = rotateAround(fwd, right, deltaPitch);
    up  = rotateAround(up, right, deltaPitch).normalized();
    if (fwd.length() < kTiny || up.length() < kTiny) {
        return;
    }
    cam->lookAt(eye, eye + fwd * std::max(distance_, kTiny), up);
    syncFromCamera();
}

void OrbitCameraManipulator::setOrbitCenter(const Vec3d& center)
{
    center_ = center;
    apply();
}

Vec3d OrbitCameraManipulator::orbitCenter() const
{
    return center_;
}

double OrbitCameraManipulator::orbitDistance() const
{
    return distance_;
}

void OrbitCameraManipulator::setOrbitDistance(double distance)
{
    distance_ = std::max(distance, kTiny);
    apply();
}

void OrbitCameraManipulator::pan(double screenDx, double screenDy)
{
    Camera* cam = camera_;
    if (cam == nullptr) {
        return;
    }
    const double vh      = viewport_h_ > 0 ? static_cast<double>(viewport_h_) : 600.0;
    const Vec3d  eye     = cam->eye();
    const Vec3d  forward = (center_ - eye).normalized();
    if (forward.length() < kTiny) {
        return;
    }
    // The picture's own axes, with the camera's up first and the manipulator's own basis behind it: a camera whose
    // authored up is degenerate or parallel to the view (a case lookAt() resolves) would otherwise turn every pan into
    // a silent no-op, because a zero vector normalises to zero.
    Vec3d right = forward.cross(cam->up()).normalized();
    if (right.length() < kTiny) {
        right = forward.cross(viewUp(yaw_, pitch_)).normalized();
    }
    if (right.length() < kTiny) {
        right = forward.cross(kWorldUp).normalized();
    }
    if (right.length() < kTiny) {
        return;
    }
    const Vec3d up = right.cross(forward).normalized();

    double world_per_pixel = 0.0;
    if (const std::optional<Camera::OrthographicWindow> window = cam->orthographicWindow()) {
        // ONE SCALE, AND IT IS THE WINDOW: a parallel picture has no depth, so the eye-to-centre distance and the field
        // of view (which an orthographic camera does not have) must not enter here. The window's height over the
        // picture's pixel height is the whole answer, and it is exact for an authored off-centre window too.
        world_per_pixel = window->height() / vh;
    }
    else {
        const double tan_half = std::tan(*cam->fieldOfView() * kDegToRad * 0.5);
        const double depth    = anchor_on_ray_ ? std::max((anchor_ - eye).dot(forward), kTiny) : std::max(distance_, kTiny);
        world_per_pixel       = 2.0 * depth * tan_half / vh;
    }

    const Vec3d delta = (-right * screenDx + up * screenDy) * world_per_pixel;
    center_ += delta;
    apply();
}

void OrbitCameraManipulator::dolly(double factor)
{
    Camera* cam = camera_;
    if (cam == nullptr || !(factor > 0.0) || !std::isfinite(factor)) {
        return;
    }

    // A PARALLEL PICTURE IS ZOOMED BY ITS WINDOW, never by the eye: the eye's position along the view axis changes
    // nothing but clipping, so moving it here would be a change the user cannot see, and deriving the window from it
    // (what this class used to do) made a zoom-in impossible wherever the eye had to stay outside the content.
    if (cam->projectionType() == Camera::ProjectionType::Orthographic) {
        zoomOrthoWindow(factor);
        return;
    }

    const double d0 = distance_;
    // A picked anchor focuses the perspective zoom about itself (see zoomAboutAnchor); the plain dolly below is the
    // fallback whenever there is no anchor to pin, or the picked point is no longer a point of the picture.
    if (dolly_to_cursor_ && anchor_on_ray_ && zoomAboutAnchor(factor, orbitFloor())) {
        return;
    }

    // A plain dolly (the cursor is off the model, `dollyToCursor` is off, or the picked point is not in front of the
    // near plane): the factor multiplies the eye-to-centre distance about the orbit centre.
    const double d1 = clampDistance(d0 * factor);
    if (std::abs(d1 - d0) < 1e-9) {
        return;
    }
    distance_ = d1;
    apply();
}

bool OrbitCameraManipulator::zoomAboutAnchor(const double factor, const double floor)
{
    Camera*      cam     = camera_;
    const Vec3d  eye     = cam->eye();
    const Vec3d  forward = (center_ - eye).normalized();
    if (forward.length() < kTiny) {
        return false;
    }
    const double pz = (anchor_ - eye).dot(forward);
    // THE PICKED POINT IS THE ZOOM'S FOCUS while it is a point of the picture - in front of the near plane after the
    // step (`pz * factor`). Its pixel stays and its depth scales by the factor, so one notch magnifies what the
    // cursor names by the same factor at every depth, whatever else the scene holds, and the eye scales about it:
    // advancing towards it on a zoom-in, retreating on a zoom-out.
    if (!(pz * factor > cam->nearPlane())) {
        // The step would carry the picked point into the near plane - the zoom has reached the surface it aimed at:
        // the pin drops and the caller's plain dolly moves the eye along the view axis THROUGH that surface (the
        // orbit centre lies behind it, at the gap kept below). The wheel is never stopped by a surface; the next
        // event picks whatever is in front of the eye again.
        return false;
    }
    // The orbit centre keeps the depth gap it has BEHIND the picked point's plane: that gap is the room the eye flies
    // through when the pin drops. A centre IN FRONT of the picked point scales with the eye about the point,
    // converging on it - otherwise the eye would reach the centre before the point it aimed at.
    const double d0          = distance_;
    const double gap         = d0 - pz;
    const auto   distance_at = [&](const double scale) { return gap >= 0.0 ? scale * pz + gap : scale * d0; };
    double       scale       = factor;
    double       d1          = distance_at(scale);
    if (d1 < floor) {
        // The minimum orbit distance: shrink the step so the zoom ends on the floor.
        scale = gap >= 0.0 ? (floor - gap) / pz : floor / d0;
        d1    = distance_at(scale);
    }
    if (std::abs(scale - 1.0) < 1e-9) {
        return true; // already on the floor: the step is consumed with nothing to change
    }
    // The eye scales about the anchor; the centre takes the new orbit distance on the new view axis.
    center_   = anchor_ + (eye - anchor_) * scale + forward * d1;
    distance_ = d1;
    apply();
    return true;
}

void OrbitCameraManipulator::moveForward(double distance)
{
    Camera* cam = camera_;
    if (cam == nullptr) {
        return;
    }
    const Vec3d forward = (cam->target() - cam->eye()).normalized();
    cam->lookAt(cam->eye() + forward * distance, cam->target() + forward * distance, cam->up());
    syncFromCamera();
}

void OrbitCameraManipulator::moveRight(double distance)
{
    Camera* cam = camera_;
    if (cam == nullptr) {
        return;
    }
    const Vec3d forward = (cam->target() - cam->eye()).normalized();
    const Vec3d right   = forward.cross(cam->up()).normalized();
    cam->lookAt(cam->eye() + right * distance, cam->target() + right * distance, cam->up());
    syncFromCamera();
}

void OrbitCameraManipulator::moveUp(double distance)
{
    Camera* cam = camera_;
    if (cam == nullptr) {
        return;
    }
    cam->lookAt(cam->eye() + cam->up() * distance, cam->target() + cam->up() * distance, cam->up());
    syncFromCamera();
}

bool OrbitCameraManipulator::fitToScreen()
{
    Camera* cam = camera_;
    if (cam == nullptr || scene_ == nullptr) {
        return false;
    }
    return fitToBox(scene_->boundingBox());
}

bool OrbitCameraManipulator::fitToBox(const vn::geom::spatial::Aabbd& bounds)
{
    Camera* cam = camera_;
    if (cam == nullptr) {
        return false;
    }
    if (!bounds.isValid()) {
        return false;
    }
    const vn::math::Point3d centre_p = bounds.center();
    const Vec3d             centre(centre_p.x, centre_p.y, centre_p.z);
    const Vec3d             size = bounds.size();
    // Bounding-sphere radius around the box centre.
    const double radius          = std::max((size * 0.5).length(), 1e-9);

    center_             = centre;
    const double aspect = std::max(viewportAspect(), 1e-3);
    const double margin = 1.15;

    // The EYE is placed the same way for both projections - far enough that the content sits between the clip planes -
    // but only a perspective picture reads that distance as a SCALE. A parallel picture is fitted by its window below.
    if (cam->projectionType() == Camera::ProjectionType::Orthographic) {
        distance_ = radius * 2.0 + margin;
    }
    else {
        const double fov_rad         = *cam->fieldOfView() * kDegToRad;
        const double tan_half        = std::tan(fov_rad * 0.5);
        const double vertical_half   = fov_rad * 0.5;
        const double horizontal_half = std::atan(tan_half * aspect);
        const double half_angle      = std::min(vertical_half, horizontal_half);
        const double sin_half        = std::sin(half_angle);
        distance_                    = std::max(radius * margin / std::max(sin_half, 1e-6), radius * 1.05);
    }
    distance_               = clampDistance(distance_);
    // The camera's clip planes belong to the content as much as the distance does: the default 0.1..1000 frustum
    // stops at the unit scale, so a millimetre-scale model - and the distance a fit gives it - would sit entirely
    // behind the far plane. The range comes from the one rule `clipRangeFor()` states for the fit and the gestures.
    const ClipRange clip = clipRangeFor(distance_);
    if (cam->projectionType() == Camera::ProjectionType::Orthographic) {
        // The window is the picture, so the fit sizes the WINDOW: one height that covers the bounding sphere in both
        // dimensions (the tighter axis decides), because a parallel picture's extent is what shows the content.
        const double height = 2.0 * radius * margin / std::min(1.0, aspect);
        const double width  = height * aspect;
        cam->setOrthographic(-width * 0.5, width * 0.5, -height * 0.5, height * 0.5, clip.near_plane, clip.far_plane);
    }
    else {
        cam->setPerspective(*cam->fieldOfView(), clip.near_plane, clip.far_plane);
    }
    // FRAMING IS NOT A VIEW CHANGE: the centre and the distance are the fit's business, the camera's direction and up
    // are the user's. A trackball's roll is the view it left behind, so `home()` - not a fit - is what levels it.
    apply();
    return true;
}

void OrbitCameraManipulator::home()
{
    center_   = home_center_;
    distance_ = home_distance_;
    yaw_      = home_yaw_;
    pitch_    = home_pitch_;
    roll_     = home_roll_;
    apply();
}

bool OrbitCameraManipulator::orientTo(const ViewOrientation& orientation)
{
    if (camera_ == nullptr || !orientation.isValid()) {
        return false;
    }

    const Vec3d& direction = orientation.eye_direction;
    double       yaw       = 0.0;
    double       pitch     = 0.0;
    sphericalFromDirection(direction, yaw, pitch);
    if (std::hypot(direction.x, direction.y) <= 1e-6) {
        // At a world-up pole the azimuth comes from the requested up, keeping a top/bottom click from twisting the
        // picture by 180 degrees.
        yaw = poleAzimuthYaw(direction, orientation.up);
    }

    yaw_   = yaw;
    pitch_ = pitch;
    roll_  = rollTowardUp(direction, yaw, pitch, orientation.up);
    apply();
    return true;
}

void OrbitCameraManipulator::setDollyToCursor(bool enabled)
{
    dolly_to_cursor_ = enabled;
}

bool OrbitCameraManipulator::dollyToCursor() const
{
    return dolly_to_cursor_;
}

void OrbitCameraManipulator::setMinOrbitDistance(double distance)
{
    min_orbit_distance_ = distance;
}

double OrbitCameraManipulator::minOrbitDistance() const
{
    return min_orbit_distance_;
}

void OrbitCameraManipulator::setScene(rptr<Scene> scene)
{
    scene_ = scene;
}

rptr<Scene> OrbitCameraManipulator::scene() const
{
    return scene_;
}

std::optional<Vec3d> OrbitCameraManipulator::pickAt(double screenX, double screenY) const
{
    if (scene_ == nullptr || camera_ == nullptr) {
        return std::nullopt;
    }
    Vec3d origin;
    Vec3d direction;
    makeScreenRay(screenX, screenY, origin, direction);
    RayIntersectionResult result = RayIntersection::intersectScene(vn::geom::spatial::Rayd(vn::math::Point3d(origin.x, origin.y, origin.z), direction), scene_);
    if (!result.hit) {
        return std::nullopt;
    }
    return result.point;
}

bool OrbitCameraManipulator::setCenterFromScreen(double screenX, double screenY)
{
    bool        on_ray = false;
    const Vec3d anchor = resolveAnchor(screenX, screenY, on_ray);
    aimCenterAt(anchor);
    return on_ray;
}

void OrbitCameraManipulator::apply()
{
    Camera* cam = camera_;
    if (cam == nullptr) {
        return;
    }
    pitch_ = std::clamp(pitch_, -kMaxElevationRad, kMaxElevationRad);
    if (cam->projectionType() == Camera::ProjectionType::Orthographic) {
        // A parallel picture has no eye depth to speak of: keeping the eye outside the content is a CLIPPING placement
        // (geometry between the eye and the near plane is cut), so it may move the eye freely - it must never reach
        // the window, which is the picture.
        clampEyeOutsideBounds();
    }
    distance_ = clampDistance(distance_);

    if (cam->projectionType() == Camera::ProjectionType::Perspective) {
        // THE CLIP RANGE FOLLOWS THE VIEW SCALE (see `clipRangeFor`): what a zoom-in approaches stays in front of the
        // near plane at every depth, and the far plane never moves nearer than it already is, so looking further out
        // keeps the content covered. A parallel picture's clip range and window are its own: the window IS the
        // picture and is written only by a zoom, a resize or a fit.
        const ClipRange clip      = clipRangeFor(distance_);
        const double    far_plane = std::max(cam->farPlane(), clip.far_plane);
        // An unbounded zoom-out can push the distance past a finite frustum (a camera that refused the numbers would
        // throw out of a gesture): such a view has no clip range to state, so the camera keeps its own.
        if (std::isfinite(clip.near_plane) && std::isfinite(far_plane) && far_plane > clip.near_plane) {
            cam->setPerspective(*cam->fieldOfView(), clip.near_plane, far_plane);
        }
    }

    // Unit direction from the orbit centre towards the eye.
    const Vec3d dir = eyeDirection(yaw_, pitch_);
    const Vec3d eye = center_ + dir * distance_;

    // Level no-roll up, then any accumulated roll about the view axis (a host
    // may hand over a rolled camera; pan / zoom / fit / home keep it, while the
    // turntable drag is what levels it).
    Vec3d up = viewUp(yaw_, pitch_);
    if (std::abs(roll_) > 1e-9) {
        const Vec3d view_fwd = (center_ - eye).normalized();
        up                   = rotateAround(up, view_fwd, roll_);
    }
    cam->lookAt(eye, center_, up);
    // The projection's SCALE is the CAMERA's: the field of view and the orthographic window (its picture's extent) are
    // written only where the user asks for them to change (a zoom, a resize that reshapes it, fitToScreen), never
    // from the viewpoint state - only the perspective clip range follows the orbit distance above. That is what lets
    // an authored off-centre orthographic window survive a gesture.
}

void OrbitCameraManipulator::onMousePress(const vn::windowing::MouseEvent& event)
{
    last_x_ = event.x;
    last_y_ = event.y;

    switch (event.button) {
    case vn::windowing::MouseButton::Left: drag_ = CameraManipulator::DragAction::Rotate; break;
    case vn::windowing::MouseButton::Middle:
    case vn::windowing::MouseButton::Right: drag_ = CameraManipulator::DragAction::Pan; break;
    default: drag_ = CameraManipulator::DragAction::None; break;
    }

    // Resolve the interaction anchor: the picked model point under the cursor,
    // falling back to the scene bounding-box centre or the world origin. It is
    // the rotate pivot (the whole rig turns rigidly about it, so the grabbed
    // point stays pinned under the cursor) and the pan / zoom depth reference.
    // The anchor is not applied on press, so a press never moves the camera.
    anchor_ = resolveAnchor(event.x, event.y, anchor_on_ray_);
}

void OrbitCameraManipulator::onMouseMove(const vn::windowing::MouseEvent& event)
{
    const double dx = event.x - last_x_;
    const double dy = event.y - last_y_;
    last_x_         = event.x;
    last_y_         = event.y;

    switch (drag_) {
    case CameraManipulator::DragAction::Rotate:
        // ONE ROTATE GESTURE PER MODE, in one exhaustive switch: a new Mode cannot silently fall into the turntable.
        switch (mode_) {
        case Mode::FirstPerson:
            // A first-person look turns ABOUT THE EYE: the eye must not travel an arc of the orbit radius while the
            // user looks (that is what orbit() does, and it is not a look).
            lookRotate(dx, dy);
            break;
        case Mode::Trackball:
            // A Trackball turns the rig rigidly about the press anchor in the picture's own frame, so the grabbed
            // point stays pinned while the up is carried and the view may roll and cross the pole (see trackballDrag()).
            trackballDrag(dx, dy);
            break;
        case Mode::Orbit:
            // The Orbit drag is a TURNTABLE about the press anchor: the grabbed point stays pinned, the horizon stays
            // level, the view never rolls, and a horizontal drag can never reverse (see orbitDrag()).
            orbitDrag(dx, dy);
            break;
        }
        break;
    case CameraManipulator::DragAction::Pan: pan(dx, dy); break;
    default: break;
    }
}

void OrbitCameraManipulator::onMouseRelease(const vn::windowing::MouseEvent& event)
{
    (void)event;
    drag_ = CameraManipulator::DragAction::None;
}

void OrbitCameraManipulator::onScroll(const vn::windowing::ScrollEvent& event)
{
    Camera* cam = camera_;
    if (cam == nullptr || std::abs(event.deltaY) < 1e-6) {
        return;
    }
    // THE WHEEL IS ONE ZOOM, and `dolly()` is that operation: the event picks the point it aims at and states a
    // direction; the factor per notch, the anchor policy (`setDollyToCursor`) and the projection's own scale all live
    // in the one implementation. A positive deltaY is the wheel turned away from the user (the window's convention)
    // and zooms in, which is the direction this manipulator has always shown.
    anchor_ = resolveAnchor(event.x, event.y, anchor_on_ray_);
    dolly(event.deltaY > 0.0 ? 1.0 / wheel_factor_ : wheel_factor_);
}

void OrbitCameraManipulator::onKeyDown(const vn::windowing::KeyEvent& event)
{
    if (event.code == vn::windowing::KeyCode::Home) {
        if (!fitToScreen()) {
            home();
        }
        return;
    }
    if (mode_ != Mode::FirstPerson) {
        return;
    }
    switch (event.code) {
    case vn::windowing::KeyCode::W: moveForward(move_step_); break;
    case vn::windowing::KeyCode::S: moveForward(-move_step_); break;
    case vn::windowing::KeyCode::A: moveRight(-move_step_); break;
    case vn::windowing::KeyCode::D: moveRight(move_step_); break;
    case vn::windowing::KeyCode::E: moveUp(move_step_); break;
    case vn::windowing::KeyCode::Q: moveUp(-move_step_); break;
    // The arrows LOOK, through the one look verb the left-drag reaches. They used to call `orbit()` - the turntable's
    // verb - so the keyboard carried the eye round an arc of the orbit radius while the drag in the same mode turned
    // about it: one mode, two pictures of "look".
    case vn::windowing::KeyCode::Left: look(rotate_step_, 0.0); break;
    case vn::windowing::KeyCode::Right: look(-rotate_step_, 0.0); break;
    case vn::windowing::KeyCode::Up: look(0.0, rotate_step_); break;
    case vn::windowing::KeyCode::Down: look(0.0, -rotate_step_); break;
    default: break;
    }
}

void OrbitCameraManipulator::onKeyUp(const vn::windowing::KeyEvent& event)
{
    (void)event;
    // Movement is event-driven per key press; nothing to track on release.
}

void OrbitCameraManipulator::onResize(const vn::windowing::ResizeEvent& event)
{
    if (event.width <= 0 || event.height <= 0) {
        return;
    }
    viewport_w_ = event.width;
    viewport_h_ = event.height;
    Camera* cam = camera_;
    if (cam == nullptr) {
        return;
    }
    // The camera already holds the shape of its picture (see Camera): the view that owns it pushes the pane's shape
    // there and calls this with the same rectangle, so what onResize keeps is the PIXEL extent the interaction math
    // needs (gains per pixel, the pointer's default centre), not a second copy of the aspect (see viewportAspect).
    // A parallel picture is the exception that proves the rule: its window IS the picture, so a new shape has to reach
    // the window - and only the SHAPE does, because the height is the scale the user zoomed to.
    if (cam->projectionType() == Camera::ProjectionType::Orthographic) {
        fitOrthoWindowToAspect();
    }
}

void OrbitCameraManipulator::makeScreenRay(double screenX, double screenY, Vec3d& origin, Vec3d& direction) const
{
    Camera* cam = camera_;
    origin      = cam != nullptr ? cam->eye() : Vec3d();
    direction   = Vec3d(0.0, 0.0, -1.0);
    if (cam == nullptr && !presented_camera_.has_value()) {
        return;
    }
    const double w = viewport_w_ > 0 ? static_cast<double>(viewport_w_) : 1.0;
    const double h = viewport_h_ > 0 ? static_cast<double>(viewport_h_) : 1.0;
    // A POINTER NAMES A PIXEL, NOT A CORNER: the position a window reports is the pixel's INDEX and
    // the picture is normalised 0..1 across its extent, so the index's centre sits half a pixel further along. Without
    // the half the ray is biased up-left by half a texel everywhere, which a pick at a silhouette answers from the
    // wrong side. The picture's own centre is therefore (w/2 - 0.5, h/2 - 0.5) in this spelling.
    const double picture_x = (screenX + 0.5) / w;
    const double picture_y = (screenY + 0.5) / h;
    // THE PICTURE THE USER IS AIMING AT, when the host says it is not the live camera (design N17): the camera may have
    // moved since the frame that is on screen was answered, and a pick that used the new pose would resolve an anchor
    // or a selection off by exactly that much. With nothing set (inline mode, a still picture) this is the live camera,
    // as it has always been.
    if (presented_camera_.has_value()) {
        if (const std::optional<vn::geom::spatial::Rayd> ray = presented_camera_->screenRay(Vec2d(picture_x, picture_y));
            ray.has_value()) {
            origin    = Vec3d(ray->origin.x, ray->origin.y, ray->origin.z);
            direction = Vec3d(ray->direction.x, ray->direction.y, ray->direction.z);
            return;
        }
    }
    if (cam == nullptr) {
        return;
    }
    const vn::geom::spatial::Rayd ray = cam->screenToWorldRay(Vec2d(picture_x, picture_y));
    origin                       = Vec3d(ray.origin.x, ray.origin.y, ray.origin.z);
    direction                    = ray.direction;
}

Vec3d OrbitCameraManipulator::resolveAnchor(double screenX, double screenY, bool& onRay) const
{
    onRay = false;
    if (const std::optional<Vec3d> hit = pickAt(screenX, screenY); hit.has_value()) {
        onRay = true;
        return *hit;
    }
    if (scene_ != nullptr) {
        const Aabbd bounds = scene_->boundingBox();
        if (bounds.isValid()) {
            const vn::math::Point3d centre_p = bounds.center();
            return Vec3d(centre_p.x, centre_p.y, centre_p.z);
        }
    }
    return Vec3d(0.0, 0.0, 0.0);
}

void OrbitCameraManipulator::aimCenterAt(const Vec3d& point)
{
    Camera* cam = camera_;
    if (cam == nullptr) {
        return;
    }
    const Vec3d  eye    = cam->eye();
    const Vec3d  offset = eye - point;
    const double d      = offset.length();
    if (d < 1e-9) {
        return;
    }
    center_   = point;
    distance_ = clampDistance(d);
    sphericalFromDirection(offset / d, yaw_, pitch_);
    apply();
}

void OrbitCameraManipulator::orbitDrag(double screenDx, double screenDy)
{
    if (std::abs(screenDx) < 1e-12 && std::abs(screenDy) < 1e-12) {
        return;
    }

    // The drag's share of a turntable is only this: pixels become angles (a
    // right drag turns the eye to the picture's left, a down drag lifts it).
    // The turning itself is `orbitAbout()` about the press anchor, so the
    // grabbed point stays pinned under the cursor while the horizon stays
    // level and the elevation stays clamped.
    orbitAbout(anchor_, screenDx * drag_sensitivity_, screenDy * drag_sensitivity_);
}

void OrbitCameraManipulator::trackballDrag(double screenDx, double screenDy)
{
    if (std::abs(screenDx) < 1e-12 && std::abs(screenDy) < 1e-12) {
        return;
    }

    // The drag's share of a trackball is only this: pixels become angles with the signs the drag means (a right drag
    // turns the picture right, a down drag turns it down). The turning itself is `tumbleAbout()` about the press
    // anchor, so the grabbed point stays pinned while the picture may roll and cross the pole.
    tumbleAbout(anchor_, screenDx * drag_sensitivity_, screenDy * drag_sensitivity_);
}

void OrbitCameraManipulator::lookRotate(double screenDx, double screenDy)
{
    // The drag's share of a look is only this: pixels become angles (a drag to the right turns the view right, a drag
    // up looks up). The turning itself is `look()`, which the arrow keys reach too - one look, two devices.
    look(-screenDx * drag_sensitivity_, -screenDy * drag_sensitivity_);
}

void OrbitCameraManipulator::syncFromCamera()
{
    Camera* cam = camera_;
    if (cam == nullptr) {
        return;
    }
    const Vec3d eye     = cam->eye();
    center_             = cam->target();
    const Vec3d  offset = eye - center_;
    const double d      = offset.length();
    if (d > 1e-9) {
        distance_       = d;
        const Vec3d dir = offset / d;
        double      yaw = 0.0;
        sphericalFromDirection(dir, yaw, pitch_);
        // Near a pole the azimuth is ill defined, but the picture's up still carries it: reading the yaw from the up
        // keeps a top view's orientation (the default camera looks straight down with up +Y) instead of imposing the
        // yaw=0 frame and turning the picture 180 degrees.
        const Vec3d cam_up = cam->up().normalized();
        if (std::hypot(dir.x, dir.y) > 1e-4) {
            yaw_ = yaw;
        }
        else if (std::hypot(cam_up.x, cam_up.y) > 1e-9) {
            yaw_ = poleAzimuthYaw(dir, cam_up);
        }
        roll_ = rollTowardUp(dir, yaw_, pitch_, cam_up);
    }
}

void OrbitCameraManipulator::clampEyeOutsideBounds()
{
    Camera* cam = camera_;
    if (cam == nullptr || scene_ == nullptr) {
        return;
    }
    const Aabbd bounds = scene_->boundingBox();
    if (!bounds.isValid()) {
        return;
    }
    const Vec3d dir = eyeDirection(yaw_, pitch_);

    // Slab ray from the orbit centre along the eye direction: the eye must
    // stay outside the box, so it may not sit between the entry and exit.
    double t_min = -std::numeric_limits<double>::max();
    double t_max = std::numeric_limits<double>::max();
    for (int axis = 0; axis < 3; ++axis) {
        const double d  = axis == 0 ? dir.x : (axis == 1 ? dir.y : dir.z);
        const double o  = axis == 0 ? center_.x : (axis == 1 ? center_.y : center_.z);
        const double lo = axis == 0 ? bounds.min().x : (axis == 1 ? bounds.min().y : bounds.min().z);
        const double hi = axis == 0 ? bounds.max().x : (axis == 1 ? bounds.max().y : bounds.max().z);
        if (std::abs(d) < 1e-12) {
            if (o < lo || o > hi) {
                return; // Parallel to the slab and outside: the ray misses the box.
            }
        }
        else {
            double t1 = (lo - o) / d;
            double t2 = (hi - o) / d;
            if (t1 > t2) {
                std::swap(t1, t2);
            }
            t_min = std::max(t_min, t1);
            t_max = std::min(t_max, t2);
        }
    }
    // Clamp only when the current distance would place the eye inside the box.
    if (distance_ >= t_min && distance_ <= t_max && t_max < std::numeric_limits<double>::max()) {
        distance_ = t_max * 1.02 + 1e-6;
    }
}

double OrbitCameraManipulator::orbitFloor() const noexcept
{
    return min_orbit_distance_ > 0.0 ? min_orbit_distance_ : kDefaultOrbitFloor;
}

double OrbitCameraManipulator::clampDistance(double distance) const
{
    return std::max(distance, orbitFloor());
}

void OrbitCameraManipulator::fitOrthoWindowToAspect()
{
    Camera* cam = camera_;
    if (cam == nullptr) {
        return;
    }
    const std::optional<Camera::OrthographicWindow> window = cam->orthographicWindow();
    if (!window.has_value()) {
        return;
    }
    // The HEIGHT is the picture's scale - it is what a zoom changes - so a new shape changes only the width and keeps
    // the window's own centre: an off-centre window (a tiled view, one eye of a stereo pair) stays off-centre.
    const double height = window->height();
    if (!(height > 0.0)) {
        return;
    }
    const double centre_x = 0.5 * (window->left + window->right);
    const double centre_y = 0.5 * (window->bottom + window->top);
    const double width    = height * viewportAspect();
    cam->setOrthographic(centre_x - 0.5 * width, centre_x + 0.5 * width, centre_y - 0.5 * height, centre_y + 0.5 * height, cam->nearPlane(), cam->farPlane());
}

void OrbitCameraManipulator::zoomOrthoWindow(double factor)
{
    Camera* cam = camera_;
    if (cam == nullptr) {
        return;
    }
    const std::optional<Camera::OrthographicWindow> window = cam->orthographicWindow();
    if (!window.has_value()) {
        return;
    }
    double left   = window->left * factor;
    double right  = window->right * factor;
    double bottom = window->bottom * factor;
    double top    = window->top * factor;
    // A window with no extent has no inverse (the projection divides by it), so a scale that would collapse it is
    // refused instead of passed on. Precision, not a limit: fp64 carries about fifteen decades of it.
    if (!(top - bottom > 0.0) || !(right - left > 0.0) || !std::isfinite(top) || !std::isfinite(right)) {
        return;
    }
    // Pin the picked point: scaling the window about the camera's own axis moves every picture position except the
    // axis itself, so the window slides by exactly the amount that keeps the anchor where it was. The identity is
    // left' = factor * left + x * (1 - factor) for the anchor's view-space x, and the same for the vertical pair.
    if (dolly_to_cursor_ && anchor_on_ray_) {
        const Vec3d eye = cam->eye();
        const Vec3d fwd = (center_ - eye).normalized();
        if (fwd.length() >= kTiny) {
            const Vec3d right_axis = fwd.cross(cam->up()).normalized();
            const Vec3d up_axis    = right_axis.cross(fwd).normalized();
            if (right_axis.length() >= kTiny && up_axis.length() >= kTiny) {
                const Vec3d  offset  = anchor_ - eye;
                const double slide_x = offset.dot(right_axis) * (1.0 - factor);
                const double slide_y = offset.dot(up_axis) * (1.0 - factor);
                left += slide_x;
                right += slide_x;
                bottom += slide_y;
                top += slide_y;
            }
        }
    }
    cam->setOrthographic(left, right, bottom, top, cam->nearPlane(), cam->farPlane());
}

double OrbitCameraManipulator::viewportAspect() const
{
    // The shape of the picture the interaction works in. Under ONE CAMERA, ONE PICTURE SHAPE (see Camera) that is the
    // CAMERA's own aspect: the same number the projection is built with, the culling uses and the picking ray
    // (Camera::screenToWorldRay) follows - so orbit gains, framing and the orthographic window cannot disagree with
    // what the user is pointing at. A manipulator with no camera has nothing to draw through, and falls back to the
    // rectangle it was last resized to, which is all it has (guarded: an unlaid-out viewport must not divide by
    // zero or produce a degenerate frustum).
    if (camera_ != nullptr) {
        return camera_->aspect();
    }
    if (viewport_w_ <= 0 || viewport_h_ <= 0) {
        return 1.0;
    }
    return std::max(static_cast<double>(viewport_w_) / static_cast<double>(viewport_h_), 1e-6);
}

VN_GRAPHICS_NS_END
