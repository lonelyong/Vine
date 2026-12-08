#pragma once

#include <cmath>
#include <cstdint>

#include <vine/String.hpp>
#include <vine/math/Isometry3.hpp>
#include <vine/math/Point3.hpp>
#include <vine/math/Vector3.hpp>
#include <robotstudio/kit/GeometryEdit.hpp>

/**
 * @brief The kit's private geometry helpers: pose composition and dimension validation.
 *
 * @details
 * - ONE POSE CONVENTION: `poseTransform()` is the one place offset millimetres + extrinsic-XYZ degrees become a `tf`,
 *   so a geometry and a joint cannot read the same numbers differently (`G6`).
 * - ONE DIMENSION RULE: `dimensionsPositive()` is what a primitive row's factory calls; the row states which
 *   components it reads, and a component it does not read is ignored exactly as the shape ignores it (`G1`).
 * - Nothing here is installed in the SDK: this header sits beside the kit's sources, not under `sdk/`, because it is
 *   the factories' shared half, not a capability a consumer states.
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
 * @brief Whether every dimension a row reads is finite and positive.
 *
 * @details
 * - Only the components the row states are checked; a component the shape does not read is ignored, exactly as the
 *   shape ignores it. A zero or negative extent is the one way a primitive becomes geometry no check can use.
 *
 * @param size       The full dimensions in millimetres.
 * @param dimensions The `kDimensionX` / `kDimensionY` / `kDimensionZ` bits the row reads.
 * @return true when the read components are finite and greater than zero.
 */
inline bool dimensionsPositive(const vn::math::Vec3d& size, std::uint8_t dimensions)
{
    if (!isFinite(size)) {
        return false;
    }
    if ((dimensions & kDimensionX) != 0u && size.x <= 0.0) {
        return false;
    }
    if ((dimensions & kDimensionY) != 0u && size.y <= 0.0) {
        return false;
    }
    if ((dimensions & kDimensionZ) != 0u && size.z <= 0.0) {
        return false;
    }
    return true;
}

} // namespace robotstudio::kit::detail
