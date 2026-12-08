#include "RemoveCollisionCommand.hpp"

#include <optional>
#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>

#include "GeometrySupport.hpp"
#include "EditSupport.hpp"
#include "RoboticsDocumentTypes.hpp"

namespace robotstudio
{

VN_OBJECT_META_IMPL(RemoveCollisionCommand, vn::appfw::Command)

vn::String RemoveCollisionCommand::group() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Geometry");
}

vn::String RemoveCollisionCommand::description() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Remove a collision geometry from a link or a rigid object");
}

vn::appfw::CommandRequirements RemoveCollisionCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    // Both document types, for the same reason `AddCollisionCommand` declares them (2.27, 2.33).
    for (const char8_t* type_id : kRoboticsDocumentTypeIds) {
        requirements.document_types.emplace_back(type_id);
    }
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> RemoveCollisionCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();

    CommandParameter collision;
    collision.name        = u8"collision";
    collision.kind        = CommandParameterKind::Integer;
    collision.position    = 0;
    collision.required    = true;
    collision.description = vn::appfw::translate(u8"robotstudio", u8"Collision body index in the owner (0 is the first)");

    CommandParameter owner;
    owner.name        = u8"owner";
    owner.kind        = CommandParameterKind::String;
    owner.description = vn::appfw::translate(
      u8"robotstudio", u8"Link (a device) or scene object (a scene) that loses the body; empty uses the selection");

    set.parameters = { collision, owner };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> RemoveCollisionCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    RoboticsDocument* document = detail::roboticsDocumentOf(context);
    if (document == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"The current document is not a robot document"));
    }

    const std::optional<int> collision = context->arguments().value<int>(u8"collision");
    if (!collision.has_value() || *collision < 0) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate(u8"robotstudio", u8"remove_collision needs a collision body index"));
    }

    const std::optional<vn::String> owner =
      detail::geometryOwnerOf(context, *document, context->arguments().value<vn::String>(u8"owner"));
    if (!owner.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"Select a link or a rigid object to remove a collision body from"));
    }

    co_return detail::commandResultOf(document->removeCollision(*owner, static_cast<std::size_t>(*collision)));
}

} // namespace robotstudio
