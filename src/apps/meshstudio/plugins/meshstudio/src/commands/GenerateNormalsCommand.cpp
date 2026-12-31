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
    return vn::appfw::translate("meshstudio", "Generate smooth, auto-smooth or flat normals for the current model");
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

    const kit::GenerateNormalsOptions defaults;

    CommandParameter mode;
    mode.name          = u8"mode";
    mode.kind          = CommandParameterKind::Choice;
    mode.choices       = kit::normalShadingNames();
    mode.default_value = CommandValue(kit::normalShadingName(defaults.shading));
    mode.label         = vn::appfw::translate("meshstudio", "Shading");
    mode.description   = vn::appfw::translate("meshstudio", "Smooth across shared vertices, smooth by crease angle (auto) or per face (flat)");

    CommandParameter crease_angle;
    crease_angle.name          = u8"crease_angle";
    crease_angle.kind          = CommandParameterKind::Double;
    crease_angle.default_value = CommandValue(defaults.crease_angle_degrees);
    crease_angle.label         = vn::appfw::translate("meshstudio", "Crease angle");
    crease_angle.description   = vn::appfw::translate("meshstudio", "Maximum angle between faces that still shade smoothly in auto mode, in degrees");
    crease_angle.constraint =
      vn::appfw::CommandNumberInterval{ .lower = vn::appfw::CommandNumberBound{ kit::kMinimumCreaseAngleDegrees, false },
                                        .upper = vn::appfw::CommandNumberBound{ kit::kMaximumCreaseAngleDegrees, false } };

    CommandParameter weighting;
    weighting.name          = u8"weighting";
    weighting.kind          = CommandParameterKind::Choice;
    weighting.choices       = kit::normalWeightingNames();
    weighting.default_value = CommandValue(kit::normalWeightingName(defaults.weighting));
    weighting.label         = vn::appfw::translate("meshstudio", "Normal weighting");
    weighting.description   = vn::appfw::translate("meshstudio", "Weight smooth normals by face area, corner angle or equally");

    set.parameters = { mode, crease_angle, weighting };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> GenerateNormalsCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    kit::GenerateNormalsOptions options;
    if (const auto mode = context->arguments().value<vn::String>(u8"mode"); mode.has_value()) {
        if (const auto parsed = kit::normalShadingFromName(*mode)) {
            options.shading = *parsed;
        }
    }
    if (const auto crease_angle = context->arguments().value<double>(u8"crease_angle"); crease_angle.has_value()) {
        options.crease_angle_degrees = *crease_angle;
    }
    if (const auto weighting = context->arguments().value<vn::String>(u8"weighting"); weighting.has_value()) {
        if (const auto parsed = kit::normalWeightingFromName(*weighting)) {
            options.weighting = *parsed;
        }
    }

    co_return co_await runMeshWorkerEdit(
      context, vn::appfw::translate("meshstudio", "Generating normals"),
      vn::appfw::translate("meshstudio", "Building the scene"),
      [options](vn::models::Model& working, vn::progress::ProgressRange range) {
          return kit::generateNormals(working, options, std::move(range));
      });
}

} // namespace meshstudio
