#pragma once

#include <cmath>

#include <vine/String.hpp>
#include <vine/intrusive_ptr.hpp>
#include <vine/math/Isometry3.hpp>
#include <vine/math/Point3.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/models/Box.hpp>
#include <vine/models/Cylinder.hpp>
#include <vine/models/Sphere.hpp>
#include <vine/robotics/workcell/Collision.hpp>
#include <robotstudio/kit/CollisionEdit.hpp>

/**
 * @brief The kit's private half of a collision body: the spec's validation, its shape and its placement.
 *
 * @details
 * - ONE RULE FOR TWO OWNERS: a device link and a scene rigid object are both `IRigidBody`, so the
 *   device edit (`DeviceEdit.cpp`) and the scene edit (`SceneEdit.cpp`) build a body here instead of each spelling
 *   "which dimensions must be positive, how a primitive is made, how its placement is composed" (`G1`).
 * - The pose composition is the one a joint's fixed transform uses, so a body and a joint cannot read the same
 *   millimetre/degree vectors differently (`G6`).
 * - Nothing here is installed in the SDK: this header sits beside the kit's sources, not under `sdk/`, because it is
 *   the two edits' shared body, not a capability a consumer states.
 */
namespace robotstudio::kit::detail
{

/// The conversion between the UI's degrees and the model's radians.
inline constexpr double kDegToRad = 3.14159265358979323846 / 180.0;

/// The tolerance used to compare two poses (millimetres and unit quaternions).
inline constexpr double kPoseEpsilon = 1.0e-9;

/**
 * @brief Whether a value is finite.
 *
 * @param value The value to check.
 * @return true when the value is neither infinite nor NaN.
 */
inline bool isFinite(double value)
{
    return std::isfinite(value);
}

/**
 * @brief Whether every component of a vector is finite.
 *
 * @param value The vector to check.
 * @return true when no component is infinite or NaN.
 */
inline bool isFinite(const vn::math::Vec3d& value)
{
    return isFinite(value.x) && isFinite(value.y) && isFinite(value.z);
}

/**
 * @brief Composes a transform from an offset and an extrinsic-XYZ rotation.
 *
 * @param offset   Translation in millimetres.
 * @param rotation Rotation in degrees, extrinsic XYZ (X applied first).
 * @return The transform.
 */
inline vn::math::Isometry3d poseTransform(const vn::math::Vec3d& offset, const vn::math::Vec3d& rotation)
{
    vn::math::Isometry3d pose;
    pose.preRotate(vn::math::Vec3d::unitX(), rotation.x * kDegToRad);
    pose.preRotate(vn::math::Vec3d::unitY(), rotation.y * kDegToRad);
    pose.preRotate(vn::math::Vec3d::unitZ(), rotation.z * kDegToRad);
    pose.translation = vn::math::Point3d(offset.x, offset.y, offset.z);
    return pose;
}

/**
 * @brief Decomposes a transform into its extrinsic-XYZ rotation, in degrees.
 *
 * @details
 * - `R = Rz * Ry * Rx` (the UI's X / Y / Z fields, applied X first), so the matrix's first column gives `Ry` and the
 *   first two columns give `Rx` / `Rz`. When `cos(Ry)` vanishes the two rotations are not separable; the answer keeps
 *   `Rz` at zero and states the same rotation (`G4`).
 *
 * @param pose The transform to decompose.
 * @return The rotation as X / Y / Z degrees.
 */
inline vn::math::Vec3d rotationOfPose(const vn::math::Isometry3d& pose)
{
    const vn::math::Vec3d first  = pose.axisX();
    const vn::math::Vec3d second = pose.axisY();
    const vn::math::Vec3d third  = pose.axisZ();

    const double cos_y = std::sqrt(first.x * first.x + first.y * first.y);
    if (cos_y > kPoseEpsilon) {
        return { std::atan2(second.z, third.z) / kDegToRad, std::atan2(-first.z, cos_y) / kDegToRad,
                 std::atan2(first.y, first.x) / kDegToRad };
    }
    return { std::atan2(-third.y, second.y) / kDegToRad,
             (first.z < 0.0 ? 1.5707963267948966 : -1.5707963267948966) / kDegToRad, 0.0 };
}

/**
 * @brief Builds one collision body from a spec, or answers why it cannot.
 *
 * @details
 * - Only the dimensions the primitive reads have to be positive; the rest are ignored, exactly as the shape ignores
 *   them. A zero or negative extent is the one way a primitive becomes geometry no collision check can use.
 *
 * @param spec      The primitive and its placement.
 * @param collision Receives the body; unchanged when the function refuses.
 * @return An empty sentence on success, or why the spec cannot state a body.
 */
inline vn::String makeCollision(const CollisionSpec& spec, vn::robotics::workcell::Collision& collision)
{
    if (!isFinite(spec.size) || !isFinite(spec.offset) || !isFinite(spec.rotation)) {
        return vn::String(u8"the collision body is not a finite value");
    }
    const bool needs_y = spec.shape == CollisionShape::Box || spec.shape == CollisionShape::Cylinder;
    const bool needs_z = spec.shape == CollisionShape::Box;
    if (spec.size.x <= 0.0 || (needs_y && spec.size.y <= 0.0) || (needs_z && spec.size.z <= 0.0)) {
        return vn::String(u8"a collision body needs positive dimensions");
    }

    vn::intrusive_ptr<vn::models::Shape> shape;
    switch (spec.shape) {
        case CollisionShape::Cylinder:
            shape = vn::make_intrusive<vn::models::Cylinder>(static_cast<float>(spec.size.x),
                                                             static_cast<float>(spec.size.y));
            break;
        case CollisionShape::Sphere:
            shape = vn::make_intrusive<vn::models::Sphere>(static_cast<float>(spec.size.x));
            break;
        case CollisionShape::Box:
        default:
            shape = vn::make_intrusive<vn::models::Box>(static_cast<float>(spec.size.x), static_cast<float>(spec.size.y),
                                                        static_cast<float>(spec.size.z));
            break;
    }

    collision.setShape(shape);
    collision.setTf(poseTransform(spec.offset, spec.rotation));
    return {};
}

} // namespace robotstudio::kit::detail
