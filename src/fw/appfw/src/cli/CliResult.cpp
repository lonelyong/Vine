#include "CliResult.hpp"

#include "../JsonCommandOutputSerializer.hpp"
#include "CliProcess.hpp"
#include "CommandResultText.hpp"

namespace
{

using vn::String;
using vn::appfw::CommandOutput;
using vn::appfw::CommandResult;

/// One built-in machine result document: the name `--result-format` accepts and the serializer that writes it.
struct ResultFormatSpec
{
    const char8_t* name;
    String (*serialize)(const CommandResult&, std::span<const CommandOutput>);
};

/**
 * @brief Serializes one result through the built-in JSON document serializer.
 */
String serializeJsonResult(const CommandResult& result, std::span<const CommandOutput> declared)
{
    vn::appfw::JsonCommandOutputSerializer serializer;
    return serializer.serialize(result, declared);
}

/**
 * @brief The built-in result formats a pre-host standalone action may select.
 *
 * @details
 * - A pre-host action has no `CommandManager` or plugin serializer registry, so its machine formats are this closed
 *   table; the name and the document stay beside each other so the option parser, help/refusals and serializer read
 *   one vocabulary. The JSON entry shares `JsonCommandOutputSerializer` with `exec --format json`, so the schema and
 *   value rendering cannot drift between the two surfaces.
 */
constexpr ResultFormatSpec kResultFormats[] = {
    { vn::appfw::JsonCommandOutputSerializer::kFormatName, &serializeJsonResult },
};

} // namespace

VN_APPFW_NS_BEGIN

String cliResultText(const CommandResult& result, std::span<const CommandOutput> declared, std::size_t columns)
{
    // The answer is the shared renderer's; the CLI adds one thing of its own - the status line that stands in for words
    // a failed run did not give. A script reads English, and the GUI panel answers the same gap with a translated
    // sentence of its own, which is why that sentence belongs to the host and not to commandResultText().
    const String body = commandResultText(result, declared, columns);
    if (!result.message().empty() || result.status() == CommandStatus::Success) {
        return body;
    }

    String text;
    switch (result.status()) {
    case CommandStatus::NotApplicable: text = String(u8"the command does not apply here\n"); break;
    case CommandStatus::Cancelled: text = String(u8"the command was cancelled\n"); break;
    case CommandStatus::InvalidArguments: text = String(u8"the command line does not match the command's parameters\n"); break;
    case CommandStatus::Failed:
    case CommandStatus::Success: text = String(u8"the command failed\n"); break;
    }
    return text + body;
}

void cliPrintResult(const CommandResult& result, std::span<const CommandOutput> declared, std::size_t columns)
{
    const String text = cliResultText(result, declared, columns);
    if (text.empty()) {
        return;
    }

    // The stream follows the status exactly as the message always did: a result the shell can consume goes to stdout,
    // a result that explains why the work did not happen goes to stderr.
    if (result.status() == CommandStatus::Success) {
        detail::cliWriteStdout(text);
    }
    else {
        detail::cliWriteStderr(text);
    }
}

bool cliResultFormatKnown(const String& format)
{
    for (const ResultFormatSpec& spec : kResultFormats) {
        if (format == String(spec.name)) {
            return true;
        }
    }
    return false;
}

String cliResultFormatNames()
{
    String names;
    for (const ResultFormatSpec& spec : kResultFormats) {
        if (!names.empty()) {
            names += u8", ";
        }
        names += String(spec.name);
    }
    return names;
}

String cliSerializeResult(const String& format, const CommandResult& result, std::span<const CommandOutput> declared)
{
    for (const ResultFormatSpec& spec : kResultFormats) {
        if (format == String(spec.name)) {
            return spec.serialize(result, declared);
        }
    }
    return {};
}

VN_APPFW_NS_END
