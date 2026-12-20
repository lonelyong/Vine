#pragma once

#include <algorithm>
#include <cmath>

#include <vine/math/Math.hpp>
#include <vine/robotics/kinematics/DofInfo.hpp>

VN_ROBOTICS_KINEMATICS_NS_BEGIN

namespace detail
{

/// Distance a joint value may exceed a bound before it is rejected instead of clamped; also used as the
/// equivalence tolerance for whole-turn representatives.
inline constexpr double kJointLimitTolerance = 1e-6;

/**
 * @brief Finds the bounded representative of a periodic joint value.
 *
 * @details
 * - An unbounded joint (DofInfo::isBounded() == false) takes the value unchanged.
 * - A value already inside [lower, upper] is returned unchanged.
 * - Otherwise the k with q + 2πk inside [lower, upper] closest to zero is chosen, so a range that covers a full turn
 *   (or more) accepts an equivalent angle instead of failing at its boundary.
 * - If no whole-turn representative fits but q lies within tolerance of a bound, the bound itself is returned; a
 *   value outside by more than tolerance is rejected.
 *
 * @param q_raw The joint value to place in range.
 * @param dof The joint descriptor holding the bounds.
 * @param out Receives the in-range representative.
 * @param tolerance Distance a value may exceed a bound before it is rejected.
 * @return true when an in-range value was produced.
 */
inline bool equivalentInRange(double q_raw, const DofInfo& dof, double& out, double tolerance = kJointLimitTolerance)
{
    using namespace math;

    if (!dof.isBounded()) {
        out = q_raw;
        return true;
    }
    if (q_raw >= dof.lower && q_raw <= dof.upper) {
        out = q_raw;
        return true;
    }

    const double     two_pi = math::PI_TWO;
    const long long  k_min  = static_cast<long long>(std::ceil((dof.lower - q_raw) / two_pi));
    const long long  k_max  = static_cast<long long>(std::floor((dof.upper - q_raw) / two_pi));
    if (k_min <= k_max) {
        const long long k = std::clamp<long long>(0, k_min, k_max);
        out               = q_raw + static_cast<double>(k) * two_pi;
        return true;
    }

    if (q_raw < dof.lower && dof.lower - q_raw <= tolerance) {
        out = dof.lower;
        return true;
    }
    if (q_raw > dof.upper && q_raw - dof.upper <= tolerance) {
        out = dof.upper;
        return true;
    }
    return false;
}

/**
 * @brief Places an iterative step's joint value inside the joint bounds.
 *
 * @details
 * - A revolute joint is first matched to a whole-turn representative inside the bounds, so crossing a full-turn
 *   range's boundary continues through the equivalent angle rather than stopping at a false wall.
 * - A prismatic joint (and any value with no equivalent representative) is clamped to [lower, upper].
 * - An unbounded joint is returned unchanged.
 *
 * @param q_raw The joint value after the step.
 * @param dof The joint descriptor holding the bounds and type.
 * @param tolerance Tolerance passed to equivalentInRange().
 * @return The in-range joint value.
 */
inline double clampIntoRange(double q_raw, const DofInfo& dof, double tolerance = kJointLimitTolerance)
{
    if (!dof.isBounded()) {
        return q_raw;
    }
    double wrapped = q_raw;
    if (dof.type == DofType::RevoluteJoint && equivalentInRange(q_raw, dof, wrapped, tolerance)) {
        return wrapped;
    }
    return std::clamp(q_raw, dof.lower, dof.upper);
}

/**
 * @brief Selects the whole-turn representative of a solved angle nearest a reference that fits the bounds.
 *
 * @details
 * - Only revolute joints have whole-turn equivalents; a prismatic joint is returned unchanged.
 * - For an unbounded joint, the representative closest to the reference is returned (an angle can always be
 *   shifted by a full turn without changing the configuration).
 * - For a bounded joint, the representative inside [lower, upper] closest to the reference wins, so a joint whose
 *   range spans more than one turn reports the value nearest the seed instead of a whole turn away.
 * - When no representative fits the bounds (a solution accepted with joint-limit checking disabled), the value
 *   is returned unchanged.
 *
 * @param q The solved joint angle.
 * @param reference The seed value the representative should be closest to.
 * @param dof The joint descriptor holding the bounds.
 * @return The equivalent joint angle.
 */
inline double closestEquivalentInRange(double q, double reference, const DofInfo& dof)
{
    using namespace math;

    if (dof.type != DofType::RevoluteJoint) {
        return q;
    }

    const double base = reference + normalizeAngle(q - reference);
    if (!dof.isBounded()) {
        return base;
    }

    const double    two_pi = PI_TWO;
    const long long k_min  = static_cast<long long>(std::ceil((dof.lower - base) / two_pi));
    const long long k_max  = static_cast<long long>(std::floor((dof.upper - base) / two_pi));
    if (k_min > k_max) {
        return q;
    }
    const long long k = std::clamp<long long>(0, k_min, k_max);
    return base + static_cast<double>(k) * two_pi;
}

} // namespace detail

VN_ROBOTICS_KINEMATICS_NS_END
