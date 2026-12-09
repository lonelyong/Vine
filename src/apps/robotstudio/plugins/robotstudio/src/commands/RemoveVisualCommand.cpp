#include "RemoveVisualCommand.hpp"

#include <optional>
#include <utility>
#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>

#include "EditSupport.hpp"
#include "GeometrySupport.hpp"
#include "RoboticsDocumentTypes.hpp"

namespace robotstudio
{

VN_OBJECT_META_IMPL(RemoveVisualCommand, vn::appfw::Command)

vn::String RemoveVisualCommand::group() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Geometry");
}

vn::String RemoveVisualCommand::description() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Remove a visual geometry from a link or a rigid object");
}

vn::appfw::CommandRequirements RemoveVisualCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    // Both document types, for the same reason `AddVisualCommand` declares them (2.27, 2.33).
    for (const char8_t* type_id : kRoboticsDocumentTypeIds) {
        requirements.document_types.emplace_back(type_id);
    }
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> RemoveVisualCommand::parameterSets() const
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
    visual.description = vn::appfw::translate(u8"robotstudio", u8"Visual geometry index in the owner (0 is the first)");

    CommandParameter owner;
    owner.name         = u8"owner";
    owner.kind         = CommandParameterKind::String;
    owner.names_object = true;
    owner.description  = vn::appfw::translate(
      u8"robotstudio", u8"Link (a device) or scene object (a scene) that loses the geometry; empty uses the selection");

    set.parameters = { visual, owner };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> RemoveVisualCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    RoboticsDocument* document = detail::roboticsDocumentOf(context);
    if (document == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"The current document is not a robot document"));
    }

    const std::optional<int> visual = context->arguments().value<int>(u8"visual");
    if (!visual.has_value() || *visual < 0) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate(u8"robotstudio", u8"remove_visual needs a visual geometry index"));
    }

    const std::optional<vn::String> owner =
      detail::geometryOwnerOf(context, *document, context->arguments().value<vn::String>(u8"owner"));
    if (!owner.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"Select a link or a rigid object to remove a visual geometry from"));
    }

    co_return detail::commandResultOf(document->removeVisual(*owner, static_cast<std::size_t>(*visual)));
}

} // namespace robotstudio
