#include <vine/robotics/kinematics/KinematicsBase.hpp>

#include <stdexcept>

VN_ROBOTICS_KINEMATICS_NS_BEGIN

namespace
{

/**
 * @brief Returns the root frame of the tree the frame belongs to.
 */
const Frame* treeRoot(const Frame* frame)
{
    const Frame* root = frame;
    while (root != nullptr && root->parent() != nullptr) {
        root = root->parent();
    }
    return root;
}

} // namespace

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
    if (ik_solver_) {
        for (std::size_t i = 0; i < dof(); ++i) {
            ik_solver_->setDofBounds(i, lower_bounds_[i], upper_bounds_[i]);
        }
    }
}

void KinematicsBase::setUpperBounds(const Q& bounds)
{
    if (bounds.size() != dof()) {
        throw std::invalid_argument("KinematicsBase::setUpperBounds, bounds size does not match the DOF.");
    }
    upper_bounds_ = bounds;
    if (ik_solver_) {
        for (std::size_t i = 0; i < dof(); ++i) {
            ik_solver_->setDofBounds(i, lower_bounds_[i], upper_bounds_[i]);
        }
    }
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
    if (!end || !base || default_ik_solver_type_ == IKSolverType::None || joints_.empty() || common_base_ == nullptr
        || chain_end_ == nullptr) {
        return {};
    }
    const auto* const last_joint = joints_.back();
    // `end` may be the last joint itself (a chain that ends at a joint) or any frame below it.
    if (end != last_joint && !last_joint->isAncestorOf(end)) {
        return {};
    }
    // `base` may be any frame in the chain's tree - above, below, or on a sibling branch. A sibling is in the same
    // tree without being an ancestor or descendant, so the rule is the shared root (the one Frame::frameInFrame uses).
    if (treeRoot(base) != treeRoot(common_base_)) {
        return {};
    }
    if (treeRoot(end) != treeRoot(common_base_)) {
        return {};
    }
    // `pose` is end-in-base; the virtual solver takes chain_end-in-chain_base. Strip the offset from chain_end to end,
    // then express the result in the chain base. frameInFrame() handles base above, below or beside the chain.
    const auto end_to_chain_end       = Frame::frameInFrame(end, chain_end_, state); // p_chain_end = T * p_end
    const auto chain_end_pose_in_base = pose * end_to_chain_end.inverted();
    const auto p                      = Frame::frameInFrame(base, common_base_, state) * chain_end_pose_in_base;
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
        const std::size_t jdof = joint->dofInfos().size();
        const Q           jq   = state.qstate(common_base_).getQ(joint);
        // A state set up on a middle frame registers only that subtree, so a joint can be absent from a state that
        // still holds its neighbours. The slot belongs to the joint's index, not to the count of values that arrived:
        // advance by the joint's dof count and leave an absent joint zero, as an un-set-up tree reads.
        if (jq.size() == jdof) {
            q.set(offset, jq.data(), jdof);
        }
        offset += jdof;
    }
    return q;
}

VN_ROBOTICS_KINEMATICS_NS_END
