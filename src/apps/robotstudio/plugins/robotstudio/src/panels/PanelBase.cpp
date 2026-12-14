#include "PanelBase.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

#include <vine/Signal.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/UserIO.hpp>
#include <vine/appfw/gui/CentralDocumentHost.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/robotics/workcell/Device.hpp>

#include "RoboticsDocument.hpp"
#include "SceneRenderView.hpp"

namespace robotstudio
{

void PanelBase::follow(vn::appfw::DocumentManager& documents, vn::appfw::gui::MainWindow& window)
{
    window_ = &window;
    current_connection_ = documents.current_changed.connect(
      [this](vn::appfw::DocumentManager& owner, vn::appfw::DocumentEventArgs&) { setDocument(owner.current()); });
    setDocument(documents.current());
}

void PanelBase::setDocument(vn::appfw::Document* document)
{
    document_connection_.disconnect();
    pose_connection_.disconnect();
    selection_connection_.disconnect();
    view_     = nullptr; // the view belonged to the previous document; never compared against after this point
    document_ = dynamic_cast<RoboticsDocument*>(document);

    if (document_ != nullptr) {
        document_connection_ = document_->changed.connect([this](vn::appfw::ContentDocument&) { refresh(); });
        pose_connection_     = document_->poseChanged.connect([this](RoboticsDocument&) { onViewStateChanged(); });
    }
    refresh();
}

const vn::robotics::workcell::Device* PanelBase::builderDevice()
{
    if (document_ == nullptr) {
        return nullptr;
    }
    if (const vn::raw_ptr<const vn::robotics::workcell::Device> definition = document_->definitionDevice();
        definition != nullptr) {
        return definition;
    }
    const SceneRenderView* found = resolveView();
    return found != nullptr ? dynamic_cast<const vn::robotics::workcell::Device*>(found->selectedObject()) : nullptr;
}

bool PanelBase::runEdit(const vn::String& command, const vn::appfw::CommandArguments& arguments)
{
    auto* app      = vn::appfw::Application::current();
    auto* commands = app != nullptr ? app->commandManager() : nullptr;
    if (commands == nullptr) {
        return false;
    }
    const vn::appfw::CommandResult result =
      commands->executeCommandAndWait(command, arguments, vn::appfw::gui::resolveCommandTarget(window_));
    if (!result.succeeded()) {
        report(result.message());
    }
    return result.succeeded();
}

void PanelBase::runCommandDetached(const vn::String& command, const vn::appfw::CommandArguments& arguments)
{
    auto* app      = vn::appfw::Application::current();
    auto* commands = app != nullptr ? app->commandManager() : nullptr;
    if (commands == nullptr) {
        return;
    }
    commands->executeDetached(command, arguments, vn::appfw::gui::resolveCommandTarget(window_));
}

void PanelBase::report(const vn::String& sentence)
{
    auto* app = vn::appfw::Application::current();
    if (app == nullptr) {
        return;
    }
    if (vn::appfw::UserIO* io = app->userIO(); io != nullptr) {
        io->putString(sentence);
    }
}

void PanelBase::runCommandFromUi(const vn::String& command)
{
    vn::appfw::gui::executeCommandFromUi(command);
}

std::uint32_t PanelBase::builderLink(const vn::robotics::workcell::Device& device)
{
    const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = device.links();
    const std::uint32_t none = links.empty() ? kNoLink : 0u;

    const SceneRenderView* found = resolveView();
    if (found != nullptr && found->selectedObject() != nullptr) {
        if (found->selectedObject() != &device) {
            return kNoLink;
        }
        return found->selectedLink() != kNoLink ? found->selectedLink() : none;
    }
    return document_ != nullptr && document_->definitionDevice() == &device ? none : kNoLink;
}

SceneRenderView* PanelBase::resolveView()
{
    SceneRenderView* found = nullptr;
    if (window_ != nullptr && document_ != nullptr) {
        // The window owns the host; the host answers "the view that shows THIS document". The command target is
        // not asked here: it names the view on screen NOW, which is a different question once a document floats.
        auto* host = window_->centralDocumentHost();
        found      = host != nullptr ? dynamic_cast<SceneRenderView*>(host->findView(*document_)) : nullptr;
    }
    if (found != view_) {
        selection_connection_.disconnect();
        view_ = found;
        if (view_ != nullptr) {
            selection_connection_ = view_->selectionChanged.connect([this](SceneRenderView&) { onViewStateChanged(); });
        }
    }
    return view_;
}

void PanelBase::refresh()
{
    resolveView();
    rebuild();
}

} // namespace robotstudio
