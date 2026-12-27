#include "CliActions.hpp"

#include <utility>
#include <vector>

#include <brepstudio/kit/Export.hpp>
#include <brepstudio/kit/Operations.hpp>
#include <vine/String.hpp>
#include <vine/apps/CliMeshConvert.hpp>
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
using vn::appfw::CommandParameterSet;
using vn::appfw::CommandStatus;

/**
 * @brief Builds the declared parameter set of the `convert` B-rep to mesh action.
 *
 * @return The single default parameter set: the shared input/output/format/encoding block.
 */
std::vector<CommandParameterSet> convertParameters()
{
    CommandParameterSet set;
    set.parameters = vn::apps::meshConvertParameters(u8"Input B-rep file (STEP, IGES or BREP)",
                                                     brepstudio::kit::meshFormatNames());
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
    const vn::apps::MeshConvertValues values = vn::apps::meshConvertValues(arguments);

    brepstudio::kit::ConvertOptions options;
    options.input  = values.input;
    options.output = values.output;
    options.text   = values.text;
    if (values.format.has_value()) {
        options.format = brepstudio::kit::meshFormatFromName(*values.format);
    }

    const vn::meshio::MeshFormat resolved = brepstudio::kit::resolveMeshFormat(options);
    if (const String problem = vn::apps::meshConvertArgumentProblem(resolved, options.text); !problem.empty()) {
        return CliActionResult(CommandStatus::InvalidArguments, problem);
    }

    const brepstudio::kit::ConvertResult result = brepstudio::kit::convertBrepFile(options, context.progress.range());
    if (!result.ok) {
        if (context.isCancelled()) {
            return CliActionResult(CommandStatus::Cancelled, result.reason);
        }
        return CliActionResult(CommandStatus::Failed, result.reason);
    }

    return vn::apps::meshConvertSuccess(options.output, resolved);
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
    convert.outputs     = vn::apps::meshConvertOutputs();
    convert.run         = runConvert;
    return { std::move(convert) };
}

} // namespace brepstudio::cli
