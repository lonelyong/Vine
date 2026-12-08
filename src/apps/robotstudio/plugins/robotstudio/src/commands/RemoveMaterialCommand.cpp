#include "RemoveMaterialCommand.hpp"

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

VN_OBJECT_META_IMPL(RemoveMaterialCommand, vn::appfw::Command)

vn::String RemoveMaterialCommand::group() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Material");
}

vn::String RemoveMaterialCommand::description() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Remove an unused material from the device definition");
}

vn::appfw::CommandRequirements RemoveMaterialCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(DeviceDocument::kTypeId) };
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> RemoveMaterialCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();

    CommandParameter material;
    material.name        = u8"material";
    material.kind        = CommandParameterKind::String;
    material.position    = 0;
    material.required    = true;
    material.description = vn::appfw::translate(u8"robotstudio", u8"Material to remove");

    set.parameters = { material };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> RemoveMaterialCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    DeviceDocument* document = detail::deviceDocumentOf(context);
    if (document == nullptr || document->device() == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"The current document is not a device definition"));
    }

    const std::optional<vn::String> material = context->arguments().value<vn::String>(u8"material");
    if (!material.has_value() || material->empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate(u8"robotstudio", u8"remove_material needs a material name"));
    }

    co_return detail::commandResultOf(document->applyDefinitionEdit(
      [&](const vn::robotics::workcell::Device& definition) { return robotstudio::kit::removeMaterial(definition, *material); }));
}

} // namespace robotstudio
