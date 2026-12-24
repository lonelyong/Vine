#pragma once

#include <vine/robotics/robot_core_global.hpp>

#include <array>

#include <vine/math/Isometry3.hpp>
#include <vine/robotics/kinematics/ClosedFormIKSolver.hpp>
#include <vine/robotics/kinematics/DHParameter.hpp>

VN_ROBOTICS_KINEMATICS_NS_BEGIN

/**
 * @brief Analytic inverse kinematics for 6-DOF serial robots with a spherical wrist.
 *
 * Implements the Pieper decoupling method under the modified Denavit-Hartenberg
 * (MDH / Craig) convention: Tᵢ = Rx(αᵢ₋₁)·Tx(aᵢ₋₁)·Rz(θᵢ)·Tz(dᵢ).
 *
 * Input contract:
 *
 * - exactly 6 revolute joints in axis/origin form (`DofInfo::origin` and `DofInfo::axis`); the axis may point in
 *   any direction and the origin may be any isometry. The constructor converts the chain to an equivalent MDH
 *   parameterization from the physical joint axes (common-normal frames), so a URDF / robot-product definition
 *   (plain translations plus arbitrary axes) is accepted without an MDH-form origin per joint.
 * - a degenerate chain whose consecutive joints are coaxial has fewer than six effective degrees of freedom and
 *   is rejected.
 *
 * Supported class, validated on the converted MDH parameters (rows `mdh_[0..5]`):
 *
 * - spherical wrist: `mdh_[4].a = mdh_[4].d = mdh_[5].a = 0`, so the axes of joints 4, 5 and 6 meet at one
 *   point;
 * - wrist twists: `sin(mdh_[4].alpha) ≠ 0` and `sin(mdh_[5].alpha) ≠ 0`, i.e. no two consecutive wrist axes may
 *   be parallel or anti-parallel (that would leave the wrist with only two degrees of freedom);
 * - arm positioning: the first three joints can generically move the wrist centre in three dimensions. The
 *   general 3R position subproblem is solved analytically, so arbitrary arm twists and link offsets are supported
 *   (no planar/PUMA-only perpendicularity or link-length restrictions). Structural degeneracies are rejected:
 *   the wrist centre lies on the joint-3 axis (`mdh_[3].a = mdh_[3].d·sin(mdh_[3].alpha) = 0`), all three arm axes
 *   are parallel (`sin(mdh_[1].alpha) = sin(mdh_[2].alpha) = 0`), two consecutive arm axes are coaxial
 *   (`sin(mdh_[k].alpha) = 0` with the corresponding lateral offset `a_k = 0`), or all three arm axes meet at the
 *   base origin (`mdh_[1].a = mdh_[1].d = mdh_[2].a = 0`, which confines the wrist centre to a sphere).
 *
 * A non-zero nominal θ in the converted MDH table is folded into the solved total angle and removed again from
 * the returned q, so any per-joint angle zero offset cancels out.
 *
 * At most 8 solutions are produced (up to four arm configurations × up to two wrist branches).
 * Branches that are unreachable, violate joint limits or fail the internal
 * forward-kinematics cross-check are discarded, so fewer may be returned.
 *
 * Robots outside the supported class are rejected: isValid() reports false and
 * every solve() call returns false immediately.
 */
class VN_ROBOTICS_CORE_API PieperIKSolver : public ClosedFormIKSolver {

  public:
    /**
     * @brief Builds the solver from the joint descriptors and validates the 456 spherical-wrist class.
     *
     * @param dofs Joint descriptors in base-to-tool order.
     */
    PieperIKSolver(const std::vector<DofInfo>& dofs);

  public:
    /**
     * @brief Solves the inverse kinematics for a target pose.
     *
     * Equivalent to calling solve(target, solutions, Q{}) : the solutions are ordered by
     * angular distance from the zero configuration.
     *
     * @param target Desired pose of the tool frame (frame 6) in the robot base frame.
     * @param solutions Receives the solutions in joint space; left empty when none is found.
     * @return true if at least one solution was found, false otherwise.
     */
    bool solve(const math::Isometry3d& target, std::vector<Q>& solutions) const override;

    /**
     * @brief Solves the inverse kinematics and orders the solutions by distance from a seed.
     *
     * @param target Desired pose of the tool frame (frame 6) in the robot base frame.
     * @param solutions Receives the solutions sorted by increasing angular distance from seed.
     * @param seed Reference joint configuration; joints are compared with 2π-periodic wrapping.
     * @return true if at least one solution was found, false otherwise.
     */
    bool solve(const math::Isometry3d& target, std::vector<Q>& solutions, const Q& seed) const override;

  private:
    /// MDH parameters with the nominal θ removed (the solver works in total angles offset + q).
    std::array<DHParameter, 6> mdh_;
    /// Nominal θ of each joint in the converted MDH table; removed from the solved total angle when reporting q.
    std::array<double, 6> theta_offset_{};
    /// Transform from the chain base into the MDH model's base frame.
    math::Isometry3d mdh_base_;
    /// Transform from the MDH model's last joint output to the chain end.
    math::Isometry3d mdh_end_;
};

VN_ROBOTICS_KINEMATICS_NS_END