#pragma once

#include <vine/robotics/robot_core_global.hpp>

#include <stdexcept>
#include <vector>

#include <vine/math/Isometry3.hpp>
#include <vine/math/Math.hpp>
#include <vine/robotics/kinematics/DofInfo.hpp>
#include <vine/robotics/kinematics/Q.hpp>

VN_ROBOTICS_KINEMATICS_NS_BEGIN

class VN_ROBOTICS_CORE_API IKSolver {
  public:
    virtual ~IKSolver() = default;

  protected:
    /// Tolerance on |q|² - 1 for a quaternion describing a rigid rotation.
    static constexpr double kUnitQuaternionTolerance = 1e-6;

    /**
     * @brief Checks that a pose is numerically finite and its rotation is a unit quaternion.
     */
    static bool isValidPose(const math::Isometry3d& pose)
    {
        return pose.isFinite() && pose.rotation.isUnit(kUnitQuaternionTolerance);
    }

    IKSolver(const std::vector<DofInfo>& dofs)
      : dofs_(dofs)
      , is_valid_(!dofs_.empty())
    {
        // Every solver consumes dof.axis as a unit direction (the geometric Jacobian copies it into a column and
        // the rotation is built by Quatd(angle, axis)); normalizing once here keeps all subclasses agreeing.
        // Reject non-finite or degenerate descriptors at construction: a NaN axis/bound/quaternion must never
        // silently turn into a solver that reports itself valid.
        for (DofInfo& dof : dofs_) {
            const double axis_len = dof.axis.length();
            const bool   descriptor_valid = isValidPose(dof.origin) && dof.axis.isFinite()
                                            && math::isFinite(axis_len) && axis_len > 0.0
                                            && math::isFinite(dof.lower) && math::isFinite(dof.upper);
            if (!descriptor_valid) {
                is_valid_ = false;
                continue;
            }
            dof.axis = dof.axis.normalized();
        }
    }


  public:
    /**
     * @brief Solves the inverse kinematics for a target pose.
     *
     * @param target Desired pose of the tool frame in the robot base frame.
     * @param solutions Receives the solutions; an implementation may clear it before filling it.
     * @return true if at least one solution was found, false otherwise.
     */
    virtual bool solve(const math::Isometry3d& target, std::vector<Q>& solutions) const = 0;

    /**
     * @brief Solves the inverse kinematics starting from a caller-provided configuration.
     *
     * @details
     * - An iterative solver uses the seed as its first configuration, so a redundant robot can be steered towards the
     *   branch or posture nearest the seed; an analytic solver uses it to order the solutions it enumerates.
     * - The default implementation ignores the seed and forwards to the unseeded overload, which is the honest
     *   behaviour for a solver that cannot use one.
     * - A seed whose size differs from dof() is ignored by the solvers that read it, and an empty seed means the
     *   solver's own default.
     *
     * @param target Desired pose of the tool frame in the robot base frame.
     * @param solutions Receives the solutions; an implementation may clear it before filling it.
     * @param seed The initial joint configuration, empty for the solver's default.
     * @return true if at least one solution was found, false otherwise.
     */
    virtual bool solve(const math::Isometry3d& target, std::vector<Q>& solutions, const Q& seed) const
    {
        (void)seed;
        return solve(target, solutions);
    }

    const std::vector<DofInfo>& dofs() const
    {
        return dofs_;
    }

    virtual bool isValid() const
    {
        return is_valid_;
    };

    /**
     * @brief Updates one joint's lower and upper bounds as the solver enforces them.
     *
     * @details
     * - KinematicsBase calls this from its bound setters, so the bounds a chain reports and the bounds its solver
     *   applies cannot drift apart.
     * - A pair with lower >= upper is the unbounded sentinel.
     *
     * @param index The joint index.
     * @param lower The new lower bound, in the joint variable's own unit.
     * @param upper The new upper bound, in the joint variable's own unit.
     * @throws std::out_of_range when index is not a joint index.
     */
    void setDofBounds(std::size_t index, double lower, double upper)
    {
        if (!math::isFinite(lower) || !math::isFinite(upper)) {
            throw std::invalid_argument("IKSolver::setDofBounds, bounds must be finite.");
        }
        DofInfo& dof = dofs_.at(index);
        dof.lower    = lower;
        dof.upper    = upper;
    }

    /**
     * @brief Enables or disables joint-limit checking.
     *
     * - For iterative solvers, disabling limit checking also stops clamping intermediate iterates into the bounds,
     *   so an outside-bound target is reachable without separately changing setClampToBounds().
     *
     * @param check true to discard solutions outside the DofInfo bounds (default), false to accept them.
     */
    void setCheckJointLimits(bool check)
    {
        check_joint_limits_ = check;
    }

    /**
     * @brief Reports whether solve() discards solutions outside the joint bounds.
     *
     * @return true when solutions violating the DofInfo limits are rejected.
     */
    bool isCheckingJointLimits() const
    {
        return check_joint_limits_;
    }

  protected:
    std::vector<DofInfo> dofs_;
    bool                 is_valid_;
    bool                 check_joint_limits_{ true };
};

VN_ROBOTICS_KINEMATICS_NS_END