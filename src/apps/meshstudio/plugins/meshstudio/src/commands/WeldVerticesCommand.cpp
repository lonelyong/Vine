#include "WeldVerticesCommand.hpp"

#include <utility>

#include <vine/appfw/Translation.hpp>
#include <meshstudio/kit/Operations.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshEditSupport.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(WeldVerticesCommand, vn::appfw::Command)

vn::String WeldVerticesCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Mesh");
}

vn::String WeldVerticesCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Weld coincident vertices, preserving UV and colour seams");
}

vn::appfw::CommandRequirements WeldVerticesCommand::requirements() const
{
    return meshDocumentRequirements();
}

vn::appfw::CommandAvailability WeldVerticesCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
{
    return requireMeshFaces(context, requirements());
}

std::vector<vn::appfw::CommandParameterSet> WeldVerticesCommand::parameterSets() const
{
    using vn::appfw::CommandNumberBound;
    using vn::appfw::CommandNumberInterval;
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;
    using vn::appfw::CommandValue;

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();

    CommandParameter tolerance;
    tolerance.name          = u8"tolerance";
    tolerance.kind          = CommandParameterKind::Double;
    tolerance.default_value = CommandValue(kit::WeldOptions{}.tolerance);
    tolerance.label         = vn::appfw::translate("meshstudio", "Tolerance");
    tolerance.description   = vn::appfw::translate("meshstudio", "Maximum distance between vertices to merge, in model units");
    tolerance.constraint    = CommandNumberInterval{ .lower = CommandNumberBound{ 0.0, false } };
    set.parameters          = { tolerance };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> WeldVerticesCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    kit::WeldOptions options;
    if (const auto tolerance = context->arguments().value<double>(u8"tolerance"); tolerance.has_value()) {
        options.tolerance = *tolerance;
    }
    co_return co_await runMeshWorkerEdit(
      context, vn::appfw::translate("meshstudio", "Welding vertices"),
      vn::appfw::translate("meshstudio", "Building the scene"),
      [options](vn::models::Model& working, vn::progress::ProgressRange range) {
          return kit::weldVertices(working, options, std::move(range));
      });
}

} // namespace meshstudio
