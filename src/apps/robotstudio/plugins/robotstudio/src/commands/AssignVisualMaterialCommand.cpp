#include "AssignVisualMaterialCommand.hpp"

#include <cstddef>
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

VN_OBJECT_META_IMPL(AssignVisualMaterialCommand, vn::appfw::Command)

vn::String AssignVisualMaterialCommand::group() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Material");
}

vn::String AssignVisualMaterialCommand::description() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Assign a library material to one visual of a link");
}

vn::appfw::CommandRequirements AssignVisualMaterialCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(DeviceDocument::kTypeId) };
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> AssignVisualMaterialCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();

    CommandParameter visual;
    visual.name        = u8"visual";
    visual.kind        = CommandParameterKind::Integer;
    visual.position    = 0;
    visual.required    = true;
    visual.description = vn::appfw::translate(u8"robotstudio", u8"Visual index in the link (0 is the first)");

    CommandParameter material;
    material.name        = u8"material";
    material.kind        = CommandParameterKind::String;
    material.position    = 1;
    material.required    = true;
    material.description = vn::appfw::translate(u8"robotstudio", u8"Material name from the device library");

    // The link is optional because the picture's selection already names it; an explicit name wins so a script can
    // address a link without touching the view.
    CommandParameter link;
    link.name         = u8"link";
    link.kind         = CommandParameterKind::String;
    link.names_object = true;
    link.description  = vn::appfw::translate(u8"robotstudio", u8"Link whose visual changes; empty uses the selected link");

    set.parameters = { visual, material, link };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> AssignVisualMaterialCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    DeviceDocument* document = detail::deviceDocumentOf(context);
    if (document == nullptr || document->device() == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"The current document is not a device definition"));
    }

    const std::optional<int> visual = context->arguments().value<int>(u8"visual");
    if (!visual.has_value() || *visual < 0) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate(u8"robotstudio", u8"assign_visual_material needs a visual index"));
    }

    const std::optional<vn::String> material = context->arguments().value<vn::String>(u8"material");
    if (!material.has_value() || material->empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate(u8"robotstudio", u8"assign_visual_material needs a material name"));
    }

    auto* device = document->device();
    const std::optional<vn::String> link =
      detail::linkNameOf(context, *device, context->arguments().value<vn::String>(u8"link"));
    if (!link.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"Select a link to assign a material to"));
    }

    co_return detail::commandResultOf(document->applyDefinitionEdit(
      [&](const vn::robotics::workcell::Device& definition) {
          return robotstudio::kit::assignVisualMaterial(definition, *link, static_cast<std::size_t>(*visual), *material);
      }));
}

} // namespace robotstudio
