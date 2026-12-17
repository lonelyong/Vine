#include <vine/robotics/kinematics/SerialKinematics.hpp>

#include <algorithm>
#include <stdexcept>

#include <vine/robotics/kinematics/JacobianIKSolver.hpp>
#include <vine/robotics/kinematics/PieperIKSolver.hpp>

VN_ROBOTICS_KINEMATICS_NS_BEGIN

SerialKinematics::SerialKinematics(raw_ptr<Frame> base, raw_ptr<Frame> end)
{
    init(base, end);
}

SerialKinematics::~SerialKinematics() = default;

void SerialKinematics::init(raw_ptr<Frame> base, raw_ptr<Frame> end)
{
    if (!base) {
        throw std::invalid_argument("SerialKinematics::init, the base is null.");
    }
    if (!end) {
        throw std::invalid_argument("SerialKinematics::init, the end is null.");
    }

    common_base_ = base;
    chain_end_   = end;
    end_tf_      = math::Isometry3d{};

    if (end == base) {
        // A one-frame chain has no joints; the solver instance still matches the selected type (and reports invalid).
        ik_dofs_.clear();
        setIKSolverType(default_ik_solver_type_);
        return;
    }
    if (!base->isAncestorOf(end)) {
        throw std::runtime_error("SerialKinematics::init, the end is not a descendant of the base.");
    }

    // Walk the kinematic chain and collect every frame (moving joints plus fixed frames), in chain order (base -> end).
    std::vector<raw_ptr<Frame>> chain;
    std::size_t                 total_dof = 0;
    raw_ptr<Frame>              f         = end;
    while (f) {
        chain.push_back(f);
        total_dof += f->dofInfos().size();
        f = f->parent();
        if (f == base) {
            break;
        }
    }
    std::reverse(chain.begin(), chain.end());

    // Collect the moving joints: the frames that carry degrees of freedom.
    joints_.clear();
    for (auto* const frame : chain) {
        if (!frame->dofInfos().empty()) {
            joints_.push_back(frame);
        }
    }

    dofs_.reserve(total_dof);
    lower_bounds_.reserve(total_dof);
    upper_bounds_.reserve(total_dof);
    velocity_limits_.reserve(total_dof);
    acceleration_limits_.reserve(total_dof);
    resolutions_.reserve(total_dof);

    std::vector<DofInfo> ik_dofs;
    ik_dofs.reserve(total_dof);

    // Derive the motion data from each joint's DofInfo; the fixed transforms between two moving joints accumulate and
    // multiply into the child joint's origin (the axis is unchanged, because the rotation happens in the origin's local frame).
    math::Isometry3d fixed_accum; // Fixed transform from base / the previous moving joint to the current frame.
    for (const auto* const frame : chain) {
        if (frame->dofInfos().empty()) {
            fixed_accum = fixed_accum * frame->fixedTransform();
            continue;
        }
        // A moving frame's own zero offset is part of its transform: `Joint::transform()` composes `fixedTransform()`
        // before the dof origin, so the solver's origin must carry it too - otherwise the solver's chain is a different
        // robot from the one the frames pose (`G1`; a fixture that stores its offsets in `<origin>` solved nothing).
        // Within a multi-dof frame (a planar joint) the accumulated transform belongs to the FIRST dof's origin only:
        // Joint::transform() composes fixed * (o0 m0) * (o1 m1) * ..., and the solver's per-dof chain composes the same
        // way, so a second dof's origin is already relative to the first dof's output frame.
        fixed_accum    = fixed_accum * frame->fixedTransform();
        bool first_dof = true;
        for (const auto& dof : frame->dofInfos()) {
            DofInfo effective = dof;
            if (first_dof) {
                effective.origin = fixed_accum * effective.origin;
                first_dof        = false;
            }
            dofs_.push_back(effective.type);
            lower_bounds_.append(effective.lower);
            upper_bounds_.append(effective.upper);
            velocity_limits_.append(effective.velocity_limit);
            acceleration_limits_.append(effective.acceleration_limit);
            resolutions_.append(effective.type == DofType::RevoluteJoint ? 0.05 : 10.0);
            ik_dofs.push_back(effective);
        }
        // The fixed transforms after this moving joint start accumulating again.
        fixed_accum = math::Isometry3d{};
    }
    ik_dofs_ = std::move(ik_dofs);

    // Fixed transform from the last moving joint to `end`: solveIK() targets the pose of `end`, while the solver computes
    // up to the last joint's output frame.
    end_tf_ = fixed_accum;

    // A purely fixed chain (0 degrees of freedom) still gets a solver instance: the type and the instance always come as
    // a pair, and the instance reports isValid() == false itself.
    // Create the solver for the default solver type the base class holds.
    setIKSolverType(default_ik_solver_type_);
}

void SerialKinematics::setIKSolverType(IKSolverType type)
{
    // Set the base class's default solver type first, then rebuild the underlying solver from it.
    KinematicsBase::setIKSolverType(type);
    // ik_dofs_ is the chain model the solver is built from; its bounds are the chain's bounds, which the base's bound
    // setters may have changed while no solver existed (a type switch resets the solver), so bring the model in step
    // once here. The solver then sees one range, not the build-time copy the chain has already replaced.
    for (std::size_t i = 0; i < ik_dofs_.size() && i < lower_bounds_.size(); ++i) {
        ik_dofs_[i].lower = lower_bounds_[i];
        ik_dofs_[i].upper = upper_bounds_[i];
    }
    switch (default_ik_solver_type_) {
    case IKSolverType::None: ik_solver_.reset(); break;
    case IKSolverType::Pieper: ik_solver_ = std::make_unique<PieperIKSolver>(ik_dofs_); break;
    case IKSolverType::Iterative:
    default: ik_solver_ = std::make_unique<JacobianIKSolver>(ik_dofs_); break;
    }
}

std::vector<Q> SerialKinematics::solveIK(const math::Isometry3d& pose, const Q& guess) const
{
    if (default_ik_solver_type_ == IKSolverType::None || !ik_solver_) {
        return {};
    }
    // `pose` is the END frame's pose; the solver works to the last joint's output frame, so the fixed frames after the
    // last joint are removed from the target here. The guess reaches the solver as its first seed (or ordering
    // reference for the analytic solver).
    std::vector<Q> solutions;
    ik_solver_->solve(pose * end_tf_.inverted(), solutions, guess);
    return solutions;
}

VN_ROBOTICS_KINEMATICS_NS_END
