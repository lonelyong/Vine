#include "SaveDocumentAsCommand.hpp"

#include <filesystem>
#include <optional>
#include <vector>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/RecentDocuments.hpp>
#include <vine/appfw/UserIO.hpp>

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(SaveDocumentAsCommand, vn::appfw::Command)

vn::async::Task<vn::appfw::CommandResult> SaveDocumentAsCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    vn::appfw::Document* const document = context != nullptr ? context->target().document : nullptr;
    if (document == nullptr) {
        // NeedsDocument already refuses an empty target before this body runs; answer a hand-built execution too.
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("app_shell", "There is no document to save"));
    }

    // The type says which formats a save of it writes; with none there is no question worth asking.
    const std::vector<String> extensions = document->saveExtensions();
    if (extensions.empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("app_shell", "This document cannot be saved to a file"));
    }

    auto* app = context->application();
    auto* io  = app != nullptr ? app->userIO() : nullptr;
    if (io == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The application is not ready"));
    }

    vn::appfw::UserIO::FileReadOptions options;
    options.extensions       = extensions;
    options.require_existing = false; // a save-as names a file that does not have to be there yet
    options.suggested_path   = vn::appfw::suggestedFileName(document->title(), extensions);

    const std::optional<std::filesystem::path> chosen =
      co_await io->askFileAsync(vn::appfw::translate("app_shell", "Save the document as"), options);
    if (!chosen.has_value()) {
        // No answer is not a write failure: the user (or a host that cannot ask) named no file, so nothing changed.
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled,
                                           vn::appfw::translate("app_shell", "Nothing was saved: no file was chosen"));
    }

    if (!document->saveAs(vn::appfw::fileSource(*chosen))) {
        // The type either cannot write this source or the write failed; either way the file does not hold the
        // document's state, and the document keeps its old source and stays dirty (Document::saveAs()).
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The document could not be saved to the chosen file"));
    }

    // The document now has a source it may not have had before: the recent list records it here, because no manager
    // event announces a source that appeared (or moved) under a live document.
    if (auto* recent = app->recentDocuments(); recent != nullptr) {
        recent->remember(*document);
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::app_shell
