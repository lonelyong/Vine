#include "CliActions.hpp"

#include <filesystem>
#include <optional>
#include <utility>
#include <vector>

#include <meshstudio/kit/Operations.hpp>
#include <vine/String.hpp>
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
using vn::appfw::CommandOutput;
using vn::appfw::CommandParameter;
using vn::appfw::CommandParameterKind;
using vn::appfw::CommandParameterSet;
using vn::appfw::CommandShape;
using vn::appfw::CommandStatus;
using vn::appfw::CommandValue;

/**
 * @brief Builds the declared parameter set of the `convert` mesh action.
 *
 * @return The single default parameter set: positional input/output paths, format/encoding and the optional
 *         processing options with the kit's own ratio domain.
 */
std::vector<CommandParameterSet> convertParameters()
{
    CommandParameter input;
    input.name             = u8"input";
    input.kind             = CommandParameterKind::File;
    input.position         = 0;
    input.required         = true;
    input.require_existing = true;
    input.description      = u8"Input model file";

    CommandParameter output;
    output.name             = u8"output";
    output.kind             = CommandParameterKind::File;
    output.position         = 1;
    output.required         = true;
    output.require_existing = false;
    output.description      = u8"Output mesh file";

    CommandParameter format;
    format.name        = u8"format";
    format.kind        = CommandParameterKind::Choice;
    format.choices     = meshstudio::kit::formatNames();
    format.description = u8"Output mesh format (default: the output path extension)";

    CommandParameter encoding;
    encoding.name          = u8"encoding";
    encoding.kind          = CommandParameterKind::Choice;
    encoding.choices       = { String(u8"binary"), String(u8"text") };
    encoding.default_value = CommandValue(String(u8"binary"));
    encoding.description   = u8"Encoding variant for formats that offer both";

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
    set.parameters = { std::move(input), std::move(output), std::move(format), std::move(encoding),
                       std::move(simplify), std::move(normals) };
    std::vector<CommandParameterSet> sets;
    sets.push_back(std::move(set));
    return sets;
}

/**
 * @brief Declares the successful result values of the `convert` action.
 *
 * @return The output path and resolved mesh format names.
 */
std::vector<CommandOutput> convertOutputs()
{
    return {
        CommandOutput{ String(u8"output"), CommandShape::leaf(CommandParameterKind::String) },
        CommandOutput{ String(u8"format"), CommandShape::leaf(CommandParameterKind::String) },
    };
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
    meshstudio::kit::ConvertOptions options;
    options.input  = std::filesystem::path(arguments.value<String>(u8"input").value_or(String{}).as_std_u8str());
    options.output = std::filesystem::path(arguments.value<String>(u8"output").value_or(String{}).as_std_u8str());
    if (const std::optional<String> format = arguments.value<String>(u8"format"); format.has_value()) {
        options.format = meshstudio::kit::formatFromName(*format);
    }
    const String encoding = arguments.value<String>(u8"encoding").value_or(String(u8"binary"));
    options.text          = encoding == u8"text";
    options.simplify      = arguments.value<double>(u8"simplify");
    if (const std::optional<String> normals = arguments.value<String>(u8"normals");
        normals.has_value() && *normals != u8"none") {
        meshstudio::kit::GenerateNormalsOptions normals_options;
        normals_options.smooth = *normals == u8"smooth";
        options.normals        = normals_options;
    }

    const vn::meshio::MeshFormat resolved = meshstudio::kit::resolveFormat(options);
    if (resolved == vn::meshio::MeshFormat::Unknown) {
        return CliActionResult(CommandStatus::InvalidArguments,
                               String(u8"No output format: the output path names none; pass --format"));
    }
    if (options.text && !vn::meshio::formatInfo(resolved).has_encoding) {
        return CliActionResult(CommandStatus::InvalidArguments,
                               String(u8"This format has no text variant: ")
                                 + String::fromUtf8(vn::meshio::formatName(resolved)));
    }

    const meshstudio::kit::OperationResult result = meshstudio::kit::convert(options, context.progress.range());
    if (!result.ok) {
        if (context.isCancelled()) {
            return CliActionResult(CommandStatus::Cancelled, result.message);
        }
        return CliActionResult(CommandStatus::Failed, result.message);
    }

    CliActionResult outcome(CommandStatus::Success);
    outcome.setOutput(u8"output", CommandValue(String(options.output.u8string())));
    outcome.setOutput(u8"format", CommandValue(String::fromUtf8(vn::meshio::formatName(resolved))));
    return outcome;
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
    convert.outputs     = convertOutputs();
    convert.run         = runConvert;
    return { std::move(convert) };
}

} // namespace meshstudio::cli
