#include <vine/robotics/kinematics/IKSolver.hpp>

#include <vector>

#include <vine/math/Math.hpp>

#include "PoseValidation.hpp"

VN_ROBOTICS_KINEMATICS_NS_BEGIN

IKSolver::IKSolver(const std::vector<DofInfo>& dofs)
  : dofs_(dofs)
  , is_valid_(!dofs_.empty())
{
    // Every solver consumes dof.axis as a unit direction (the geometric Jacobian copies it into a column and
    // the rotation is built by Quatd(angle, axis)); normalizing once here keeps all subclasses agreeing.
    // Reject non-finite or degenerate descriptors at construction: a NaN axis/bound/quaternion must never
    // silently turn into a solver that reports itself valid.
    for (DofInfo& dof : dofs_) {
        const double axis_len = dof.axis.length();
        const bool   descriptor_valid = detail::isValidPose(dof.origin) && dof.axis.isFinite()
                                        && math::isFinite(axis_len) && axis_len > 0.0
                                        && math::isFinite(dof.lower) && math::isFinite(dof.upper);
        if (!descriptor_valid) {
            is_valid_ = false;
            continue;
        }
        dof.axis = dof.axis.normalized();
    }
}

VN_ROBOTICS_KINEMATICS_NS_END
