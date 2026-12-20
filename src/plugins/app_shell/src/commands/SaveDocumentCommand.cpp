#include "SaveDocumentCommand.hpp"

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Document.hpp>

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(SaveDocumentCommand, vn::appfw::Command)

vn::async::Task<vn::appfw::CommandResult> SaveDocumentCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    vn::appfw::Document* const document = context != nullptr ? context->target().document : nullptr;
    if (document == nullptr) {
        // NeedsDocument already refuses an empty target before this body runs; answer a hand-built execution too.
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("app_shell", "There is no document to save"));
    }

    if (!document->source().valid()) {
        // Not a failure: the document was never backed by anything, and saving it is simply not the operation that
        // applies. A host turns this into "save as" on its side.
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("app_shell", "The document has no source to save to"));
    }

    if (!document->save()) {
        // The type either cannot write this source or the write failed; either way the source does not hold the
        // document's state, which is what Failed reports.
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The document could not be saved to its source"));
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::app_shell
