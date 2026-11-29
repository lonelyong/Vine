#pragma once

#include <vine/appfw/Command.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief The console host's interactive shell, registered by CliApplication.
 *
 * @details
 * - It is a host command, not a second dispatch path: every line goes through CommandManager::executeCommandLineAsync(),
 *   so names, aliases, arguments, history, cancellation and command requirements are the ones every other command uses.
 * - The only text that is tokenised is the line typed here; argv never passes through this class.
 * - `quit`, `exit` and end of input end the loop with Success; a cancellation (Ctrl-C, shutdown) ends it as Cancelled.
 * - A line is a TOP-LEVEL command: an Exclusive line takes the foreground by cancelling every live chain, this shell's
 *   own chain included, so it ends the shell. No in-tree command is Exclusive; a shell that must survive one needs a
 *   nested (argument-carrying) child entry, which does not exist yet.
 */
class CliReplCommand : public Command
{
    VN_OBJECT_META_DECL;

  public:
    String name() const override;
    String group() const override;
    String description() const override;
    CommandFlags flags() const override;

    vn::async::Task<CommandResult> execute(CommandExecutionContext* context) override;
};

VN_APPFW_NS_END
