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
    return vn::appfw::translate("meshstudio", "Weld coincident vertices within a tolerance, optionally preserving UV and colour seams");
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

    const kit::WeldOptions defaults;

    CommandParameter tolerance;
    tolerance.name          = u8"tolerance";
    tolerance.kind          = CommandParameterKind::Double;
    tolerance.default_value = CommandValue(defaults.tolerance);
    tolerance.label         = vn::appfw::translate("meshstudio", "Tolerance");
    tolerance.description   = vn::appfw::translate("meshstudio", "Maximum distance between vertices to merge, in model units");
    tolerance.constraint    = CommandNumberInterval{ .lower = CommandNumberBound{ 0.0, false } };

    CommandParameter uv_seams;
    uv_seams.name          = u8"uv_seams";
    uv_seams.kind          = CommandParameterKind::Choice;
    uv_seams.choices       = kit::weldSeamNames();
    uv_seams.default_value = CommandValue(kit::weldSeamName(defaults.uv_seams));
    uv_seams.label         = vn::appfw::translate("meshstudio", "UV seams");
    uv_seams.description   = vn::appfw::translate("meshstudio", "Keep vertices with different texture coordinates separate, or merge across the seam");

    CommandParameter colour_seams;
    colour_seams.name          = u8"colour_seams";
    colour_seams.kind          = CommandParameterKind::Choice;
    colour_seams.choices       = kit::weldSeamNames();
    colour_seams.default_value = CommandValue(kit::weldSeamName(defaults.colour_seams));
    colour_seams.label         = vn::appfw::translate("meshstudio", "Colour seams");
    colour_seams.description   = vn::appfw::translate("meshstudio", "Keep vertices with different colours separate, or merge across the seam");

    set.parameters = { tolerance, uv_seams, colour_seams };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> WeldVerticesCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    kit::WeldOptions options;
    if (const auto tolerance = context->arguments().value<double>(u8"tolerance"); tolerance.has_value()) {
        options.tolerance = *tolerance;
    }
    if (const auto uv_seams = context->arguments().value<vn::String>(u8"uv_seams"); uv_seams.has_value()) {
        if (const auto parsed = kit::weldSeamFromName(*uv_seams)) {
            options.uv_seams = *parsed;
        }
    }
    if (const auto colour_seams = context->arguments().value<vn::String>(u8"colour_seams"); colour_seams.has_value()) {
        if (const auto parsed = kit::weldSeamFromName(*colour_seams)) {
            options.colour_seams = *parsed;
        }
    }
    co_return co_await runMeshWorkerEdit(
      context, vn::appfw::translate("meshstudio", "Welding vertices"),
      vn::appfw::translate("meshstudio", "Building the scene"),
      [options](vn::models::Model& working, vn::progress::ProgressRange range) {
          return kit::weldVertices(working, options, std::move(range));
      });
}

} // namespace meshstudio
