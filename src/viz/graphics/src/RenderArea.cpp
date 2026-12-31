#include <vine/graphics/RenderArea.hpp>

#include <vine/graphics/PassChain.hpp>
#include <vine/graphics/RenderEngine.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/SceneView.hpp>

#include "EngineDiagnostics.hpp"
#include "SurfaceLedger.hpp"

VN_GRAPHICS_NS_BEGIN

RenderArea::RenderArea(const sptr<RenderEngine>& engine)
  : engine_(wptr<RenderEngine>(engine))
{
    // Built only by RenderEngine::createArea, which keeps the result: the 1:1 relation (one engine, one area) is
    // OWNED by the engine, so there is nothing to register here and no way to create a second one. The lease records
    // that the engine is a borrow - an area a host kept after the engine went away answers "no engine" instead of
    // calling into freed memory.
}

RenderArea::~RenderArea()
{
    // The view is the host's, and it outlives this area whenever the host says so: stop naming it, so a view
    // destroyed later does not call back into a surface that is gone (see SceneView::~SceneView).
    if (view_ != nullptr) {
        view_->setSurface(nullptr);
    }
    // Nothing is unregistered: the engine OWNS this area (RenderEngine::createArea), so it is the engine that
    // drops it (and clears its own handle first, see ~RenderEngine). The lease still guards the one window where the
    // engine is already gone - a host that kept a handle: no call reaches the destroyed engine.
}

sptr<RenderPass> RenderArea::passOf(rptr<SceneView> view) const
{
    if (view == nullptr) {
        return sptr<RenderPass>();
    }
    // Resolved on every read, never remembered: a view's window pass is a NEW pass each time a recipe change
    // rebuilds its pipeline, and the area has to name the one that is in the frame.
    const sptr<PassChain> pipeline = view->chain();
    return pipeline != nullptr ? pipeline->presentingPass() : sptr<RenderPass>();
}

void RenderArea::reportSecondPresentation()
{
    if (const sptr<RenderEngine> engine = engine_.lock(); engine != nullptr && picture_declared_.shouldReport()) {
        // ONE condition, not a per-call event: a host that tries every frame must not be flooded, and the moment
        // it stops trying (or takes the first presentation away) is what arms the next report.
        engine->reportDiagnostic(detail::engineProblem(u8"engine.area.picture_already_declared",
                                                          DiagnosticCategory::PassProtocolViolation,
                                                          u8"RenderArea::present: this area already draws a picture, and one area "
                                                          u8"draws one picture - dismiss the presentation that is there first (a second "
                                                          u8"one is a second pass writing the same window, which is neither an overlay "
                                                          u8"nor a split)"));
    }
}

PresentationOutcome RenderArea::present(SceneView& view)
{
    const sptr<RenderEngine> engine = engine_.lock();
    if (engine == nullptr) {
        // An area that outlived its engine has no frame to put a picture in; there is also nobody left to report
        // it to (the route went with the engine), so this is the refusal code alone.
        return PresentationOutcome{ PresentationOutcome::Status::Refused, PresentationOutcome::Refusal::EngineGone };
    }
    // An area this engine does not drive is not a place a picture can end up in: the frame resolves its default
    // framebuffer through the area the engine registered, so this one would present nothing at all. Refused out
    // loud, once - a host that built two areas on one engine has to hear which one is dead.
    if (!engine->drivesArea(this)) {
        if (not_the_engines_.shouldReport()) {
            engine->reportDiagnostic(
                detail::engineProblem(u8"engine.area.foreign",
                                      DiagnosticCategory::UnsupportedRequest,
                                      u8"RenderArea::present: this area is not the one its engine drives (an engine drives one area, "
                                      u8"see RenderEngine::createArea), so nothing it declares would reach the frame: give this window its "
                                      u8"own engine"));
        }
        return PresentationOutcome{ PresentationOutcome::Status::Refused, PresentationOutcome::Refusal::ForeignArea };
    }
    // A presentation is a statement about THIS engine's frame: the pass is registered there, and the order comes
    // from there. A view bound to another engine (or to none) could present this area never, and "declared, but
    // nothing is drawn" is exactly the silence this area exists to end - so it is refused out loud.
    if (view.engine() != engine) {
        if (view_foreign_.shouldReport()) {
            engine->reportDiagnostic(detail::engineProblem(u8"engine.present.view_foreign",
                                                              DiagnosticCategory::PassProtocolViolation,
                                                              u8"RenderArea::present: this view is not bound to the engine of this area, so its window pass "
                                                              u8"is registered on another frame and will never present this area; bind the view to the same "
                                                              u8"engine first (SceneView::setEngine)"));
        }
        return PresentationOutcome{ PresentationOutcome::Status::Refused, PresentationOutcome::Refusal::ForeignView };
    }
    // DECLARING A VIEW IS DECLARING ITS CHAIN. What presents this area is the pass of the chain the view
    // ADOPTED (SceneView::setChain - built by BuiltinPipeline::build), and this area reads it back through the
    // view, so it never has to know a recipe, a chain or an overlay: a view with no chain has nothing to
    // resolve, and a declaration without one would leave a host believing a window is being drawn into.
    if (view.chain() == nullptr) {
        if (no_chain_.shouldReport()) {
            engine->reportDiagnostic(detail::engineProblem(u8"engine.present.no_chain",
                                                              DiagnosticCategory::PassProtocolViolation,
                                                              u8"RenderArea::present: this view has no pipeline to draw with, so nothing could declare this "
                                                              u8"area: build one (BuiltinPipeline::build) and adopt it (SceneView::setChain) first"));
        }
        return PresentationOutcome{ PresentationOutcome::Status::Refused, PresentationOutcome::Refusal::NoChain };
    }
    const sptr<RenderPass> requested = passOf(&view);
    if (requested == nullptr) {
        if (no_window_pass_.shouldReport()) {
            engine->reportDiagnostic(detail::engineProblem(u8"engine.present.no_window_pass",
                                                              DiagnosticCategory::PassProtocolViolation,
                                                              u8"RenderArea::present: this view's chain names no window pass, so it has nothing to "
                                                              u8"present this area with; state one with PassChain::setWindowPass (or build through "
                                                              u8"BuiltinPipeline::build) first"));
        }
        return PresentationOutcome{ PresentationOutcome::Status::Refused, PresentationOutcome::Refusal::NoPresentingPass };
    }
    if (view_ == &view) {
        // The same view (and therefore its live window pass) is already the picture: nothing to do, not a refusal.
        return PresentationOutcome{ PresentationOutcome::Status::AlreadyPresented };
    }
    if (view_ != nullptr || pass_ != nullptr) {
        // The same picture declared again is not a second one: a host that names the very pass this area already
        // draws through (its view's window pass) has said nothing new.
        if (requested == presentingPass()) {
            return PresentationOutcome{ PresentationOutcome::Status::AlreadyPresented };
        }
        reportSecondPresentation();
        return PresentationOutcome{ PresentationOutcome::Status::Refused, PresentationOutcome::Refusal::AnotherPresentation };
    }
    view_ = &view;
    // The view and the area name each other while the presentation stands: the area resolves the view's window pass
    // from it, and the view reads this area's size and reports back when its chain is rebuilt.
    view.setSurface(this);
    // The declaration is valid, so every refusal condition this entry can state is over: a later break is a new
    // episode. Each cause owns its own ReportOnce, so one refusal cannot hide another distinct one.
    picture_declared_.rearm();
    no_chain_.rearm();
    no_window_pass_.rearm();
    view_foreign_.rearm();
    unregistered_.rearm();
    not_the_engines_.rearm();
    // The size this area last saw reaches the new presentation AT ONCE (the view reads it from here): a view
    // added to a running surface is sized without the host feeding it (that is what makes the surface the ONE owner
    // of the size), and its geometry follows from it - its window pass keeps no viewport of its own, so a full-area
    // view costs nothing extra.
    view.applySurfaceGeometry();
    return PresentationOutcome{ PresentationOutcome::Status::Declared };
}

PresentationOutcome RenderArea::present(sptr<RenderPass> pass)
{
    if (pass == nullptr) {
        // A null handle asks for nothing: no diagnostic, but the outcome still says why no picture was declared.
        return PresentationOutcome{ PresentationOutcome::Status::Refused, PresentationOutcome::Refusal::NoPass };
    }
    const sptr<RenderEngine> engine = engine_.lock();
    if (engine == nullptr) {
        return PresentationOutcome{ PresentationOutcome::Status::Refused, PresentationOutcome::Refusal::EngineGone };
    }
    if (!engine->drivesArea(this)) {
        if (not_the_engines_.shouldReport()) {
            engine->reportDiagnostic(
                detail::engineProblem(u8"engine.area.foreign",
                                      DiagnosticCategory::UnsupportedRequest,
                                      u8"RenderArea::present: this area is not the one its engine drives (an engine drives one area, "
                                      u8"see RenderEngine::createArea), so nothing it declares would reach the frame: give this window its "
                                      u8"own engine"));
        }
        return PresentationOutcome{ PresentationOutcome::Status::Refused, PresentationOutcome::Refusal::ForeignArea };
    }
    // A pass that the engine does not run draws nothing here, whatever it is named: the same silence the view form
    // refuses (see the class note). A pipeline's passes are registered when it is built, so a host declaring its own
    // main pass has already done this; a pass that is not in the frame is refused and reported once.
    if (!engine->passOrder(pass).has_value()) {
        if (unregistered_.shouldReport()) {
            engine->reportDiagnostic(
                detail::engineProblem(u8"engine.present.pass_unregistered",
                                      DiagnosticCategory::PassProtocolViolation,
                                      u8"RenderArea::present: this pass is not registered on the engine of this area, so it draws "
                                      u8"nothing here; state it first (RenderEngine::applyPlan - a chain states its own when it is "
                                      u8"built) and declare it again"));
        }
        return PresentationOutcome{ PresentationOutcome::Status::Refused, PresentationOutcome::Refusal::UnregisteredPass };
    }
    if (pass_ == pass) {
        return PresentationOutcome{ PresentationOutcome::Status::AlreadyPresented };
    }
    if (view_ != nullptr) {
        // The view's window pass IS this pass: the same picture, already declared (see the note above).
        if (passOf(view_) == pass) {
            return PresentationOutcome{ PresentationOutcome::Status::AlreadyPresented };
        }
    }
    if (view_ != nullptr || pass_ != nullptr) {
        reportSecondPresentation();
        return PresentationOutcome{ PresentationOutcome::Status::Refused, PresentationOutcome::Refusal::AnotherPresentation };
    }
    pass_ = std::move(pass);
    picture_declared_.rearm();
    no_chain_.rearm();
    no_window_pass_.rearm();
    view_foreign_.rearm();
    unregistered_.rearm();
    not_the_engines_.rearm();
    return PresentationOutcome{ PresentationOutcome::Status::Declared };
}

bool RenderArea::dismiss(const sptr<SceneView>& view)
{
    return dismiss(view.get());
}

bool RenderArea::dismiss(rptr<SceneView> view)
{
    if (view == nullptr || view_ != view) {
        return false;
    }
    view_ = nullptr;
    // Called from ~SceneView as well: the view stops naming this area. Nothing here touches it beyond this
    // pointer, so a half-destroyed view is safe to pass.
    view->setSurface(nullptr);
    return true;
}

bool RenderArea::dismiss(const sptr<RenderPass>& pass)
{
    if (pass_ == nullptr || pass_ != pass) {
        return false;
    }
    pass_ = nullptr;
    return true;
}

bool RenderArea::hasPresentation() const noexcept
{
    // "Declared" is not "drawn": a host-declared pass that has left the frame, or a view whose chain was dropped,
    // presents nothing, and answering true would keep a default path from building its own picture while the window
    // stays empty. Both forms resolve through `presentingPass()` - a view's chain resolves its live window pass on
    // each read, so a rebuilt chain is followed and a missing one answers none.
    return presentingPass() != nullptr;
}

sptr<RenderPass> RenderArea::presentingPass() const
{
    if (pass_ != nullptr) {
        const sptr<RenderEngine> engine = engine_.lock();
        return (engine != nullptr && engine->passOrder(pass_).has_value()) ? pass_ : sptr<RenderPass>();
    }
    return passOf(view_);
}

rptr<SceneView> RenderArea::presentedView() const noexcept
{
    return view_;
}

PlanResult RenderArea::resize(int width, int height, double pixel_ratio)
{
    if (width <= 0 || height <= 0) {
        return PlanResult{ PlanResult::Status::Applied };
    }
    width_  = width;
    height_ = height;
    if (pixel_ratio > 0.0) {
        pixel_ratio_ = pixel_ratio;
    }
    // The frame hears the same ONE announcement because the area IS its single owner: the engine reads the width and
    // height from the area it drives (see detail::SurfaceLedger), so there is no second copy to push to it.
    // The WINDOW's own half of it is NOT told here: that is the swapchain, the one place a frame waits on the device,
    // and it belongs to the frame (`RenderEngine` hands the recorded size to the target at the frame's head - see
    // design 2.12). Telling it from this call would be the UI thread writing engine-side state, one call away from
    // being the wrong thread, and it would resize a surface whose next frame is already laid out on the new number.
    // Handed to the view that presents this area, and only to it: a pass a host declared has no view to feed,
    // and it states its own rectangle in device pixels. The view RE-DERIVES its geometry from the numbers recorded
    // here (it reads them - see SceneView::areaWidth), so there is one size and no copy to keep in step.
    if (view_ != nullptr) {
        return view_->applySurfaceGeometry();
    }
    return PlanResult{ PlanResult::Status::Applied };
}

double RenderArea::pixelRatio() const noexcept
{
    return pixel_ratio_;
}

void RenderArea::bindTarget(rptr<WindowPresentTarget> target)
{
    // The area holds the object its device made (see RenderDevice::createSurfaceTarget): nothing has to be handed
    // on, refused or reported here - a device that presents nothing never made one, and said so where it was
    // asked. What a recreated window is announced on is the target itself (WindowPresentTarget::setWindowHandle).
    if (target_ == target) {
        return;
    }
    target_ = target;
    // A NEW BINDING HAS RECEIVED NOTHING YET: the token moves on every change, including a target at a recycled
    // address or the same address rebound later. The next frame captures the pair; the engine half sees a token it
    // has not applied and resizes the new target once. No engine-side cache is written from this thread.
    ++target_generation_;
}

rptr<WindowPresentTarget> RenderArea::target() const noexcept
{
    return target_;
}

bool RenderArea::hasTarget() const noexcept
{
    return target_ != nullptr;
}

VN_GRAPHICS_NS_END
