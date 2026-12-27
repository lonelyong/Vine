#include "CliActions.hpp"

#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <meshstudio/kit/Operations.hpp>
#include <vine/String.hpp>
#include <vine/meshio/MeshFormat.hpp>

namespace meshstudio::cli
{

namespace
{

using vn::String;
using vn::appfw::CliExitCode;
using vn::appfw::CliProductAction;
using vn::appfw::CliProductActionOutcome;

constexpr const char8_t* kConvertUsage =
  u8"convert <input> <output> [--format <name>] [--encoding <binary|text>] [--simplify <ratio>] "
  u8"[--normals <none|smooth|flat>]";

/**
 * @brief Builds a caller-error answer for the convert action, with the action usage line.
 *
 * @param message Diagnostic naming the bad argument or combination.
 * @return A `Usage` outcome carrying the message and one usage line on stderr.
 */
CliProductActionOutcome usageFailure(String message)
{
    CliProductActionOutcome outcome;
    outcome.code       = CliExitCode::Usage;
    outcome.diagnostic = message + u8"\nusage: " + String(kConvertUsage);
    return outcome;
}

/**
 * @brief Joins the mesh format names the exporter offers, for one diagnostic.
 *
 * @return Comma-separated format names.
 */
String formatChoices()
{
    String text;
    for (const String& name : meshstudio::kit::formatNames()) {
        if (!text.empty()) {
            text += u8", ";
        }
        text += name;
    }
    return text;
}

/**
 * @brief Parses one finite decimal number, refusing trailing text or overflow.
 *
 * @param value Token text to parse.
 * @param number Receives the value on success.
 * @return true when the whole token is a finite number.
 */
bool parseFiniteNumber(const String& value, double& number)
{
    const std::string text = value.as_std_str();
    if (text.empty()) {
        return false;
    }
    errno    = 0;
    char* end = nullptr;
    const double parsed = std::strtod(text.c_str(), &end);
    if (errno == ERANGE || end != text.c_str() + text.size() || !std::isfinite(parsed)) {
        return false;
    }
    number = parsed;
    return true;
}

/**
 * @brief Parses the convert action's explicit input, output and configuration tokens.
 *
 * @details
 * - Two positionals are the input and output paths. `--format`, `--encoding`, `--simplify` and `--normals` may
 *   appear before or after them; `--` ends option parsing so a path can start with '-'. `--simplify` uses the kit's
 *   own ratio domain `(kMinimumTriangleRatio, kMaximumTriangleRatio]`; the action holds no second range.
 * - The result carries the caller error when a token is missing, duplicated, or outside the kit's vocabulary; it
 *   never writes anything.
 *
 * @param arguments Tokens after the `convert` action name, verbatim.
 * @param failure   Receives the usage diagnostic on failure.
 * @return The parsed options, or std::nullopt when the invocation is not a valid convert invocation.
 */
std::optional<meshstudio::kit::ConvertOptions> parseConvertArguments(std::span<const String> arguments, String& failure)
{
    meshstudio::kit::ConvertOptions options;
    std::vector<String>             positional;
    bool                            literal       = false;
    bool                            format_seen   = false;
    bool                            encoding_seen = false;
    bool                            simplify_seen = false;
    bool                            normals_seen  = false;

    for (std::size_t index = 0; index < arguments.size(); ++index) {
        const String& token = arguments[index];
        if (!literal && token == u8"--") {
            literal = true;
            continue;
        }
        if (!literal && token != u8"-" && token.startsWith(u8"-")) {
            if (!token.startsWith(u8"--")) {
                failure = String(u8"unknown option '") + token + u8"'";
                return std::nullopt;
            }

            String name = token;
            String value;
            bool   attached = false;
            if (const auto equals = token.find(u8'='); equals != String::npos) {
                name     = token.substr(0, equals);
                value    = token.substr(equals + 1);
                attached = true;
            }
            if (name != u8"--format" && name != u8"--encoding" && name != u8"--simplify" && name != u8"--normals") {
                failure = String(u8"unknown option '") + name + u8"'";
                return std::nullopt;
            }
            if (!attached) {
                if (index + 1 >= arguments.size()) {
                    failure = String(u8"'") + name + u8"' needs a value";
                    return std::nullopt;
                }
                value = arguments[++index];
            }
            if (value.empty()) {
                failure = String(u8"'") + name + u8"' needs a value";
                return std::nullopt;
            }

            if (name == u8"--format") {
                if (format_seen) {
                    failure = u8"'--format' was given twice";
                    return std::nullopt;
                }
                format_seen = true;
                const vn::meshio::MeshFormat format = meshstudio::kit::formatFromName(value);
                if (format == vn::meshio::MeshFormat::Unknown) {
                    failure = String(u8"unknown format '") + value + u8"'; expected one of: " + formatChoices();
                    return std::nullopt;
                }
                options.format = format;
            }
            else if (name == u8"--encoding") {
                if (encoding_seen) {
                    failure = u8"'--encoding' was given twice";
                    return std::nullopt;
                }
                encoding_seen = true;
                if (value == u8"binary") {
                    options.text = false;
                }
                else if (value == u8"text") {
                    options.text = true;
                }
                else {
                    failure = String(u8"unknown encoding '") + value + u8"'; expected 'binary' or 'text'";
                    return std::nullopt;
                }
            }
            else if (name == u8"--simplify") {
                if (simplify_seen) {
                    failure = u8"'--simplify' was given twice";
                    return std::nullopt;
                }
                simplify_seen = true;
                double ratio  = 0.0;
                if (!parseFiniteNumber(value, ratio)) {
                    failure = String(u8"'--simplify' needs a finite number, got '") + value + u8"'";
                    return std::nullopt;
                }
                if (!(ratio > meshstudio::kit::kMinimumTriangleRatio) || ratio > meshstudio::kit::kMaximumTriangleRatio) {
                    failure = u8"'--simplify' must be in (0, 1]";
                    return std::nullopt;
                }
                options.simplify = ratio;
            }
            else {
                if (normals_seen) {
                    failure = u8"'--normals' was given twice";
                    return std::nullopt;
                }
                normals_seen = true;
                if (value == u8"none") {
                    options.normals.reset();
                }
                else if (value == u8"smooth" || value == u8"flat") {
                    meshstudio::kit::NormalsOptions normals_options;
                    normals_options.smooth = value == u8"smooth";
                    options.normals        = normals_options;
                }
                else {
                    failure = String(u8"unknown normals mode '") + value
                              + u8"'; expected 'none', 'smooth' or 'flat'";
                    return std::nullopt;
                }
            }
            continue;
        }
        positional.push_back(token);
    }

    if (positional.size() != 2u) {
        failure = u8"convert needs an input path and an output path";
        return std::nullopt;
    }
    if (positional[0].empty() || positional[1].empty()) {
        failure = u8"convert needs non-empty input and output paths";
        return std::nullopt;
    }
    options.input  = std::filesystem::path(positional[0].as_std_u8str());
    options.output = std::filesystem::path(positional[1].as_std_u8str());
    return options;
}

/**
 * @brief Runs the complete mesh file -> mesh file conversion action.
 *
 * @details
 * - The action explicitly validates the caller's format, encoding and batch-processing configuration, resolves the
 *   output format through the kit's one rule, and invokes the kit's load/process/export composition. A caller error
 *   exits 2 and writes nothing; a read, processing or write refusal exits 1 with the kit reason.
 *
 * @param arguments Tokens after the `convert` action name.
 * @return The process outcome with stdout result lines or stderr diagnostic.
 */
CliProductActionOutcome runConvert(std::span<const String> arguments)
{
    String failure;
    const std::optional<meshstudio::kit::ConvertOptions> options = parseConvertArguments(arguments, failure);
    if (!options.has_value()) {
        return usageFailure(std::move(failure));
    }

    const vn::meshio::MeshFormat resolved = meshstudio::kit::resolveFormat(*options);
    if (resolved == vn::meshio::MeshFormat::Unknown) {
        return usageFailure(u8"No output format: the output path names none; pass --format");
    }
    if (options->text && !vn::meshio::formatInfo(resolved).has_encoding) {
        return usageFailure(String(u8"This format has no text variant: ")
                            + String::fromUtf8(vn::meshio::formatName(resolved)));
    }

    const meshstudio::kit::OperationResult result = meshstudio::kit::convert(*options);
    if (!result.ok) {
        CliProductActionOutcome outcome;
        outcome.code       = CliExitCode::Failed;
        outcome.diagnostic = result.message;
        return outcome;
    }

    CliProductActionOutcome outcome;
    outcome.output = String(u8"output: ") + String(options->output.u8string()) + String(u8"\nformat: ")
                     + String::fromUtf8(vn::meshio::formatName(resolved));
    return outcome;
}

} // namespace

std::vector<CliProductAction> cliActions()
{
    CliProductAction convert;
    convert.name    = u8"convert";
    convert.usage   = String(kConvertUsage);
    convert.summary = u8"Convert a mesh file to another format";
    convert.run     = runConvert;
    return { std::move(convert) };
}

} // namespace meshstudio::cli
