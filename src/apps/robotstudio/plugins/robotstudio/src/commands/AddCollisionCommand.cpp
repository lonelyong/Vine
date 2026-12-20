#include "AddCollisionCommand.hpp"

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>

#include "GeometrySupport.hpp"
#include "RoboticsDocumentTypes.hpp"

namespace robotstudio
{

VN_OBJECT_META_IMPL(AddCollisionCommand, vn::appfw::Command)

vn::String AddCollisionCommand::group() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Geometry");
}

vn::String AddCollisionCommand::description() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Add a collision geometry to a link or a rigid object");
}

vn::appfw::CommandRequirements AddCollisionCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    // BOTH DOCUMENT TYPES: the family decides what the owner means, so the command declares the product's one type list
    // instead of picking a type (2.27, 2.33).
    for (const char8_t* type_id : kRoboticsDocumentTypeIds) {
        requirements.document_types.emplace_back(type_id);
    }
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> AddCollisionCommand::parameterSets() const
{
    return detail::geometryParameterSets(description());
}

vn::async::Task<vn::appfw::CommandResult> AddCollisionCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    co_return co_await detail::addGeometryFromArguments(context, false);
}

} // namespace robotstudio
