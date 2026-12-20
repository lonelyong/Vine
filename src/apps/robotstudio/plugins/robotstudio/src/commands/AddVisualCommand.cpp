#include "AddVisualCommand.hpp"

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>

#include "GeometrySupport.hpp"
#include "RoboticsDocumentTypes.hpp"

namespace robotstudio
{

VN_OBJECT_META_IMPL(AddVisualCommand, vn::appfw::Command)

vn::String AddVisualCommand::group() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Geometry");
}

vn::String AddVisualCommand::description() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Add a visual geometry to a link or a rigid object");
}

vn::appfw::CommandRequirements AddVisualCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    // BOTH DOCUMENT TYPES: the family decides what the owner means, so the command declares the product's one type list
    // instead of picking a type (2.27, 2.33).
    for (const char8_t* type_id : kRoboticsDocumentTypeIds) {
        requirements.document_types.emplace_back(type_id);
    }
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> AddVisualCommand::parameterSets() const
{
    return detail::geometryParameterSets(description());
}

vn::async::Task<vn::appfw::CommandResult> AddVisualCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    co_return co_await detail::addGeometryFromArguments(context, true);
}

} // namespace robotstudio
