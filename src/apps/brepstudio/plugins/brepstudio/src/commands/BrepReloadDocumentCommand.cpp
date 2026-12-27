#include "BrepReloadDocumentCommand.hpp"

#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <utility>

#include <brepstudio/kit/BrepDocumentPayload.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandProgress.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentFileFlow.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/OperationProgress.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/logging/Log.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <vine/progress/ProgressScope.hpp>

#include "BrepCommandSupport.hpp"
#include "BrepDocument.hpp"

namespace brepstudio
{

VN_OBJECT_META_IMPL(ReloadDocumentCommand, vn::appfw::Command)

namespace
{

/// File name text for the reload stage label; empty when the path has no name.
vn::String fileNameText(const std::filesystem::path& path)
{
    return vn::String(path.filename().u8string());
}

} // namespace

vn::String ReloadDocumentCommand::group() const
{
    return vn::appfw::translate("brepstudio", "Document");
}

vn::String ReloadDocumentCommand::description() const
{
    return vn::appfw::translate("brepstudio", "Reload the current B-rep document from the file it was opened from");
}

vn::appfw::CommandRequirements ReloadDocumentCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(BrepDocument::kTypeId) };
    return requirements;
}

vn::async::Task<vn::appfw::CommandResult> ReloadDocumentCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app       = context != nullptr ? context->application() : nullptr;
    auto* documents = app != nullptr ? app->documentManager() : nullptr;
    if (documents == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("brepstudio", "The application is not ready"));
    }

    BrepDocument* document = targetBrepDocument(context);
    if (document == nullptr) {
        co_return noBrepDocument();
    }

    const vn::appfw::DocumentSource source = document->source();
    if (!source.valid()) {
        co_return vn::appfw::CommandResult(
          vn::appfw::CommandStatus::NotApplicable,
          vn::appfw::translate("brepstudio", "This document was not opened from a file, so there is nothing to reload"));
    }
    if (!vn::appfw::isFileSource(source)) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("brepstudio", "This document's source cannot be read") +
                                             vn::String(u8": ") + source.scheme);
    }

    const std::filesystem::path path = vn::appfw::fileSourcePath(source);
    const std::optional<vn::appfw::DocumentFormatReader> reader = vn::appfw::DocumentFileFlow::readerForOpen(
      *documents, source, vn::String(BrepDocument::kTypeId), document->format());
    if (!reader.has_value()) {
        co_return vn::appfw::CommandResult(
          vn::appfw::CommandStatus::NotApplicable,
          vn::appfw::translate("brepstudio",
                               "This document's source cannot be read: no readable format for the file name"));
    }

    // Reload uses the document's pinned tessellation options, never current configuration or a prompt: resolve them
    // through the same read-parameter funnel and carry canonical values to the worker read.
    const vn::appfw::DocumentReadPreparation prepared = documents->prepareReadParameters(*reader);
    if (!prepared.problem.empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, prepared.problem);
    }
    vn::appfw::DocumentReadResolution resolution =
      documents->resolveReadValues(prepared, brepReadValues(document->tessellationOptions()));
    if (!resolution.problem.empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, resolution.problem);
    }
    const vn::appfw::CommandArguments canonical_read_values = std::move(resolution.values);

    const vn::String           stage_label = vn::appfw::translate("brepstudio", "Reload") + u8" " + fileNameText(path);
    vn::appfw::OperationProgress progress   = context->progress();
    vn::progress::ProgressScope  root       = vn::appfw::beginOperationProgress(progress, stage_label);
    vn::progress::ProgressRange  read_stage = vn::appfw::workerStage(root);

    std::unique_ptr<vn::Object> payload;
    try {
        const auto read = reader->read;
        payload         = co_await vn::appfw::runOnWorker(
          progress, std::move(read_stage), stage_label,
          [read, source, canonical_read_values](vn::progress::ProgressRange read_progress) {
              return read(source, canonical_read_values, std::move(read_progress));
          });
    }
    catch (const std::exception& e) {
        VN_LOGE("brepstudio: reloading {} threw on the worker: {}", fileNameText(path).as_std_str(), e.what());
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::String::fromUtf8(e.what()));
    }
    catch (...) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("brepstudio", "The file could not be read"));
    }

    co_await vn::appfw::MainThreadDispatcher::resumeOnMainThread();
    if (context->isCancelled()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled);
    }

    auto* brep_payload = payload != nullptr ? vn::obj_cast<brepstudio::kit::BrepDocumentPayload>(payload.get()) : nullptr;
    if (brep_payload == nullptr || brep_payload->assembly == nullptr || brep_payload->display == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("brepstudio", "The file could not be read"));
    }

    vn::progress::ProgressScope installing =
      vn::appfw::installStage(progress, root, vn::appfw::translate("brepstudio", "Building the scene"));
    if (!document->adoptSource(std::move(brep_payload->assembly), std::move(brep_payload->display))) {
        co_return vn::appfw::CommandResult(
          vn::appfw::CommandStatus::Failed,
          vn::appfw::translate("brepstudio", "The reloaded source and display projection do not form a valid pair"));
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace brepstudio
