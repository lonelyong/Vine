#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::app_shell
{

/**
 * @brief Switches the current document to the one the user names by number, title or type id.
 *
 * @details
 * - The number is the position `list_documents` prints (1-based, the manager's open order), so a listed row is a
 *   copyable argument: `switch_document 2` and `switch_document "Demo scene"` are the two spellings of one lookup.
 * - The name is read through UserIO when the call supplies no argument, so a console REPL prompts as before while a
 *   script states the target inline; an empty answer cancels, as does cancelling the prompt.
 * - The name lookup is DocumentManager::findByTitleOrTypeId(): titles first, then type ids, exact text. When several
 *   documents answer to the same name the command refuses and names the numbered candidates instead of picking one.
 * - The command only REQUESTS the switch: DocumentManager::setCurrent() decides, and every surface (tab strip,
 *   floating window, command target) follows the same event - there is no second owner of "which document".
 */
class SwitchDocumentCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SwitchDocumentCommand, u8"switch_document")

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Document");
    }

    String description() const override
    {
        return vn::appfw::translate("app_shell", "Switch the current document by number, title or type id");
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    /**
     * @brief Declares the optional document target (a number, title or type id).
     *
     * @return One default parameter set with the optional `document` parameter.
     */
    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override;

    /**
     * @brief Resolves the target and makes it current.
     *
     * @param context Execution context; its arguments may carry the target, its application the manager and I/O.
     * @return Success when the document is current, Cancelled when the prompt was cancelled, NotApplicable when the
     *         number is out of range or the name matches nothing or several documents, Failed when the application
     *         has no manager, or no I/O is available to ask for an omitted target.
     */
    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace vn::app_shell
