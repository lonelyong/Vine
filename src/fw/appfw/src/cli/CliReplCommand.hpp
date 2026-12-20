#pragma once

#include <vine/appfw/Command.hpp>

VN_APPFW_NS_BEGIN

class DocumentManager;

/**
 * @brief Explains why the shell may not end yet, or answers an empty string when it may.
 *
 * @details
 * - A document blocks the end of the session when the document itself says it cannot close (`Document::canClose()`),
 *   which is the same query the close path uses: the type decides what "cannot close" means (unsaved changes for most
 *   types, its own reason for the rest), and the shell does not invent a second answer.
 * - The message names every blocking document as `'title' (type id)`, so the user can save exactly what is at risk.
 * - It is a free function so the rule is testable without a terminal; the REPL adds the remedy it can offer
 *   (`quit!` or the end-of-input warning).
 *
 * @param documents Open documents to check.
 * @return The refusal text, or an empty string when every open document may close.
 */
VN_APPFW_API String cliReplQuitRefusal(const DocumentManager& documents);

/**
 * @brief The console host's interactive shell, registered by CliApplication.
 *
 * @details
 * - It is a host command, not a second dispatch path: every line goes through CommandManager::executeCommandLineAsync(),
 *   so names, aliases, arguments, history, cancellation and command requirements are the ones every other command uses.
 * - The only text that is tokenised is the line typed here; argv never passes through this class.
 * - `quit` / `exit` end the loop with Success only when every open document may close; a document that refuses keeps
 *   the shell alive with the refusal and the `quit!` / `exit!` force (the `:q` / `:q!` shape). End of input ends the
 *   loop anyway - an EOF cannot be refused, because the same read would return it again - and warns when documents
 *   are being discarded. A cancellation (Ctrl-C, shutdown) ends it as Cancelled.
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
