#pragma once

#include <filesystem>
#include <optional>
#include <utility>
#include <vector>

#include <vine/String.hpp>

#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/appfw/cli/CliAction.hpp>
#include <vine/meshio/MeshFormat.hpp>

namespace vn::apps
{

/**
 * @brief The canonical values a product's declared mesh conversion action reads.
 *
 * @details
 * - `input`, `output` and `encoding` are filled by the shared declaration, so a handler receives them by contract;
 *   `format` is optional because an absent explicit choice lets the output path extension decide.
 */
struct MeshConvertValues
{
    /// Input file selected by the declaration's first positional parameter.
    std::filesystem::path input;

    /// Output file selected by the declaration's second positional parameter.
    std::filesystem::path output;

    /// Explicit target format name; empty lets the output extension resolve the format.
    std::optional<String> format;

    /// Whether the text encoding variant was selected (the `encoding` choice, default `binary`).
    bool text{ false };
};

/**
 * @brief Builds the input/output/format/encoding parameters shared by a product's mesh conversion action.
 *
 * @details
 * - Declares the two positional paths and the explicit `--format` / `--encoding` choices in the canonical order; a
 *   product with additional options appends them to the returned parameter list after these.
 * - Both BrepStudio and MeshStudio declare `convert` over this block, so their option spellings, choices, default and
 *   descriptions stay one declaration (`G1`, `G5`).
 *
 * @param input_description Description of the input positional parameter, naming the product's accepted formats.
 * @param format_choices    Writable mesh format names from the product kit, in its declared order.
 * @return The common parameters, in declaration order.
 */
inline std::vector<appfw::CommandParameter> meshConvertParameters(const String& input_description,
                                                                   std::vector<String> format_choices)
{
    appfw::CommandParameter input;
    input.name             = u8"input";
    input.kind             = appfw::CommandParameterKind::File;
    input.position         = 0;
    input.required         = true;
    input.require_existing = true;
    input.description      = input_description;

    appfw::CommandParameter output;
    output.name             = u8"output";
    output.kind             = appfw::CommandParameterKind::File;
    output.position         = 1;
    output.required         = true;
    output.require_existing = false;
    output.description      = u8"Output mesh file";

    appfw::CommandParameter format;
    format.name        = u8"format";
    format.kind        = appfw::CommandParameterKind::Choice;
    format.choices     = std::move(format_choices);
    format.description = u8"Output mesh format (default: the output path extension)";

    appfw::CommandParameter encoding;
    encoding.name          = u8"encoding";
    encoding.kind          = appfw::CommandParameterKind::Choice;
    encoding.choices       = { String(u8"binary"), String(u8"text") };
    encoding.default_value = appfw::CommandValue(String(u8"binary"));
    encoding.description   = u8"Encoding variant for formats that offer both";

    std::vector<appfw::CommandParameter> parameters;
    parameters.push_back(std::move(input));
    parameters.push_back(std::move(output));
    parameters.push_back(std::move(format));
    parameters.push_back(std::move(encoding));
    return parameters;
}

/**
 * @brief Declares the result values every mesh conversion action produces on success.
 *
 * @return `output` and `format` as String leaves, in declaration order.
 */
inline std::vector<appfw::CommandOutput> meshConvertOutputs()
{
    return {
        appfw::CommandOutput{ String(u8"output"), appfw::CommandShape::leaf(appfw::CommandParameterKind::String) },
        appfw::CommandOutput{ String(u8"format"), appfw::CommandShape::leaf(appfw::CommandParameterKind::String) },
    };
}

/**
 * @brief Reads the canonical arguments of the shared mesh conversion parameters.
 *
 * @details
 * - The declaration validates `input`, `output` and fills the `encoding` default before the handler runs, so they
 *   are read by contract; only `format` is optional.
 *
 * @param arguments Canonical arguments of the action, declared over meshConvertParameters().
 * @return The typed values mapped onto the conversion options' common fields.
 */
inline MeshConvertValues meshConvertValues(const appfw::CommandArguments& arguments)
{
    MeshConvertValues values;
    values.input  = std::filesystem::path((*arguments.value<String>(u8"input")).as_std_u8str());
    values.output = std::filesystem::path((*arguments.value<String>(u8"output")).as_std_u8str());
    values.format = arguments.value<String>(u8"format");
    values.text   = *arguments.value<String>(u8"encoding") == u8"text";
    return values;
}

/**
 * @brief Returns the caller-error sentence for a resolved mesh conversion target, or empty when it is usable.
 *
 * @details
 * - Both product kits resolve the target format from the explicit choice or the output extension; this function is
 *   the one refusal wording for an unresolved format and a text encoding on a format without that variant.
 *
 * @param resolved Format the conversion would write, or `Unknown`.
 * @param text     Whether the text encoding variant was requested.
 * @return The refusal sentence, or an empty string when the target is usable.
 */
inline String meshConvertArgumentProblem(meshio::MeshFormat resolved, bool text)
{
    if (resolved == meshio::MeshFormat::Unknown) {
        return String(u8"no output format: the output path names none; pass --format");
    }
    if (text && !meshio::formatInfo(resolved).has_encoding) {
        return String(u8"this format has no text variant: ")
               + String::fromUtf8(meshio::formatName(resolved));
    }
    return {};
}

/**
 * @brief Builds the successful result of a mesh conversion action from its written path and resolved format.
 *
 * @param output   Path the conversion wrote; rendered as the declared `output` value.
 * @param resolved Non-`Unknown` format the conversion wrote; rendered as the declared `format` value.
 * @return A Success result carrying the two declared outputs.
 */
inline appfw::CommandResult meshConvertSuccess(const std::filesystem::path& output, meshio::MeshFormat resolved)
{
    appfw::CommandResult result(appfw::CommandStatus::Success);
    result.setOutput(u8"output", appfw::CommandValue(String(output.u8string())));
    result.setOutput(u8"format", appfw::CommandValue(String::fromUtf8(meshio::formatName(resolved))));
    return result;
}

} // namespace vn::apps
