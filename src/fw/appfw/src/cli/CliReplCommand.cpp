#include "CliReplCommand.hpp"

#include <iostream>
#include <optional>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/UserIO.hpp>

VN_APPFW_NS_BEGIN

VN_OBJECT_META_IMPL(CliReplCommand, Command)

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

    while (!context->isCancelled()) {
        const std::optional<String> line = co_await io->getStringAsync(prompt);
        if (!line) {
            // A read that ends without a line is either end of input (normal) or a cancellation (shutdown, Ctrl-C).
            co_return context->isCancelled() ? CommandResult(CommandStatus::Cancelled) : CommandResult(CommandStatus::Success);
        }

        const String trimmed = line->trimmed();
        if (trimmed.empty()) {
            continue;
        }
        if (trimmed == u8"quit" || trimmed == u8"exit") {
            co_return CommandResult(CommandStatus::Success);
        }

        // Each line is a fresh dispatch: the document may have changed since the previous one, so the target is
        // resolved per line instead of being captured when the shell started.
        CommandTarget target;
        target.document = app->documentManager() != nullptr ? app->documentManager()->current() : nullptr;

        const CommandResult result = co_await manager->executeCommandLineAsync(*line, target);
        if (!result.message().empty()) {
            std::ostream& stream = result.status() == CommandStatus::Success ? std::cout : std::cerr;
            stream << result.message().as_std_str() << std::endl;
        }
    }

    co_return CommandResult(CommandStatus::Cancelled);
}

VN_APPFW_NS_END
