#pragma once

#include <vine/robotics/robot_core_global.hpp>

#include <vector>

#include <vine/math/Isometry3.hpp>
#include <vine/robotics/kinematics/DofInfo.hpp>
#include <vine/robotics/kinematics/Q.hpp>

VN_ROBOTICS_KINEMATICS_NS_BEGIN

class VN_ROBOTICS_CORE_API IKSolver {
  public:
    virtual ~IKSolver() = default;

  protected:
    IKSolver(const std::vector<DofInfo>& dofs)
      : dofs_(dofs)
      , is_valid_(!dofs_.empty())
    {}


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
     * @brief Enables or disables joint-limit checking.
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