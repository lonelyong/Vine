#include "AddRigidObjectCommand.hpp"

#include <exception>
#include <filesystem>
#include <optional>
#include <utility>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandProgress.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/meshio/MeshLoader.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <robotstudio/kit/SceneEdit.hpp>

#include "EditSupport.hpp"
#include "SceneEditSupport.hpp"

namespace robotstudio
{

VN_OBJECT_META_IMPL(AddRigidObjectCommand, vn::appfw::Command)

vn::String AddRigidObjectCommand::group() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Scene");
}

vn::String AddRigidObjectCommand::description() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Import a mesh file as a rigid object of the scene");
}

vn::appfw::CommandFlags AddRigidObjectCommand::flags() const
{
    return vn::appfw::CommandFlags::LongRunning;
}

vn::appfw::CommandRequirements AddRigidObjectCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(WorkcellDocument::kTypeId) };
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> AddRigidObjectCommand::parameterSets() const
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
    input.description = vn::appfw::translate(u8"robotstudio", u8"Mesh file to import");
    // The loader's own set is what it can read; the loader spells an extension with its dot, while the picker's filter
    // and `open_device`'s extensions want the bare name.
    for (const vn::String& extension : vn::meshio::MeshLoader::supportedExtensions()) {
        input.extensions.push_back(!extension.empty() && extension.data()[0] == '.' ? extension.substr(1) : extension);
    }

    CommandParameter name;
    name.name        = u8"name";
    name.kind        = CommandParameterKind::String;
    name.label       = vn::appfw::translate(u8"robotstudio", u8"Name");
    name.description = vn::appfw::translate(u8"robotstudio", u8"Name of the object; empty uses the file's stem");

    CommandParameter parent;
    parent.name         = u8"parent";
    parent.kind         = CommandParameterKind::String;
    parent.names_object = true;
    parent.label        = vn::appfw::translate(u8"robotstudio", u8"Parent");
    parent.description  = vn::appfw::translate(u8"robotstudio", u8"Object to mount on; empty mounts on the world frame");

    set.parameters = { input, name, parent };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> AddRigidObjectCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    WorkcellDocument* document = detail::sceneDocumentOf(context);
    if (document == nullptr || document->workcell() == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"The current document is not a scene"));
    }

    const std::optional<vn::String> input = context->arguments().value<vn::String>(u8"input");
    if (!input.has_value() || input->empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate(u8"robotstudio", u8"add_rigid_object needs a mesh file"));
    }

    // The parent is resolved before the read, so a bad name is answered without parsing a mesh.
    const detail::ParentFrame parent =
      detail::parentFrameOf(*document->workcell(), context->arguments().value<vn::String>(u8"parent"));
    if (!parent.reason.empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, parent.reason);
    }

    const std::filesystem::path path(input->as_std_u8str());
    const vn::String            name = context->arguments().value<vn::String>(u8"name").value_or(vn::String{});

    vn::appfw::OperationProgress progress = context->progress();
    const vn::String             label    = vn::appfw::translate(u8"robotstudio", u8"Reading the mesh");

    auto       root  = vn::appfw::beginOperationProgress(progress, label);
    auto       stage = vn::appfw::workerStage(root);
    robotstudio::kit::RigidObjectRead read;
    try {
        read = co_await vn::appfw::runOnWorker(progress, std::move(stage), label, [path, name](vn::progress::ProgressRange read_progress) {
            return robotstudio::kit::readRigidObject(path, name, std::move(read_progress));
        });
    }
    catch (const std::exception& e) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::String::fromUtf8(e.what()));
    }
    catch (...) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate(u8"robotstudio", u8"The mesh file could not be read"));
    }

    co_await vn::appfw::MainThreadDispatcher::resumeOnMainThread();

    if (context->isCancelled()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled);
    }
    if (read.object == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, read.reason);
    }

    // The kit names the object (the file's stem when the argument is empty), and the name is what the selection below
    // finds after the workcell has taken ownership.
    const vn::String object_name = read.object->name();
    const vn::appfw::CommandResult added = detail::commandResultOf(document->applyStructureEdit(
      [&](vn::robotics::workcell::Workcell& cell) { return robotstudio::kit::addRigidObject(cell, std::move(read.object), parent.frame); }));
    if (!added.succeeded()) {
        co_return added;
    }

    // Selecting what was just imported is what makes the other panels show it; the object is now the workcell's.
    if (auto* view = dynamic_cast<SceneRenderView*>(context->target().view); view != nullptr) {
        if (auto* object = document->workcell()->findObject(object_name); object != nullptr) {
            view->selectObject(object);
        }
    }

    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace robotstudio
