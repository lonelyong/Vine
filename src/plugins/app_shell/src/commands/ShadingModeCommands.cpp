#include "ShadingModeCommands.hpp"

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <vine/appfw/gui/View3D.hpp>
#include <vine/appfw/gui/Viewer.hpp>
#include <vine/graphics/BuiltinPipeline.hpp>
#include <vine/graphics/PassChain.hpp>
#include <vine/graphics/SceneView.hpp>

namespace vn::app_shell
{

namespace
{

/// The picture a target presents, or nullptr when its view has no 3D area. View3D::viewer() never returns null, so a
/// null answer means exactly "this view has no 3D area".
vn::appfw::gui::View3D* pictureOf(const vn::appfw::CommandTarget& target)
{
    return dynamic_cast<vn::appfw::gui::View3D*>(vn::appfw::gui::targetView(target));
}

/// The request object of the target's picture, or nullptr when its view has none.
vn::appfw::gui::Viewer* viewerOf(const vn::appfw::CommandTarget& target)
{
    auto* picture = pictureOf(target);
    return picture != nullptr ? picture->viewer() : nullptr;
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

/// The sentence a recipe button carries while the view draws a picture the viewer does not own.
vn::String pictureNotMineDetail()
{
    return vn::appfw::translate("app_shell", "This view draws its own picture (a pass or a chain of its own): the built-in pipeline does not apply to it");
}

/// The current window's picture request (the checked-state providers have no target of their own: see the header).
vn::appfw::gui::Viewer* currentViewer()
{
    return viewerOf(vn::appfw::gui::resolveCommandTarget(vn::appfw::gui::MainWindow::current()));
}

/// Asks the LIVE CHAIN whether it can express @p mode; nothing draws before the first build, so the request stands.
bool chainCanExpress(const vn::appfw::gui::Viewer& viewer, vn::graphics::ShadingMode mode)
{
    const auto view  = viewer.view();
    const auto chain = view != nullptr ? view->chain() : vn::sptr<vn::graphics::PassChain>{};
    return chain == nullptr || chain->canExpress(mode);
}

} // namespace

VN_OBJECT_META_IMPL(SetShadingLitCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(SetShadingFlatCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(SetShadingUnlitCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(SetShadingNormalsCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(SetShadingWireframeCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(ToggleBackfaceCullingCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(SetPipelineForwardCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(SetPipelineDeferredCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(ToggleShadowsCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(ToggleAntiAliasingCommand, vn::appfw::Command)

bool isCurrentShadingMode(vn::graphics::ShadingMode mode)
{
    auto* viewer = currentViewer();
    if (viewer == nullptr) {
        return false;
    }
    const vn::appfw::gui::ViewerOptions options      = viewer->viewerOptions();
    const auto view       = viewer->view();
    const auto live_chain = view != nullptr ? view->chain() : vn::sptr<vn::graphics::PassChain>{};

    // WHICH GROUP IS ON, answered by the picture that exists: only a picture pass with geometry can carry a mode, so
    // the representative ask is `canExpress(Flat)` on the LIVE chain (a host's own chain reads correctly). The
    // deferred full-screen picture - and a host chain built the same way - checks no mode button. Before the first
    // build there is no chain, and the builder's description-side ask stands in (`D9`).
    const bool mode_group_on = live_chain != nullptr
                                   ? live_chain->canExpress(vn::graphics::ShadingMode::Flat)
                                   : vn::graphics::BuiltinPipeline::canExpress(options.recipe.path, vn::graphics::ShadingMode::Flat);
    if (!mode_group_on) {
        return false;
    }

    // WHAT THE PICTURE MEANS is the live chain's answer (so a host chain's mode reads correctly); before the first
    // build there is no chain, and the request is all there is.
    return live_chain != nullptr ? live_chain->shadingMode() == mode : options.style.mode == mode;
}

bool isCurrentRenderPath(vn::graphics::ShadingPath path)
{
    auto* viewer = currentViewer();
    // THE PATH IS A REQUEST FACT, so it only answers while the request is the picture: a host's own chain is not on
    // Forward just because the viewer never built one (the demo's shape: its chain is adopted before the first attach).
    return viewer != nullptr && viewer->ownsPicture() && viewer->viewerOptions().recipe.path == path;
}

bool isShadowsEnabled()
{
    auto* viewer = currentViewer();
    // A RECIPE SWITCH IS A REQUEST FACT TOO, answered under the same ownership rule as the path: the host's picture
    // names its own shadow state, and the viewer's request is not what is drawn there.
    return viewer != nullptr && viewer->ownsPicture() && viewer->viewerOptions().recipe.shadows;
}

bool isAntiAliasingEnabled()
{
    auto* viewer = currentViewer();
    return viewer != nullptr && viewer->ownsPicture() && viewer->viewerOptions().recipe.samples > 1;
}

bool isBackfaceCullingEnabled()
{
    auto* viewer = currentViewer();
    if (viewer == nullptr) {
        return false;
    }
    const auto view       = viewer->view();
    const auto live_chain = view != nullptr ? view->chain() : vn::sptr<vn::graphics::PassChain>{};
    // A STYLE FACT: the live chain's answer (so a host's own chain reads correctly); before the first build there is
    // no chain, and the stored request is all there is (`appfw-render-view.md` 2.9).
    return live_chain != nullptr ? live_chain->style().cull_backfaces : viewer->viewerOptions().style.cull_backfaces;
}

vn::appfw::CommandAvailability DisplayCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
{
    vn::appfw::CommandAvailability answer = vn::appfw::Command::availability(context);
    if (!answer.isAvailable()) {
        return answer;
    }
    auto* viewer = viewerOf(context.target);
    if (viewer == nullptr) {
        answer.reason = vn::appfw::CommandAvailabilityReason::NotApplicable;
        answer.detail = noAreaDetail();
        return answer;
    }
    // A RECIPE VERB REBUILDS THE CHAIN, so it needs a picture the viewer owns: a host's pass or chain is not ours to
    // replace. Asked before the field's own rule, so the greyed tooltip names the real reason.
    if (changesRecipe() && !viewer->ownsPicture()) {
        answer.reason = vn::appfw::CommandAvailabilityReason::NotApplicable;
        answer.detail = pictureNotMineDetail();
        return answer;
    }
    if (!availableOn(*viewer)) {
        answer.reason = vn::appfw::CommandAvailabilityReason::NotApplicable;
        answer.detail = unavailableDetail();
    }
    return answer;
}

vn::async::Task<vn::appfw::CommandResult> DisplayCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    if (context == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::appfw::translate("app_shell", "There is no execution context"));
    }

    auto* picture = pictureOf(context->target());
    if (picture == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, noAreaDetail());
    }
    auto* viewer = picture->viewer();
    if (viewer == nullptr) {
        // The interface promises a request object; the belt keeps a misbehaving implementation from being dereferenced.
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, noAreaDetail());
    }
    // THE SAME GUARDS availability() EVALUATED: a direct caller (a script, a test) gets the greyed button's answer
    // rather than a failed call, and the body never states a choice the live chain cannot honour - nor rebuilds a
    // picture the host owns.
    if (changesRecipe() && !viewer->ownsPicture()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, pictureNotMineDetail());
    }
    if (!availableOn(*viewer)) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, unavailableDetail());
    }
    if (!apply(*viewer)) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, refusedDetail());
    }

    // On-demand drawing: a change only edits the chain's state and produces no frame by itself. A REQUEST, not an
    // immediate draw: the frame lands on the next display-sync beat and several requests in one beat merge.
    picture->requestFrame();
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success, description());
}

bool StyleCommand::apply(vn::appfw::gui::Viewer& viewer) const
{
    // ONE DECLARATION DIFF: the command writes its field into the style the area states, and the viewer applies it to
    // whatever chain is live (one restate), never building anything.
    vn::appfw::gui::ViewStyle style = viewer.viewerOptions().style;
    choose(style);
    return viewer.setStyle(style);
}

bool RecipeCommand::apply(vn::appfw::gui::Viewer& viewer) const
{
    // ONE RESTATEMENT: the command writes its field into the recipe the area states; the viewer decides whether that
    // is a change at all (an equal recipe is nothing) and re-assembles in the view's scope when it is.
    vn::appfw::gui::PipelineRecipe recipe = viewer.viewerOptions().recipe;
    choose(recipe);
    return viewer.setRecipe(recipe);
}

bool SetShadingLitCommand::availableOn(const vn::appfw::gui::Viewer& viewer) const
{
    return chainCanExpress(viewer, vn::graphics::ShadingMode::Lit);
}

vn::String SetShadingLitCommand::unavailableDetail() const
{
    return noGeometryDetail();
}

bool SetShadingFlatCommand::availableOn(const vn::appfw::gui::Viewer& viewer) const
{
    return chainCanExpress(viewer, vn::graphics::ShadingMode::Flat);
}

vn::String SetShadingFlatCommand::unavailableDetail() const
{
    return noGeometryDetail();
}

bool SetShadingUnlitCommand::availableOn(const vn::appfw::gui::Viewer& viewer) const
{
    return chainCanExpress(viewer, vn::graphics::ShadingMode::Unlit);
}

vn::String SetShadingUnlitCommand::unavailableDetail() const
{
    return noGeometryDetail();
}

bool SetShadingNormalsCommand::availableOn(const vn::appfw::gui::Viewer& viewer) const
{
    return chainCanExpress(viewer, vn::graphics::ShadingMode::Normals);
}

vn::String SetShadingNormalsCommand::unavailableDetail() const
{
    return noGeometryDetail();
}

bool SetShadingWireframeCommand::availableOn(const vn::appfw::gui::Viewer& viewer) const
{
    return chainCanExpress(viewer, vn::graphics::ShadingMode::Wireframe);
}

vn::String SetShadingWireframeCommand::unavailableDetail() const
{
    return noGeometryDetail();
}

bool ToggleBackfaceCullingCommand::availableOn(const vn::appfw::gui::Viewer& viewer) const
{
    // A STYLE SWITCH: the picture's geometry passes can always carry a cull override (the chain maps it), so there is
    // no field precondition - the 3D-area gate is the family's (DisplayCommand::availability).
    static_cast<void>(viewer);
    return true;
}

vn::String ToggleBackfaceCullingCommand::unavailableDetail() const
{
    return vn::String();
}

bool SetPipelineForwardCommand::availableOn(const vn::appfw::gui::Viewer& viewer) const
{
    static_cast<void>(viewer);
    return true; // no field precondition: the ownership gate is the family's (DisplayCommand::changesRecipe)
}

vn::String SetPipelineForwardCommand::unavailableDetail() const
{
    return vn::String();
}

bool SetPipelineDeferredCommand::availableOn(const vn::appfw::gui::Viewer& viewer) const
{
    static_cast<void>(viewer);
    return true; // a Deferred recipe refuses a non-Lit style itself, with the library's sentence
}

vn::String SetPipelineDeferredCommand::unavailableDetail() const
{
    return vn::String();
}

bool ToggleShadowsCommand::availableOn(const vn::appfw::gui::Viewer& viewer) const
{
    static_cast<void>(viewer);
    return true; // a shadow map is a photo of the content: every path can declare or drop it
}

vn::String ToggleShadowsCommand::unavailableDetail() const
{
    return vn::String();
}

bool ToggleAntiAliasingCommand::availableOn(const vn::appfw::gui::Viewer& viewer) const
{
    // THE BUILDER'S ASK ABOUT THE COUNT THIS CLICK WOULD STATE: the deferred path refuses multisampling (the build
    // says so with its own sentence), so the button asks that rule instead of restating it - and asking about the
    // NEXT count keeps the answer right in both directions of the toggle.
    vn::appfw::gui::PipelineRecipe next = viewer.viewerOptions().recipe;
    choose(next);
    return vn::graphics::BuiltinPipeline::canSample(next.path, static_cast<std::uint32_t>(next.samples));
}

vn::String ToggleAntiAliasingCommand::unavailableDetail() const
{
    return vn::appfw::translate("app_shell", "Anti-aliasing is a forward-picture feature: switch the pipeline to Forward first");
}

} // namespace vn::app_shell
