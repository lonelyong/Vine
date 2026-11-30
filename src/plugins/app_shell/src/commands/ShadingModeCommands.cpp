#include "ShadingModeCommands.hpp"

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <vine/appfw/gui/RenderControl.hpp>
#include <vine/appfw/gui/View3D.hpp>

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(SetShadingLitCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(SetShadingFlatCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(SetShadingUnlitCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(SetShadingNormalsCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(SetShadingWireframeCommand, vn::appfw::Command)

bool isCurrentShadingMode(vn::graphics::ShadingMode mode)
{
    auto* window  = vn::appfw::gui::MainWindow::current();
    auto* view    = vn::appfw::gui::targetView(vn::appfw::gui::resolveCommandTarget(window));
    auto* area    = dynamic_cast<vn::appfw::gui::View3D*>(view);
    auto* control = area != nullptr ? area->renderControl() : nullptr;
    // The REQUEST, not the built chain: it is the area's own record of what it was asked to show, it survives a
    // surface that has not attached yet, and Viewer::setShadingMode() only changes it when the request succeeded.
    return control != nullptr && control->viewerOptions().mode == mode;
}

vn::async::Task<vn::appfw::CommandResult> ShadingModeCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    if (context == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::appfw::translate("app_shell", "There is no execution context"));
    }

    // The target is the area the dispatch resolved: a document and its view. The framework has already refused
    // "there is no view" (`NeedsView`); what is left is the view's ability - does it have a 3D area at all - and the
    // interface cast is the answer. No document type is consulted: a demo view with a 3D area is a valid target, and
    // a model view without one is not.
    const vn::appfw::CommandTarget& target = context->target();
    auto*                           view   = vn::appfw::gui::targetView(target);
    auto*                           area   = dynamic_cast<vn::appfw::gui::View3D*>(view);
    auto*                           control = area != nullptr ? area->renderControl() : nullptr;
    if (control == nullptr) {
        co_return vn::appfw::CommandResult(
            vn::appfw::CommandStatus::NotApplicable,
            vn::appfw::translate("app_shell", "The target view has no 3D area: show a 3D view, then try again"));
    }

    // The mode is the one item a built chain can still change (see PassChain::setShadingMode()). The control owns the
    // decision: it knows whether it built that chain - a direct change is free, a chain that cannot express the mode
    // is rebuilt once with it (a deferred chain has no geometric pass to change; the rebuild follows the solid path's
    // precondition chain, see PassChain::effectivePath()). "How to rebuild" is the area owner's call.
    if (!control->setShadingMode(mode())) {
        co_return vn::appfw::CommandResult(
            vn::appfw::CommandStatus::Failed,
            vn::appfw::translate("app_shell", "This mode did not take effect: the graphics layer refused the rebuild (see the diagnostics)"));
    }

    // On-demand drawing: a mode change only edits the chain's state and produces no frame by itself. A REQUEST, not an
    // immediate draw (RenderControl::requestFrame()): the frame lands on the next display-sync beat, several requests
    // in one beat merge, and nothing is drawn before the window is on screen - so the command does not block on frame
    // time. Before attach the request draws nothing; the attach frame shows the new mode anyway.
    control->requestFrame();

    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success, description());
}

} // namespace vn::app_shell
