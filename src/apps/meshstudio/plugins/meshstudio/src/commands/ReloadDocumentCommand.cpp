#include "ReloadDocumentCommand.hpp"

#include <exception>
#include <filesystem>
#include <utility>

#include <vine/appfw/Document.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/OperationProgress.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/logging/Log.hpp>

#include "MeshFileOpener.hpp"
#include "ModelCommandSupport.hpp"
#include "ModelDocument.hpp"
#include "WorkerProgress.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(ReloadDocumentCommand, vn::appfw::Command)

namespace
{

/// The one source scheme a model file opener produces (MeshStudioPlugin::registerDocumentSurface).
constexpr const char8_t* kFileScheme = u8"file";

} // namespace

vn::String ReloadDocumentCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Model");
}

vn::String ReloadDocumentCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Reload the current model from the file it was opened from");
}

vn::appfw::CommandRequirements ReloadDocumentCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(ModelDocument::kTypeId) };
    return requirements;
}

vn::async::Task<vn::appfw::CommandResult> ReloadDocumentCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    ModelDocument* document = targetModel(context);
    if (document == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("meshstudio", "No model document is open"));
    }

    const vn::appfw::DocumentSource source = document->source();
    if (!source.valid()) {
        // A memory-opened document is not broken: it has nowhere to read from (`P3`).
        co_return vn::appfw::CommandResult(
            vn::appfw::CommandStatus::NotApplicable,
            vn::appfw::translate("meshstudio", "This document was not opened from a file, so there is nothing to reload"));
    }
    if (source.scheme != kFileScheme) {
        // "Can this reader open it" is the reading rule's answer, stated here once; a scheme this build does not read
        // is a request it understands but cannot serve (`R1`).
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("meshstudio", "This document's source cannot be read") +
                                               vn::String(u8": ") + source.scheme);
    }

    // Read first, install second: a failed read must leave the document exactly as it was (`C3`). The read is the
    // slow half and touches no document - `source()` was already copied into `path` on the application thread - so it
    // runs on a worker while the bar reports and offers cancel (WorkerProgress.hpp / meshstudio.md 2.17). The loader
    // has no interruption seam, so a stop lands once the read has returned and the result is then discarded.
    const std::filesystem::path path(source.address.as_std_u8str());
    const vn::String            file_name(vn::String::fromLocal8Bit(path.filename().string().c_str()));
    const vn::String            stage_label = vn::appfw::translate("meshstudio", "Reload") + vn::String(u8" ") + file_name;

    vn::appfw::OperationProgress progress = context->progress();
    const std::stop_token        cancel   = context->stopToken();

    // ONE scale, in two stages: the read owns the worker stage and installing the model owns the rest, so a large
    // model does not park the bar at 100 % while the view rebuilds its scene (WorkerProgress.hpp / meshstudio.md 2.17).
    vn::progress::ProgressScope root       = beginOperationProgress(progress, stage_label);
    vn::progress::ProgressRange read_stage = workerStage(root);

    ModelFileRead read;
    try {
        read = co_await runOnWorker(progress, std::move(read_stage), stage_label, cancel, [path](const kit::OperationContext& operation_context) {
            return readModelFile(path, operation_context);
        });
    }
    catch (const std::exception& e) {
        VN_LOGE("reload_document threw on the worker: {}", e.what());
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::String::fromUtf8(e.what()));
    }
    catch (...) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("meshstudio", "The file could not be read"));
    }

    // Back on the application thread: installing the model is document state.
    co_await vn::appfw::MainThreadDispatcher::resumeOnMainThread();

    if (context->isCancelled()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled);
    }
    if (read.model == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, read.reason);
    }

    // The install stage: `adoptSourceModel()` announces the new content, and the views subscribed to it rebuild their
    // scene and draw a frame synchronously inside this block, so the bar is still moving while the picture is made.
    vn::progress::ProgressScope installing = installStage(progress, root, vn::appfw::translate("meshstudio", "Building the scene"));

    document->adoptSourceModel(std::move(read.model));
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace meshstudio
