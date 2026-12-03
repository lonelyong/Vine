#include "ShadingModeCommands.hpp"

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <vine/appfw/gui/RenderControl.hpp>
#include <vine/appfw/gui/View3D.hpp>
#include <vine/graphics/BuiltinPipeline.hpp>
#include <vine/graphics/PassChain.hpp>
#include <vine/graphics/SceneView.hpp>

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

/// The one sentence for "the graphics layer refused it" (the reason itself is in the diagnostics).
vn::String refusedDetail()
{
    return vn::appfw::translate("app_shell", "The change did not take effect: the graphics layer refused it (see the diagnostics)");
}

/// The sentence a shading button carries while the picture cannot express a mode at all.
vn::String noGeometryDetail()
{
    return vn::appfw::translate("app_shell", "This shading mode needs a picture pass with geometry: a deferred picture has none (switch the pipeline to Forward first)");
}

/// The current window's 3D area (the checked-state providers have no target of their own: see `ShadingModeCommands.hpp`).
vn::appfw::gui::RenderControl* currentControl()
{
    return renderControlOf(vn::appfw::gui::resolveCommandTarget(vn::appfw::gui::MainWindow::current()));
}

/// Asks the LIVE CHAIN whether it can express @p mode; nothing draws before the first build, so the request stands.
bool chainCanExpress(const vn::appfw::gui::RenderControl& control, vn::graphics::ShadingMode mode)
{
    const vn::graphics::PassChain* const chain = control.view()->chain();
    return chain == nullptr || chain->canExpress(mode);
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
    auto* control = currentControl();
    if (control == nullptr) {
        return false;
    }
    const vn::appfw::gui::ViewerOptions options = control->viewerOptions();
    // THE MODE GROUP IS THE PICTURE THAT CAN EXPRESS A MODE: a full-screen picture (the deferred one) expresses only
    // `Lit` and no mode button is checked there - the pipeline button is. Flat is the representative mode that needs
    // a geometry pass, so the ask is the builder's own rule instead of a copy of the path condition (`D9`).
    if (!vn::graphics::BuiltinPipeline::canExpress(options.recipe.path, vn::graphics::ShadingMode::Flat)) {
        return false;
    }
    // WHAT THE PICTURE MEANS is the live chain's answer (so a host chain's mode reads correctly); before the first
    // build there is no chain, and the request is all there is.
    if (const vn::graphics::PassChain* const chain = control->view()->chain(); chain != nullptr) {
        return chain->shadingMode() == mode;
    }
    return options.style.mode == mode;
}

bool isCurrentRenderPath(vn::graphics::ShadingPath path)
{
    auto* control = currentControl();
    return control != nullptr && control->viewerOptions().recipe.path == path;
}

vn::appfw::CommandAvailability DisplayCommand::availability(const vn::appfw::CommandContext& context) const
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
    if (!availableOn(*control)) {
        answer.available = false;
        answer.reason    = vn::appfw::CommandAvailabilityReason::NotApplicable;
        answer.detail    = unavailableDetail();
    }
    return answer;
}

vn::async::Task<vn::appfw::CommandResult> DisplayCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    if (context == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::appfw::translate("app_shell", "There is no execution context"));
    }

    auto* control = renderControlOf(context->target());
    if (control == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, noAreaDetail());
    }
    // THE SAME GUARD availability() EVALUATED: a direct caller (a script, a test) gets the greyed button's answer
    // rather than a failed call, and the body never states a choice the live chain cannot honour.
    if (!availableOn(*control)) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, unavailableDetail());
    }
    if (!apply(*control)) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, refusedDetail());
    }

    // On-demand drawing: a change only edits the chain's state and produces no frame by itself. A REQUEST, not an
    // immediate draw: the frame lands on the next display-sync beat and several requests in one beat merge.
    control->requestFrame();
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success, description());
}

bool StyleCommand::apply(vn::appfw::gui::RenderControl& control) const
{
    // ONE DECLARATION DIFF: the command writes its field into the style the area states, and the viewer applies it to
    // whatever chain is live (one restate), never building anything.
    vn::appfw::gui::ViewStyle style = control.viewerOptions().style;
    choose(style);
    return control.setStyle(style);
}

bool RecipeCommand::apply(vn::appfw::gui::RenderControl& control) const
{
    // ONE RESTATEMENT: the command writes its field into the recipe the area states; the viewer decides whether that
    // is a change at all (an equal recipe is nothing) and re-assembles in the view's scope when it is.
    vn::appfw::gui::PipelineRecipe recipe = control.viewerOptions().recipe;
    choose(recipe);
    return control.setRecipe(recipe);
}

bool SetShadingLitCommand::availableOn(const vn::appfw::gui::RenderControl& control) const
{
    return chainCanExpress(control, vn::graphics::ShadingMode::Lit);
}

vn::String SetShadingLitCommand::unavailableDetail() const
{
    return noGeometryDetail();
}

bool SetShadingFlatCommand::availableOn(const vn::appfw::gui::RenderControl& control) const
{
    return chainCanExpress(control, vn::graphics::ShadingMode::Flat);
}

vn::String SetShadingFlatCommand::unavailableDetail() const
{
    return noGeometryDetail();
}

bool SetShadingUnlitCommand::availableOn(const vn::appfw::gui::RenderControl& control) const
{
    return chainCanExpress(control, vn::graphics::ShadingMode::Unlit);
}

vn::String SetShadingUnlitCommand::unavailableDetail() const
{
    return noGeometryDetail();
}

bool SetShadingNormalsCommand::availableOn(const vn::appfw::gui::RenderControl& control) const
{
    return chainCanExpress(control, vn::graphics::ShadingMode::Normals);
}

vn::String SetShadingNormalsCommand::unavailableDetail() const
{
    return noGeometryDetail();
}

bool SetShadingWireframeCommand::availableOn(const vn::appfw::gui::RenderControl& control) const
{
    return chainCanExpress(control, vn::graphics::ShadingMode::Wireframe);
}

vn::String SetShadingWireframeCommand::unavailableDetail() const
{
    return noGeometryDetail();
}

bool SetPipelineForwardCommand::availableOn(const vn::appfw::gui::RenderControl& control) const
{
    static_cast<void>(control);
    return true; // a forward picture is always assemblable; a refusal names its own reason
}

vn::String SetPipelineForwardCommand::unavailableDetail() const
{
    return vn::String();
}

bool SetPipelineDeferredCommand::availableOn(const vn::appfw::gui::RenderControl& control) const
{
    static_cast<void>(control);
    return true; // a Deferred recipe refuses a non-Lit style itself, with the library's sentence
}

vn::String SetPipelineDeferredCommand::unavailableDetail() const
{
    return vn::String();
}

bool ToggleShadowsCommand::availableOn(const vn::appfw::gui::RenderControl& control) const
{
    static_cast<void>(control);
    return true; // a shadow map is a photo of the content: every path can declare or drop it
}

vn::String ToggleShadowsCommand::unavailableDetail() const
{
    return vn::String();
}

bool ToggleAntiAliasingCommand::availableOn(const vn::appfw::gui::RenderControl& control) const
{
    // THE BUILDER'S ASK ABOUT THE COUNT THIS CLICK WOULD STATE: the deferred path refuses multisampling (the build
    // says so with its own sentence), so the button asks that rule instead of restating it - and asking about the
    // NEXT count keeps the answer right in both directions of the toggle.
    vn::appfw::gui::PipelineRecipe next = control.viewerOptions().recipe;
    choose(next);
    return vn::graphics::BuiltinPipeline::canSample(next.path, static_cast<std::uint32_t>(next.samples));
}

vn::String ToggleAntiAliasingCommand::unavailableDetail() const
{
    return vn::appfw::translate("app_shell", "Anti-aliasing is a forward-picture feature: switch the pipeline to Forward first");
}

} // namespace vn::app_shell
