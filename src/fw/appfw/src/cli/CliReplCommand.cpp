#include "CliReplCommand.hpp"

#include <cstddef>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/UserIO.hpp>
#include <vine/appfw/cli/CliApplication.hpp>

#include "../ConsoleUserIO.hpp"
#include "CliResult.hpp"

VN_APPFW_NS_BEGIN

VN_OBJECT_META_IMPL(CliReplCommand, Command)

String cliReplQuitRefusal(const DocumentManager& documents)
{
    std::vector<Document*> blocked;
    for (Document* document : documents.documents()) {
        if (document != nullptr && !document->canClose()) {
            blocked.push_back(document);
        }
    }
    if (blocked.empty()) {
        return {};
    }

    String text = blocked.size() == 1 ? String(u8"1 document cannot be closed")
                                      : String::fromUtf8(std::to_string(blocked.size())) + String(u8" documents cannot be closed");
    text += u8": ";
    for (std::size_t index = 0; index < blocked.size(); ++index) {
        if (index != 0) {
            text += u8", ";
        }
        text += u8"'";
        text += blocked[index]->title();
        text += u8"' (";
        text += blocked[index]->typeId();
        text += u8")";
    }
    return text;
}

namespace
{

/**
 * @brief Reports the documents an end of input is discarding, so the data loss is visible instead of silent.
 *
 * @param documents Open documents, or nullptr when the host has no manager.
 */
void reportDiscardedDocuments(const DocumentManager* documents)
{
    if (documents == nullptr) {
        return;
    }
    const String refusal = cliReplQuitRefusal(*documents);
    if (!refusal.empty()) {
        std::cerr << refusal.as_std_str() << ". The unsaved changes are discarded." << std::endl;
    }
}

} // namespace

String CliReplCommand::name() const
{
    return String(u8"repl");
}

String CliReplCommand::group() const
{
    return String(u8"Host");
}

String CliReplCommand::description() const
{
    return String(u8"Reads commands from the terminal until quit or end of input");
}

CommandFlags CliReplCommand::flags() const
{
    return CommandFlags::None;
}

vn::async::Task<CommandResult> CliReplCommand::execute(CommandExecutionContext* context)
{
    Application* app = context != nullptr ? context->application() : nullptr;
    if (app == nullptr || app->userIO() == nullptr || app->commandManager() == nullptr) {
        co_return CommandResult(CommandStatus::Failed, String(u8"the console host is not available"));
    }

    UserIO*         io      = app->userIO();
    CommandManager* manager = app->commandManager();
    const String    prompt  = app->appInfo().name + String(u8"> ");

    DocumentManager* const documents = app->documentManager();
    auto* const             cli       = dynamic_cast<CliApplication*>(app);
    while (!context->isCancelled()) {
        if (cli != nullptr) {
            cli->setReplPromptWaiting(true);
        }
        const std::optional<String> line = co_await io->askStringAsync(prompt);
        if (cli != nullptr) {
            cli->setReplPromptWaiting(false);
        }
        if (!line) {
            // A read that ends without a line is either end of input (normal) or a cancellation (shutdown, Ctrl-C).
            // End of input must end the shell - refusing it would read the same EOF forever - but it must not be
            // silent when documents are being discarded.
            if (!context->isCancelled()) {
                reportDiscardedDocuments(documents);
            }
            co_return context->isCancelled() ? CommandResult(CommandStatus::Cancelled) : CommandResult(CommandStatus::Success);
        }

        const String trimmed = line->trimmed();
        if (trimmed.empty()) {
            continue;
        }

        // `quit` / `exit` end the session only when nothing refuses a close; `quit!` / `exit!` discard. The explicit
        // force is the Vim `:q` / `:q!` shape: a shell that silently dropped unsaved work would be a data-loss trap,
        // and a yes/no prompt would add a second question path with no test seam in the console host.
        if (trimmed == u8"quit" || trimmed == u8"exit") {
            const String refusal = documents != nullptr ? cliReplQuitRefusal(*documents) : String{};
            if (refusal.empty()) {
                co_return CommandResult(CommandStatus::Success);
            }
            std::cerr << refusal.as_std_str() << ". Save them first, or type quit! to discard." << std::endl;
            continue;
        }
        if (trimmed == u8"quit!" || trimmed == u8"exit!") {
            co_return CommandResult(CommandStatus::Success);
        }

        // Each line is a fresh dispatch: the document may have changed since the previous one, so the target is
        // resolved per line instead of being captured when the shell started.
        CommandTarget target;
        target.document = documents != nullptr ? documents->current() : nullptr;

        // The declaration is read BEFORE the run, by the same split dispatch uses: it names the headers of a shaped
        // answer, and a plugin that unloads meanwhile must not change how the answer it produced is rendered.
        const std::vector<CommandOutput> declared =
            manager->commandOutputsForLine(*line).value_or(std::vector<CommandOutput>{});

        // The same renderer the one-shot entry uses: the message, the declared outputs, and the stream by status.
        // This shell exists only in the console host, whose UserIO is the ConsoleUserIO that owns the streams.
        const CommandResult line_result = co_await manager->executeCommandLineAsync(*line, target);
        cliPrintResult(line_result, declared, static_cast<ConsoleUserIO*>(io)->terminalColumns());

        // A quit request that is being served by "let the work finish" has been served by this line: end the session
        // with the line's own outcome, so an automated caller reads what actually happened rather than 130.
        if (cli != nullptr && cli->stopRequested()) {
            co_return line_result;
        }
    }

    co_return CommandResult(CommandStatus::Cancelled);
}

VN_APPFW_NS_END
