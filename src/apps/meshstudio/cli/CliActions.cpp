#include "CliActions.hpp"

#include <optional>
#include <utility>
#include <vector>

#include <meshstudio/kit/Operations.hpp>
#include <vine/String.hpp>
#include <vine/apps/CliMeshConvert.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/meshio/MeshFormat.hpp>

namespace meshstudio::cli
{

namespace
{

using vn::String;
using vn::appfw::CliActionContext;
using vn::appfw::CliActionResult;
using vn::appfw::CliProductAction;
using vn::appfw::CommandArguments;
using vn::appfw::CommandNumberBound;
using vn::appfw::CommandNumberInterval;
using vn::appfw::CommandParameter;
using vn::appfw::CommandParameterKind;
using vn::appfw::CommandParameterSet;
using vn::appfw::CommandStatus;

/**
 * @brief Builds the declared parameter set of the `convert` mesh action.
 *
 * @return The single default parameter set: the shared input/output/format/encoding block followed by the optional
 *         processing options with the kit's own ratio domain.
 */
std::vector<CommandParameterSet> convertParameters()
{
    CommandParameter simplify;
    simplify.name        = u8"simplify";
    simplify.kind        = CommandParameterKind::Double;
    simplify.description = u8"Ratio of triangles to keep in (0, 1]";
    CommandNumberInterval ratio_interval;
    ratio_interval.lower = CommandNumberBound{ meshstudio::kit::kMinimumTriangleRatio, true };
    ratio_interval.upper = CommandNumberBound{ meshstudio::kit::kMaximumTriangleRatio, false };
    simplify.constraint  = ratio_interval;

    CommandParameter normals;
    normals.name        = u8"normals";
    normals.kind        = CommandParameterKind::Choice;
    normals.choices     = { String(u8"none"), String(u8"smooth"), String(u8"flat") };
    normals.description = u8"Generate normals before exporting: none, smooth or flat";

    CommandParameterSet set;
    set.parameters = vn::apps::meshConvertParameters(u8"Input model file", meshstudio::kit::formatNames());
    set.parameters.push_back(std::move(simplify));
    set.parameters.push_back(std::move(normals));
    return { std::move(set) };
}

/**
 * @brief Runs the complete mesh file -> mesh file conversion from canonical declared arguments.
 *
 * @details
 * - The framework has already parsed and validated the declared values (including the simplify ratio domain); this
 *   handler maps them to the kit options, keeps the kit-dependent format/encoding checks, then calls the kit with the
 *   action's progress/cancellation range. A caller error returns `InvalidArguments`; the runner appends the generated
 *   usage and maps the status to exit code 2.
 *
 * @param context   Action execution facts, including progress and stop token.
 * @param arguments Canonical declared arguments with defaults filled.
 * @return The action result; success declares the written path and resolved format.
 */
CliActionResult runConvert(const CliActionContext& context, const CommandArguments& arguments)
{
    const vn::apps::MeshConvertValues values = vn::apps::meshConvertValues(arguments);

    meshstudio::kit::ConvertOptions options;
    options.input  = values.input;
    options.output = values.output;
    options.text   = values.text;
    if (values.format.has_value()) {
        options.format = meshstudio::kit::formatFromName(*values.format);
    }
    options.simplify = arguments.value<double>(u8"simplify");
    if (const std::optional<String> normals = arguments.value<String>(u8"normals");
        normals.has_value() && *normals != u8"none") {
        meshstudio::kit::GenerateNormalsOptions normals_options;
        normals_options.smooth = *normals == u8"smooth";
        options.normals        = normals_options;
    }

    const vn::meshio::MeshFormat resolved = meshstudio::kit::resolveFormat(options);
    if (const String problem = vn::apps::meshConvertArgumentProblem(resolved, options.text); !problem.empty()) {
        return CliActionResult(CommandStatus::InvalidArguments, problem);
    }

    const meshstudio::kit::OperationResult result = meshstudio::kit::convert(options, context.progress.range());
    if (!result.ok) {
        if (context.isCancelled()) {
            return CliActionResult(CommandStatus::Cancelled, result.message);
        }
        return CliActionResult(CommandStatus::Failed, result.message);
    }

    return vn::apps::meshConvertSuccess(options.output, resolved);
}

} // namespace

std::vector<CliProductAction> cliActions()
{
    CliProductAction convert;
    convert.name        = u8"convert";
    convert.summary     = u8"Convert a mesh file to another format";
    convert.description = u8"Load a model file, optionally simplify it and author normals, then write it in the chosen "
                          u8"mesh format.";
    convert.parameters  = convertParameters();
    convert.outputs     = vn::apps::meshConvertOutputs();
    convert.run         = runConvert;
    return { std::move(convert) };
}

} // namespace meshstudio::cli
