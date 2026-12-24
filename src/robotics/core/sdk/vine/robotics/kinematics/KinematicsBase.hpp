#pragma once

#include <vine/robotics/robot_core_global.hpp>

#include <cstddef>
#include <memory>
#include <vector>

#include <vine/math/Isometry3.hpp>
#include <vine/Ptr.hpp>
#include <vine/robotics/kinematics/DofInfo.hpp>
#include <vine/robotics/kinematics/Frame.hpp>
#include <vine/robotics/kinematics/IKSolver.hpp>
#include <vine/robotics/kinematics/Q.hpp>
#include <vine/robotics/kinematics/State.hpp>

VN_ROBOTICS_KINEMATICS_NS_BEGIN

/**
 * @brief Kind of inverse kinematics solver.
 */
enum class IKSolverType
{
    None,
    Pieper,
    Iterative,
};

/**
 * @brief Base class of a kinematic chain model.
 *
 * Models a chain of joints (frames whose dofInfos() is non-empty) together
 * with the per-dof motion data: types, lower/upper bounds and velocity /
 * acceleration limits. Joint values are read and written through a scene
 * State; the concrete subclass provides the IK solving.
 */
class VN_ROBOTICS_CORE_API KinematicsBase {
  public:
    virtual ~KinematicsBase() = default;

    /**
     * @brief Validates a joint-space vector against the dof count and the lower/upper bounds.
     *
     * A bound pair with lower >= upper is the DofInfo sentinel for an unbounded joint and accepts any value.
     *
     * @param q The joint values.
     * @throws std::runtime_error when q.size() differs from the dof count.
     * @throws std::invalid_argument when a value is outside a bounded joint's range.
     */
    void validateQ(const Q& q) const;

    /**
     * @brief Returns the joints of the chain (chain order).
     *
     * @return The joints, non-owning views.
     */
    const std::vector<rptr<Frame>>& joints() const
    {
        return joints_;
    }

    /**
     * @brief Returns the motion type of every dof, one entry per dof.
     *
     * @return The dof types.
     */
    const std::vector<DofType>& dofs() const
    {
        return dofs_;
    }

    /**
     * @brief Returns the number of degrees of freedom.
     *
     * @return The dof count.
     */
    std::size_t dof() const
    {
        return dofs_.size();
    }

    /**
     * @brief Returns the motion type of a single dof.
     *
     * @param idx The dof index.
     * @return The dof type.
     */
    DofType dofType(std::size_t idx) const
    {
        return dofs_.at(idx);
    }

    /**
     * @brief Returns the per-dof lower bounds.
     *
     * @return The lower bounds.
     */
    const Q& lowerBounds() const
    {
        syncBoundsFromSolver();
        return lower_bounds_;
    }

    /**
     * @brief Returns the per-dof upper bounds.
     *
     * @return The upper bounds.
     */
    const Q& upperBounds() const
    {
        syncBoundsFromSolver();
        return upper_bounds_;
    }

    /**
     * @brief Returns the per-dof velocity limits.
     *
     * @return The velocity limits.
     */
    const Q& maxVelocityLimits() const
    {
        return velocity_limits_;
    }

    /**
     * @brief Returns the per-dof acceleration limits.
     *
     * @return The acceleration limits.
     */
    const Q& maxAccelerationLimits() const
    {
        return acceleration_limits_;
    }

    /**
     * @brief Returns the per-dof constraint-checking resolution.
     *
     * @return The joint resolutions.
     */
    const Q& jointResolutions() const
    {
        return resolutions_;
    }

    /**
     * @brief Returns the type of the IK solver currently in use.
     *
     * @return The solver type; None means IK solving is disabled.
     */
    IKSolverType ikSolverType() const
    {
        return default_ik_solver_type_;
    }

    /**
     * @brief Sets the IK solver type.
     *
     * This is the only way to select a solver: the kinematics object owns it and rebuilds it to match, so no instance
     * of another type survives the call. The base implementation only drops the old instance; a concrete class
     * rebuilds the solver to match (SerialKinematics does), so for it ikSolver() is null only when the type is None.
     * The instance may still report isValid() == false for a chain it cannot solve (no joints, or a robot outside the
     * analytic solver's class). Handing in a foreign solver instance is deliberately not supported, because a type and
     * an instance would then be two sources of truth for the same question.
     *
     * @param type The solver type; None disables IK solving.
     */
    virtual void setIKSolverType(IKSolverType type);

    /**
     * @brief Returns the owned IK solver (non-owning, read-only).
     *
     * @return The IK solver, or null when none is set.
     */
    rptr<const IKSolver> ikSolver() const
    {
        return ik_solver_.get();
    }

    /**
     * @brief Returns the owned IK solver for parameter tuning (non-owning).
     *
     * Adjust tolerances, iteration budgets or the constraint mask here; the solver itself is still
     * selected through setIKSolverType().
     *
     * @return The IK solver, or null when none is set.
     */
    rptr<IKSolver> ikSolver()
    {
        return ik_solver_.get();
    }

    /**
     * @brief Sets the lower bounds.
     *
     * @param bounds New lower bounds; its size must match the dof count.
     */
    void setLowerBounds(const Q& bounds);

    /**
     * @brief Sets the upper bounds.
     *
     * @param bounds New upper bounds; its size must match the dof count.
     */
    void setUpperBounds(const Q& bounds);

    /**
     * @brief Sets the velocity limits.
     *
     * @param limits New velocity limits; its size must match the dof count.
     */
    void setMaxVelocityLimits(const Q& limits);

    /**
     * @brief Sets the acceleration limits.
     *
     * @param limits New acceleration limits; its size must match the dof count.
     */
    void setMaxAccelerationLimits(const Q& limits);

    /**
     * @brief Sets the joint resolutions.
     *
     * @param limits New resolutions; its size must match the dof count.
     */
    void setJointResolutions(const Q& limits);

    /**
     * @brief Solves IK for a target pose expressed in the chain base.
     *
     * @details
     * - The target is the pose of the END frame, not of the last joint's output frame; fixed frames after the last
     *   joint are compensated by the implementation.
     * - The result is zero, one or several feasible solutions, not an exhaustive enumeration: the iterative solver
     *   stops at the first seed that converges, while the analytic solver returns every branch it validates. A caller
     *   that needs all branches opts into the analytic solver.
     *
     * @param pose The target pose of the end frame in the chain base frame.
     * @param guess The initial configuration: seed 0 for an iterative solver, and the ordering reference for the
     *              analytic one. Empty means the solver's default (the zero configuration, or distance from zero).
     * @return Zero, one or more feasible joint-state solutions.
     */
    virtual std::vector<Q> solveIK(const math::Isometry3d& pose, const Q& guess = {}) const = 0;

    /**
     * @brief Solves IK with explicit end/base frames.
     *
     * Converts the target pose into the chain base using the scene state and forwards it to the virtual overload, so
     * both entry points apply the same target conversion (including the fixed frames after the last joint).
     *
     * @param pose The target pose of end in base.
     * @param end The end frame; must hang from the chain's last joint.
     * @param base The base frame; must be in the same frame tree and its pose relative the chain base must not
     *             depend on this chain's joints (an ancestor, sibling, or fixed prefix frame).
     * @param state The scene state.
     * @param guess The initial configuration (see the virtual overload).
     * @return Zero, one or more feasible joint-state solutions; empty when the frames do not match the chain or
     *         the base is moved by the chain.
     */
    std::vector<Q> solveIK(const math::Isometry3d& pose, rptr<const Frame> end, rptr<const Frame> base, const State& state, const Q& guess = {});

    /**
     * @brief Writes the joint values of this chain into a scene state.
     *
     * @param q The joint values; must match the dof count and bounds.
     * @param state The scene state to write into.
     * @throws std::runtime_error when q.size() differs from dof().
     * @throws std::invalid_argument when q is out of bounds or the state did not register a joint of this chain.
     */
    void setQ(const Q& q, State& state) const;

    /**
     * @brief Reads the joint values of this chain from a scene state.
     *
     * @details
     * - The result always has dof() entries, in chain order. A joint whose frame the state did not register (a tree
     *   never set up, or a middle-frame setup that registers only that subtree) reads zero in its own slots, so the
     *   values of the remaining joints never shift.
     *
     * @param state The scene state.
     * @return The joint values, one per dof.
     */
    Q getQ(const State& state) const;

  protected:
    /// Copies live solver bounds back into the chain's bound vectors; a direct IKSolver::setDofBounds() call is then
    /// visible through this model and survives solver recreation.
    void syncBoundsFromSolver() const;

    std::vector<DofType>        dofs_;
    mutable Q                   lower_bounds_;
    mutable Q                   upper_bounds_;
    Q                           velocity_limits_;
    Q                           acceleration_limits_;
    Q                           resolutions_;
    rptr<Frame>              common_base_{ nullptr };
    /// The chain's own end frame, whose pose the virtual solveIK() overload targets.
    rptr<Frame>              chain_end_{ nullptr };
    std::vector<rptr<Frame>> joints_;
    IKSolverType                default_ik_solver_type_{ IKSolverType::Iterative };
    std::unique_ptr<IKSolver>   ik_solver_;
};

VN_ROBOTICS_KINEMATICS_NS_END
