#include "ReloadDocumentCommand.hpp"

#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <utility>

#include <meshstudio/kit/MeshDocumentPayload.hpp>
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

#include "MeshCommandSupport.hpp"
#include "MeshDocument.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(ReloadDocumentCommand, vn::appfw::Command)

namespace
{

/// The file name the read stage names; empty when the path has none.
vn::String fileNameText(const std::filesystem::path& path)
{
    return vn::String(path.filename().u8string());
}

} // namespace

vn::String ReloadDocumentCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Document");
}

vn::String ReloadDocumentCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Reload the current model from the file it was opened from");
}

vn::appfw::CommandRequirements ReloadDocumentCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(MeshDocument::kTypeId) };
    return requirements;
}

vn::appfw::CommandAvailability ReloadDocumentCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
{
    vn::appfw::CommandAvailability answer = vn::appfw::Command::availability(context);
    if (!answer.isAvailable()) {
        return answer;
    }
    const auto* document = dynamic_cast<const MeshDocument*>(context.target.document);
    if (document == nullptr) {
        answer.reason = vn::appfw::CommandAvailabilityReason::NotApplicable;
        answer.detail = vn::appfw::translate("meshstudio", "No mesh document is open");
        return answer;
    }
    const vn::appfw::DocumentSource source = document->source();
    if (!source.valid()) {
        answer.reason = vn::appfw::CommandAvailabilityReason::NotApplicable;
        answer.detail = vn::appfw::translate("meshstudio", "This document was not opened from a file, so there is nothing to reload");
        return answer;
    }
    if (!vn::appfw::isFileSource(source)) {
        answer.reason = vn::appfw::CommandAvailabilityReason::NotApplicable;
        answer.detail = vn::appfw::translate("meshstudio", "This document's source cannot be read") + vn::String(u8": ") + source.scheme;
        return answer;
    }
    auto* documents = context.application != nullptr ? context.application->documentManager() : nullptr;
    if (documents != nullptr) {
        const std::optional<vn::appfw::DocumentFormatReader> reader =
          vn::appfw::DocumentFileFlow::readerForOpen(*documents, source, vn::String(MeshDocument::kTypeId), document->format());
        if (!reader.has_value()) {
            answer.reason = vn::appfw::CommandAvailabilityReason::NotApplicable;
            answer.detail = vn::appfw::translate("meshstudio", "This document's source cannot be read: no readable format for the file name");
            return answer;
        }
    }
    return answer;
}

vn::async::Task<vn::appfw::CommandResult> ReloadDocumentCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app       = context != nullptr ? context->application() : nullptr;
    auto* documents = app != nullptr ? app->documentManager() : nullptr;
    if (documents == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("meshstudio", "The application is not ready"));
    }

    MeshDocument* document = targetMeshDocument(context);
    if (document == nullptr) {
        co_return noMeshDocument();
    }

    const vn::appfw::DocumentSource source = document->source();
    if (!source.valid()) {
        // A memory-opened document is not broken: it has nowhere to read from (`P3`).
        co_return vn::appfw::CommandResult(
            vn::appfw::CommandStatus::NotApplicable,
            vn::appfw::translate("meshstudio", "This document was not opened from a file, so there is nothing to reload"));
    }
    if (!vn::appfw::isFileSource(source)) {
        // "Can this reader open it" is the reading rule's answer, stated here once; a scheme this build does not read
        // is a request it understands but cannot serve (`R1`).
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("meshstudio", "This document's source cannot be read") +
                                               vn::String(u8": ") + source.scheme);
    }

    // RELOAD IS THE FORMAT'S RULE: the readable format is resolved from the document's recorded format first (the
    // codec its bytes were opened with), falling back to the type-scoped file suffix only when no format was recorded;
    // its `read` is the one reading rule (`meshstudio.md` 2.20, `appfw-document-model.md` N15).
    const std::filesystem::path path = vn::appfw::fileSourcePath(source);
    const std::optional<vn::appfw::DocumentFormatReader> reader =
      vn::appfw::DocumentFileFlow::readerForOpen(*documents, source, vn::String(MeshDocument::kTypeId), document->format());
    if (!reader.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("meshstudio", "This document's source cannot be read: no readable format for the file name"));
    }

    const vn::appfw::DocumentReadPreparation prepared = documents->prepareReadParameters(*reader);
    if (!prepared.problem.empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, prepared.problem);
    }
    vn::appfw::DocumentReadResolution resolution = documents->resolveReadValues(prepared, {});
    if (!resolution.problem.empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, resolution.problem);
    }
    const vn::appfw::CommandArguments canonical_read_values = std::move(resolution.values);

    // Read first, install second: a failed read must leave the document exactly as it was (`C3`). The read runs on a
    // worker and the install owns the rest of the one scale, like the open flow's two stages.
    const vn::String            stage_label = vn::appfw::translate("meshstudio", "Reload") + u8" " + fileNameText(path);
    vn::appfw::OperationProgress progress    = context->progress();
    vn::progress::ProgressScope  root        = vn::appfw::beginOperationProgress(progress, stage_label);
    vn::progress::ProgressRange  read_stage  = vn::appfw::workerStage(root);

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
        VN_LOGE("meshstudio: reloading {} threw on the worker: {}", fileNameText(path).as_std_str(), e.what());
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::String::fromUtf8(e.what()));
    }
    catch (...) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("meshstudio", "The file could not be read"));
    }

    // Back on the application thread: the adopt below touches the document and the views subscribed to it.
    co_await vn::appfw::MainThreadDispatcher::resumeOnMainThread();

    if (context->isCancelled()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled);
    }

    auto* model_payload =
      payload != nullptr ? vn::obj_cast<meshstudio::kit::MeshDocumentPayload>(payload.get()) : nullptr;
    if (model_payload == nullptr || model_payload->model == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("meshstudio", "The file could not be read"));
    }

    vn::progress::ProgressScope installing =
      vn::appfw::installStage(progress, root, vn::appfw::translate("meshstudio", "Building the scene"));
    // `adoptSourceModel()` announces the new content, and the views subscribed to it rebuild their scene and draw a
    // frame synchronously inside this block, so the bar is still moving while the picture is made.
    document->adoptSourceModel(std::move(model_payload->model));
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace meshstudio
