#include "AddMaterialCommand.hpp"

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

VN_OBJECT_META_IMPL(AddMaterialCommand, vn::appfw::Command)

vn::String AddMaterialCommand::group() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Material");
}

vn::String AddMaterialCommand::description() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Add a colour material to the device definition");
}

vn::appfw::CommandRequirements AddMaterialCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(DeviceDocument::kTypeId) };
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> AddMaterialCommand::parameterSets() const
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
    name.description = vn::appfw::translate(u8"robotstudio", u8"Name of the new material");

    // A channel is optional with an opaque-white default: a call that names only the material creates a white one, and
    // the form a panel opens starts from the same value.
    // The description is translated AT THE CALL SITE: `lupdate` extracts `translate(context, literal)` pairs, so a
    // literal hidden behind this helper's parameter would never reach the catalogue.
    const auto channel = [](const char8_t* parameter_name, int position, const vn::String& description) {
        CommandParameter channel_parameter;
        channel_parameter.name          = parameter_name;
        channel_parameter.kind          = CommandParameterKind::Integer;
        channel_parameter.position      = position;
        channel_parameter.default_value = CommandValue(255);
        channel_parameter.description   = description;
        return channel_parameter;
    };

    set.parameters = { name,
                       channel(u8"red", 1, vn::appfw::translate(u8"robotstudio", u8"Red channel, 0..255")),
                       channel(u8"green", 2, vn::appfw::translate(u8"robotstudio", u8"Green channel, 0..255")),
                       channel(u8"blue", 3, vn::appfw::translate(u8"robotstudio", u8"Blue channel, 0..255")),
                       channel(u8"alpha", 4, vn::appfw::translate(u8"robotstudio", u8"Alpha channel, 0..255")) };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> AddMaterialCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    DeviceDocument* document = detail::deviceDocumentOf(context);
    if (document == nullptr || document->device() == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"The current document is not a device definition"));
    }

    const std::optional<vn::String> name = context->arguments().value<vn::String>(u8"name");
    if (!name.has_value() || name->empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate(u8"robotstudio", u8"add_material needs a material name"));
    }

    const std::optional<vn::Colorf> color = detail::colorFromArguments(context->arguments());
    if (!color.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate(u8"robotstudio", u8"add_material needs RGBA channels in 0..255"));
    }

    robotstudio::kit::MaterialSpec spec;
    spec.name  = *name;
    spec.color = *color;
    co_return detail::commandResultOf(document->applyDefinitionEdit(
      [&](const vn::robotics::workcell::Device& definition) { return robotstudio::kit::addMaterial(definition, spec); }));
}

} // namespace robotstudio
