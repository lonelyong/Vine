#include "SetJointCommand.hpp"

#include <optional>
#include <utility>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/math/Point3.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Joint.hpp>
#include <robotstudio/kit/DeviceEdit.hpp>

#include "DeviceEditSupport.hpp"
#include "EditSupport.hpp"

namespace robotstudio
{

VN_OBJECT_META_IMPL(SetJointCommand, vn::appfw::Command)

vn::String SetJointCommand::group() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Link");
}

vn::String SetJointCommand::description() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Edit the selected link's joint");
}

vn::appfw::CommandRequirements SetJointCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(DeviceDocument::kTypeId) };
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> SetJointCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();

    CommandParameter joint;
    joint.name        = u8"joint";
    joint.kind        = CommandParameterKind::String;
    joint.description = vn::appfw::translate(u8"robotstudio", u8"Joint to edit; empty uses the joint of the selected link");

    CommandParameter axis;
    axis.name        = u8"axis";
    axis.kind        = CommandParameterKind::Point3d;
    axis.description = vn::appfw::translate(u8"robotstudio", u8"Joint motion axis (normalized)");

    CommandParameter offset;
    offset.name        = u8"offset";
    offset.kind        = CommandParameterKind::Point3d;
    offset.description = vn::appfw::translate(u8"robotstudio", u8"Joint placement in the parent link's base frame (mm)");

    CommandParameter rotation;
    rotation.name        = u8"rotation";
    rotation.kind        = CommandParameterKind::Point3d;
    rotation.description = vn::appfw::translate(u8"robotstudio", u8"Joint rotation in the parent link's base frame (degrees, XYZ)");

    CommandParameter lower;
    lower.name        = u8"lower";
    lower.kind        = CommandParameterKind::Double;
    lower.description = vn::appfw::translate(
      u8"robotstudio", u8"Lower joint limit (radians for a revolute joint, millimetres for a prismatic one)");

    CommandParameter upper;
    upper.name        = u8"upper";
    upper.kind        = CommandParameterKind::Double;
    upper.description = vn::appfw::translate(u8"robotstudio", u8"Upper joint limit (same unit as the lower limit)");

    CommandParameter velocity;
    velocity.name        = u8"velocity";
    velocity.kind        = CommandParameterKind::Double;
    velocity.description = vn::appfw::translate(
      u8"robotstudio", u8"Maximum joint velocity (radians/s for a revolute joint, millimetres/s for a prismatic one)");

    CommandParameter acceleration;
    acceleration.name        = u8"acceleration";
    acceleration.kind        = CommandParameterKind::Double;
    acceleration.description = vn::appfw::translate(
      u8"robotstudio", u8"Maximum joint acceleration (the velocity unit per second, squared)");

    set.parameters = { joint, axis, offset, rotation, lower, upper, velocity, acceleration };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> SetJointCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    DeviceDocument* document = detail::deviceDocumentOf(context);
    if (document == nullptr || document->device() == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"The current document is not a device definition"));
    }

    auto* device = document->device();

    // The joint an argument leaves out is the one that carries the picture's selected link; the base link carries none.
    const std::optional<vn::String> requested = context->arguments().value<vn::String>(u8"joint");
    vn::String                     joint_name;
    if (requested.has_value() && !requested->empty()) {
        joint_name = *requested;
    }
    else {
        const std::uint32_t  link  = detail::selectedLinkOf(context, *device);
        const auto* const    joint = detail::carrierJointOf(*device, link);
        if (joint == nullptr) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                               vn::appfw::translate(u8"robotstudio", u8"Select a link whose joint you want to edit"));
        }
        joint_name = joint->name();
    }

    const vn::robotics::workcell::Joint* joint = nullptr;
    for (const vn::raw_ptr<vn::robotics::workcell::Joint> candidate : device->joints()) {
        if (candidate != nullptr && candidate->name() == joint_name) {
            joint = candidate;
            break;
        }
    }
    if (joint == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::String(u8"no joint named '") + joint_name + vn::String(u8"' exists"));
    }

    const std::optional<vn::math::Point3d> axis     = context->arguments().value<vn::math::Point3d>(u8"axis");
    const std::optional<vn::math::Point3d> offset   = context->arguments().value<vn::math::Point3d>(u8"offset");
    const std::optional<vn::math::Point3d> rotation = context->arguments().value<vn::math::Point3d>(u8"rotation");
    const std::optional<double>            lower    = context->arguments().value<double>(u8"lower");
    const std::optional<double>            upper    = context->arguments().value<double>(u8"upper");
    const std::optional<double>            velocity = context->arguments().value<double>(u8"velocity");
    const std::optional<double>            acceleration = context->arguments().value<double>(u8"acceleration");

    if (!axis.has_value() && !offset.has_value() && !rotation.has_value() && !lower.has_value() && !upper.has_value() &&
        !velocity.has_value() && !acceleration.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate(u8"robotstudio", u8"set_joint needs at least one value to change"));
    }
    if (joint->dofInfos().empty() &&
        (axis.has_value() || lower.has_value() || upper.has_value() || velocity.has_value() || acceleration.has_value())) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate(u8"robotstudio", u8"The joint has no degree of freedom"));
    }

    robotstudio::kit::JointSpec spec = robotstudio::kit::jointSpec(*joint);
    if (axis.has_value()) {
        spec.axis = { axis->x, axis->y, axis->z };
    }
    if (offset.has_value()) {
        spec.offset = { offset->x, offset->y, offset->z };
    }
    if (rotation.has_value()) {
        spec.rotation = { rotation->x, rotation->y, rotation->z };
    }
    if (lower.has_value()) {
        spec.lower = *lower;
    }
    if (upper.has_value()) {
        spec.upper = *upper;
    }
    if (velocity.has_value()) {
        spec.velocity_limit = *velocity;
    }
    if (acceleration.has_value()) {
        spec.acceleration_limit = *acceleration;
    }

    co_return detail::commandResultOf(document->applyDefinitionEdit(
      [&](const vn::robotics::workcell::Device& definition) { return robotstudio::kit::setJoint(definition, joint_name, spec); }));
}

} // namespace robotstudio
