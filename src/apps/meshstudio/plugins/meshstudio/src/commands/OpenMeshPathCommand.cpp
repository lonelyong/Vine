#include "OpenMeshPathCommand.hpp"

#include <exception>
#include <filesystem>
#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/OperationProgress.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/logging/Log.hpp>
#include <vine/meshio/MeshLoader.hpp>

#include "MeshFileOpener.hpp"
#include "ModelPayload.hpp"
#include "WorkerProgress.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(OpenMeshPathCommand, vn::appfw::Command)

vn::String OpenMeshPathCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Model");
}

vn::String OpenMeshPathCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Open a mesh file from a path");
}

std::vector<vn::appfw::CommandParameterSet> OpenMeshPathCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();

    CommandParameter input;
    input.name        = u8"input";
    input.kind        = CommandParameterKind::File;
    input.position    = 0;
    input.required    = true;
    input.description = vn::appfw::translate("meshstudio", "Input mesh file");
    // The picker offers exactly what the loader can read, from the loader's own table, so a filter cannot drift from
    // what is actually openable.
    for (const vn::String& extension : vn::meshio::MeshLoader::supportedExtensions()) {
        input.extensions.push_back(extension);
    }

    set.parameters = { input };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> OpenMeshPathCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app       = context != nullptr ? context->application() : nullptr;
    auto* documents = app != nullptr ? app->documentManager() : nullptr;
    if (documents == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("meshstudio", "The application is not ready"));
    }

    const auto input = context->arguments().value<vn::String>(u8"input");
    if (!input.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate("meshstudio", "open_mesh needs an input path"));
    }

    const std::filesystem::path path(input->as_std_u8str());
    const vn::String            file_name(vn::String::fromLocal8Bit(path.filename().string().c_str()));
    const vn::String            stage_label = vn::appfw::translate("meshstudio", "Opening") + vn::String(u8" ") + file_name;

    // The read is the slow half and it touches no document: run it on a worker so the bar paints and Cancel can be
    // clicked, and create the document back on the application thread (WorkerProgress.hpp / meshstudio.md 2.17). The
    // loader cannot be interrupted, so a stop lands when the read returns - the result is then discarded.
    vn::appfw::OperationProgress progress = context->progress();
    const std::stop_token        cancel   = context->stopToken();

    // ONE scale for the whole open, in two stages: the read owns the worker stage, the install below owns the rest.
    // Without the second band the run hit 100 % when the bytes were parsed and then sat there while this thread built
    // the scene - on a large model that is the longest part of the open.
    vn::progress::ProgressScope root       = beginOperationProgress(progress, stage_label);
    vn::progress::ProgressRange read_stage = workerStage(root);

    ModelFileRead read;
    try {
        read = co_await runOnWorker(progress, std::move(read_stage), stage_label, cancel, [path](const kit::OperationContext& operation_context) {
            return readModelFile(path, operation_context);
        });
    }
    catch (const std::exception& e) {
        VN_LOGE("open_mesh threw on the worker: {}", e.what());
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::String::fromUtf8(e.what()));
    }
    catch (...) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("meshstudio", "The file could not be read"));
    }

    // Back on the application thread: everything below - the opener, the document, the view the host creates - is
    // application-thread state.
    co_await vn::appfw::MainThreadDispatcher::resumeOnMainThread();

    if (context->isCancelled()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled);
    }
    if (read.model == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, read.reason);
    }

    // The install stage: creating the document, the page that shows it, the view's scene build and its first frame all
    // happen inside this block (the host calls the view synchronously), so the bar is not already at 100 % while they
    // run - and it reaches 100 % with the picture, not before it.
    vn::progress::ProgressScope installing = installStage(progress, root, vn::appfw::translate("meshstudio", "Building the scene"));

    // The document door stays the opener: the read already happened (on the worker), and this payload carries its result
    // with the identity `readModelFile()` computed, so no second parse and no second naming rule.
    LoadedModelPayload payload;
    payload.display_name = std::move(read.display_name);
    payload.source       = std::move(read.source);
    payload.model        = std::move(read.model);

    vn::appfw::Document* document = documents->open(&payload);
    if (document == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("meshstudio", "The model could not be opened"));
    }

    documents->setCurrent(document);
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace meshstudio
