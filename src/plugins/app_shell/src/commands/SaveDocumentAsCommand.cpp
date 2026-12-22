#include "SaveDocumentAsCommand.hpp"

#include <filesystem>
#include <optional>
#include <vector>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/RecentDocuments.hpp>
#include <vine/appfw/UserIO.hpp>

#include "DocumentFileFlow.hpp"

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

    auto* app       = context->application();
    auto* documents = app != nullptr ? app->documentManager() : nullptr;
    if (documents == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The application is not ready"));
    }

    // Candidates: the type's writable formats that have a file suffix, the recorded format first. With none there is
    // no question worth asking (a suffix-less writable format is not offered by a file picker).
    const std::vector<vn::appfw::UserIO::FileFilter> filters =
      DocumentFileFlow::saveFilters(*documents, document->typeId(), document->format());
    if (filters.empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("app_shell", "This document cannot be saved to a file"));
    }

    auto* io = app->userIO();
    if (io == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The application is not ready"));
    }

    vn::appfw::UserIO::FileReadOptions options;
    options.filters          = filters;
    options.require_existing = false; // a save-as names a file that does not have to be there yet
    options.suggested_path   = vn::appfw::suggestedFileName(document->title(), filters.front().extensions);

    const std::optional<std::filesystem::path> chosen =
      co_await io->askFileAsync(vn::appfw::translate("app_shell", "Save the document as"), options);
    if (!chosen.has_value()) {
        // No answer is not a write failure: the user (or a host that cannot ask) named no file, so nothing changed.
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled,
                                           vn::appfw::translate("app_shell", "Nothing was saved: no file was chosen"));
    }

    // The picked path's suffix is the one selector: it must name a writable format of the type.
    const String suffix = DocumentFileFlow::suffixOf(*chosen);
    const std::optional<vn::appfw::DocumentFormatInfo> format =
      suffix.empty() ? std::nullopt : documents->formatForExtension(document->typeId(), suffix);
    if (!format.has_value() || !format->can_write) {
        const String writable = DocumentFileFlow::writableSuffixes(*documents, document->typeId());
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "No writable format for the chosen file name (writable: ")
                                               + writable + u8")");
    }

    if (!documents->saveAs(*document, vn::appfw::fileSource(*chosen), format->name)) {
        // The write failed or the content callback produced nothing; either way the file does not hold the
        // document's state, and the document keeps its old source, its format and stays dirty.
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
