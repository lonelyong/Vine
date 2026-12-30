#include "CliActions.hpp"

#include <utility>
#include <vector>

#include <brepstudio/kit/Export.hpp>
#include <brepstudio/kit/Operations.hpp>
#include <vine/String.hpp>
#include <vine/apps/CliMeshFile.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/meshio/MeshFormat.hpp>

namespace brepstudio::cli
{

namespace
{

using vn::String;
using vn::appfw::CliActionContext;
using vn::appfw::CliActionResult;
using vn::appfw::CliProductAction;
using vn::appfw::CommandArguments;
using vn::appfw::CommandParameter;
using vn::appfw::CommandParameterKind;
using vn::appfw::CommandParameterSet;
using vn::appfw::CommandStatus;
using vn::appfw::CommandValue;

/**
 * @brief Builds the declared parameter set of the `convert` B-rep to mesh action.
 *
 * @return The single default parameter set: the shared input/output/format/encoding block.
 */
std::vector<CommandParameterSet> convertParameters()
{
    CommandParameterSet set;
    set.parameters = vn::apps::meshFileParameters(u8"Input B-rep file (STEP, IGES or BREP)",
                                                  brepstudio::kit::meshFormatNames());
    // The shared block carries input/output/--format/--encoding; convert adds the material grouping choice.

    CommandParameter materials;
    materials.name          = u8"materials";
    materials.kind          = CommandParameterKind::Choice;
    materials.choices       = { String(u8"single"), String(u8"per_part") };
    materials.default_value = CommandValue(String(u8"single"));
    materials.description   = u8"Use one material for the whole model or one material per part";
    set.parameters.push_back(std::move(materials));

    return { std::move(set) };
}

/**
 * @brief Runs the complete B-rep file -> mesh file conversion from canonical declared arguments.
 *
 * @details
 * - The framework has already converted and validated the declared values; this handler maps them to the kit options,
 *   keeps only kit-dependent semantic checks (resolved target format and text-variant support), then calls the kit
 *   with the action's progress/cancellation range. A caller error returns `InvalidArguments` without the usage line -
 *   the runner appends the generated usage and maps the status to exit code 2.
 *
 * @param context   Action execution facts, including progress and stop token.
 * @param arguments Canonical declared arguments with defaults filled.
 * @return The action result; success declares the written path and resolved format.
 */
CliActionResult runConvert(const CliActionContext& context, const CommandArguments& arguments)
{
    const vn::apps::MeshFileValues values = vn::apps::meshFileValues(arguments);

    brepstudio::kit::ConvertOptions options;
    options.input  = values.input;
    options.output = values.output;
    options.text   = values.text;
    if (values.format.has_value()) {
        options.format = brepstudio::kit::meshFormatFromName(*values.format);
    }
    options.material_mode = *arguments.value<String>(u8"materials") == u8"per_part"
                              ? brepstudio::kit::MeshExportMaterialMode::PerPart
                              : brepstudio::kit::MeshExportMaterialMode::Single;

    const vn::meshio::MeshFormat resolved = brepstudio::kit::resolveMeshFormat(options);
    if (const String problem = vn::apps::meshFileArgumentProblem(resolved, options.text); !problem.empty()) {
        return CliActionResult(CommandStatus::InvalidArguments, problem);
    }

    const brepstudio::kit::ConvertResult result = brepstudio::kit::convertBrepFile(options, context.progress.range());
    if (!result.ok) {
        if (context.isCancelled()) {
            return CliActionResult(CommandStatus::Cancelled, result.reason);
        }
        return CliActionResult(CommandStatus::Failed, result.reason);
    }

    return vn::apps::meshFileSuccess(options.output, resolved);
}

} // namespace

std::vector<CliProductAction> cliActions()
{
    CliProductAction convert;
    convert.name        = u8"convert";
    convert.summary     = u8"Convert a B-rep file to a mesh file";
    convert.description = u8"Read a STEP, IGES or BREP file through the product assembly reader and write its derived "
                          u8"triangle geometry in the chosen mesh format.";
    convert.parameters  = convertParameters();
    convert.outputs     = vn::apps::meshFileOutputs();
    convert.run         = runConvert;
    return { std::move(convert) };
}

} // namespace brepstudio::cli
