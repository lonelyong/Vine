#include "WeldVerticesCommand.hpp"

#include <utility>

#include <vine/appfw/Translation.hpp>
#include <meshstudio/kit/Operations.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshDocument.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(WeldVerticesCommand, vn::appfw::Command)

vn::String WeldVerticesCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Mesh");
}

vn::String WeldVerticesCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Weld coincident vertices");
}

vn::appfw::CommandRequirements WeldVerticesCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(MeshDocument::kTypeId) };
    return requirements;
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
    tolerance.description   = vn::appfw::translate("meshstudio", "Maximum distance between vertices to merge");
    tolerance.constraint    = CommandNumberInterval{ .lower = CommandNumberBound{ 0.0, false } };
    set.parameters          = { tolerance };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> WeldVerticesCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    MeshDocument* document = targetMeshDocument(context);
    if (document == nullptr || document->model() == nullptr) {
        co_return noMeshDocument();
    }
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
