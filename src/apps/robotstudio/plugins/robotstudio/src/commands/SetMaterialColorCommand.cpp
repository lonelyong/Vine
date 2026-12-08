#include "SetMaterialColorCommand.hpp"

#include <optional>
#include <utility>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <robotstudio/kit/DeviceEdit.hpp>

#include "DeviceEditSupport.hpp"
#include "EditSupport.hpp"
#include "MaterialEditSupport.hpp"

namespace robotstudio
{

VN_OBJECT_META_IMPL(SetMaterialColorCommand, vn::appfw::Command)

vn::String SetMaterialColorCommand::group() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Material");
}

vn::String SetMaterialColorCommand::description() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Recolour a material of the device definition");
}

vn::appfw::CommandRequirements SetMaterialColorCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(DeviceDocument::kTypeId) };
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> SetMaterialColorCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;
    using vn::appfw::CommandValue;

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();

    CommandParameter material;
    material.name        = u8"material";
    material.kind        = CommandParameterKind::String;
    material.position    = 0;
    material.required    = true;
    material.description = vn::appfw::translate(u8"robotstudio", u8"Material to recolour");

    // All four channels are required: a colour is four values, and an absent channel would need a second meaning. The
    // description is translated AT THE CALL SITE, the way every extractable string is.
    const auto channel = [](const char8_t* parameter_name, int position, const vn::String& description) {
        CommandParameter channel_parameter;
        channel_parameter.name        = parameter_name;
        channel_parameter.kind        = CommandParameterKind::Integer;
        channel_parameter.position    = position;
        channel_parameter.required    = true;
        channel_parameter.description = description;
        return channel_parameter;
    };

    set.parameters = { material,
                       channel(u8"red", 1, vn::appfw::translate(u8"robotstudio", u8"Red channel, 0..255")),
                       channel(u8"green", 2, vn::appfw::translate(u8"robotstudio", u8"Green channel, 0..255")),
                       channel(u8"blue", 3, vn::appfw::translate(u8"robotstudio", u8"Blue channel, 0..255")),
                       channel(u8"alpha", 4, vn::appfw::translate(u8"robotstudio", u8"Alpha channel, 0..255")) };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> SetMaterialColorCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    DeviceDocument* document = detail::deviceDocumentOf(context);
    if (document == nullptr || document->device() == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"The current document is not a device definition"));
    }

    const std::optional<vn::String> material = context->arguments().value<vn::String>(u8"material");
    if (!material.has_value() || material->empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate(u8"robotstudio", u8"set_material_color needs a material name"));
    }

    const std::optional<vn::Colorf> color = detail::colorFromArguments(context->arguments());
    if (!color.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate(u8"robotstudio", u8"set_material_color needs RGBA channels in 0..255"));
    }

    co_return detail::commandResultOf(document->applyDefinitionEdit(
      [&](const vn::robotics::workcell::Device& definition) {
          return robotstudio::kit::setMaterialColor(definition, *material, *color);
      }));
}

} // namespace robotstudio
