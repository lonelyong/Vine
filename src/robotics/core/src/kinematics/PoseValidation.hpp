#pragma once

#include <vine/math/Isometry3.hpp>

VN_ROBOTICS_KINEMATICS_NS_BEGIN

namespace detail
{

/// Tolerance on |q|² - 1 for a quaternion describing a rigid rotation.
inline constexpr double kUnitQuaternionTolerance = 1e-6;

/**
 * @brief Checks that a pose is numerically finite and its rotation is a unit quaternion.
 *
 * @param pose The pose to inspect.
 * @return true when every component is finite and the rotation is unit length within kUnitQuaternionTolerance.
 */
inline bool isValidPose(const math::Isometry3d& pose)
{
    return pose.isFinite() && pose.rotation.isUnit(kUnitQuaternionTolerance);
}

} // namespace detail

VN_ROBOTICS_KINEMATICS_NS_END
