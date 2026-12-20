#include "SetCollisionCommand.hpp"

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>

#include "GeometrySupport.hpp"
#include "RoboticsDocumentTypes.hpp"

namespace robotstudio
{

VN_OBJECT_META_IMPL(SetCollisionCommand, vn::appfw::Command)

vn::String SetCollisionCommand::group() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Geometry");
}

vn::String SetCollisionCommand::description() const
{
    return vn::appfw::translate(u8"robotstudio",
                                u8"Replace the shape and the placement of a collision geometry of a link or a rigid object");
}

vn::appfw::CommandRequirements SetCollisionCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    // BOTH DOCUMENT TYPES: the family decides what the owner means, exactly as the create and remove pairs do (2.27,
    // 2.33).
    for (const char8_t* type_id : kRoboticsDocumentTypeIds) {
        requirements.document_types.emplace_back(type_id);
    }
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> SetCollisionCommand::parameterSets() const
{
    return detail::geometryEditParameterSets(
      description(), vn::String(u8"collision"),
      vn::appfw::translate(u8"robotstudio", u8"Collision geometry index in the owner (0 is the first)"));
}

vn::async::Task<vn::appfw::CommandResult> SetCollisionCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    co_return co_await detail::setGeometryFromArguments(context, false);
}

} // namespace robotstudio
