#include "CloseDocumentCommand.hpp"

#include <utility>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/UserIO.hpp>

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(CloseDocumentCommand, vn::appfw::Command)

namespace
{

/**
 * @brief Closes the document and presents the reason when it stayed open.
 *
 * @details
 * - The gate's sentence is the framework's answer and is shown as it is; a document that vetoed through
 *   `canClose()` has no framework sentence, so this command supplies the product's own wording.
 * - A document that is no longer known to the manager (closed by someone else in between) has nothing to report.
 */
void closeAndReport(vn::appfw::DocumentManager& documents, vn::appfw::Document& document)
{
    const vn::appfw::CloseResult outcome = documents.close(&document);
    if (outcome.closed()) {
        return;
    }

    vn::String message = outcome.reason();
    if (message.empty() && outcome.refusal() == vn::appfw::CloseRefusal::Document) {
        message = vn::appfw::translate(
            "app_shell", "The document was not closed: it cannot be closed right now (for example it has unsaved changes)");
    }
    if (message.empty()) {
        return;
    }
    if (auto* app = vn::appfw::Application::current(); app != nullptr) {
        if (auto* io = app->userIO(); io != nullptr) {
            io->putString(message);
        }
    }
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
    // through the same presentation the tab's close button uses.
    context->afterFrame([documents, document] { closeAndReport(*documents, *document); });
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::app_shell
