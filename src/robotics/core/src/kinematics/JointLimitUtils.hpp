#pragma once

#include <algorithm>
#include <cmath>
#include <limits>

#include <vine/math/Math.hpp>
#include <vine/robotics/kinematics/DofInfo.hpp>

VN_ROBOTICS_KINEMATICS_NS_BEGIN

namespace detail
{

/// Distance a joint value may exceed a bound before it is rejected instead of clamped; also used as the
/// equivalence tolerance for whole-turn representatives.
inline constexpr double kJointLimitTolerance = 1e-6;

namespace periodic_detail
{

inline constexpr long double kTwoPi = 6.2831853071795864769252867665590057683943387987502L;
inline constexpr double      kFastReductionLimit = 1e6;
inline constexpr double      kEquivalentChordTol = 1e-8;

/// Reduces an angle to the principal value around 0 using the true 2π for large angles. The C library sin/cos
/// perform high-precision argument reduction, avoiding the phase drift of a rounded double 2π after ~1e15 turns.
inline long double principalRemainder(double angle)
{
    if (std::abs(angle) > kFastReductionLimit) {
        const double reduced = std::atan2(std::sin(angle), std::cos(angle));
        if (std::isfinite(reduced))
            return static_cast<long double>(reduced);
        return std::numeric_limits<double>::quiet_NaN();
    }
    return std::remainder(static_cast<long double>(angle), kTwoPi);
}

/// Verifies that a huge-angle candidate still describes the same point on the unit circle as the input, within
/// the accumulated rounding plus any intentional bound-snap allowance.
inline bool sameAngle(double a, double b, double allowed_difference = 0.0)
{
    if (std::abs(a) <= kFastReductionLimit && std::abs(b) <= kFastReductionLimit)
        return true;
    const double ds = std::sin(a) - std::sin(b);
    const double dc = std::cos(a) - std::cos(b);
    return std::isfinite(ds) && std::isfinite(dc)
           && std::hypot(ds, dc) <= kEquivalentChordTol + std::abs(allowed_difference);
}

} // namespace periodic_detail

/**
 * @brief Finds the bounded representative of a periodic joint value.
 *
 * @details
 * - An unbounded joint (DofInfo::isBounded() == false) takes the value unchanged.
 * - A value already inside [lower, upper] is returned unchanged.
 * - Otherwise the whole-turn representative q + 2πk inside [lower, upper] closest to q_raw is chosen: for
 *   q_raw > upper this is the largest in-range representative, for q_raw < lower the smallest one. This is the
 *   representative requiring the fewest whole turns into the range.
 * - If no representative fits strictly, one lying within @p tolerance of a bound is snapped to that exact bound;
 *   anything farther outside is rejected. The returned value is always inside [lower, upper].
 *
 * The periodic arithmetic is done after reducing q_raw modulo 2π and in long double, both to make the common
 * full-turn boundary case insensitive to the last-bit rounding of q_raw + k·2π and to avoid integer overflow when a
 * caller passes a very large finite angle.
 *
 * @param q_raw The joint value to place in range.
 * @param dof The joint descriptor holding the bounds.
 * @param out Receives the in-range representative.
 * @param tolerance Distance a value may exceed a bound before it is rejected.
 * @return true when an in-range value was produced.
 */
inline bool equivalentInRange(double q_raw, const DofInfo& dof, double& out, double tolerance = kJointLimitTolerance)
{
    if (!std::isfinite(q_raw) || !std::isfinite(dof.lower) || !std::isfinite(dof.upper)
        || !std::isfinite(tolerance) || tolerance < 0.0)
        return false;
    if (!dof.isBounded()) {
        out = q_raw;
        return true;
    }

    const double lower = dof.lower;
    const double upper = dof.upper;
    if (q_raw >= lower && q_raw <= upper) {
        out = q_raw;
        return true;
    }

    const long double period = periodic_detail::kTwoPi;
    const long double lo     = static_cast<long double>(lower);
    const long double hi     = static_cast<long double>(upper);
    const long double tol    = static_cast<long double>(tolerance);
    const long double q_mod  = periodic_detail::principalRemainder(q_raw);
    if (!std::isfinite(q_mod))
        return false;

    // q_raw + 2πk is the lattice q_mod + m·period. m_min/m_max are the integer indices whose representative is
    // inside the exact bounds. q_mod = q_raw (mod period), so no large k is ever formed or cast to an integer type.
    const long double m_min = std::ceil((lo - q_mod) / period);
    const long double m_max = std::floor((hi - q_mod) / period);

    auto emit = [&](long double m, long double allowed_tolerance) -> bool {
        const long double candidate_ld = q_mod + m * period;
        if (!std::isfinite(candidate_ld))
            return false;
        const double candidate = static_cast<double>(candidate_ld);
        if (!std::isfinite(candidate))
            return false;

        double emitted = 0.0;
        if (candidate_ld >= lo && candidate_ld <= hi) {
            if (candidate >= lower && candidate <= upper)
                emitted = candidate;
            else
                emitted = candidate < lower ? lower : upper; // double cast crossed a bound by half an ulp
        }
        else if (candidate_ld < lo) {
            if (lo - candidate_ld > allowed_tolerance)
                return false;
            emitted = lower;
        }
        else {
            if (candidate_ld - hi > allowed_tolerance)
                return false;
            emitted = upper;
        }
        if (!periodic_detail::sameAngle(q_raw, emitted, static_cast<double>(allowed_tolerance)))
            return false;
        out = emitted;
        return true;
    };

    if (m_min <= m_max) {
        // q_raw is outside the bounds here (the in-range case returned above): for q_raw > upper the largest
        // representative is the nearest one from below; for q_raw < lower the smallest is nearest from above.
        const long double m = (q_raw > upper) ? m_max : m_min;
        return emit(m, 0.0L);
    }

    // No representative lies strictly inside the bounds. Allow a representative within tolerance of a bound and
    // snap it onto that exact bound, preserving the C9 contract that a returned solution lies in [lower, upper].
    const long double relaxed_min = std::ceil((lo - tol - q_mod) / period);
    const long double relaxed_max = std::floor((hi + tol - q_mod) / period);
    if (relaxed_min > relaxed_max)
        return false;
    const long double m = (q_raw > upper) ? relaxed_max : relaxed_min;
    return emit(m, tol);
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
    if (!std::isfinite(q_raw) || !std::isfinite(dof.lower) || !std::isfinite(dof.upper))
        return q_raw;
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
 * - For a bounded joint, among the representatives inside [lower, upper], the one closest to the reference wins,
 *   so a joint whose range spans more than one turn reports the value nearest the seed instead of a whole turn
 *   away. When no representative fits the bounds (a solution accepted with joint-limit checking disabled), the
 *   value is returned unchanged.
 * - A candidate that lies inside the bounds in long-double arithmetic but rounds to the adjacent bound in double
 *   is snapped onto that exact bound; the result is never returned outside [lower, upper] when a representative
 *   fits.
 *
 * @param q The solved joint angle.
 * @param reference The seed value the representative should be closest to.
 * @param dof The joint descriptor holding the bounds.
 * @return The equivalent joint angle.
 */
inline double closestEquivalentInRange(double q, double reference, const DofInfo& dof)
{
    if (dof.type != DofType::RevoluteJoint)
        return q;
    if (!std::isfinite(q) || !std::isfinite(reference) || !std::isfinite(dof.lower) || !std::isfinite(dof.upper))
        return q;

    const long double period = periodic_detail::kTwoPi;
    const long double q_mod  = periodic_detail::principalRemainder(q);
    if (!std::isfinite(q_mod))
        return q;
    const long double ref_ld = static_cast<long double>(reference);

    if (!dof.isBounded()) {
        // Nearest lattice point q + 2πk to reference is the one whose index is nearest (reference - q_mod)/period.
        const long double m = std::round((ref_ld - q_mod) / period);
        const long double candidate_ld = q_mod + m * period;
        if (!std::isfinite(candidate_ld))
            return q;
        const double candidate = static_cast<double>(candidate_ld);
        return std::isfinite(candidate) && periodic_detail::sameAngle(q, candidate) ? candidate : q;
    }

    const long double ld_lo  = static_cast<long double>(dof.lower);
    const long double ld_hi  = static_cast<long double>(dof.upper);
    const long double ld_tol = static_cast<long double>(kJointLimitTolerance);
    long double       m_min  = std::ceil((ld_lo - q_mod) / period);
    long double       m_max  = std::floor((ld_hi - q_mod) / period);
    if (m_min > m_max) {
        // No lattice representative lies strictly inside the bounds. Accept one within the bound-snap tolerance
        // so the helper agrees with equivalentInRange at a whole-turn boundary (and still snaps to an exact bound).
        m_min = std::ceil((ld_lo - ld_tol - q_mod) / period);
        m_max = std::floor((ld_hi + ld_tol - q_mod) / period);
        if (m_min > m_max)
            return q;
    }

    const long double m_near = std::round((ref_ld - q_mod) / period);
    const long double m      = std::clamp(m_near, m_min, m_max);
    const long double candidate_ld = q_mod + m * period;
    if (!std::isfinite(candidate_ld))
        return q;
    const double candidate = static_cast<double>(candidate_ld);
    if (!std::isfinite(candidate))
        return q;

    // Bounds are exactly representable in long double, so rounding the latticed value to double is monotone and
    // cannot move a strictly in-range lattice point outside the double interval. Snap defensively anyway.
    double emitted = q;
    if (candidate_ld >= ld_lo && candidate_ld <= ld_hi) {
        emitted = (candidate >= dof.lower && candidate <= dof.upper)
                      ? candidate
                      : (candidate < dof.lower ? dof.lower : dof.upper);
    }
    else if (candidate_ld < ld_lo && ld_lo - candidate_ld <= ld_tol) {
        emitted = dof.lower;
    }
    else if (candidate_ld > ld_hi && candidate_ld - ld_hi <= ld_tol) {
        emitted = dof.upper;
    }
    else {
        return q;
    }
    return periodic_detail::sameAngle(q, emitted, kJointLimitTolerance) ? emitted : q;
}

} // namespace detail

VN_ROBOTICS_KINEMATICS_NS_END
