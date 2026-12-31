#include "CliActions.hpp"

#include <utility>
#include <vector>

#include <meshstudio/kit/Operations.hpp>
#include <vine/String.hpp>
#include <vine/apps/CliMeshFile.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/meshio/MeshFormat.hpp>
#include <vine/progress/ProgressRange.hpp>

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
using vn::appfw::CommandValue;

/**
 * @brief Builds the declared parameter set every MeshStudio file action starts from.
 *
 * @return The shared input/output/format/encoding block, ready for an action's own options.
 */
CommandParameterSet meshFileParameterSet()
{
    CommandParameterSet set;
    set.parameters = vn::apps::meshFileParameters(u8"Input model file", meshstudio::kit::formatNames());
    return set;
}

/**
 * @brief Builds the declared parameter set of the `convert` mesh action.
 *
 * @return The single default parameter set: the shared input/output/format/encoding block.
 */
std::vector<CommandParameterSet> convertParameters()
{
    return { meshFileParameterSet() };
}

/**
 * @brief Builds the declared parameter set of the `simplify` mesh action.
 *
 * @return The single default parameter set: the shared block plus `--ratio`, constrained by the kit's ratio domain.
 */
std::vector<CommandParameterSet> simplifyParameters()
{
    const meshstudio::kit::SimplifyOptions defaults;

    CommandParameter ratio;
    ratio.name          = u8"ratio";
    ratio.kind          = CommandParameterKind::Double;
    ratio.default_value = CommandValue(defaults.ratio);
    ratio.description   = u8"Fraction of triangles to keep";
    ratio.constraint    = CommandNumberInterval{ .lower = CommandNumberBound{ meshstudio::kit::kMinimumTriangleRatio, true },
                                                 .upper = CommandNumberBound{ meshstudio::kit::kMaximumTriangleRatio, false } };

    CommandParameter boundary;
    boundary.name          = u8"boundary";
    boundary.kind          = CommandParameterKind::Choice;
    boundary.choices       = meshstudio::kit::simplifyBoundaryNames();
    boundary.default_value = CommandValue(meshstudio::kit::simplifyBoundaryName(defaults.boundary));
    boundary.description   = u8"Let clustering move boundary vertices (free) or keep open-boundary vertices fixed (preserve)";

    CommandParameterSet set = meshFileParameterSet();
    set.parameters.push_back(std::move(ratio));
    set.parameters.push_back(std::move(boundary));
    return { std::move(set) };
}

/**
 * @brief Builds the declared parameter set of the `generate-normals` mesh action.
 *
 * @return The single default parameter set: the shared block plus `--mode` (smooth or flat, default smooth).
 */
std::vector<CommandParameterSet> generateNormalsParameters()
{
    const meshstudio::kit::GenerateNormalsOptions defaults;

    CommandParameter mode;
    mode.name          = u8"mode";
    mode.kind          = CommandParameterKind::Choice;
    mode.choices       = meshstudio::kit::normalShadingNames();
    mode.default_value = CommandValue(meshstudio::kit::normalShadingName(defaults.shading));
    mode.description   = u8"Smooth across shared vertices (smooth), by crease angle (auto) or per face (flat)";

    CommandParameter crease_angle;
    crease_angle.name          = u8"crease_angle";
    crease_angle.kind          = CommandParameterKind::Double;
    crease_angle.default_value = CommandValue(defaults.crease_angle_degrees);
    crease_angle.description   = u8"Maximum angle between faces that still shade smoothly in auto mode, in degrees";
    crease_angle.constraint =
      CommandNumberInterval{ .lower = CommandNumberBound{ meshstudio::kit::kMinimumCreaseAngleDegrees, false },
                             .upper = CommandNumberBound{ meshstudio::kit::kMaximumCreaseAngleDegrees, false } };

    CommandParameter weighting;
    weighting.name          = u8"weighting";
    weighting.kind          = CommandParameterKind::Choice;
    weighting.choices       = meshstudio::kit::normalWeightingNames();
    weighting.default_value = CommandValue(meshstudio::kit::normalWeightingName(defaults.weighting));
    weighting.description   = u8"Weight smooth normals by face area, corner angle or equally";

    CommandParameterSet set = meshFileParameterSet();
    set.parameters.push_back(std::move(mode));
    set.parameters.push_back(std::move(crease_angle));
    set.parameters.push_back(std::move(weighting));
    return { std::move(set) };
}

/**
 * @brief Maps canonical mesh-file values onto the kit's common file-job options.
 */
meshstudio::kit::MeshFileOptions fileOptions(const vn::apps::MeshFileValues& values)
{
    meshstudio::kit::MeshFileOptions options;
    options.input  = values.input;
    options.output = values.output;
    options.text   = values.text;
    if (values.format.has_value()) {
        options.format = meshstudio::kit::formatFromName(*values.format);
    }
    return options;
}

/**
 * @brief Maps a failed kit file-job result onto the action status.
 */
CliActionResult fileJobFailure(const CliActionContext& context, const meshstudio::kit::OperationResult& result)
{
    if (context.isCancelled()) {
        return CliActionResult(CommandStatus::Cancelled, result.message);
    }
    return CliActionResult(CommandStatus::Failed, result.message);
}

/**
 * @brief Runs one mesh file action through the shared resolution, kit-call and result mapping seam.
 *
 * @details
 * - Every MeshStudio file action shares the same declaration mapping, format/encoding check, cancellation result and
 *   success output shape; only the kit call between resolution and the result differs, so it is passed as the job.
 * - A caller error returns `InvalidArguments`; the runner appends the generated usage and maps the status to exit
 *   code 2. A stopped kit job maps to `Cancelled`, and success declares the written path and resolved format.
 *
 * @param context   Action execution facts, including progress and stop token.
 * @param arguments Canonical declared arguments with defaults filled.
 * @param job       Kit call receiving the file options and the action's progress range.
 * @return The action result.
 */
template <typename Job>
CliActionResult runMeshFileJob(const CliActionContext& context, const CommandArguments& arguments, Job&& job)
{
    const vn::apps::MeshFileValues         values   = vn::apps::meshFileValues(arguments);
    const meshstudio::kit::MeshFileOptions file     = fileOptions(values);
    const vn::meshio::MeshFormat           resolved = meshstudio::kit::resolveFormat(file);
    if (const String problem = vn::apps::meshFileArgumentProblem(resolved, file.text); !problem.empty()) {
        return CliActionResult(CommandStatus::InvalidArguments, problem);
    }

    const meshstudio::kit::OperationResult result = job(file, context.progress.range());
    if (!result.ok) {
        return fileJobFailure(context, result);
    }
    return vn::apps::meshFileSuccess(file.output, resolved);
}

/**
 * @brief Runs the complete mesh file -> mesh file conversion from canonical declared arguments.
 *
 * @details
 * - `kit::convert()` writes the loaded model as-is in the resolved format and encoding; the shared file-job seam owns
 *   the format/encoding check, cancellation mapping and success result.
 *
 * @param context   Action execution facts, including progress and stop token.
 * @param arguments Canonical declared arguments with defaults filled.
 * @return The action result; success declares the written path and resolved format.
 */
CliActionResult runConvert(const CliActionContext& context, const CommandArguments& arguments)
{
    return runMeshFileJob(context, arguments,
                          [](const meshstudio::kit::MeshFileOptions& file, vn::progress::ProgressRange progress) {
                              return meshstudio::kit::convert(file, std::move(progress));
                          });
}

/**
 * @brief Runs the complete mesh file simplification -> mesh file job from canonical declared arguments.
 *
 * @details
 * - The ratio comes from the action's declaration, whose domain is the kit's `SimplifyOptions::ratio` contract, and
 *   `kit::simplifyFile()` owns the load -> simplify -> export order and cancellation boundary.
 *
 * @param context   Action execution facts, including progress and stop token.
 * @param arguments Canonical declared arguments with defaults filled.
 * @return The action result; success declares the written path and resolved format.
 */
CliActionResult runSimplify(const CliActionContext& context, const CommandArguments& arguments)
{
    meshstudio::kit::SimplifyOptions simplify;
    simplify.ratio = *arguments.value<double>(u8"ratio");
    if (const auto boundary = meshstudio::kit::simplifyBoundaryFromName(*arguments.value<String>(u8"boundary"))) {
        simplify.boundary = *boundary;
    }

    return runMeshFileJob(context, arguments,
                          [&simplify](const meshstudio::kit::MeshFileOptions& file,
                                      vn::progress::ProgressRange       progress) {
                              return meshstudio::kit::simplifyFile(file, simplify, std::move(progress));
                          });
}

/**
 * @brief Runs the complete mesh file normal generation -> mesh file job from canonical declared arguments.
 *
 * @details
 * - `kit::generateNormalsFile()` owns the load -> generate normals -> export order and cancellation boundary.
 *
 * @param context   Action execution facts, including progress and stop token.
 * @param arguments Canonical declared arguments with defaults filled.
 * @return The action result; success declares the written path and resolved format.
 */
CliActionResult runGenerateNormals(const CliActionContext& context, const CommandArguments& arguments)
{
    meshstudio::kit::GenerateNormalsOptions normals;
    if (const auto shading = meshstudio::kit::normalShadingFromName(*arguments.value<String>(u8"mode"))) {
        normals.shading = *shading;
    }
    normals.crease_angle_degrees = *arguments.value<double>(u8"crease_angle");
    if (const auto weighting = meshstudio::kit::normalWeightingFromName(*arguments.value<String>(u8"weighting"))) {
        normals.weighting = *weighting;
    }

    return runMeshFileJob(context, arguments,
                          [&normals](const meshstudio::kit::MeshFileOptions& file,
                                     vn::progress::ProgressRange       progress) {
                              return meshstudio::kit::generateNormalsFile(file, normals, std::move(progress));
                          });
}

} // namespace

std::vector<CliProductAction> cliActions()
{
    CliProductAction convert;
    convert.name        = u8"convert";
    convert.summary     = u8"Convert a mesh file to another format";
    convert.description = u8"Read a mesh file through the product loader and write its geometry in the chosen mesh "
                          u8"format.";
    convert.parameters  = convertParameters();
    convert.outputs     = vn::apps::meshFileOutputs();
    convert.run         = runConvert;

    CliProductAction simplify;
    simplify.name        = u8"simplify";
    simplify.summary     = u8"Simplify a mesh file";
    simplify.description = u8"Read a mesh file, reduce its triangle count by vertex clustering at the chosen ratio, and "
                           u8"write the result in the chosen mesh format.";
    simplify.parameters  = simplifyParameters();
    simplify.outputs     = vn::apps::meshFileOutputs();
    simplify.run         = runSimplify;

    CliProductAction generate_normals;
    generate_normals.name        = u8"generate-normals";
    generate_normals.summary     = u8"Generate normals for a mesh file";
    generate_normals.description = u8"Read a mesh file, author smooth, auto-smooth or flat vertex normals, and write the "
                                   u8"result in the chosen mesh format.";
    generate_normals.parameters  = generateNormalsParameters();
    generate_normals.outputs     = vn::apps::meshFileOutputs();
    generate_normals.run         = runGenerateNormals;

    std::vector<CliProductAction> actions;
    actions.push_back(std::move(convert));
    actions.push_back(std::move(simplify));
    actions.push_back(std::move(generate_normals));
    return actions;
}

} // namespace meshstudio::cli
