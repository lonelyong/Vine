#pragma once

#include <vine/robotics/robot_core_global.hpp>

#include <vine/math/Isometry3.hpp>

VN_ROBOTICS_KINEMATICS_NS_BEGIN

enum class DofType
{
    RevoluteJoint,
    /** 1 DoF [x] */
    PrismaticJoint,
};

struct DofInfo {
    /// Joint motion type.
    DofType type = DofType::RevoluteJoint;
    /// Fixed transform from the parent frame to this dof's input frame.
    math::Isometry3d origin;
    /// Motion axis in the dof's input frame; a unit vector (the IK solvers normalize defensively, Joint::transform
    /// relies on it for prismatic translation too).
    math::Vec3d axis;
    /// Lower bound in the variable's own unit (radians for a revolute dof, the in-memory length unit - millimetres - for
    /// a prismatic one), with isBounded(); the default pair (0, 0) means the joint is unbounded.
    double lower{};
    /// Upper bound in the variable's own unit (see lower), with isBounded(); the default pair (0, 0) means the joint is
    /// unbounded.
    double upper{};
    /// Maximum joint velocity in the variable's own unit per second; zero means unset.
    double velocity_limit{};
    /// Maximum joint acceleration in the variable's own unit per second squared; zero means unset.
    double acceleration_limit{};

    /**
     * @brief Reports whether the joint has a finite travel range.
     *
     * @details
     * - The one rule every consumer uses: a range with lower >= upper is unbounded. That covers the default pair (0, 0)
     *   of a joint whose limits were never stated; the IK solvers stop clamping, KinematicsBase::validateQ() stops
     *   rejecting, and a home configuration derives zero instead of a locked value.
     * - A bounded joint keeps its stated [lower, upper], lower < upper.
     *
     * @return true when [lower, upper] limits the joint.
     */
    [[nodiscard]] bool isBounded() const noexcept
    {
        return lower < upper;
    }
};

VN_ROBOTICS_KINEMATICS_NS_END