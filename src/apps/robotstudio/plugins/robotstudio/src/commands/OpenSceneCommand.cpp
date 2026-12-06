#include "OpenSceneCommand.hpp"

#include <exception>
#include <filesystem>
#include <memory>
#include <utility>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandProgress.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/logging/Log.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <robotstudio/kit/Load.hpp>

#include "RobotDocumentSupport.hpp"
#include "RobotPayloads.hpp"

namespace robotstudio
{

VN_OBJECT_META_IMPL(OpenSceneCommand, vn::appfw::Command)

vn::String OpenSceneCommand::group() const
{
    return vn::appfw::translate("robotstudio", "Scene");
}

vn::String OpenSceneCommand::description() const
{
    return vn::appfw::translate("robotstudio", "Open a workcell package");
}

vn::appfw::CommandFlags OpenSceneCommand::flags() const
{
    return vn::appfw::CommandFlags::LongRunning;
}

std::vector<vn::appfw::CommandParameterSet> OpenSceneCommand::parameterSets() const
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
    input.description = vn::appfw::translate("robotstudio", "Workcell package or loose workcell file");
    for (const vn::String& extension : robotstudio::kit::workcellExtensions()) {
        input.extensions.push_back(extension);
    }

    set.parameters = { input };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> OpenSceneCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app       = context != nullptr ? context->application() : nullptr;
    auto* documents = app != nullptr ? app->documentManager() : nullptr;
    if (documents == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::appfw::translate("robotstudio", "The application is not ready"));
    }

    const auto input = context->arguments().value<vn::String>(u8"input");
    if (!input.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate("robotstudio", "open_scene needs an input path"));
    }

    const std::filesystem::path path(input->as_std_u8str());
    vn::appfw::OperationProgress progress = context->progress();
    const vn::String             label    = vn::appfw::translate("robotstudio", "Opening the workcell");

    auto root  = vn::appfw::beginOperationProgress(progress, label);
    auto stage = vn::appfw::workerStage(root);

    robotstudio::kit::WorkcellRead read;
    try {
        read = co_await vn::appfw::runOnWorker(progress, std::move(stage), label, [path](vn::progress::ProgressRange read_progress) {
            return robotstudio::kit::readWorkcellFile(path, std::move(read_progress));
        });
    }
    catch (const std::exception& e) {
        VN_LOGE("robotstudio: reading a workcell threw on the worker: {}", e.what());
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::String::fromUtf8(e.what()));
    }
    catch (...) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("robotstudio", "The workcell file could not be read"));
    }

    co_await vn::appfw::MainThreadDispatcher::resumeOnMainThread();

    if (context->isCancelled()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled);
    }
    if (read.workcell == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, read.reason);
    }

    auto installing = vn::appfw::installStage(progress, root, vn::appfw::translate("robotstudio", "Building the scene"));

    LoadedWorkcellPayload payload;
    payload.display_name = vn::String::fromLocal8Bit(path.filename().string().c_str());
    payload.source       = { vn::String(u8"file"), pathText(path) };
    payload.workcell     = std::shared_ptr<vn::robotics::workcell::Workcell>(std::move(read.workcell));

    vn::appfw::Document* document = documents->open(&payload);
    if (document == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::appfw::translate("robotstudio", "The workcell could not be opened"));
    }

    documents->setCurrent(document);
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace robotstudio
