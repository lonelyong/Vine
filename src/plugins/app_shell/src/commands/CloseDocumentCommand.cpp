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
 * @brief Closes the document and presents the gate's sentence when it stayed open.
 *
 * @details
 * - The gate's sentence is the framework's answer and is shown as it is.
 * - A document that vetoed through `canClose()` carries no sentence, and this command does not invent one: what
 *   "cannot close" means belongs to the document type, which may already have asked the user itself. The tab's
 *   close button answers the same way, so every close path says the same thing.
 * - A document that is no longer known to the manager (closed by someone else in between) has nothing to report: the
 *   step runs after the execution, so the user or another chain may have closed it in the meantime, and `close()`
 *   answers "not mine" instead of acting on a document that no longer exists.
 */
void closeAndReport(vn::appfw::DocumentManager& documents, vn::appfw::Document& document)
{
    const vn::appfw::CloseResult outcome = documents.close(&document);
    if (outcome.closed() || outcome.reason().empty()) {
        return;
    }
    if (auto* app = vn::appfw::Application::current(); app != nullptr) {
        if (auto* io = app->userIO(); io != nullptr) {
            io->putString(outcome.reason());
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
    context->afterExecution([documents, document] { closeAndReport(*documents, *document); });
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::app_shell
