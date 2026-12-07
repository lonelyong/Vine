#include "AddLinkCommand.hpp"

#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/math/Point3.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <robotstudio/kit/DeviceEdit.hpp>

#include "DeviceDocument.hpp"
#include "DeviceEditSupport.hpp"
#include "SceneRenderView.hpp"

namespace robotstudio
{

namespace
{

/// The joint kind a `joint` choice names.
robotstudio::kit::LinkJoint jointFrom(const vn::String& choice)
{
    if (choice == vn::String(u8"revolute")) {
        return robotstudio::kit::LinkJoint::Revolute;
    }
    if (choice == vn::String(u8"prismatic")) {
        return robotstudio::kit::LinkJoint::Prismatic;
    }
    return robotstudio::kit::LinkJoint::Fixed;
}

/// The axis a `axis` choice names; the default is the model's own Z.
vn::math::Vec3d axisFrom(const vn::String& choice)
{
    if (choice == vn::String(u8"x")) {
        return { 1.0, 0.0, 0.0 };
    }
    if (choice == vn::String(u8"y")) {
        return { 0.0, 1.0, 0.0 };
    }
    return { 0.0, 0.0, 1.0 };
}

} // namespace

VN_OBJECT_META_IMPL(AddLinkCommand, vn::appfw::Command)

vn::String AddLinkCommand::group() const
{
    return vn::appfw::translate("robotstudio", "Link");
}

vn::String AddLinkCommand::description() const
{
    return vn::appfw::translate("robotstudio", "Append a link to the device definition");
}

vn::appfw::CommandRequirements AddLinkCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(DeviceDocument::kTypeId) };
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> AddLinkCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;
    using vn::appfw::CommandValue;

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();

    CommandParameter name;
    name.name        = u8"name";
    name.kind        = CommandParameterKind::String;
    name.position    = 0;
    name.required    = true;
    name.description = vn::appfw::translate("robotstudio", "Name of the new link");

    CommandParameter parent;
    parent.name        = u8"parent";
    parent.kind        = CommandParameterKind::String;
    parent.description = vn::appfw::translate(
      "robotstudio", "Parent link; empty uses the selected link, else the last link");

    CommandParameter joint;
    joint.name          = u8"joint";
    joint.kind          = CommandParameterKind::Choice;
    joint.default_value = CommandValue(u8"fixed");
    joint.description   = vn::appfw::translate("robotstudio", "Joint kind the new link hangs on");
    joint.choices       = { vn::String(u8"fixed"), vn::String(u8"revolute"), vn::String(u8"prismatic") };

    CommandParameter axis;
    axis.name          = u8"axis";
    axis.kind          = CommandParameterKind::Choice;
    axis.default_value = CommandValue(u8"z");
    axis.description   = vn::appfw::translate("robotstudio", "Motion axis of a revolute or prismatic joint");
    axis.choices       = { vn::String(u8"x"), vn::String(u8"y"), vn::String(u8"z") };

    CommandParameter offset;
    offset.name          = u8"offset";
    offset.kind          = CommandParameterKind::Point3d;
    offset.default_value = CommandValue(vn::math::Point3d{});
    offset.description   = vn::appfw::translate(
      "robotstudio", "Joint placement in the parent link's base frame");

    set.parameters = { name, parent, joint, axis, offset };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> AddLinkCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* document = context != nullptr ? dynamic_cast<DeviceDocument*>(context->target().document) : nullptr;
    if (document == nullptr || document->device() == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("robotstudio", "The current document is not a device definition"));
    }

    const std::optional<vn::String> name = context->arguments().value<vn::String>(u8"name");
    if (!name.has_value() || name->empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate("robotstudio", "add_link needs a link name"));
    }

    auto* device = document->device();

    robotstudio::kit::LinkSpec spec;
    spec.name = *name;

    // The parent names a link of the definition that is about to be cloned, so the answer travels as a name.
    const std::optional<vn::String> parent = context->arguments().value<vn::String>(u8"parent");
    if (parent.has_value() && !parent->empty()) {
        spec.parent = *parent;
    }
    else {
        auto* view = dynamic_cast<SceneRenderView*>(context->target().view);
        const auto links = device->links();
        if (view != nullptr && view->selectedObject() == device && view->selectedLink() != kNoLink
            && view->selectedLink() < links.size() && links[view->selectedLink()] != nullptr) {
            spec.parent = links[view->selectedLink()]->name();
        }
        else if (!links.empty() && links.back() != nullptr) {
            spec.parent = links.back()->name();
        }
    }

    if (const std::optional<vn::String> joint = context->arguments().value<vn::String>(u8"joint"); joint.has_value()) {
        spec.joint = jointFrom(*joint);
    }
    if (const std::optional<vn::String> axis = context->arguments().value<vn::String>(u8"axis"); axis.has_value()) {
        spec.axis = axisFrom(*axis);
    }
    if (const std::optional<vn::math::Point3d> offset = context->arguments().value<vn::math::Point3d>(u8"offset");
        offset.has_value()) {
        spec.offset = { offset->x, offset->y, offset->z };
    }

    const vn::appfw::CommandResult installed =
      detail::installEdit(*document, robotstudio::kit::addLink(*device, spec));
    if (!installed.succeeded()) {
        co_return installed;
    }

    // The edit's result is the new link; selecting it is what makes the info panel show what was just created.
    if (auto* view = dynamic_cast<SceneRenderView*>(context->target().view); view != nullptr) {
        const auto links = device->links();
        for (std::size_t index = 0; index < links.size(); ++index) {
            if (links[index] != nullptr && links[index]->name() == spec.name) {
                view->selectLink(device, static_cast<std::uint32_t>(index));
                break;
            }
        }
    }

    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace robotstudio
