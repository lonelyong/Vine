#include "CliResult.hpp"

#include "CliProcess.hpp"
#include "CommandResultText.hpp"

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

VN_APPFW_NS_END
