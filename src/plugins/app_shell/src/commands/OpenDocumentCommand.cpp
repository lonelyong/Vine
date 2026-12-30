#include "OpenDocumentCommand.hpp"

#include <exception>
#include <filesystem>
#include <optional>
#include <span>
#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandInputRequest.hpp>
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

/// The name a stage label or a log line names: the file name of a `file` source, the address of any other source.
String sourceDisplayName(const vn::appfw::DocumentSource& source)
{
    if (vn::appfw::isFileSource(source)) {
        return fileNameText(vn::appfw::fileSourcePath(source));
    }
    return source.address;
}

} // namespace

VN_OBJECT_META_IMPL(OpenDocumentCommand, vn::appfw::Command)

std::vector<vn::appfw::CommandParameterSet> OpenDocumentCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;

    CommandParameter type;
    type.name        = u8"type";
    type.kind        = CommandParameterKind::String;
    type.position    = 0;
    type.required    = false;
    type.description = vn::appfw::translate("app_shell", "Document type id (resolved from the file suffix when omitted)");

    CommandParameter input;
    input.name        = u8"input";
    input.kind        = CommandParameterKind::Source;
    input.position    = 1;
    input.required    = false;
    input.description = vn::appfw::translate("app_shell", "Source to open (asks when omitted)");

    // NAMED ONLY: an override of the suffix selector, not a third positional slot - a script keeps spelling
    // `open_document <type> <source>` the way it always did, and names the format as `--format`.
    CommandParameter format;
    format.name        = u8"format";
    format.kind        = CommandParameterKind::String;
    format.position    = -1;
    format.required    = false;
    format.description = vn::appfw::translate("app_shell", "Format name of the type (skips the file-suffix resolution)");

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();
    set.parameters  = { type, input, format };
    return { set };
}

std::vector<vn::appfw::CommandOutput> OpenDocumentCommand::outputs() const
{
    vn::appfw::CommandOutput document;
    document.name  = u8"document";
    document.shape = vn::appfw::CommandShape::leaf(vn::appfw::CommandParameterKind::String);

    vn::appfw::CommandOutput type;
    type.name  = u8"type";
    type.shape = vn::appfw::CommandShape::leaf(vn::appfw::CommandParameterKind::String);

    return { document, type };
}

vn::async::Task<vn::appfw::CommandResult> OpenDocumentCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app       = context != nullptr ? context->application() : nullptr;
    auto* documents = app != nullptr ? app->documentManager() : nullptr;
    if (documents == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The application is not ready"));
    }
    VN_LOGT("open_document: start");

    const std::optional<String> requested_type   = context->arguments().value<String>(u8"type");
    const std::optional<String> requested_format = context->arguments().value<String>(u8"format");

    // A format name is unique within its type only: naming a format without the type would be ambiguous.
    if (requested_format.has_value() && !requested_type.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "A format needs a document type ('--type')"));
    }
    if (requested_type.has_value() && !documents->isTypeRegistered(*requested_type)) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "No document type is registered as '")
                                               + *requested_type + u8"'");
    }

    // HOW THE FORMAT IS CHOSEN - the file flow's ONE ladder (`DocumentFileFlow::readerForOpen()`), never a guess:
    //  - a named `format` is the codec itself: no suffix is read and the format's `read` decides the scheme. It is
    //    validated here, before any prompt (so an unknown format never opens one), and its suffixes scope the
    //    filters;
    //  - otherwise a `file` source's suffix selects the format through `readerForOpen()` - within `type` when it was
    //    named, across every registered type when it was not (app-wide suffix uniqueness makes that answer
    //    unambiguous).
    // The picker offers the same scope's filters: the named format's own suffixes, the type's readable file formats,
    // or every type's.
    std::optional<vn::appfw::DocumentFormatReader> reader;
    std::vector<vn::appfw::UserIO::FileFilter>     filters;
    if (requested_format.has_value()) {
        // A named format is the codec: ask the flow's one ladder for it BEFORE the prompt, so an unknown or unreadable
        // format never opens a picker. Its source is not read for a named format, so an empty one is the pre-source
        // validation request.
        reader = requested_format->empty()
                   ? std::nullopt
                   : vn::appfw::DocumentFileFlow::readerForOpen(*documents, vn::appfw::DocumentSource{},
                                                                 *requested_type, *requested_format);
        if (!reader.has_value()) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                               vn::appfw::translate("app_shell", "The '") + *requested_type
                                                   + vn::appfw::translate("app_shell", "' type has no readable format '")
                                                   + *requested_format + u8"'");
        }
        // The picker offers the named format's own suffixes (the dialog's all-files list when it has none).
        filters = vn::appfw::DocumentFileFlow::openFilters(*documents, *requested_type, *requested_format);
    }
    else if (requested_type.has_value()) {
        filters = vn::appfw::DocumentFileFlow::openFilters(*documents, *requested_type);
        if (filters.empty()) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                               vn::appfw::translate("app_shell", "The '") + *requested_type
                                                   + vn::appfw::translate("app_shell", "' type has no file format"));
        }
    }
    else {
        filters = vn::appfw::DocumentFileFlow::openFilters(*documents);
        if (filters.empty()) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                               vn::appfw::translate("app_shell", "No document type has a file format"));
        }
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

    if (!reader.has_value()) {
        // No named format: the flow's one resolver selects the format by the file suffix (type-scoped when a type
        // was named, app-wide otherwise); a non-file scheme and an unknown suffix are each refused with a sentence.
        reader = vn::appfw::DocumentFileFlow::readerForOpen(*documents, *source,
                                                            requested_type.value_or(vn::String{}), vn::String{});
        if (!reader.has_value()) {
            if (!vn::appfw::isFileSource(*source)) {
                // No suffix exists to name a format on another scheme: the caller names it (type + format).
                String message =
                  vn::appfw::translate("app_shell", "The open flow opens file sources, not '") + source->scheme + u8"'";
                if (requested_type.has_value()) {
                    message += vn::appfw::translate("app_shell", "; name a format (--format) to open another scheme");
                }
                else {
                    message +=
                      vn::appfw::translate("app_shell", "; name a type and a format (--format) to open another scheme");
                }
                co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, std::move(message));
            }
            const String suffix = vn::appfw::DocumentFileFlow::suffixOf(vn::appfw::fileSourcePath(*source));
            String       message;
            if (suffix.empty()) {
                message = vn::appfw::translate("app_shell", "The file name has no suffix");
            }
            else {
                message = vn::appfw::translate("app_shell", "No readable format for '") + suffix + u8"'";
            }
            message += vn::appfw::translate("app_shell", " (readable: ")
                       + (requested_type.has_value()
                            ? vn::appfw::DocumentFileFlow::readableSuffixText(*documents, *requested_type)
                            : vn::appfw::DocumentFileFlow::readableSuffixText(*documents))
                       + u8")";
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, std::move(message));
        }
    }

    const vn::appfw::DocumentFormatReader format_reader = *reader;

    // Read parameters (appfw-format-read-parameters.md): prepare one app-thread snapshot, ask the interactive user
    // through the generated parameter form when the format declares parameters, then resolve the answer (or the
    // defaults for a non-interactive host) into the canonical values the worker read consumes. A refusal or a
    // cancelled prompt opens nothing.
    const vn::appfw::DocumentReadPreparation prepared = documents->prepareReadParameters(format_reader);
    if (!prepared.problem.empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, prepared.problem);
    }
    vn::appfw::CommandArguments supplied_read_values;
    if (!prepared.declaration.parameters.empty()) {
        auto* io = app->userIO();
        if (io != nullptr && io->isInteractive()) {
            vn::appfw::CommandInputRequest request;
            request.title = vn::appfw::translate("app_shell", "Open options") + u8": " + sourceDisplayName(*source);
            request.sets  = std::span<const vn::appfw::CommandParameterSet>(&prepared.declaration, 1);
            // Waiting hides the working bar/cancel while the user answers the modeless parameter form.
            const vn::appfw::ProgressWait waiting = progress.waiting();
            std::optional<vn::appfw::CommandArguments> answer = co_await io->readInputAsync(request);
            if (!answer.has_value()) {
                co_return vn::appfw::CommandResult(
                  vn::appfw::CommandStatus::Cancelled,
                  vn::appfw::translate("app_shell", "Nothing was opened: no open options were confirmed"));
            }
            supplied_read_values = std::move(*answer);
        }
    }
    vn::appfw::DocumentReadResolution resolution =
      documents->resolveReadValues(prepared, supplied_read_values);
    if (!resolution.problem.empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, resolution.problem);
    }
    const vn::appfw::CommandArguments canonical_read_values = std::move(resolution.values);

    const String stage_label = vn::appfw::translate("app_shell", "Opening") + u8" " + sourceDisplayName(*source);

    vn::progress::ProgressScope root       = vn::appfw::beginOperationProgress(progress, stage_label);
    vn::progress::ProgressRange read_stage = vn::appfw::workerStage(root);

    std::unique_ptr<vn::Object> payload;
    VN_LOGT("open_document: '{}' read start (type '{}', format '{}')", sourceDisplayName(*source).as_std_str(),
            format_reader.type_id.as_std_str(), format_reader.name.as_std_str());
    try {
        const auto read = format_reader.read;
        payload         = co_await vn::appfw::runOnWorker(
          progress, std::move(read_stage), stage_label,
          [read, source, canonical_read_values](vn::progress::ProgressRange read_progress) {
              return read(*source, canonical_read_values, std::move(read_progress));
          });
    }
    catch (const std::exception& e) {
        VN_LOGE("reading {} threw on the worker: {}", sourceDisplayName(*source).as_std_str(), e.what());
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::String::fromUtf8(e.what()));
    }
    catch (...) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The document could not be opened"));
    }
    VN_LOGT("open_document: '{}' read done", sourceDisplayName(*source).as_std_str());

    // Back on the application thread: openFormatPayload() and setCurrent() touch the open set and its events.
    co_await vn::appfw::MainThreadDispatcher::resumeOnMainThread();

    if (context->isCancelled()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled);
    }
    if (payload == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The document could not be opened"));
    }

    VN_LOGT("open_document: '{}' install start", sourceDisplayName(*source).as_std_str());
    vn::progress::ProgressScope installing =
      vn::appfw::installStage(progress, root, vn::appfw::translate("app_shell", "Building the document"));

    vn::appfw::Document* const document =
      documents->openFormatPayload(format_reader, *source, std::move(payload));
    if (document == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The document could not be opened"));
    }

    documents->setCurrent(document);
    VN_LOGT("open_document: '{}' finished (type '{}', format '{}')", sourceDisplayName(*source).as_std_str(),
            format_reader.type_id.as_std_str(), format_reader.name.as_std_str());

    vn::appfw::CommandResult done(vn::appfw::CommandStatus::Success);
    done.setOutput(u8"document", vn::appfw::CommandValue(document->title()));
    done.setOutput(u8"type", vn::appfw::CommandValue(document->typeId()));
    co_return done;
}

} // namespace vn::app_shell
