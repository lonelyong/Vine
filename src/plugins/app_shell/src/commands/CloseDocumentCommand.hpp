#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::app_shell
{

/**
 * @brief Closes the document the execution was dispatched to act on.
 *
 * @details
 * - It acts on the target the dispatch resolved (CommandFlags::NeedsDocument), not on "whatever is current at run
 *   time": a command that awaits must not close a document the user has meanwhile switched away from.
 * - The manager decides: `DocumentManager::close()` asks the close gate and then `canClose()`, so a vetoed close
 *   leaves the document, its tab and its window exactly where they are. The close runs after this execution
 *   (`CommandExecutionContext::afterExecution()`), because the command's own chain still declares the document while
 *   the body runs - closing inside it would make the gate refuse the command's own request.
 * - This is the same path as the tab's close button and the floating window's close button: on `closed` the host
 *   removes the tab, destroys the view and closes the floating window (see CentralDocumentHost).
 * - It runs only at the TOP LEVEL (`CommandRequirements::top_level_only`). The close is deferred to the end of this
 *   chain, and a nested execution cannot know when its chain ends: its step runs once its own run is released, which
 *   may be before or after the parent finishes, so the same nested call would close the document or be refused
 *   depending on whether the parent happened to suspend. The manager refuses a nested run with NotApplicable instead.
 */
class CloseDocumentCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(CloseDocumentCommand, u8"close_document")

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Document");
    }

    String description() const override
    {
        return vn::appfw::translate("app_shell", "Close the current document");
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::NeedsDocument;
    }

    vn::appfw::CommandRequirements requirements() const override
    {
        vn::appfw::CommandRequirements declared;
        declared.top_level_only = true;
        return declared;
    }

    /**
     * @brief Closes the dispatch target through DocumentManager::close(), after this execution ends.
     *
     * @param context Execution context; its application supplies the document manager, its target the document.
     * @return Success when the close was requested; a refusal is presented by the host once the execution is over, not
     *         carried in this result. Failed when the application has no document manager; NotApplicable when there is
     *         no target, or when the manager refused a nested run.
     */
    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace vn::app_shell
