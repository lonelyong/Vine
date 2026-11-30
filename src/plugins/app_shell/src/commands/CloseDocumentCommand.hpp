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
 * - The manager decides: DocumentManager::close() asks canClose() first, so a vetoed close leaves the document, its tab
 *   and its window exactly where they are. The command reports that refusal as NotApplicable - an outcome, not a
 *   failure - because the request was understood.
 * - This is the same path as the tab's close button and the floating window's close button: on `closed` the host
 *   removes the tab, destroys the view and closes the floating window (see CentralDocumentHost).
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

    /**
     * @brief Closes the dispatch target through DocumentManager::close().
     *
     * @param context Execution context; its application supplies the document manager, its target the document.
     * @return Success when the document was closed, NotApplicable when it refused (canClose()) or there is no target,
     *         Failed when the application has no document manager.
     */
    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace vn::app_shell
