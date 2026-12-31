#include "GenerateNormalsCommand.hpp"

#include <utility>

#include <vine/appfw/Translation.hpp>
#include <meshstudio/kit/Operations.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshEditSupport.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(GenerateNormalsCommand, vn::appfw::Command)

vn::String GenerateNormalsCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Mesh");
}

vn::String GenerateNormalsCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Generate smooth or flat normals for the current model");
}

vn::appfw::CommandRequirements GenerateNormalsCommand::requirements() const
{
    return meshDocumentRequirements();
}

vn::appfw::CommandAvailability GenerateNormalsCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
{
    return requireMeshFaces(context, requirements());
}

std::vector<vn::appfw::CommandParameterSet> GenerateNormalsCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;
    using vn::appfw::CommandValue;

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();

    CommandParameter mode;
    mode.name          = u8"mode";
    mode.kind          = CommandParameterKind::Choice;
    mode.choices       = { u8"smooth", u8"flat" };
    mode.default_value = CommandValue(kit::GenerateNormalsOptions{}.smooth ? u8"smooth" : u8"flat");
    mode.label         = vn::appfw::translate("meshstudio", "Shading");
    mode.description   = vn::appfw::translate("meshstudio", "Normals across shared vertices (smooth) or per face (flat)");

    set.parameters = { mode };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> GenerateNormalsCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    kit::GenerateNormalsOptions options;
    if (const auto mode = context->arguments().value<vn::String>(u8"mode"); mode.has_value()) {
        options.smooth = mode->as_std_u8str() != u8"flat";
    }

    co_return co_await runMeshWorkerEdit(
      context, vn::appfw::translate("meshstudio", "Generating normals"),
      vn::appfw::translate("meshstudio", "Building the scene"),
      [options](vn::models::Model& working, vn::progress::ProgressRange range) {
          return kit::generateNormals(working, options, std::move(range));
      });
}

} // namespace meshstudio
