#include "SetLinkParentCommand.hpp"

#include <optional>
#include <utility>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <robotstudio/kit/DeviceEdit.hpp>

#include "DeviceEditSupport.hpp"
#include "EditSupport.hpp"

namespace robotstudio
{

VN_OBJECT_META_IMPL(SetLinkParentCommand, vn::appfw::Command)

vn::String SetLinkParentCommand::group() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Link");
}

vn::String SetLinkParentCommand::description() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Move a link under another parent link");
}

vn::appfw::CommandRequirements SetLinkParentCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(DeviceDocument::kTypeId) };
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> SetLinkParentCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();

    CommandParameter parent;
    parent.name         = u8"parent";
    parent.kind         = CommandParameterKind::String;
    parent.position     = 0;
    parent.required     = true;
    parent.names_object = true;
    parent.description  = vn::appfw::translate(u8"robotstudio", u8"New parent link");

    // The link is optional because the picture's selection already names it; an explicit name wins so a script can
    // address a link without touching the view.
    CommandParameter link;
    link.name         = u8"link";
    link.kind         = CommandParameterKind::String;
    link.names_object = true;
    link.description  = vn::appfw::translate(u8"robotstudio", u8"Link to re-parent; empty uses the selected link");

    set.parameters = { parent, link };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> SetLinkParentCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    DeviceDocument* document = detail::deviceDocumentOf(context);
    if (document == nullptr || document->device() == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"The current document is not a device definition"));
    }

    const std::optional<vn::String> parent = context->arguments().value<vn::String>(u8"parent");
    if (!parent.has_value() || parent->empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate(u8"robotstudio", u8"set_link_parent needs a parent link"));
    }

    auto* device = document->device();
    const std::optional<vn::String> link =
      detail::linkNameOf(context, *device, context->arguments().value<vn::String>(u8"link"));
    if (!link.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"Select a link to re-parent"));
    }

    co_return detail::commandResultOf(document->applyDefinitionEdit(
      [&](const vn::robotics::workcell::Device& definition) { return robotstudio::kit::setLinkParent(definition, *link, *parent); }));
}

} // namespace robotstudio
