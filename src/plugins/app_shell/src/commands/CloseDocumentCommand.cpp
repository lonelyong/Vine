#include "CloseDocumentCommand.hpp"

#include <utility>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/Translation.hpp>

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(CloseDocumentCommand, vn::appfw::Command)

namespace
{

/**
 * @brief Closes the document by id and presents the gate's sentence when it stayed open.
 *
 * @details
 * - The gate's sentence is the framework's answer and is shown as it is.
 * - A document that vetoed through `canClose()` carries no sentence, and this command does not invent one: what
 *   "cannot close" means belongs to the document type, which may already have asked the user itself. The tab's
 *   close button answers the same way, so every close path says the same thing.
 * - The id is captured while the document is alive; a document that closed in between answers `NotOpen`, which has
 *   nothing to report. Naming it by pointer would be unsound here: the step outlives the frame that borrowed it, and
 *   an address can be reused by a later document.
 */
void closeAndReport(vn::appfw::DocumentManager& documents, vn::appfw::DocumentId id)
{
    const vn::appfw::CloseResult outcome = documents.close(id);
    vn::appfw::presentCloseRefusal(outcome);
}

} // namespace

vn::async::Task<vn::appfw::CommandResult> CloseDocumentCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app       = context != nullptr ? context->application() : nullptr;
    auto* documents = app != nullptr ? app->documentManager() : nullptr;
    if (documents == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::appfw::translate("app_shell", "The application is not ready"));
    }

    vn::appfw::Document* const document = context != nullptr ? context->target().document : nullptr;
    if (document == nullptr) {
        // NeedsDocument already refuses an empty target before this body runs; answer a hand-built execution too.
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, vn::appfw::translate("app_shell", "There is no document to close"));
    }

    // The close cannot happen inside this frame: this command's own chain declared the document, so the close gate
    // sees a live chain acting on it and refuses the request. Ask for the close after the frame, when the borrow of
    // the target has ended - by then the gate answers about OTHER work only, and a refusal still reaches the user
    // through the same presentation the tab's close button uses. Carry the ID, not the pointer: the step outlives the
    // borrow, and a later document may reuse the address.
    const vn::appfw::DocumentId id = documents->documentId(document);
    if (id == 0) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, vn::appfw::translate("app_shell", "The document is no longer open"));
    }
    context->afterExecution([documents, id] { closeAndReport(*documents, id); });
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::app_shell
