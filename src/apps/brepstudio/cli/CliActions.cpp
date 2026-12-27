#include "CliActions.hpp"

#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <brepstudio/kit/Export.hpp>
#include <brepstudio/kit/Operations.hpp>
#include <vine/String.hpp>
#include <vine/meshio/MeshFormat.hpp>

namespace brepstudio::cli
{

namespace
{

using vn::String;
using vn::appfw::CliExitCode;
using vn::appfw::CliProductAction;
using vn::appfw::CliProductActionOutcome;

constexpr const char8_t* kConvertUsage =
  u8"convert <input> <output> [--format <name>] [--encoding <binary|text>]";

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
    for (const String& name : brepstudio::kit::meshFormatNames()) {
        if (!text.empty()) {
            text += u8", ";
        }
        text += name;
    }
    return text;
}

/**
 * @brief Parses the convert action's explicit input, output and configuration tokens.
 *
 * @details
 * - Two positionals are the input and output paths. `--format` and `--encoding` may appear before or after them;
 *   `--` ends option parsing so a path can start with '-'. The action owns this grammar because it is a complete
 *   standalone job, not a session command declaration.
 * - The result carries the caller error when a token is missing, duplicated, or outside the kit's vocabulary; it
 *   never writes anything.
 *
 * @param arguments Tokens after the `convert` action name, verbatim.
 * @param failure   Receives the usage diagnostic on failure.
 * @return The parsed options, or std::nullopt when the invocation is not a valid convert invocation.
 */
std::optional<brepstudio::kit::ConvertOptions> parseConvertArguments(std::span<const String> arguments, String& failure)
{
    brepstudio::kit::ConvertOptions options;
    std::vector<String>             positional;
    bool                            literal         = false;
    bool                            format_seen     = false;
    bool                            encoding_seen   = false;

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
            if (name != u8"--format" && name != u8"--encoding") {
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
                const vn::meshio::MeshFormat format = brepstudio::kit::meshFormatFromName(value);
                if (format == vn::meshio::MeshFormat::Unknown) {
                    failure = String(u8"unknown format '") + value + u8"'; expected one of: " + formatChoices();
                    return std::nullopt;
                }
                options.format = format;
            }
            else {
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
 * @brief Runs the complete B-rep file -> mesh file conversion action.
 *
 * @details
 * - The action explicitly validates the caller's format/encoding configuration, resolves the output format through
 *   the kit's one rule, and then invokes the kit's read-and-export composition. A caller error exits 2 and writes
 *   nothing; a read or write refusal exits 1 with the kit reason.
 *
 * @param arguments Tokens after the `convert` action name.
 * @return The process outcome with stdout result lines or stderr diagnostic.
 */
CliProductActionOutcome runConvert(std::span<const String> arguments)
{
    String failure;
    const std::optional<brepstudio::kit::ConvertOptions> options = parseConvertArguments(arguments, failure);
    if (!options.has_value()) {
        return usageFailure(std::move(failure));
    }

    const vn::meshio::MeshFormat resolved = brepstudio::kit::resolveMeshFormat(*options);
    if (resolved == vn::meshio::MeshFormat::Unknown) {
        return usageFailure(u8"No output format: the output path names none; pass --format");
    }
    if (options->text && !vn::meshio::formatInfo(resolved).has_encoding) {
        return usageFailure(String(u8"This format has no text variant: ")
                            + String::fromUtf8(vn::meshio::formatName(resolved)));
    }

    const brepstudio::kit::ConvertResult result = brepstudio::kit::convertBrepFile(*options);
    if (!result.ok) {
        CliProductActionOutcome outcome;
        outcome.code       = CliExitCode::Failed;
        outcome.diagnostic = result.reason;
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
    convert.summary = u8"Convert a B-rep file to a mesh file";
    convert.run     = runConvert;
    return { std::move(convert) };
}

} // namespace brepstudio::cli
