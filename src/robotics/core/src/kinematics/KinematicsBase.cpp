#include <vine/robotics/kinematics/KinematicsBase.hpp>

#include <stdexcept>

VN_ROBOTICS_KINEMATICS_NS_BEGIN

void KinematicsBase::setIKSolverType(IKSolverType type)
{
    default_ik_solver_type_ = type;

    // The type is the only source of truth for which solver runs, so drop any instance that does
    // not match it; subclasses recreate the solver for the newly selected type.
    ik_solver_.reset();
}

void KinematicsBase::validateQ(const Q& q) const
{
    if (q.size() != dof()) {
        throw std::runtime_error("KinematicsBase::validateQ, q has a different size than the DOF.");
    }
    for (std::size_t i = 0; i < dof(); ++i) {
        // The DofInfo sentinel (lower >= upper means unbounded) is the one rule the solvers use too; a default 0/0 pair
        // must not reject the non-zero value a solver happily returns for an unlimited joint.
        if (lower_bounds_[i] >= upper_bounds_[i]) {
            continue;
        }
        if (q[i] < lower_bounds_[i] || q[i] > upper_bounds_[i]) {
            throw std::invalid_argument("KinematicsBase::validateQ, q is out of the allowed bounds.");
        }
    }
}

void KinematicsBase::setLowerBounds(const Q& bounds)
{
    if (bounds.size() != dof()) {
        throw std::invalid_argument("KinematicsBase::setLowerBounds, bounds size does not match the DOF.");
    }
    lower_bounds_ = bounds;
}

void KinematicsBase::setUpperBounds(const Q& bounds)
{
    if (bounds.size() != dof()) {
        throw std::invalid_argument("KinematicsBase::setUpperBounds, bounds size does not match the DOF.");
    }
    upper_bounds_ = bounds;
}

void KinematicsBase::setMaxVelocityLimits(const Q& limits)
{
    if (limits.size() != dof()) {
        throw std::invalid_argument("KinematicsBase::setMaxVelocityLimits, limits size does not match the DOF.");
    }
    velocity_limits_ = limits;
}

void KinematicsBase::setMaxAccelerationLimits(const Q& limits)
{
    if (limits.size() != dof()) {
        throw std::invalid_argument("KinematicsBase::setMaxAccelerationLimits, limits size does not match the DOF.");
    }
    acceleration_limits_ = limits;
}

void KinematicsBase::setJointResolutions(const Q& limits)
{
    if (limits.size() != dof()) {
        throw std::invalid_argument("KinematicsBase::setJointResolutions, limits size does not match the DOF.");
    }
    resolutions_ = limits;
}

std::vector<Q> KinematicsBase::solveIK(const math::Isometry3d& pose, raw_ptr<const Frame> end, raw_ptr<const Frame> base, const State& state, const Q& guess)
{
    if (!end || !base || default_ik_solver_type_ == IKSolverType::None || joints_.empty() || common_base_ == nullptr) {
        return {};
    }
    const auto* const last_joint = joints_.back();
    // `end` may be the last joint itself (a chain that ends at a joint) or any fixed frame below it.
    if (end != last_joint && !last_joint->isAncestorOf(end)) {
        return {};
    }
    // The virtual solver takes the pose of the END frame in the CHAIN base; converting `end`-in-`base` into that frame
    // here keeps both entry points on one target conversion. frameInFrame() throws for frames in different trees, so
    // that case is checked first.
    const bool same_tree = base == common_base_ || base->isDescendantOf(common_base_) || common_base_->isDescendantOf(base);
    if (!same_tree) {
        return {};
    }
    const auto p = Frame::frameInFrame(base, common_base_, state) * pose;
    return solveIK(p, guess);
}

void KinematicsBase::setQ(const Q& q, State& state) const
{
    validateQ(q);

    std::size_t offset = 0;
    for (const auto* const joint : joints_) {
        const std::size_t jdof = joint->dofInfos().size();
        state.qstate(common_base_).setQ(joint, q.subQ(offset, jdof));
        offset += jdof;
    }
}

Q KinematicsBase::getQ(const State& state) const
{
    Q           q(dof());
    std::size_t offset = 0;
    for (const auto* const joint : joints_) {
        const Q jq = state.qstate(common_base_).getQ(joint);
        q.set(offset, jq.data(), jq.size());
        offset += jq.size();
    }
    return q;
}

VN_ROBOTICS_KINEMATICS_NS_END
