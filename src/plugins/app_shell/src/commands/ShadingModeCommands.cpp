#include "ShadingModeCommands.hpp"

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <vine/appfw/gui/RenderControl.hpp>
#include <vine/appfw/gui/View3D.hpp>

namespace vn::app_shell
{

namespace
{

/// The 3D area a target presents through, or nullptr when its view has none. View3D::renderControl() never returns
/// null, so a null answer means exactly "this view has no 3D area".
vn::appfw::gui::RenderControl* renderControlOf(const vn::appfw::CommandTarget& target)
{
    auto* area = dynamic_cast<vn::appfw::gui::View3D*>(vn::appfw::gui::targetView(target));
    return area != nullptr ? area->renderControl() : nullptr;
}

/// The one sentence for "the target view has no 3D area" (availability and the body say the same thing).
vn::String noAreaDetail()
{
    return vn::appfw::translate("app_shell", "The target view has no 3D area: show a 3D view, then try again");
}

} // namespace

VN_OBJECT_META_IMPL(SetShadingLitCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(SetShadingFlatCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(SetShadingUnlitCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(SetShadingNormalsCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(SetShadingWireframeCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(SetPipelineForwardCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(SetPipelineDeferredCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(ToggleShadowsCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(ToggleAntiAliasingCommand, vn::appfw::Command)

bool isCurrentShadingMode(vn::graphics::ShadingMode mode)
{
    auto* control = renderControlOf(vn::appfw::gui::resolveCommandTarget(vn::appfw::gui::MainWindow::current()));
    if (control == nullptr) {
        return false;
    }
    // The REQUEST, not the built chain: it is the area's own record of what it was asked to show, it survives a
    // surface that has not attached yet, and a rejected request leaves it unchanged. The request is a PAIR, so a
    // Deferred+Flat request (a host can state one directly) is not the same state as a forward Flat one.
    const vn::appfw::gui::ViewerOptions options = control->viewerOptions();
    return options.path == vn::graphics::ShadingPath::Forward && options.mode == mode;
}

bool isCurrentRenderPath(vn::graphics::ShadingPath path)
{
    auto* control = renderControlOf(vn::appfw::gui::resolveCommandTarget(vn::appfw::gui::MainWindow::current()));
    return control != nullptr && control->viewerOptions().path == path;
}

vn::appfw::CommandAvailability RenderPipelineCommand::availability(const vn::appfw::CommandContext& context) const
{
    vn::appfw::CommandAvailability answer = vn::appfw::Command::availability(context);
    if (!answer.available) {
        return answer;
    }
    auto* control = renderControlOf(context.target);
    if (control == nullptr) {
        answer.available = false;
        answer.reason    = vn::appfw::CommandAvailabilityReason::NotApplicable;
        answer.detail    = noAreaDetail();
        return answer;
    }
    if (dimension() == Dimension::Shading && control->viewerOptions().path != vn::graphics::ShadingPath::Forward) {
        answer.available = false;
        answer.reason    = vn::appfw::CommandAvailabilityReason::NotApplicable;
        answer.detail    = vn::appfw::translate("app_shell", "This shading mode is a feature of the forward pipeline: switch the pipeline to Forward first");
    }
    return answer;
}

vn::async::Task<vn::appfw::CommandResult> RenderPipelineCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    if (context == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::appfw::translate("app_shell", "There is no execution context"));
    }

    auto* control = renderControlOf(context->target());
    if (control == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, noAreaDetail());
    }

    const vn::appfw::gui::ViewerOptions current = control->viewerOptions();
    bool                                applied = false;
    if (dimension() == Dimension::Shading) {
        // The guard availability() already evaluated, repeated for a direct caller and for a request that changed
        // between the two calls: a mode never switches the pipeline behind the user's back.
        if (current.path != vn::graphics::ShadingPath::Forward) {
            co_return vn::appfw::CommandResult(
                vn::appfw::CommandStatus::NotApplicable,
                vn::appfw::translate("app_shell", "This shading mode is a feature of the forward pipeline: switch the pipeline to Forward first"));
        }
        if (current.mode == mode()) {
            control->requestFrame();
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success, description());
        }
        // One declaration diff on the live chain: no rebuild.
        applied = control->setShadingMode(mode());
    }
    else {
        vn::appfw::gui::ViewerOptions wanted = current;
        wanted.path                           = path();
        if (wanted.path == vn::graphics::ShadingPath::Deferred) {
            wanted.mode = vn::graphics::ShadingMode::Lit; // the deferred picture shades only Lit
        }
        if (wanted.path == current.path && wanted.mode == current.mode) {
            control->requestFrame();
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success, description());
        }
        // Any path change is one chain build; the control owns how to rebuild (see BuiltinPipeline::effectivePath()).
        applied = control->setViewerOptions(wanted);
    }
    if (!applied) {
        co_return vn::appfw::CommandResult(
            vn::appfw::CommandStatus::Failed,
            vn::appfw::translate("app_shell", "The change did not take effect: the graphics layer refused the rebuild (see the diagnostics)"));
    }

    // On-demand drawing: a change only edits the chain's state and produces no frame by itself. A REQUEST, not an
    // immediate draw (RenderControl::requestFrame()): the frame lands on the next display-sync beat and several
    // requests in one beat merge. Before attach the request draws nothing; the attach frame shows the change anyway.
    control->requestFrame();

    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success, description());
}

vn::appfw::CommandAvailability PlannedFeatureCommand::availability(const vn::appfw::CommandContext& context) const
{
    vn::appfw::CommandAvailability answer = vn::appfw::Command::availability(context);
    if (!answer.available) {
        return answer;
    }
    answer.available = false;
    answer.reason    = vn::appfw::CommandAvailabilityReason::NotApplicable;
    answer.detail    = featureDetail();
    return answer;
}

vn::async::Task<vn::appfw::CommandResult> PlannedFeatureCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    static_cast<void>(context);
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, featureDetail());
}

} // namespace vn::app_shell
