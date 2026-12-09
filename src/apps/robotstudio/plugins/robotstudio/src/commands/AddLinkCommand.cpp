#include "AddLinkCommand.hpp"

#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <robotstudio/kit/DeviceEdit.hpp>

#include "DeviceDocument.hpp"
#include "DeviceEditSupport.hpp"
#include "EditSupport.hpp"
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
    name.label       = vn::appfw::translate("robotstudio", "Name");
    name.description = vn::appfw::translate("robotstudio", "Name of the new link");

    // Three facts, and only creation-time ones: what the link is called, which link carries it, and how that
    // connection moves. The joint's axis, limits and pose belong to `set_joint` (the Joint page and its form), so a
    // builder does not have to place a link before it exists (3.15, G1).
    CommandParameter parent;
    parent.name         = u8"parent";
    parent.kind         = CommandParameterKind::String;
    parent.names_object = true;
    parent.label        = vn::appfw::translate("robotstudio", "Parent");
    parent.description  = vn::appfw::translate(
      "robotstudio", "Parent link; empty uses the selected link, else the base link");

    CommandParameter joint;
    joint.name          = u8"joint";
    joint.kind          = CommandParameterKind::Choice;
    joint.default_value = CommandValue(u8"fixed");
    joint.label         = vn::appfw::translate("robotstudio", "Joint");
    joint.description   = vn::appfw::translate("robotstudio", "Joint kind the new link hangs on");
    joint.choices       = { vn::String(u8"fixed"), vn::String(u8"revolute"), vn::String(u8"prismatic") };

    set.parameters = { name, parent, joint };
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
        // The picture's selection names the parent when it has one; otherwise the base link does, because a chain is
        // grown from its root and "the last link" is an order rather than a structure. A definition with no links has
        // no base link and no parent at all: the new link becomes its base link (`kit::addLink`).
        auto* view = dynamic_cast<SceneRenderView*>(context->target().view);
        const auto links = device->links();
        if (view != nullptr && view->selectedObject() == device && view->selectedLink() != kNoLink
            && view->selectedLink() < links.size() && links[view->selectedLink()] != nullptr) {
            spec.parent = links[view->selectedLink()]->name();
        }
        else if (const auto base = device->baseLink(); base != nullptr) {
            spec.parent = base->name();
        }
    }

    if (const std::optional<vn::String> joint = context->arguments().value<vn::String>(u8"joint"); joint.has_value()) {
        spec.joint = jointFrom(*joint);
    }

    const vn::appfw::CommandResult installed = detail::commandResultOf(document->applyDefinitionEdit(
      [&](const vn::robotics::workcell::Device& definition) { return robotstudio::kit::addLink(definition, spec); }));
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
