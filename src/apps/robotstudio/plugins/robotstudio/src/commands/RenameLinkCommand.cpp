#include "RenameLinkCommand.hpp"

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

VN_OBJECT_META_IMPL(RenameLinkCommand, vn::appfw::Command)

vn::String RenameLinkCommand::group() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Link");
}

vn::String RenameLinkCommand::description() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Rename a link of the device definition");
}

vn::appfw::CommandRequirements RenameLinkCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(DeviceDocument::kTypeId) };
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> RenameLinkCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();

    CommandParameter link;
    link.name         = u8"link";
    link.kind         = CommandParameterKind::String;
    link.names_object = true;
    link.description  = vn::appfw::translate(u8"robotstudio", u8"Link to rename; empty uses the selected link");

    CommandParameter name;
    name.name        = u8"name";
    name.kind        = CommandParameterKind::String;
    name.position    = 0;
    name.required    = true;
    name.label       = vn::appfw::translate(u8"robotstudio", u8"New name");
    name.description = vn::appfw::translate(u8"robotstudio", u8"New name of the link");

    set.parameters = { link, name };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> RenameLinkCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    DeviceDocument* document = detail::deviceDocumentOf(context);
    if (document == nullptr || document->device() == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"The current document is not a device definition"));
    }

    const std::optional<vn::String> name = context->arguments().value<vn::String>(u8"name");
    if (!name.has_value() || name->empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate(u8"robotstudio", u8"rename_link needs a new link name"));
    }

    auto* device = document->device();
    const std::optional<vn::String> link =
      detail::linkNameOf(context, *device, context->arguments().value<vn::String>(u8"link"));
    if (!link.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"Select a link to rename"));
    }

    co_return detail::commandResultOf(document->applyDefinitionEdit(
      [&](const vn::robotics::workcell::Device& definition) { return robotstudio::kit::renameLink(definition, *link, *name); }));
}

} // namespace robotstudio
