#include "SetVisualCommand.hpp"

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>

#include "GeometrySupport.hpp"
#include "RoboticsDocumentTypes.hpp"

namespace robotstudio
{

VN_OBJECT_META_IMPL(SetVisualCommand, vn::appfw::Command)

vn::String SetVisualCommand::group() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Geometry");
}

vn::String SetVisualCommand::description() const
{
    return vn::appfw::translate(u8"robotstudio",
                                u8"Replace the shape and the placement of a visual geometry of a link or a rigid object");
}

vn::appfw::CommandRequirements SetVisualCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    // Both document types, for the same reason `set_collision` declares them (2.27, 2.33).
    for (const char8_t* type_id : kRoboticsDocumentTypeIds) {
        requirements.document_types.emplace_back(type_id);
    }
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> SetVisualCommand::parameterSets() const
{
    return detail::geometryEditParameterSets(
      description(), vn::String(u8"visual"),
      vn::appfw::translate(u8"robotstudio", u8"Visual geometry index in the owner (0 is the first)"));
}

vn::async::Task<vn::appfw::CommandResult> SetVisualCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    co_return co_await detail::setGeometryFromArguments(context, true);
}

} // namespace robotstudio
