#pragma once

#include <vine/robotics/robot_core_global.hpp>

#include <vine/robotics/kinematics/KinematicsBase.hpp>

VN_ROBOTICS_KINEMATICS_NS_BEGIN

/**
 * @brief Kinematics of a serial (open) chain between a base and an end frame.
 *
 * Walks the frame tree from the end frame up to the base frame, collecting
 * every frame with degrees of freedom (the joints) and deriving the per-dof
 * motion data (types, bounds, velocity/acceleration limits) from the joint
 * DofInfos. Starts with the iterative (Jacobian) solver; setIKSolverType()
 * selects the analytic Pieper solver for a supported 6-DOF spherical-wrist
 * chain (MotionDevice::init() applies a definition's recorded preference).
 */
class VN_ROBOTICS_CORE_API SerialKinematics : public KinematicsBase {
  public:
    /**
     * @brief Builds the serial-chain model between base and end.
     *
     * @param base The chain root frame; must be an ancestor of end.
     * @param end The chain end frame.
     * @throws std::invalid_argument when either frame is null.
     * @throws std::runtime_error when end is not a descendant of base.
     */
    SerialKinematics(raw_ptr<Frame> base, raw_ptr<Frame> end);

    /**
     * @brief Destroys the kinematics.
     */
    ~SerialKinematics() override;

  public:
    /// Keeps the explicit end/base overload of the base class visible next to the virtual override.
    using KinematicsBase::solveIK;

    /**
     * @brief Solves IK for a target pose expressed in the chain base.
     *
     * The target is the END frame's pose: the fixed frames between the last joint and the end frame are compensated
     * here, so a chain with a fixed tool frame solves for the tool, not for the last joint.
     *
     * @param pose The target pose of the end frame in the chain base frame.
     * @param guess The initial configuration: the first seed of the iterative solver, or the ordering reference of
     *              the analytic one. Empty means the solver's default.
     * @return Zero, one or more feasible joint-state solutions (see KinematicsBase::solveIK).
     */
    std::vector<Q> solveIK(const math::Isometry3d& pose, const Q& guess = {}) const override;

    /**
     * @brief Sets the default IK solver type, recreating the underlying
     *        solver to match.
     *
     * None disables solving; Pieper selects the analytic solver (only valid
     * for a supported 6-DOF spherical-wrist robot), Iterative selects the
     * Jacobian numerical solver.
     *
     * @param type The solver type.
     */
    void setIKSolverType(IKSolverType type) override;

  private:
    /**
     * @brief Builds the chain model and picks the default IK solver.
     */
    void init(raw_ptr<Frame> base, raw_ptr<Frame> end);

  private:
    std::vector<DofInfo> ik_dofs_;
    /// Transform from the last joint's output frame to the chain end frame (identity when the last frame is a joint).
    math::Isometry3d end_tf_;
};

VN_ROBOTICS_KINEMATICS_NS_END
