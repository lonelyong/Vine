#pragma once

#include <vine/robotics/robot_core_global.hpp>

#include <vine/robotics/kinematics/IterativeIKSolver.hpp>

VN_ROBOTICS_KINEMATICS_NS_BEGIN

class VN_ROBOTICS_CORE_API JacobianIKSolver : public IterativeIKSolver {

  public:
    JacobianIKSolver(const std::vector<DofInfo>& dofs)
      : IterativeIKSolver(dofs)
    {}

  public:
    /**
     * @brief Solves from the zero configuration (clamped to the bounds) and then from the random restarts.
     *
     * @param target Desired pose of the tool frame in the robot base frame.
     * @param solutions Receives at most one solution (the first seed that converges).
     * @return true when a solution was found.
     */
    bool solve(const math::Isometry3d& target, std::vector<Q>& solutions) const override;

    /**
     * @brief Solves from the caller's configuration and then from the random restarts.
     *
     * @details
     * - The seed replaces the deterministic zero seed; it is clamped into the bounds when the joint is bounded, and a
     *   seed whose size differs from dof() falls back to the zero configuration.
     * - maxSeeds() counts the seed: 0 makes solve() attempt nothing and return false.
     *
     * @param target Desired pose of the tool frame in the robot base frame.
     * @param solutions Receives at most one solution (the first seed that converges).
     * @param seed The initial joint configuration, empty for the zero configuration.
     * @return true when a solution was found.
     */
    bool solve(const math::Isometry3d& target, std::vector<Q>& solutions, const Q& seed) const override;
};

VN_ROBOTICS_KINEMATICS_NS_END