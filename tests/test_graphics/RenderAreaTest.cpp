#include <vine/graphics/BuiltinPipeline.hpp>
#include <vine/graphics/Camera.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/RenderBackend.hpp>
#include <vine/graphics/RenderEngine.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/RenderArea.hpp>
#include <vine/graphics/SceneView.hpp>
#include <vine/graphics/WindowPresentTarget.hpp>

#include <vine/Color.hpp>

#include <gtest/gtest.h>

#include <type_traits>

#include "PlanTestSupport.hpp"

using namespace vn::graphics;
using vn::Color;
using vn::sptr;

static_assert(!std::is_copy_constructible_v<RenderArea>, "an area is the engine's one surface proxy: it is not copyable");
static_assert(!std::is_copy_assignable_v<RenderArea>, "an area is the engine's one surface proxy: it is not copy-assignable");

namespace
{

/**
 * @brief Builds a chain for @p view from @p options and adopts it: the two steps a host does for a view.
 *
 * A view no longer carries a recipe - a chain IS the recipe (see BuiltinPipeline::build and
 * SceneView::setChain) - so a test that wants "this view, drawn this way" states the options here and hands the
 * result over. The builder is given the view's own camera and scene, which is what every caller in the app does.
 *
 * @param view    View the chain is built for; it adopts the result.
 * @param engine  Engine the passes are registered on.
 * @param options The build options (chain, mode, overlays; see BuiltinPipelineDesc).
 * @return The chain that was built and adopted; null when the builder refused @p options.
 */
sptr<PassChain> buildFor(const sptr<SceneView>& view, const sptr<RenderEngine>& engine, const BuiltinPipelineDesc& options = {})
{
    BuiltinPipelineDesc request                 = options;
    request.camera                    = view->camera();
    request.content                   = view->scene();
    sptr<PassChain> pipeline = BuiltinPipeline::build(engine, request, view->passScope());
    if (pipeline != nullptr) {
        view->setChain(pipeline);
    }
    return pipeline;
}

/** @brief A view bound to @p engine and drawing @p options (the engine outlives the view in these tests). */
sptr<SceneView> viewOn(const sptr<RenderEngine>& engine, const BuiltinPipelineDesc& options = {})
{
    auto view = vn::make_shared<SceneView>();
    view->setEngine(engine);
    buildFor(view, engine, options);
    return view;
}

/** @brief A window target that records what the world half tells it. */
class RecordingWindowTarget final : public WindowPresentTarget {
  public:
    void setWindowHandle(vn::windowing::NativeWindowHandle handle) override
    {
        handle_ = handle;
    }

    vn::windowing::NativeWindowHandle nativeHandle() const override
    {
        return handle_;
    }

    void resize(int width, int height) override
    {
        ++resize_calls;
        last_width  = width;
        last_height = height;
    }

    PresentOutcome present() override
    {
        ++present_calls;
        return PresentOutcome::Presented;
    }

  public:
    int                              resize_calls  = 0;
    int                              present_calls = 0;
    int                              last_width    = 0;
    int                              last_height   = 0;
    vn::windowing::NativeWindowHandle handle_{};
};

/** @brief A device with one window target, enough for the area/ledger cases to drive a frame. */
class AreaBackend final : public RenderBackend {
  public:
    bool initialize() override
    {
        up_ = true;
        return true;
    }

    void shutdown() override
    {
        up_ = false;
    }

    bool initialized() const noexcept override
    {
        return up_;
    }

    RenderFrameExecutor& executor() override
    {
        return *this;
    }

    SurfaceTargetResult createSurfaceTarget(vn::windowing::NativeWindowHandle handle) override
    {
        ++target_requests;
        target_.setWindowHandle(handle);
        return SurfaceTargetResult(SurfaceTargetStatus::Ok, &target_);
    }

    PresentOutcome executeFrame(const FrameDescription&, PresentTarget* present_to = nullptr) override
    {
        return present_to != nullptr ? present_to->present() : PresentOutcome::Skipped;
    }

    void setRenderTarget(RenderTarget*) override
    {}

    Capabilities capabilities() const noexcept override
    {
        return Capabilities{ .render_targets = true };
    }

  public:
    RecordingWindowTarget target_;
    int                   target_requests = 0;

  private:
    bool up_ = true;
};

} // namespace

/**
 * @brief One render area: the ONE pass that paints this window, and the size it is painted at.
 *
 * "Who presents this surface" used to be inferred - a view asked the engine whether ANY registered pass carried its
 * camera with a null target (the removed RenderEngine::hasWindowPass) and stood down when one did, and a table used
 * to build the view's default window pass on demand. These tests pin the replacement: the AREA owns the answer, a
 * HOST declares it, a declaration resolves to a pass (a view's declaration points at the pipeline the view adopted;
 * a host with its own pass declares that one), and the area declares nothing else - no panes, no rectangles, no
 * focus, and no clear policy of its own. One area, one picture.
 */
TEST(RenderAreaTest, PresentingAViewDeclaresWhatItDraws)
{
    // The declaration a host makes when it has no main pass of its own: this area is presented by the pass of the
    // pipeline the VIEW adopted. The area resolves the pass back through the view (it builds nothing), so the host
    // order is: build, adopt, declare.
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);
    auto surface = engine->createArea(engine);

    EXPECT_FALSE(surface->hasPresentation());
    EXPECT_EQ(surface->presentingPass(), nullptr);
    EXPECT_EQ(surface->presentedView(), nullptr);
    auto pipeline = buildFor(view, engine);
    ASSERT_NE(pipeline, nullptr);
    EXPECT_TRUE(surface->present(*view).declared());
    EXPECT_TRUE(surface->hasPresentation());
    EXPECT_EQ(engine->passCount(), 1u) << "one pass: the window pass of the pipeline that was adopted";
    EXPECT_EQ(surface->presentingPass(), pipeline->presentingPass());
    EXPECT_EQ(surface->presentedView(), view.get());

    // Declaring the same view twice is ONE presentation, and the answer says so instead of calling it a refusal.
    const PresentationOutcome repeat = surface->present(*view);
    EXPECT_TRUE(repeat.alreadyPresented());
    EXPECT_FALSE(repeat.declared());
    EXPECT_EQ(surface->presentingPass(), pipeline->presentingPass());

    // Naming the very pass that presents the area is the same picture again - not a second presentation.
    EXPECT_TRUE(surface->present(pipeline->presentingPass()).alreadyPresented());
    EXPECT_EQ(surface->presentedView(), view.get()) << "declaring the pass again must not turn the view's presentation into a host pass";

    // Dismissing it empties the area and leaves the view alone: the pipeline is the view's, not the surface's.
    EXPECT_TRUE(surface->dismiss(view));
    EXPECT_FALSE(surface->hasPresentation());
    EXPECT_FALSE(surface->dismiss(view));
    EXPECT_NE(view->chain(), nullptr);
    EXPECT_EQ(engine->passCount(), 1u);
}

/**
 * @brief The frame context carries the area's size and ratio, and the engine states the frame id.
 *
 * The area owns the announcement (RenderArea::resize); the context is how the per-frame work reads it without asking a
 * view or a camera - and the device-pixel answer here is the same rounding the engine lays a frame out with.
 */
TEST(RenderAreaTest, TheFrameContextCarriesTheAreasSizeAndRatio)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto surface = engine->createArea(engine);
    ASSERT_NE(surface, nullptr);

    // Nothing announced yet: the context says so instead of inventing a size.
    const FrameContext empty = engine->frameContext();
    EXPECT_FALSE(empty.hasArea());
    EXPECT_EQ(empty.area_width, 0);
    EXPECT_EQ(empty.renderWidth(), 0);
    EXPECT_EQ(empty.elapsed_seconds, 0.0) << "no frame has run, so nothing was measured";
    EXPECT_EQ(empty.frame_number, engine->frameNumber() + 1) << "the frame the caller is helping to build";

    surface->resize(800, 600, 2.0);

    const FrameContext context = engine->frameContext();
    EXPECT_TRUE(context.hasArea());
    EXPECT_EQ(context.area_width, 800);
    EXPECT_EQ(context.area_height, 600);
    EXPECT_EQ(context.pixel_ratio, 2.0);
    EXPECT_EQ(context.renderWidth(), 1600) << "device pixels use the engine's one rounding rule";
    EXPECT_EQ(context.renderHeight(), 1200);

    // A pure read: a host that asks twice for the same frame gets the same answer.
    const FrameContext again = engine->frameContext();
    EXPECT_EQ(again.frame_number, context.frame_number);
    EXPECT_EQ(again.area_width, context.area_width);
    EXPECT_EQ(again.elapsed_seconds, context.elapsed_seconds);

    // The ratio belongs to the area: an announcement without one keeps the last, and the context follows.
    surface->resize(640, 480);
    const FrameContext smaller = engine->frameContext();
    EXPECT_EQ(smaller.area_width, 640);
    EXPECT_EQ(smaller.pixel_ratio, 2.0) << "an announcement without a ratio keeps the one the area last saw";
    EXPECT_EQ(smaller.renderHeight(), 960);

    // THE ONE ROUNDING RULE IS TRUNCATING, like detail::toDeviceSize: fractional results lose the fraction.
    surface->resize(201, 101, 1.5);
    const FrameContext fractional = engine->frameContext();
    EXPECT_EQ(fractional.renderWidth(), 301) << "201 * 1.5 = 301.5 truncates to 301";
    EXPECT_EQ(fractional.renderHeight(), 151) << "101 * 1.5 = 151.5 truncates to 151";
}

TEST(RenderAreaTest, APassRegisteredOnTheEngineIsNotAPresentation)
{
    // Merely existing is not a presentation (that inference is what S7 removed): a pass carrying this very camera and
    // drawing the default framebuffer presents nothing until somebody says so. A HUD pass is the case that matters -
    // a null-target pass that is not the picture.
    auto engine  = vn::make_shared<RenderEngine>();
    auto surface = engine->createArea(engine);
    vn::graphics::PassDesc hud_desc;
    hud_desc.name = vn::String(u8"fps_overlay");
    const auto hud = vn::test::applyPassForTest(engine, std::move(hud_desc), 30);

    EXPECT_EQ(engine->passCount(), 1u);
    EXPECT_FALSE(surface->hasPresentation()) << "a pass is not a presentation by existing";
    EXPECT_EQ(surface->presentingPass(), nullptr);
}

TEST(RenderAreaTest, AHostDeclaredPassIsTheSurfacesPresentation)
{
    // The declaration a host makes when it built its own main pass (the demo's deferred pipeline does exactly this):
    // the pass presents the area, and there is no view to name.
    auto engine  = vn::make_shared<RenderEngine>();
    auto surface = engine->createArea(engine);
    vn::graphics::PassDesc main_desc;
    main_desc.name = vn::String(u8"deferred_lighting");
    const auto main = vn::test::applyPassForTest(engine, std::move(main_desc), 0);

    EXPECT_TRUE(surface->present(main).declared());
    EXPECT_TRUE(surface->hasPresentation());
    EXPECT_EQ(surface->presentingPass(), main.get());
    EXPECT_EQ(surface->presentedView(), nullptr) << "a host's own pass has no view";
    EXPECT_TRUE(surface->present(main).alreadyPresented()) << "the same pass twice is one presentation";
    EXPECT_TRUE(surface->dismiss(main));
    EXPECT_FALSE(surface->hasPresentation());
}

TEST(RenderAreaTest, ThePassFollowsARebuiltPipeline)
{
    // The pass is not remembered as a pointer: it is resolved through the view every time the area is read, so a
    // recipe change (which rebuilds the pipeline and creates a NEW window pass) is followed instead of leaving the
    // area naming a pass that left the frame.
    auto engine  = vn::make_shared<RenderEngine>();
    auto view    = viewOn(engine);
    auto surface = engine->createArea(engine);
    ASSERT_TRUE(surface->present(*view).declared());
    const sptr<RenderPass> first = surface->presentingPass();
    ASSERT_NE(first, nullptr);

    BuiltinPipelineDesc with_gizmo;
    with_gizmo.gizmo.source_camera = view->camera();
    ASSERT_NE(buildFor(view, engine, with_gizmo), nullptr);
    ASSERT_NE(view->chain(), nullptr);
    // A REBUILD IS THE SAME SCOPE RESTATED (see BuiltinPipeline::build(engine, desc, owner)): the same name is the same node,
    // updated in place - everything the backend keyed by it survives, which is the point. What the area must follow is
    // the CHAIN, and that is what it reads back; the new recipe's overlay is what proves the new shape applied.
    EXPECT_EQ(surface->presentingPass(), first) << "same name, same scope: an update, not a new node";
    EXPECT_EQ(surface->presentingPass(), view->chain()->presentingPass());
    EXPECT_NE(view->chain()->passByRole(BuiltinPipeline::kGizmoRole), nullptr) << "the new recipe's overlay is in the frame";
    EXPECT_EQ(surface->presentedView(), view.get());
}

TEST(RenderAreaTest, AViewWithNoPipelineIsRefusedOutLoud)
{
    // A declaration without a chain would leave a host believing a window is being drawn into while nothing draws.
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);
    auto surface = engine->createArea(engine);

    EXPECT_EQ(view->chain(), nullptr);
    const PresentationOutcome refused = surface->present(*view);
    EXPECT_TRUE(refused.refused());
    EXPECT_EQ(refused.refusal, PresentationOutcome::Refusal::NoChain);
    EXPECT_FALSE(surface->hasPresentation());
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::PassProtocolViolation), 1u);
}

TEST(RenderAreaTest, AViewWhoseChainNamesNoWindowPassIsRefusedOutLoud)
{
    // A chain can exist without naming a window pass; then there is no concrete pass to resolve through the view,
    // so declaring it would claim a picture that draws nothing. The outcome names the cause and the refusal is
    // reported once, like the missing-chain case beside it.
    auto engine = vn::make_shared<RenderEngine>();
    auto view   = vn::make_shared<SceneView>();
    view->setEngine(engine);
    auto chain = vn::make_shared<PassChain>(engine->passes(engine), engine->diagnostics(engine));
    PassDesc overlay;
    overlay.name        = u8"overlay";
    overlay.stage       = PassStage::Overlay;
    overlay.kind        = DrawKind::Scene;
    overlay.attachments = AttachmentPolicy::drawOver();
    ASSERT_TRUE(chain->addPass(overlay));
    ASSERT_TRUE(chain->apply().applied());
    view->setChain(chain);
    auto surface = engine->createArea(engine);

    const PresentationOutcome refused = surface->present(*view);
    EXPECT_TRUE(refused.refused());
    EXPECT_EQ(refused.refusal, PresentationOutcome::Refusal::NoPresentingPass);
    EXPECT_FALSE(surface->hasPresentation());
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::PassProtocolViolation), 1u);

    EXPECT_TRUE(surface->present(*view).refused());
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::PassProtocolViolation), 1u)
        << "the same missing-window-pass condition is one episode";
}

TEST(RenderAreaTest, AViewOnAnotherEngineIsRefusedOutLoud)
{
    // A view bound to another engine registers its passes on THAT frame: it could present this surface never. The
    // refusal says so instead of leaving a host looking at an empty area.
    auto engine  = vn::make_shared<RenderEngine>();
    auto other   = vn::make_shared<RenderEngine>();
    auto view    = viewOn(other);
    auto surface = engine->createArea(engine);

    ASSERT_NE(view->chain(), nullptr);
    const PresentationOutcome refused = surface->present(*view);
    EXPECT_TRUE(refused.refused());
    EXPECT_EQ(refused.refusal, PresentationOutcome::Refusal::ForeignView);
    EXPECT_FALSE(surface->hasPresentation());
    EXPECT_EQ(engine->passCount(), 0u) << "nothing of that view was ever registered on this surface's engine";
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::PassProtocolViolation), 1u);
}

TEST(RenderAreaTest, ASecondAreaIsAConstructionFailureNotASecondObject)
{
    // ONE engine drives ONE area, and the ENGINE OWNS it (RenderEngine::createArea): two areas would both declare
    // a picture for one swapchain (they draw over each other, and only one's target is the frame's default
    // framebuffer) while the other's size quietly drove the passes. What used to be a refusal at registration is now
    // impossible to construct: the second call answers null, ONCE, and says why. A host that wants a second window
    // builds a second engine (a device may serve several).
    auto engine = vn::make_shared<RenderEngine>();
    auto first  = engine->createArea(engine);
    ASSERT_NE(first, nullptr);

    auto second = engine->createArea(engine);
    auto third  = engine->createArea(engine);
    EXPECT_EQ(second, nullptr) << "there is no second area to get";
    EXPECT_EQ(third, nullptr);
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::UnsupportedRequest), 1u) << "one condition, one report - not one per attempt";
    EXPECT_EQ(engine->diagnosticCount(), 1u);

    // The area the engine drives is untouched by the refusals: it still decides what this engine presents.
    auto view = viewOn(engine);
    ASSERT_NE(view->chain(), nullptr);
    EXPECT_TRUE(first->present(*view).declared());
    EXPECT_TRUE(first->hasPresentation());
}

TEST(RenderAreaTest, ARefusedSecondAreaCannotReshapeTheFrame)
{
    // The frame context is what the passes lay themselves out on, so exactly one thing may feed it. There is only one
    // area to resize, which is the point of the ownership: the "another window's size shaped my frame" failure has no
    // object to come from any more. What is worth pinning is that the refusal leaves the standing area in charge.
    auto engine = vn::make_shared<RenderEngine>();
    auto first  = engine->createArea(engine);
    ASSERT_NE(first, nullptr);
    EXPECT_EQ(engine->createArea(engine), nullptr);

    first->resize(800, 600);
    EXPECT_EQ(engine->areaWidth(), 800);
    EXPECT_EQ(engine->areaHeight(), 600);

    first->resize(1024, 768);
    EXPECT_EQ(engine->areaWidth(), 1024) << "the engine's own area is still the one it hears";
    EXPECT_EQ(engine->areaHeight(), 768);
}

TEST(RenderAreaTest, APassThatIsNotInTheFrameCannotPresentTheArea)
{
    // "Declared, but nothing is drawn" is the silence this area exists to end: a pass the engine does not run draws
    // nothing here, so declaring it is refused and reported once - the demo and every host register their pass first
    // (RenderEngine::addPass, which a pipeline does itself when it is built).
    auto engine  = vn::make_shared<RenderEngine>();
    auto surface = engine->createArea(engine);
    // The pass exists but is not registered: a node is a declaration, and the area resolves a picture through
    // the engine's table (see RenderArea::present).
    vn::graphics::PassDesc pass_desc;
    pass_desc.name = vn::String(u8"deferred_lighting");
    auto pass      = vn::make_shared<RenderPass>();
    vn::graphics::detail::PassNode::adopt(*pass, pass_desc);

    // A null handle asks for nothing: refused before any pass is read, and not a wiring report (see the bug
    // graphics-renderengine-addpass-null-pass-crash: the old registration entry point dereferenced an empty pass).
    const sptr<RenderPass> no_pass;
    const PresentationOutcome no_handle = surface->present(no_pass);
    EXPECT_TRUE(no_handle.refused());
    EXPECT_EQ(no_handle.refusal, PresentationOutcome::Refusal::NoPass);
    EXPECT_FALSE(surface->dismiss(no_pass));
    EXPECT_EQ(engine->diagnosticCount(), 0u) << "a null handle is not a pass that is missing from the frame";

    const PresentationOutcome unregistered = surface->present(pass);
    EXPECT_TRUE(unregistered.refused());
    EXPECT_EQ(unregistered.refusal, PresentationOutcome::Refusal::UnregisteredPass);
    EXPECT_FALSE(surface->hasPresentation()) << "a pass the engine never registered draws nothing here";
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::PassProtocolViolation), 1u);
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    EXPECT_TRUE(surface->present(pass).refused()) << "and trying again is not a second report";
    EXPECT_EQ(engine->diagnosticCount(), 1u);

    // Registering the declaration builds the engine's node: THAT is the pass a picture is declared on.
    const auto registered = vn::test::applyPassForTest(engine, std::move(pass_desc), 0);
    EXPECT_TRUE(surface->present(registered).declared()) << "registered first, declared second - the host order";
    EXPECT_TRUE(surface->hasPresentation());
    EXPECT_EQ(surface->presentingPass(), registered.get());
}

TEST(RenderAreaTest, APresentationWhosePassLeavesTheFrameStopsPresenting)
{
    // The other half of the same rule: a declared pass can leave the frame (RenderEngine::removePass, a pipeline that
    // was thrown away), and then the area presents NOTHING - "declared" is not "drawn". Answering otherwise would keep
    // a default path from building its own picture (Viewer::takeArea) while the window stayed empty.
    auto engine  = vn::make_shared<RenderEngine>();
    auto surface = engine->createArea(engine);
    const auto pass = vn::test::applyPassForTest(engine, vn::graphics::PassDesc{}, 0);
    ASSERT_TRUE(surface->present(pass).declared());
    EXPECT_TRUE(surface->hasPresentation());

    vn::test::removePassForTest(engine, pass.get());
    EXPECT_FALSE(surface->hasPresentation()) << "a pass that is not in the frame presents nothing";
    EXPECT_EQ(surface->presentingPass(), nullptr);
    const PresentationOutcome stale = surface->present(pass);
    EXPECT_TRUE(stale.refused());
    EXPECT_EQ(stale.refusal, PresentationOutcome::Refusal::UnregisteredPass)
        << "a same-pointer declaration is not 'already presented' when its pass left the frame";
    EXPECT_TRUE(surface->dismiss(pass)) << "and the declaration can still be taken back";
}

TEST(RenderAreaTest, OneAreaDrawsOnePicture)
{
    // The rule that replaced the multi-pane table: a second presentation (a view or a host pass) is refused, and the
    // refusal is REPORTED once per episode instead of silently drawing two passes into one window.
    auto engine  = vn::make_shared<RenderEngine>();
    auto first   = viewOn(engine);
    auto second  = viewOn(engine);
    auto surface = engine->createArea(engine);
    ASSERT_TRUE(surface->present(*first).declared());

    const PresentationOutcome second_view = surface->present(*second);
    EXPECT_TRUE(second_view.refused()) << "a second view is not a split - it is a second picture";
    EXPECT_EQ(second_view.refusal, PresentationOutcome::Refusal::AnotherPresentation);
    EXPECT_EQ(surface->presentedView(), first.get());
    EXPECT_EQ(surface->presentingPass(), first->chain()->presentingPass());

    const auto host_pass = vn::test::applyPassForTest(engine, vn::graphics::PassDesc{}, 40);
    const PresentationOutcome second_pass = surface->present(host_pass);
    EXPECT_TRUE(second_pass.refused());
    EXPECT_EQ(second_pass.refusal, PresentationOutcome::Refusal::AnotherPresentation);
    EXPECT_EQ(surface->presentedView(), first.get());
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::PassProtocolViolation), 1u) << "one condition, one report - not one per attempt";

    // Taking the first picture away arms the next report: a host that fixes it hears about a NEW conflict.
    ASSERT_TRUE(surface->dismiss(first));
    ASSERT_TRUE(surface->present(host_pass).declared());
    EXPECT_TRUE(surface->present(*second).refused());
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::PassProtocolViolation), 2u);
}

TEST(RenderAreaTest, TheAreaOwnsTheSizeAndTheViewReadsIt)
{
    // The size of the thing the picture ends up in is a fact about the AREA: a host announces it once, and the view
    // reads it from there (its camera shape, its off-screen targets, its HUD boxes and its layout steps all follow
    // from it). A view presented LATER gets the remembered size at once - the host does not have to feed it.
    auto engine  = vn::make_shared<RenderEngine>();
    auto view    = viewOn(engine);
    auto surface = engine->createArea(engine);
    ASSERT_TRUE(surface->present(*view).declared());

    surface->resize(800, 600, 2.0);
    EXPECT_EQ(surface->pixelRatio(), 2.0);
    EXPECT_EQ(view->areaWidth(), 800);
    EXPECT_EQ(view->areaHeight(), 600);
    EXPECT_EQ(view->surfacePixelRatio(), 2.0);
    EXPECT_NEAR(view->camera()->aspect(), 800.0 / 600.0, 1e-9) << "the camera is shaped for the area";
    EXPECT_FALSE(surface->presentingPass()->viewport().has_value())
        << "a full-area picture is what a pass without a viewport already means";

    // State the size before anything is presented: the view that comes later is laid out with it at once. A second
    // WINDOW is a second engine (see RenderEngine::createArea), which is what this half uses.
    auto other_engine = vn::make_shared<RenderEngine>();
    auto other        = other_engine->createArea(other_engine);
    auto later        = viewOn(other_engine);
    other->resize(400, 400, 1.0);
    ASSERT_TRUE(other->present(*later).declared());
    EXPECT_EQ(later->areaWidth(), 400);
    EXPECT_EQ(later->areaHeight(), 400);
    EXPECT_NEAR(later->camera()->aspect(), 1.0, 1e-9);
}

TEST(RenderAreaTest, TheAreaDoesNotTouchTheClearPolicyOfItsPicture)
{
    // What the area owns is WHO paints it - not whether that pass clears. The pass' own ask stands (a HUD-style pass
    // that draws over what is there keeps asking for no clear), and the backend's rule (the first clear announced per
    // attachment wins) is exactly the swapchain's own: one area, one picture, one clear.
    auto              engine  = vn::make_shared<RenderEngine>();
    auto              view    = viewOn(engine);
    auto              surface = engine->createArea(engine);
    const sptr<RenderPass> window = view->chain()->presentingPass();
    ASSERT_NE(window, nullptr);
    EXPECT_TRUE(window->isClearEnabled());

    ASSERT_TRUE(surface->present(*view).declared());
    EXPECT_TRUE(window->isClearEnabled()) << "the presentation's own ask is untouched";
    EXPECT_EQ(window->clearColor(), Color(51, 51, 51, 255).toLinear()) << "the window's grey is the linear light that displays as #333333";

    // A LIVE EDIT IS ONE DECLARATION DIFF (see E-04): the chain that owns the row restates it, and the area still
    // invents nothing.
    {
        vn::graphics::PassDesc desc = window->declaration();
        desc.attachments            = AttachmentPolicy::drawOver();
        ASSERT_TRUE(view->chain()->restate(desc).applied());
    }
    BuiltinPipelineDesc with_gizmo;
    with_gizmo.gizmo.source_camera = view->camera();
    ASSERT_NE(buildFor(view, engine, with_gizmo), nullptr);
    EXPECT_EQ(surface->presentingPass(), window) << "same name, same scope: the node survives the rebuild";
    EXPECT_TRUE(surface->presentingPass()->isClearEnabled())
        << "the rebuilt chain states its own (default) ask, and the statement is what the node now is - the area "
           "invents nothing either way";

    // Deferred: the picture is a fullscreen pass, and its recipe STATES the clear it owns - a pixel the G-buffer marks
    // as background is not written by the lighting program, so the pass' clear is the picture's empty colour. The area still invents nothing: it presents the pass, and the pass' own declaration states the clear.
    auto      deferred_engine = vn::make_shared<RenderEngine>();
    BuiltinPipelineDesc deferred;
    deferred.path      = ShadingPath::Deferred;
    auto deferred_view = viewOn(deferred_engine, deferred);
    auto deferred_area = deferred_engine->createArea(deferred_engine);
    ASSERT_TRUE(deferred_area->present(*deferred_view).declared());
    ASSERT_NE(deferred_view->chain()->presentingPass(), nullptr);
    EXPECT_TRUE(deferred_view->chain()->presentingPass()->isClearEnabled())
        << "the deferred picture owns its background through its own clear ";
}

TEST(RenderAreaTest, APresentedViewThatDiesLeavesTheSurface)
{
    // The area borrows its view (it is the host's), so a host that drops it must not leave the area pointing at it:
    // the view leaves the area itself, in its own destructor, while the area is still there to be told.
    auto engine  = vn::make_shared<RenderEngine>();
    auto view    = viewOn(engine);
    auto surface = engine->createArea(engine);
    ASSERT_TRUE(surface->present(*view).declared());
    const sptr<RenderPass> window = surface->presentingPass();

    view = nullptr;
    EXPECT_FALSE(surface->hasPresentation()) << "a view that is gone cannot stay presented";
    EXPECT_EQ(surface->presentedView(), nullptr);
    EXPECT_EQ(surface->presentingPass(), nullptr);
    EXPECT_NE(window, nullptr) << "the pass itself is the pipeline's, and the pipeline went with the view";
}

TEST(RenderAreaTest, AViewThatOutlivesItsSurfaceDoesNotCallIntoIt)
{
    // The other order: the host drops the surface (or the whole control) while its view lives on. The view must stop
    // naming it - it is going away, and a view that outlived it must not reach back into it.
    auto engine  = vn::make_shared<RenderEngine>();
    auto view    = viewOn(engine);
    auto surface = engine->createArea(engine);
    ASSERT_TRUE(surface->present(*view).declared());
    surface->resize(320, 240, 1.0);
    ASSERT_EQ(view->areaWidth(), 320);

    surface = nullptr;
    // The view keeps the numbers it last derived from the area, and is its own again: the host sizes it directly.
    EXPECT_EQ(view->areaWidth(), 320);
    EXPECT_EQ(view->areaHeight(), 240);
    view->resize(640, 480);
    EXPECT_EQ(view->areaWidth(), 640);
    EXPECT_EQ(view->areaHeight(), 480);
    EXPECT_NE(view->chain(), nullptr) << "the pipeline is the view's, not the surface's";
}

TEST(RenderAreaTest, ADroppedChainStopsPresentingAndTakesItsRowsBack)
{
    // Dropping a view's chain while it is the area's presentation must end both: the view owns the rows (the chain did
    // not clear them in its destructor), and hasPresentation() must resolve the live window pass rather than answer true
    // for a view that no longer has one.
    auto engine  = vn::make_shared<RenderEngine>();
    auto view    = viewOn(engine);
    auto surface = engine->createArea(engine);
    ASSERT_TRUE(surface->present(*view).declared());
    EXPECT_TRUE(surface->hasPresentation());
    EXPECT_EQ(engine->passCount(), 1u);

    view->setChain(nullptr);
    EXPECT_EQ(engine->passCount(), 0u) << "the view's rows leave with the chain it dropped";
    EXPECT_EQ(surface->presentingPass(), nullptr);
    EXPECT_FALSE(surface->hasPresentation()) << "a view with no chain has nothing in the frame to present";
    EXPECT_EQ(surface->presentedView(), view.get()) << "dropping the chain is not dismissing the view's presentation";
}

TEST(RenderAreaTest, ARepeatedInitializeKeepsTheDeviceTargetItWasGiven)
{
    // The no-area engine asks the device for its own window target once; a second initialize() must not request another.
    auto backend = vn::make_shared<AreaBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());
    ASSERT_TRUE(engine->initialize());
    EXPECT_EQ(backend->target_requests, 1);
}

TEST(RenderAreaTest, ANewlyBoundTargetAtTheSameSizeReceivesTheFramesSize)
{
    // The applied-size cache belongs to the target it was told to. Binding a different target of the same extent must
    // not skip its first resize: the new target has never heard the size.
    auto backend = vn::make_shared<AreaBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    auto area = engine->createArea(engine);
    area->resize(320, 200, 1.0);
    ASSERT_TRUE(engine->initialize());
    ASSERT_TRUE(engine->frame().ran());
    ASSERT_EQ(backend->target_.resize_calls, 1);
    EXPECT_EQ(area->target(), &backend->target_);

    RecordingWindowTarget second;
    area->bindTarget(&second);
    ASSERT_TRUE(engine->frame().ran());
    EXPECT_EQ(second.resize_calls, 1) << "the new target receives the established size even though it matches the old one";
    EXPECT_EQ(second.last_width, 320);
    EXPECT_EQ(second.last_height, 200);
    EXPECT_EQ(backend->target_.resize_calls, 1) << "the old target is no longer the frame's target";
    area->bindTarget(nullptr);
}

TEST(RenderAreaTest, DismissingAViewStopsFeedingItTheSize)
{
    // A dismissed view is the host's again and draws nothing into the area, so the area's size announcements must not
    // reach it any more: what it derives from is its own last-known size, which the dismissal hands back to it.
    auto engine  = vn::make_shared<RenderEngine>();
    auto view    = viewOn(engine);
    auto surface = engine->createArea(engine);
    ASSERT_TRUE(surface->present(*view).declared());
    surface->resize(640, 480, 1.0);
    ASSERT_EQ(view->areaWidth(), 640);

    ASSERT_TRUE(surface->dismiss(view));
    surface->resize(1280, 720, 1.0);
    EXPECT_EQ(view->areaWidth(), 640) << "the area no longer feeds a view it does not present";
    EXPECT_EQ(view->areaHeight(), 480);

    // Presented again, it follows the area's current size (one owner, no second copy to keep in step).
    ASSERT_TRUE(surface->present(*view).declared());
    EXPECT_EQ(view->areaWidth(), 1280);
    EXPECT_EQ(view->areaHeight(), 720);
}

/**
 * @brief An area that outlives its engine is a DEAD area, not a dangling pointer.
 *
 * The area borrows its engine (it is 1:1 with it and registers itself on it), and "borrowed" used to mean a raw
 * pointer plus a comment: a host that kept the area past the engine's destruction called into freed memory from
 * ~RenderArea, from resize() and from hasPresentation(). The borrow is a `wptr<RenderEngine>` now - the same one the
 * view and the pipeline hold - so every use asks whether the engine is still there.
 */
TEST(RenderAreaTest, AnAreaOutlivingItsEngineAnswersNothingInsteadOfCallingIntoIt)
{
    sptr<RenderArea> surface;
    {
        auto engine = vn::make_shared<RenderEngine>();
        surface     = engine->createArea(engine);
        surface->resize(640, 480, 1.0);
        EXPECT_FALSE(surface->hasPresentation());
    } // the engine goes first

    EXPECT_FALSE(surface->hasPresentation());
    EXPECT_EQ(surface->presentingPass(), nullptr);
    EXPECT_EQ(surface->presentedView(), nullptr);

    // A size announcement is recorded (the number is the area's own fact) but reaches no frame.
    surface->resize(800, 600, 1.0);
    EXPECT_EQ(surface->pixelRatio(), 1.0);

    // And no picture can be declared into a frame that is gone.
    auto view = vn::make_shared<SceneView>();
    const PresentationOutcome gone = surface->present(*view);
    EXPECT_TRUE(gone.refused());
    EXPECT_EQ(gone.refusal, PresentationOutcome::Refusal::EngineGone);
}
