#include "AddDeviceCommand.hpp"

#include <exception>
#include <filesystem>
#include <optional>
#include <utility>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandProgress.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <robotstudio/kit/Load.hpp>
#include <robotstudio/kit/SceneEdit.hpp>

#include "EditSupport.hpp"
#include "SceneEditSupport.hpp"

namespace robotstudio
{

VN_OBJECT_META_IMPL(AddDeviceCommand, vn::appfw::Command)

vn::String AddDeviceCommand::group() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Scene");
}

vn::String AddDeviceCommand::description() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Import a device package as one robot of the scene");
}

vn::appfw::CommandRequirements AddDeviceCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(WorkcellDocument::kTypeId) };
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> AddDeviceCommand::parameterSets() const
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
    input.label       = vn::appfw::translate(u8"robotstudio", u8"File");
    input.description = vn::appfw::translate(u8"robotstudio", u8"Device package to import");
    // The opener's own list is what a device door accepts, so the picker cannot offer a format the read refuses.
    input.extensions = robotstudio::kit::deviceExtensions();

    // The dialog may state the instance's name; an empty one keeps the name the package states, which is the only name
    // this command can find without asking (`2.43`).
    CommandParameter name;
    name.name        = u8"name";
    name.kind        = CommandParameterKind::String;
    name.label       = vn::appfw::translate(u8"robotstudio", u8"Name");
    name.description = vn::appfw::translate(u8"robotstudio", u8"Name of the device; empty keeps the package's name");

    // The mount names one of the OPEN scene's objects, so a form offers them instead of asking for text (`2.43`).
    CommandParameter parent;
    parent.name         = u8"parent";
    parent.kind         = CommandParameterKind::String;
    parent.names_object = true;
    parent.label        = vn::appfw::translate(u8"robotstudio", u8"Parent");
    parent.description  = vn::appfw::translate(u8"robotstudio", u8"Object to mount on; empty mounts on the world frame");

    set.parameters = { input, name, parent };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> AddDeviceCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    WorkcellDocument* document = detail::sceneDocumentOf(context);
    if (document == nullptr || document->workcell() == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"The current document is not a scene"));
    }

    const std::optional<vn::String> input = context->arguments().value<vn::String>(u8"input");
    if (!input.has_value() || input->empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate(u8"robotstudio", u8"add_device needs a device package"));
    }

    // The parent is resolved before the read, so a bad name is answered without opening a package.
    const detail::ParentFrame parent =
      detail::parentFrameOf(*document->workcell(), context->arguments().value<vn::String>(u8"parent"));
    if (!parent.reason.empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, parent.reason);
    }

    const std::filesystem::path path = std::filesystem::path(input->as_std_u8str());

    vn::appfw::OperationProgress progress = context->progress();
    const vn::String             label    = vn::appfw::translate(u8"robotstudio", u8"Reading the device");

    auto                       root  = vn::appfw::beginOperationProgress(progress, label);
    auto                       stage = vn::appfw::workerStage(root);
    robotstudio::kit::DeviceRead read;
    try {
        read = co_await vn::appfw::runOnWorker(progress, std::move(stage), label, [path](vn::progress::ProgressRange read_progress) {
            return robotstudio::kit::readDeviceFile(path, std::move(read_progress));
        });
    }
    catch (const std::exception& e) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::String::fromUtf8(e.what()));
    }
    catch (...) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate(u8"robotstudio", u8"The device file could not be read"));
    }

    co_await vn::appfw::MainThreadDispatcher::resumeOnMainThread();

    if (context->isCancelled()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled);
    }
    if (read.device == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, read.reason);
    }

    // The dialog can state the instance's name; the package's own name is what an empty argument keeps. Naming a device
    // the workcell does not own yet completes the READ - the workcell's uniqueness and mount rules stay `addDevice`'s.
    if (const std::optional<vn::String> requested_name = context->arguments().value<vn::String>(u8"name");
        requested_name.has_value() && !requested_name->empty()) {
        read.device->setName(*requested_name);
    }

    // The package names the device, and that name is what the selection below finds once the workcell owns it.
    const vn::String device_name = read.device->name();
    const vn::appfw::CommandResult added = detail::commandResultOf(document->applyStructureEdit(
      [&](vn::robotics::workcell::Workcell& cell) {
          return robotstudio::kit::addDevice(cell, std::move(read.device), parent.frame);
      }));
    if (!added.succeeded()) {
        co_return added;
    }

    // Selecting what was just imported is what makes the other panels show it; the device is now the workcell's.
    if (auto* view = dynamic_cast<SceneRenderView*>(context->target().view); view != nullptr) {
        if (auto* object = document->workcell()->findObject(device_name); object != nullptr) {
            view->selectObject(object);
        }
    }

    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace robotstudio
