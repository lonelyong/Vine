#include <vine/graphics/SceneView.hpp>

#include <memory>
#include <utility>

#include <vine/graphics/AxisGizmo.hpp>
#include <vine/graphics/Camera.hpp>
#include <vine/graphics/CameraManipulator.hpp>
#include <vine/graphics/FpsOverlay.hpp>
#include <vine/graphics/OrbitCameraManipulator.hpp>
#include <vine/graphics/PassChain.hpp>
#include <vine/graphics/RenderEngine.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/RenderArea.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/ViewNavigationChrome.hpp>
#include <vine/windowing/InputEvent.hpp>

#include "EngineDiagnostics.hpp"

VN_GRAPHICS_NS_BEGIN

SceneView::SceneView()
  : camera_(vn::make_shared<Camera>())
  , scene_(vn::make_shared<Scene>())
{}

SceneView::~SceneView()
{
    // NO HOST CALLBACK SURVIVES THE START OF THIS BODY. A layout step is the creator's closure over its own objects
    // (the demo's calls back into the RenderControl that embeds this view), and the view is destroyed INSIDE that
    // creator's teardown - the widget tree deletes the surface after the control's own members are gone. The steps are
    // therefore dropped first, before any later teardown step could run one (the crash this records: a step called
    // RenderControl::view() through a control whose Impl had already been destroyed).
    clearSurfaceResizeHandlers();
    // Leave the surface next, while the adopted pipeline is still there to hold the engine alive. The surface also
    // stops naming this view, so the other order - the surface destroyed first - leaves this pointer null and nothing
    // to do.
    if (surface_ != nullptr) {
        surface_->dismiss(this);
    }
    // Drop the pipeline this view adopted, DIRECTLY: dropping needs no geometry pass, and this body must not depend on
    // `setChain`'s policy for that (it applies geometry only when a chain is ADOPTED). Then the rows a chain stated IN
    // THIS VIEW'S SCOPE (see BuiltinPipeline::build(engine, desc, owner)): a rebuilt chain leaves its rows to the scope, so
    // the view is what takes them back. THE TAKE-BACK IS NEVER REFUSED (graphics-threading.md 2.19): asked while a frame
    // records, the engine holds it until the next frame head instead of dropping it, so a view destroyed with a frame in
    // flight does not leave its rows behind. The lease answers "gone" when the engine went first, so this never reaches
    // into freed memory.
    pipeline_ = nullptr;
    if (const sptr<RenderEngine> engine = engine_.lock()) {
        engine->passes(engine).clearOwnedBy(scope_);
    }
}

void SceneView::setSurface(rptr<RenderArea> surface) noexcept
{
    if (surface == nullptr && surface_ != nullptr) {
        // The size the surface owned becomes this view's own statement (see RenderArea::dismiss): a view that
        // stops presenting must keep being sizeable by its host from here on, and the surface is not there to be
        // asked any more.
        resize_.resize(surface_->width_, surface_->height_, surface_->pixel_ratio_);
    }
    surface_ = surface;
}

void SceneView::setEngine(sptr<RenderEngine> engine)
{
    if (this->engine() == engine) {
        return;
    }
    // The adopted pipeline's passes live in the OLD engine's frame: dropping the handle takes them out of it
    // (see Pipeline), and the host adopts one built on the new engine if it wants this view to keep drawing.
    setChain(nullptr);
    // A BORROW, not an ownership: the engine is the owner's to keep alive, and this weak handle only says whether that
    // is still true (see wptr). Taking a strong reference here would invert ownership - a view would keep a
    // whole device alive after its owner released it.
    engine_ = wptr<RenderEngine>(engine);
}

sptr<RenderEngine> SceneView::engine() const
{
    return engine_.lock();
}

sptr<PassChain> SceneView::chain() const
{
    return pipeline_;
}

PassScope SceneView::passScope() const noexcept
{
    return scope_;
}

ChainOutcome SceneView::setChain(sptr<PassChain> pipeline)
{
    if (pipeline_.get() == pipeline.get()) {
        return ChainOutcome{ ChainOutcome::Status::Applied };
    }
    const bool adopting = pipeline != nullptr;
    const bool dropping = pipeline_ != nullptr && pipeline == nullptr;
    // WHOSE SCOPE THE OUTGOING ROWS LIVE IN (`G1` / `G4`): a chain built with this view as its scope (the rebuild
    // shape, see BuiltinPipeline::build) does not own its rows, so its destructor leaves them for the scope. Dropping
    // the chain must take them back, AND SO MUST REPLACING IT WITH A CHAIN OF ANOTHER SCOPE (a self-owned chain): that
    // chain only replaces rows under ITS scope, so the view's rows would otherwise survive beside it and draw twice.
    // A chain that carries this view's scope has already replaced those rows in its own apply(), so nothing is
    // cleared for it.
    const bool releases_view_scope = pipeline_ != nullptr && pipeline_->scope_ == scope_ &&
                                     (pipeline == nullptr || pipeline->scope_ != scope_);
    pipeline_ = std::move(pipeline);
    // View chrome belongs to the picture that declared its overlay. Replacing the chain withdraws it while the chrome
    // is still whole; the composer re-attaches its chrome after adopting the new chain.
    if (navigation_chrome_ != nullptr) {
        setNavigationChrome(nullptr);
    }
    // The take-back is the same accepted/deferred one the destructor uses, so it is safe inside a frame as well.
    if (dropping || releases_view_scope) {
        if (const sptr<RenderEngine> engine = engine_.lock()) {
            engine->passes(engine).clearOwnedBy(scope_);
        }
    }
    // ADOPTING A CHAIN SIZES IT AT ONCE: the view brings what a chain cannot know - the surface size it comes out of
    // and the pixel ratio - and everything else (which passes exist, the shading mode, the overlays) is the chain's,
    // which is why adopting one is one call and why a chain change never has to re-state any of it.
    //
    // DROPPING ONE APPLIES NOTHING. There is no chain to lay out, so a layout step has no subject - and a step is a
    // creator's callback, so the drop path must not call one (the view's destruction is a drop: it happens inside the
    // creator's own teardown, where the callback's captures may already be gone).
    if (adopting) {
        const ChainOutcome layout = applySurfaceGeometry();
        checkChainContent();
        return layout;
    }
    // The one thing the two halves can disagree on: the chain may have been built for OTHER content. Reported once
    // per episode (see checkChainContent) - the structure is legal, and drawing a scene nobody has is exactly
    // what an empty surface looks like from the host's side.
    checkChainContent();
    return ChainOutcome{ ChainOutcome::Status::Applied };
}

void SceneView::checkChainContent()
{
    const sptr<RenderEngine> engine = engine_.lock();
    if (pipeline_ == nullptr || scene_ == nullptr || engine == nullptr) {
        content_mismatch_.rearm(); // nothing to be wrong about yet: a later break is a new episode
        return;
    }
    if (pipeline_->draws(scene_)) {
        content_mismatch_.rearm();
        return;
    }
    if (!content_mismatch_.shouldReport()) {
        return;
    }
    engine->reportDiagnostic(
        detail::engineProblem(u8"engine.view.content_mismatch",
                              vn::graphics::DiagnosticCategory::ContentSkipped,
                              u8"this view adopted a pipeline whose passes draw other content: none of them draws the view's scene, so the"
                              u8" view's content never reaches the surface - build the chain for the view's scene"
                              u8" (BuiltinPipelineDesc::content), or bind the pass that should draw it"
                              u8" (RenderEngine::bindPassContent)"));
}

int SceneView::areaWidth() const noexcept
{
    return surface_ != nullptr ? surface_->width_ : resize_.width();
}

int SceneView::areaHeight() const noexcept
{
    return surface_ != nullptr ? surface_->height_ : resize_.height();
}

double SceneView::surfacePixelRatio() const noexcept
{
    return surface_ != nullptr ? surface_->pixel_ratio_ : resize_.pixelRatio();
}

ChainOutcome SceneView::applySurfaceGeometry()
{
    const int surface_w = areaWidth();
    const int surface_h = areaHeight();
    if (surface_w <= 0 || surface_h <= 0) {
        return ChainOutcome{ ChainOutcome::Status::Applied };
    }

    ChainOutcome outcome = ChainOutcome{ ChainOutcome::Status::Applied };

    // The view's own step runs first and in one place: the camera's shape, the manipulator's aspect, then the
    // adopted pipeline's targets and HUD boxes. Everything else is a step registered against the layout (see
    // ResizeParticipant), which runs after this one and in registration order. The SIZE is the effective one
    // (surface's while this view presents one), not the participant's recorded copy.
    //
    // A SURFACE CHANGE IS A SESSION CHANGE, and the chain's restatement of its boxes (PassChain::resize) waits for
    // the frame in flight on its own - a chain commit is a UI verb, so the engine takes the wait (PlanWait::Wait, the
    // same wait the next frame takes in FramePump::beginFrame; `graphics-threading.md` R8). No timeout lives here:
    // the wait ends when the frame it waits for does.
    resize_.applySize(surface_w, surface_h, surfacePixelRatio(), [this, &outcome](int width, int height, double ratio) {
        // 1) The camera's shape: the surface IS the picture this view's projection is built for (one camera, one
        //    shape - see Camera), so the shape is pushed where the size is known. The manipulator is told the same
        //    size for its own aspect, and it drags the camera rather than holding a shape of its own.
        if (camera_ != nullptr) {
            camera_->setAspect(static_cast<double>(width) / static_cast<double>(height));
        }
        if (CameraManipulator* manip = manipulator(); manip != nullptr) {
            manip->onResize(vn::windowing::ResizeEvent{ width, height });
        }

        // 2) The adopted pipeline: its off-screen targets and HUD boxes are sized for the surface, and its window
        //    pass draws the whole of it (a pass with no viewport of its own - the view states none: one area draws
        //    one picture, and its rectangle is the area).
        if (pipeline_ != nullptr) {
            outcome = pipeline_->resize(width, height, ratio);
        }
    });
    return outcome;
}

void SceneView::update(const FrameContext& context)
{
    // The chain owns its overlays' per-frame work (see FrameUpdate / PassChain::update): the view only says which
    // chain it adopted, exactly as it does for publishing. The context is forwarded unchanged - one value per frame,
    // so the gizmo and the readout cannot window the same frame differently.
    if (pipeline_ != nullptr) {
        pipeline_->update(context);
    }
}

void SceneView::publishContent()
{
    // THE VIEW'S OWN CONTENT FIRST, then what its chain contributes: after this call the next frame built by the engine
    // draws exactly these publications (see Scene::publish / detail::PublicationStore).
    if (scene_ != nullptr) {
        (void)scene_->publish();
    }
    if (pipeline_ != nullptr) {
        pipeline_->publishContent();
    }
}

sptr<Camera> SceneView::camera() const
{
    return camera_;
}

sptr<Scene> SceneView::scene() const
{
    return scene_;
}

SceneBindOutcome SceneView::setScene(sptr<Scene> scene)
{
    // THE VIEW ALWAYS NAMES A SCENE (see scene()): null clears the picture to a fresh empty one, which a later
    // setScene can re-bind like any other scene. Keeping the empty scene non-null is what makes the rebind chain
    // (previous -> requested) continuous instead of losing the passes at the null step.
    if (scene == nullptr) {
        scene = vn::make_shared<Scene>();
    }
    if (scene_ == scene) {
        return SceneBindOutcome{ SceneBindOutcome::Status::Bound };
    }
    // THE CHAIN GOES FIRST: a scene the chain refused must not become the view's statement, or `scene()` and
    // `chain()->draws(scene())` would name different pictures until the next scene change (see SceneBindOutcome).
    // The adopted chain was built for the scene that was current then, and a pass' content is bound to the pass, not
    // to this view: without re-binding EVERY pass that names it the view would keep drawing the replaced scene - and
    // only part of it, because a baked picture draws the content far below its presenting pass (see
    // PassChain::rebindContent). Re-binding the presenting pass alone is the defect this replaces.
    if (pipeline_ != nullptr && scene_ != nullptr) {
        if (const sptr<RenderEngine> engine = engine_.lock()) {
            // A BIND IS A SHAPE CHANGE (C20), AND A CHAIN'S COMMIT WAITS FOR THE FRAME IN FLIGHT (PlanWait::Wait, the
            // wait the next frame takes in FramePump::beginFrame): a scene swap from the host lands between frames
            // with no timeout to miss, so a heavy frame cannot drop it. A refusal is therefore the frame's own code
            // asking (a hook or a diagnostic sink inside it), which cannot wait for itself.
            const ChainOutcome rebound = pipeline_->rebindContent(scene_, scene);
            if (!rebound.applied()) {
                if (content_bind_.shouldReport()) {
                    // The scene was NOT changed, so say that here instead of letting checkChainContent read a torn
                    // state - and name the reason the chain answered, because the two ask for different moves.
                    if (rebound.invalid()) {
                        engine->reportDiagnostic(
                            detail::engineProblem(u8"engine.view.content_not_bound",
                                                  vn::graphics::DiagnosticCategory::ContentSkipped,
                                                  u8"this view's scene was not changed: its chain refused the rebind because the shape"
                                                  u8" is invalid (see the chain's own report). The view keeps the previous scene;"
                                                  u8" repair the chain's declarations and call setScene again"));
                    }
                    else {
                        engine->reportDiagnostic(
                            detail::engineProblem(u8"engine.view.content_not_bound",
                                                  vn::graphics::DiagnosticCategory::ContentSkipped,
                                                  u8"this view's scene was not changed: its chain refused the rebind - a frame was"
                                                  u8" being built or answered on this thread (a hook or a diagnostic sink inside"
                                                  u8" it), which cannot wait for itself, or the chain's engine is gone (see"
                                                  u8" SceneBindOutcome::chain). The view keeps the previous scene; call setScene"
                                                  u8" again after the frame returns"));
                    }
                }
                return SceneBindOutcome{ SceneBindOutcome::Status::NotBound, rebound };
            }
            content_bind_.rearm(); // the wire is right again: a later refusal is a new episode
        }
    }
    scene_ = std::move(scene);
    // A scene-aware manipulator (the lazily created orbit default or a host's own) holds a non-owning view of the
    // scene for picking and fitting; the base hook reaches every kind, so the view never inspects the concrete type.
    if (manipulator_ != nullptr) {
        manipulator_->setScene(scene_.get());
    }
    // Rebinding may have been exactly what the adopted chain drew: the wire is right again, so a later break is a
    // new episode (see checkChainContent).
    checkChainContent();
    return SceneBindOutcome{ SceneBindOutcome::Status::Bound };
}

rptr<CameraManipulator> SceneView::manipulator()
{
    if (manipulator_ == nullptr) {
        // Default orbit manipulator bound to this view's camera and content
        // scene; created lazily so it snapshots its home from the camera's
        // final placement (after the application has framed the view).
        manipulator_ = vn::make_shared<OrbitCameraManipulator>(camera_.get(), scene_.get());
        applyPresentedCamera();
    }
    // One place keeps the router pointed at the manipulator that is really here, including the lazy default -
    // otherwise the first event would find a router that never heard of it.
    input_router_.setManipulator(manipulator_.get());
    return manipulator_.get();
}

void SceneView::setManipulator(sptr<CameraManipulator> manipulator)
{
    manipulator_ = std::move(manipulator);
    if (manipulator_ != nullptr) {
        manipulator_->setScene(scene_.get());
    }
    applyPresentedCamera();
    input_router_.setManipulator(manipulator_.get());
}

void SceneView::setPresentedCamera(const CameraSnapshot& picture)
{
    presented_camera_ = picture;
    applyPresentedCamera();
}

const CameraSnapshot& SceneView::presentedCamera() const noexcept
{
    return presented_camera_;
}

void SceneView::applyPresentedCamera()
{
    // NOTHING IS CREATED HERE: a view whose manipulator is the lazy default gets the picture when that default is
    // created (see manipulator()), and a host that never touches the manipulator pays nothing.
    if (manipulator_ == nullptr) {
        return;
    }
    if (presented_camera_.present) {
        manipulator_->setPresentedCamera(presented_camera_);
        return;
    }
    manipulator_->clearPresentedCamera();
}

bool SceneView::fitToScreen()
{
    CameraManipulator* manip = manipulator();
    if (manip == nullptr) {
        return false;
    }
    return manip->fitToScreen();
}

void SceneView::home()
{
    CameraManipulator* manip = manipulator();
    if (manip != nullptr) {
        manip->home();
    }
}

void SceneView::pushEvent(const vn::windowing::MouseEvent& event)
{
    // The lazy default manipulator exists before the first event, exactly as it did when this branch lived here.
    manipulator();
    // The chrome's ViewInputRegion half is offered as the transient candidate of this event; the router keeps no
    // registration and never sees the navigation surface.
    input_router_.pushEvent(event, navigation_chrome_);
}

void SceneView::pushEvent(const vn::windowing::ScrollEvent& event)
{
    manipulator();
    input_router_.pushEvent(event);
}

void SceneView::pushEvent(const vn::windowing::KeyEvent& event)
{
    manipulator();
    input_router_.pushEvent(event);
}

/** @brief The live queries this view answers for an activated tool (see SceneView::activateTool). */
class SceneView::ToolAdapter final : public ToolContext {
  public:
    /** @brief Binds the adapter to the view whose facts it answers.
     *
     * @param view View that owns this adapter and outlives it (the adapter is its member).
     */
    explicit ToolAdapter(SceneView& view) noexcept
      : view_(&view)
    {}

  public:
    rptr<Camera> camera() const override
    {
        return view_->camera_.get();
    }

    rptr<Scene> scene() const override
    {
        return view_->scene_.get();
    }

    vn::math::Vec2i pixelExtent() const override
    {
        // THE EVENTS' OWN UNIT: the size this view hands its manipulator (applySurfaceGeometry) - so a pick and the
        // camera answer about one picture, and no ratio is guessed here (design `P1`).
        return vn::math::Vec2i(view_->areaWidth(), view_->areaHeight());
    }

    const CameraSnapshot& presentedCamera() const override
    {
        return view_->presented_camera_;
    }

  private:
    /// The view whose facts are answered; borrowed, and it outlives this adapter.
    SceneView* view_ = nullptr;
};

/** @brief The live navigation surface attached navigation chrome receives (see setNavigationChrome). */
class SceneView::ViewNavigationAdapter final : public ViewNavigation {
  public:
    /** @brief Binds the adapter to the view that owns it.
     *
     * @param view View that owns this adapter and outlives it (the adapter is its member).
     */
    explicit ViewNavigationAdapter(SceneView& view) noexcept
      : view_(&view)
    {}

  public:
    bool orientTo(const ViewOrientation& orientation) override
    {
        const rptr<CameraManipulator> manipulator = view_->manipulator();
        return manipulator != nullptr && manipulator->orientTo(orientation);
    }

  private:
    /// The view whose current manipulator receives orientation requests; borrowed.
    SceneView* view_ = nullptr;
};

void SceneView::setNavigationChrome(rptr<ViewNavigationChrome> chrome)
{
    if (navigation_chrome_ == chrome) {
        return;
    }
    if (navigation_chrome_ != nullptr) {
        const rptr<ViewNavigationChrome> previous = navigation_chrome_;
        navigation_chrome_                   = nullptr;
        // End routing state while the navigation surface is still valid, then detach; a running region gesture gets
        // its one terminal call and hover is cleared before the owner lets go of it.
        input_router_.withdrawRegion(previous, Tool::CancelReason::Deactivated);
        previous->onDetach();
    }
    if (chrome != nullptr) {
        if (navigation_adapter_ == nullptr) {
            navigation_adapter_ = std::make_unique<ViewNavigationAdapter>(*this);
        }
        navigation_chrome_ = chrome;
        chrome->onAttach(*navigation_adapter_);
    }
}

rptr<ViewNavigationChrome> SceneView::navigationChrome() const noexcept
{
    return navigation_chrome_;
}

bool SceneView::hasNavigationChrome() const noexcept
{
    return navigation_chrome_ != nullptr;
}

bool SceneView::activateTool(rptr<Tool> tool)
{
    if (tool == nullptr) {
        deactivateTool();
        return false;
    }
    if (tool_adapter_ == nullptr) {
        tool_adapter_ = std::make_unique<ToolAdapter>(*this);
    }
    // The router holds the slot and calls the lifecycle; this view only supplies the live context (`2.4`).
    return input_router_.activateTool(tool, tool_adapter_.get());
}

void SceneView::deactivateTool()
{
    input_router_.deactivateTool();
}

rptr<Tool> SceneView::tool() const noexcept
{
    return input_router_.tool();
}

void SceneView::cancelGesture(Tool::CancelReason reason)
{
    input_router_.cancelGesture(reason);
}

InputRouter& SceneView::inputRouter() noexcept
{
    return input_router_;
}

const InputRouter& SceneView::inputRouter() const noexcept
{
    return input_router_;
}

bool SceneView::hasSurface() const noexcept
{
    return surface_ != nullptr;
}

ChainOutcome SceneView::resize(int width, int height, double pixel_ratio)
{
    if (width <= 0 || height <= 0) {
        return ChainOutcome{ ChainOutcome::Status::Applied };
    }
    if (surface_ != nullptr) {
        // While this view presents a surface, the size of the thing the picture ends up in is that SURFACE's
        // fact: it is recorded there and fanned out to every view that presents it, so a host still spelling the
        // size this way (the entry a view with no surface uses) still states ONE size for the whole surface - and
        // the other panes are not left behind.
        return surface_->resize(width, height, pixel_ratio);
    }
    return setOwnSurfaceSize(width, height, pixel_ratio > 0.0 ? pixel_ratio : surfacePixelRatio());
}

ChainOutcome SceneView::setOwnSurfaceSize(int width, int height, double pixel_ratio)
{
    resize_.resize(width, height, pixel_ratio);
    // One place turns {surface size, viewport, ratio} into this view's rectangle: the camera aspect, the window
    // pass viewport, the size the default pipeline and the resize steps are told (see applySurfaceGeometry).
    return applySurfaceGeometry();
}

ResizeParticipant::StepId SceneView::addSurfaceResizeHandler(std::function<void(int width, int height)> handler)
{
    return resize_.addStep(std::move(handler));
}

ResizeParticipant::StepId SceneView::addSurfaceResizeHandler(std::function<void(int width, int height, double pixel_ratio)> handler)
{
    return resize_.addStep(std::move(handler));
}

bool SceneView::removeSurfaceResizeHandler(ResizeParticipant::StepId id) noexcept
{
    return resize_.removeStep(id);
}

void SceneView::clearSurfaceResizeHandlers()
{
    resize_.clearSteps();
}

VN_GRAPHICS_NS_END
