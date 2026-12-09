#include "RemoveLinkCommand.hpp"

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

VN_OBJECT_META_IMPL(RemoveLinkCommand, vn::appfw::Command)

vn::String RemoveLinkCommand::group() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Link");
}

vn::String RemoveLinkCommand::description() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Remove a link from the device definition");
}

vn::appfw::CommandRequirements RemoveLinkCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(DeviceDocument::kTypeId) };
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> RemoveLinkCommand::parameterSets() const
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
    link.description  = vn::appfw::translate(u8"robotstudio", u8"Link to remove; empty uses the selected link");

    set.parameters = { link };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> RemoveLinkCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    DeviceDocument* document = detail::deviceDocumentOf(context);
    if (document == nullptr || document->device() == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"The current document is not a device definition"));
    }

    auto* device = document->device();
    const std::optional<vn::String> link =
      detail::linkNameOf(context, *device, context->arguments().value<vn::String>(u8"link"));
    if (!link.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"Select a link to remove"));
    }

    const robotstudio::kit::EditResult installed =
      document->applyDefinitionEdit([&](const vn::robotics::workcell::Device& definition) {
          return robotstudio::kit::removeLink(definition, *link);
      });
    if (installed.ok && installed.changed) {
        // The removed link cannot stay selected; the device's base link is what a builder names with no link picked.
        if (auto* view = dynamic_cast<SceneRenderView*>(context->target().view); view != nullptr) {
            view->selectObject(device);
        }
    }
    co_return detail::commandResultOf(std::move(installed));
}

} // namespace robotstudio
