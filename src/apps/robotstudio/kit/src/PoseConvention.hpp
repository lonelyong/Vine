#pragma once

#include <cmath>

#include <vine/math/Isometry3.hpp>
#include <vine/math/Point3.hpp>
#include <vine/math/Vector3.hpp>
#include <robotstudio/kit/GeometryEdit.hpp>

/**
 * @brief The kit's one pose convention: six numbers in millimetres and extrinsic-XYZ degrees.
 *
 * @details
 * - ONE CONVENTION, THREE SUBJECTS: a joint's pose (`JointSpec`), a geometry's placement (`GeometryPlacement`) and a
 *   scene object's pose (`ObjectPose`) are the same six numbers in the same order of application, so this header is
 *   where they become a transform, become numbers again, and are compared - one spelling instead of three (`G6`).
 * - ITS OWN HEADER BECAUSE ITS SUBJECTS DIFFER: the geometry table's private half is `GeometryBuild.hpp`, and a scene
 *   placement reads no geometry table, so it must state the convention without depending on one (`G5`, `G12`).
 * - Nothing here is installed in the SDK: this header sits beside the kit's sources, not under `sdk/`, because it is
 *   the edits' shared half, not a capability a consumer states.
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
 * @brief Composes a transform from a placement: the inverse of `geometryPlacement()`.
 *
 * @details
 * - The overload exists so a caller that already holds the six numbers as one value states the conversion once, instead
 *   of unpacking the two vectors at every call site (`G4`).
 *
 * @param placement Translation in millimetres and an extrinsic-XYZ rotation in degrees.
 * @return The transform.
 */
inline vn::math::Isometry3d poseTransform(const GeometryPlacement& placement)
{
    return poseTransform(placement.offset_mm, placement.rotation_deg);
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
 * @brief Whether two transforms state the same pose.
 *
 * @details
 * - ONE EQUALITY RULE FOR EVERY EDIT THAT STATES A POSE: a joint edit and a scene object's placement both answer
 *   "changed" from a posed comparison, so they ask this one function instead of each spelling the tolerance again
 *   (`G1`). The translation and the three axes are compared, which is what an `Isometry3d` actually states.
 *
 * @param left  One transform.
 * @param right The other transform.
 * @return true when the translation and every rotation axis agree within `kPoseEpsilon`.
 */
inline bool samePose(const vn::math::Isometry3d& left, const vn::math::Isometry3d& right)
{
    return left.translation.isEqual(right.translation, kPoseEpsilon) &&
           left.axisX().isEqual(right.axisX(), kPoseEpsilon) && left.axisY().isEqual(right.axisY(), kPoseEpsilon) &&
           left.axisZ().isEqual(right.axisZ(), kPoseEpsilon);
}

} // namespace robotstudio::kit::detail
