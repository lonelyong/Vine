#include "OpenDocumentSourceCommand.hpp"

#include <exception>
#include <filesystem>
#include <optional>
#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandProgress.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentFileFlow.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/OperationProgress.hpp>
#include <vine/appfw/UserIO.hpp>
#include <vine/logging/Log.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <vine/progress/ProgressScope.hpp>

namespace vn::app_shell
{

namespace
{

/// The file name a stage label names; empty when the path has none.
String fileNameText(const std::filesystem::path& path)
{
    return String(path.filename().u8string());
}

} // namespace

VN_OBJECT_META_IMPL(OpenDocumentSourceCommand, vn::appfw::Command)

std::vector<vn::appfw::CommandParameterSet> OpenDocumentSourceCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;

    CommandParameter type;
    type.name        = u8"type";
    type.kind        = CommandParameterKind::String;
    type.position    = 0;
    type.required    = true;
    type.description = vn::appfw::translate("app_shell", "Document type id (show_document_types lists them)");

    CommandParameter input;
    input.name        = u8"input";
    input.kind        = CommandParameterKind::Source;
    input.position    = 1;
    input.required    = false;
    input.description = vn::appfw::translate("app_shell", "Source to open (asks when omitted)");

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();
    set.parameters  = { type, input };
    return { set };
}

std::vector<vn::appfw::CommandOutput> OpenDocumentSourceCommand::outputs() const
{
    vn::appfw::CommandOutput document;
    document.name  = u8"document";
    document.shape = vn::appfw::CommandShape::leaf(vn::appfw::CommandParameterKind::String);

    vn::appfw::CommandOutput type;
    type.name  = u8"type";
    type.shape = vn::appfw::CommandShape::leaf(vn::appfw::CommandParameterKind::String);

    return { document, type };
}

vn::async::Task<vn::appfw::CommandResult> OpenDocumentSourceCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app       = context != nullptr ? context->application() : nullptr;
    auto* documents = app != nullptr ? app->documentManager() : nullptr;
    if (documents == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The application is not ready"));
    }

    const std::optional<String> requested = context->arguments().value<String>(u8"type");
    if (!requested.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "No document type was given"));
    }
    const String type_id = *requested;

    if (!documents->isTypeRegistered(type_id)) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "No document type is registered as '") + type_id + u8"'");
    }

    // The type's open door is its readable formats that have a file suffix: with none there is no file open flow.
    const std::vector<vn::appfw::UserIO::FileFilter> filters =
      vn::appfw::DocumentFileFlow::openFilters(*documents, type_id);
    if (filters.empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The '") + type_id
                                               + vn::appfw::translate("app_shell", "' type has no file format"));
    }

    // The execution's progress surface is taken before the prompt: while the user is choosing a source the operation
    // is WAITING, not working, so presenters hide its bar and cancel control for the prompt's duration.
    vn::appfw::OperationProgress progress = context->progress();

    std::optional<vn::appfw::DocumentSource> source;
    if (const std::optional<String> input = context->arguments().value<String>(u8"input"); input.has_value()) {
        source = vn::appfw::sourceFromText(*input);
        if (!source.has_value()) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                               vn::appfw::translate("app_shell", "The input is not a source (scheme:address)"));
        }
    }
    else {
        auto* io = app->userIO();
        if (io == nullptr) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                               vn::appfw::translate("app_shell", "The application is not ready"));
        }
        vn::appfw::UserIO::SourceReadOptions options;
        options.filters          = filters;
        options.require_existing = true;
        const vn::appfw::ProgressWait waiting = progress.waiting();
        source = co_await io->askSourceAsync(vn::appfw::translate("app_shell", "Open a document"), options);
        if (!source.has_value()) {
            // No answer is not a failure: nobody named a source, so nothing was opened and nothing changed.
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled,
                                               vn::appfw::translate("app_shell", "Nothing was opened: no source was chosen"));
        }
    }

    if (context->isCancelled()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled);
    }

    if (!vn::appfw::isFileSource(*source)) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The open flow opens file sources, not '") + source->scheme + u8"'");
    }

    const std::optional<vn::appfw::DocumentFormatReader> reader =
      vn::appfw::DocumentFileFlow::readerForSource(*documents, type_id, *source);
    if (!reader.has_value()) {
        const String suffix = vn::appfw::DocumentFileFlow::suffixOf(vn::appfw::fileSourcePath(*source));
        String       message;
        if (suffix.empty()) {
            message = vn::appfw::translate("app_shell", "The file name has no suffix");
        }
        else {
            message = vn::appfw::translate("app_shell", "No readable format for '") + suffix + u8"'";
        }
        message += vn::appfw::translate("app_shell", " (readable: ")
                   + vn::appfw::DocumentFileFlow::readableSuffixText(*documents, type_id) + u8")";
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, std::move(message));
    }

    const std::filesystem::path path        = vn::appfw::fileSourcePath(*source);
    const String                stage_label = vn::appfw::translate("app_shell", "Opening") + u8" " + fileNameText(path);

    vn::progress::ProgressScope root = vn::appfw::beginOperationProgress(progress, stage_label);
    vn::progress::ProgressRange  read_stage = vn::appfw::workerStage(root);

    std::unique_ptr<vn::Object> payload;
    try {
        const auto read = reader->read;
        payload         = co_await vn::appfw::runOnWorker(progress, std::move(read_stage), stage_label,
                                                 [read, source](vn::progress::ProgressRange read_progress) {
                                                     return read(*source, std::move(read_progress));
                                                 });
    }
    catch (const std::exception& e) {
        VN_LOGE("reading {} threw on the worker: {}", fileNameText(path).as_std_str(), e.what());
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::String::fromUtf8(e.what()));
    }
    catch (...) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The document could not be opened"));
    }

    // Back on the application thread: openFormatPayload() and setCurrent() touch the open set and its events.
    co_await vn::appfw::MainThreadDispatcher::resumeOnMainThread();

    if (context->isCancelled()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled);
    }
    if (payload == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The document could not be opened"));
    }

    vn::progress::ProgressScope installing =
      vn::appfw::installStage(progress, root, vn::appfw::translate("app_shell", "Building the document"));

    vn::appfw::Document* const document = documents->openFormatPayload(*reader, *source, std::move(payload));
    if (document == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The document could not be opened"));
    }

    documents->setCurrent(document);

    vn::appfw::CommandResult done(vn::appfw::CommandStatus::Success);
    done.setOutput(u8"document", vn::appfw::CommandValue(document->title()));
    done.setOutput(u8"type", vn::appfw::CommandValue(document->typeId()));
    co_return done;
}

} // namespace vn::app_shell
