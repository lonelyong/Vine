#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include <QAction>
#include <QApplication>
#include <QColor>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPalette>
#include <QPoint>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <QWindow>

#include <vine/Color.hpp>
#include <vine/Colorf.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/Menu.hpp>
#include <vine/appfw/gui/RenderControl.hpp>
#include <vine/appfw/gui/Viewer.hpp>

#include <vine/async/DetachedTask.hpp>
#include <vine/graphics/AxisGizmo.hpp>
#include <vine/graphics/BuiltinPipeline.hpp>
#include <vine/graphics/FpsOverlay.hpp>
#include <vine/graphics/Camera.hpp>
#include <vine/graphics/CameraManipulator.hpp>
#include <vine/graphics/RenderBackend.hpp>
#include <vine/graphics/RenderBackendRegistry.hpp>
#include <vine/graphics/DrawItem.hpp>
#include <vine/graphics/RenderEngine.hpp>
#include <vine/graphics/RenderArea.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/SceneView.hpp>
#include <vine/graphics/ViewCube.hpp>
#include <vine/windowing/InputEvent.hpp>

namespace
{

using vn::appfw::gui::RenderControl;

/**
 * @brief Backend stub.
 *
 * The surface lifecycle is about *when* the control attaches, not about pixels, so what the
 * control asks of the backend is all the test needs: the handle it was handed, the size it was
 * told, and how often initialize() was called. A stub also makes the failure paths reachable
 * without a GPU, which is what pins "retries, then gives up" and "never attaches to an empty
 * surface".
 */
class StubBackend : public vn::graphics::RenderBackend {
  public:
    /**
     * @brief The WINDOW HALF of the stub (see vn::graphics::RenderDevice::createSurfaceTarget): everything the control asks about the surface - the window the
     *   target was made for, the size it was told, the presents it drove.
     */
    class StubSurface : public vn::graphics::WindowPresentTarget {
      public:
        void setWindowHandle(vn::windowing::NativeWindowHandle handle) override
        {
            last_handle = handle;
            ++handle_calls;
        }

        vn::windowing::NativeWindowHandle nativeHandle() const override
        {
            return last_handle;
        }

        void resize(int w, int h) override
        {
            width  = w;
            height = h;
            ++resize_calls;
        }

        vn::graphics::PresentOutcome present() override
        {
            ++presents;
            return outcome;
        }

      public:
        /// What this surface answers (a case that wants a lost picture makes it answer Lost).
        vn::graphics::PresentOutcome outcome{ vn::graphics::PresentOutcome::Presented };
        /// ATOMIC, because these are written where the engine half runs - on the control's frame thread by default -
        /// and read here, on the test's thread. A plain int would be a data race the moment the host is threaded,
        /// which is exactly the arrangement these cases exercise.
        std::atomic<int> handle_calls{ 0 };
        std::atomic<int> resize_calls{ 0 };
        std::atomic<int> presents{ 0 };
        vn::windowing::NativeWindowHandle last_handle{};
        int   width{ 0 };
        int   height{ 0 };
    };

    bool initialize() override
    {
        ++initialize_calls;
        return up = initialize_calls > failures;
    }

    void shutdown() override
    {
        ++shutdown_calls;
        up = false;
    }

    /**
     * @brief Whether this device is up (see RenderDevice::initialized): the CONTROL is its creator, so the attach asks - the engine, which only borrows it,
     *   never brings it up.
     */
    bool initialized() const noexcept override
    {
        return up;
    }

    /**
     * @brief The limits of a device that can build the targets a picture bakes.
     *
     * @details
     * - The base answer is the NEUTRAL one (1 sample, a 1-pixel extent), and a build pre-checks `Capabilities::limits`
     *   against exactly the shape it is about to create - so a stub that leaves it alone tells the SDK it cannot build a
     *   640 x 360 G-buffer, and the deferred cases here would be refused before the chain they are about exists.
     * - Everything else keeps the base answer: these cases are about a control's chain switches, not about what a
     *   device can do.
     */
    vn::graphics::Capabilities capabilities() const noexcept override
    {
        vn::graphics::Capabilities capabilities;
        capabilities.limits.max_samples           = 4;
        capabilities.limits.max_color_attachments = 8;
        capabilities.limits.max_target_extent     = 16384;
        return capabilities;
    }

    vn::graphics::PresentOutcome executeFrame(const vn::graphics::FrameDescription& frame,
                                              vn::graphics::PresentTarget*               present_to = nullptr) override
    {
        // THE GATE makes "a frame is being recorded" a deterministic fact: armed, a frame stops here until
        // releaseFrame() (see AResizeWaitsForTheFrameInFlightBeforeItRestatesTheChain).
        {
            std::unique_lock<std::mutex> lock(gate_mutex);
            if (gated) {
                entered = true;
                gate_changed.notify_all();
                gate_changed.wait(lock, [this] { return released; });
            }
        }
        ++frames;
        {
            const std::lock_guard<std::mutex> lock(witness_mutex);
            present_targets.push_back(present_to);
        }
        for (const vn::graphics::FrameDescription::Pass& entry : frame.passes) {
            draws += entry.draw.has_value() ? entry.draw->packets.size() : 0u;
        }
        // The frame's tail is the executor's (see RenderFrameExecutor::executeFrame): this stub presents through the
        // target the frame named, exactly as the real device does.
        return present_to != nullptr ? present_to->present() : vn::graphics::PresentOutcome::Skipped;
    }

    void setRenderTarget(vn::graphics::RenderTarget*) override
    {}

    vn::graphics::RenderFrameExecutor& executor() override
    {
        return *this;
    }

    /**
     * @brief Hands out the one window half this stub has (see RenderDevice::createSurfaceTarget): the window the control asks for is remembered, so "the target
     *   was made for THIS window" is checkable without a GPU. A stub whose `presents_nothing` is set answers the way a display-less device does, without a
     *   report.
     */
    [[nodiscard]] vn::graphics::SurfaceTargetResult createSurfaceTarget(vn::windowing::NativeWindowHandle native_handle) override
    {
        ++target_calls;
        if (presents_nothing) {
            return vn::graphics::SurfaceTargetResult(vn::graphics::SurfaceTargetStatus::NoPresentation, nullptr);
        }
        surface_half.setWindowHandle(native_handle);
        return vn::graphics::SurfaceTargetResult(vn::graphics::SurfaceTargetStatus::Ok, &surface_half);
    }

  public:
    /// Arms the frame gate: the next executeFrame() stops inside until releaseFrame().
    void armGate()
    {
        const std::lock_guard<std::mutex> lock(gate_mutex);
        gated    = true;
        entered  = false;
        released = false;
    }

    /// Waits until the armed frame reached its stop inside executeFrame().
    void waitInFrame()
    {
        std::unique_lock<std::mutex> lock(gate_mutex);
        gate_changed.wait(lock, [this] { return entered; });
    }

    /// Lets the gated frame continue (later frames pass straight through).
    void releaseFrame()
    {
        const std::lock_guard<std::mutex> lock(gate_mutex);
        released = true;
        gate_changed.notify_all();
    }

  public:
    StubSurface surface_half;

    /// How many initialize() calls should report failure.
    int failures{ 0 };

    /// Set to make this stub a device that presents nothing (see createSurfaceTarget).
    bool presents_nothing{ false };

    /// Whether this device is up (see RenderDevice::initialized): false until its creator brings it up.
    bool up{ false };

    int initialize_calls{ 0 };
    int shutdown_calls{ 0 };
    int target_calls{ 0 };
    /// How many frames the control's views ran, how many draw packets they carried, and what each frame named as
    /// the surface it resolves to: the stub's own reading of the value the engine handed over (see
    /// RenderFrameExecutor::executeFrame).
    ///
    /// ATOMIC / LOCKED, because the host runs the engine half on its own thread by default: a case that reads these
    /// is reading what another thread wrote, so it reads them under `witness_mutex` (see `witnesses()`) after the
    /// frame it asked for has been answered (`HostedControl::settle`).
    std::atomic<int>                                                    frames{ 0 };
    std::atomic<std::size_t>                                            draws{ 0 };
    mutable std::mutex                                                  witness_mutex;
    std::vector<vn::graphics::PresentTarget*>                           present_targets;
    /// The frame gate's state (see armGate / waitInFrame / releaseFrame).
    std::mutex              gate_mutex;
    std::condition_variable gate_changed;
    bool                    gated{ false };
    bool                    entered{ false };
    bool                    released{ false };
};

/**
 * @brief Waits until the control's engine has answered the frame it was last asked for.
 *
 * The host runs the engine half on its own thread by default, so everything a backend stub records about a frame
 * (how many frames ran, what they drew, which target they presented through) is written THERE. A case that reads
 * those witnesses says so here first - it is the one explicit wait of the engine (RenderEngine::waitForFrame), and it
 * is a no-op inline.
 * @param control The control whose frame to wait for.
 * @return true when the frame was answered.
 */
bool settle(RenderControl* control)
{
    if (control == nullptr || control->engine() == nullptr) {
        return false;
    }
    return control->engine()->waitForFrame();
}

/**
 * @brief Pumps the event loop until 'done' holds or 'timeout_ms' elapses.
 *
 * @param done Predicate to wait for.
 * @param timeout_ms Upper bound on the wait.
 * @return true when the predicate held before the timeout.
 */
bool pumpUntil(const std::function<bool()>& done, int timeout_ms)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        QApplication::processEvents();
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    QApplication::processEvents();
    return done();
}

/**
 * @brief 记录型操纵器：只回答"哪些事件到了这个视图"。分屏那两条用例用它把**路由**变成可断言的事实 —— 相机怎么动是 OrbitCameraManipulator 自己的用例的事，这里问的是"这条输入到底去了哪一格"。
 */
class RecordingManipulator : public vn::graphics::CameraManipulator {
  public:
    /**
     * @brief 需要一个相机（基类要它）：用哪个都行 —— 这个双只是"事件到了没有"的记录器，不驱动任何相机。
     */
    explicit RecordingManipulator(vn::rptr<vn::graphics::Camera> camera)
      : vn::graphics::CameraManipulator(camera)
    {}

  public:
    void apply() override
    {}

    void onMousePress(const vn::windowing::MouseEvent&) override
    {
        ++mouse_presses;
    }

    void onMouseMove(const vn::windowing::MouseEvent&) override
    {
        ++mouse_moves;
    }

    void onMouseRelease(const vn::windowing::MouseEvent&) override
    {
        ++mouse_releases;
    }

    void onScroll(const vn::windowing::ScrollEvent&) override
    {
        ++scrolls;
    }

    void onKeyDown(const vn::windowing::KeyEvent&) override
    {
        ++key_downs;
    }

    void onKeyUp(const vn::windowing::KeyEvent&) override
    {
        ++key_ups;
    }

    void onResize(const vn::windowing::ResizeEvent&) override
    {
        ++resizes;
    }

    bool fitToScreen() override
    {
        ++fits;
        return false;
    }

    void home() override
    {
        ++homes;
    }

  public:
    int mouse_presses{ 0 };
    int mouse_moves{ 0 };
    int mouse_releases{ 0 };
    int scrolls{ 0 };
    int key_downs{ 0 };
    int key_ups{ 0 };
    int resizes{ 0 };
    int fits{ 0 };
    int homes{ 0 };
};

/**
 * @brief Hosts a RenderControl in a window, with a stub backend unless asked not to have one.
 */
class HostedControl {
  public:
    explicit HostedControl(bool with_backend = true)
    {
        // The control keeps its surface to itself (it creates it in its own constructor), so the test
        // takes it the one way left open: it is the window that appears while the control is built.
        const QWindowList before = QGuiApplication::allWindows();

        layout_.reset(new QVBoxLayout(&window_));
        control_ = new RenderControl();
        layout_->addWidget(control_->impl<QWidget>());

        for (QWindow* candidate : QGuiApplication::allWindows()) {
            if (!before.contains(candidate) && candidate->surfaceType() == QSurface::VulkanSurface) {
                surface_ = candidate;
                break;
            }
        }

        if (with_backend) {
            auto stub         = vn::make_shared<StubBackend>();
            stub_             = stub.get();
            const auto engine = control_->engine();
            engine->setDevice(std::move(stub));
        }

        window_.resize(320, 240);
    }

    void show()
    {
        window_.show();
    }

    /**
     * @brief Resizes the window the control lives in (the layout then gives the surface the new area).
     *
     * @param w New window width.
     * @param h New window height.
     */
    void resizeWindow(int w, int h)
    {
        window_.resize(w, h);
    }

    RenderControl* control() const
    {
        return control_;
    }

    StubBackend* stub() const
    {
        return stub_;
    }

    QWindow* surface() const
    {
        return surface_;
    }

  private:
    QWidget                      window_;
    std::unique_ptr<QVBoxLayout> layout_;
    RenderControl*               control_{ nullptr };
    StubBackend*                 stub_{ nullptr };
    QWindow*                     surface_{ nullptr };
};

/**
 * @brief A second pane on @p engine: its own view with the chain a HOST builds for it, adopted.
 *
 * The order a host has on a surface of its own is build -> adopt -> declare: RenderArea::present resolves a
 * view's declaration to the window pass of the pipeline the view adopted and builds nothing itself (a pane whose
 * chain nobody built has nothing to point at, and is refused). The control does this for ITS view (see
 * RenderControl::viewerOptions); a pane the test adds is the test's own.
 *
 * @param engine Engine the pane's passes are registered on (the control's, in these tests).
 * @return The view, ready to present.
 */
vn::sptr<vn::graphics::SceneView> secondPane(const vn::sptr<vn::graphics::RenderEngine>& engine)
{
    auto view = vn::make_shared<vn::graphics::SceneView>();
    view->setEngine(engine);
    vn::graphics::BuiltinPipelineDesc options;
    options.camera  = view->camera();
    options.content = view->scene();
    view->setChain(vn::graphics::BuiltinPipeline::build(engine, options));
    return view;
}

/**
 * @brief A pane that waits for its chain: a view bound to @p engine, with nothing adopted and nothing declared.
 *
 * The shape `Viewer::takeArea` builds for (it assembles the pane from its request when the area is the viewer's),
 * so the test states a request and
 * lets the viewer own the build rather than pre-building a chain the way secondPane does.
 *
 * @param engine Engine the pane's chain will be registered on (the control's, in these tests).
 * @return The view, ready to be added to a viewer.
 */
vn::sptr<vn::graphics::SceneView> barePane(const vn::sptr<vn::graphics::RenderEngine>& engine)
{
    auto view = vn::make_shared<vn::graphics::SceneView>();
    view->setEngine(engine);
    return view;
}

} // namespace

// 控件自驱：宿主把后端装上、把窗口显示出来就够了 —— 不需要自己挑时机调 init()（它仍然是显式入口，幂等）。
TEST(RenderControlTest, AttachesItselfOnceTheBackendAndWindowAreThere)
{
    HostedControl host; // 控件先建、后端后装：这正是 SDK 里写的次序（engine()->setDevice() 在 init() 之前）
    host.show();

    // 窗口一显示（容器的 show ⇒ 控件自己的重试）会话就起来了，那一帧也落了进去。
    ASSERT_TRUE(pumpUntil([&] { return host.control()->state() == RenderControl::SurfaceState::Presenting; }, 3000));
    EXPECT_GT(host.stub()->initialize_calls, 0);
    EXPECT_TRUE(host.stub()->surface_half.last_handle.isValid());
    EXPECT_GT(host.stub()->surface_half.width, 0);
    EXPECT_GT(host.stub()->surface_half.height, 0);

    ASSERT_NE(host.surface(), nullptr);
    EXPECT_TRUE(host.surface()->isVisible()); // 有帧可看 ⇒ 表面就位
}

// 这块表面由**谁**画：控件把自己的视图声明在表面自己的呈现表上（`RenderControl::area()`）。这条表是
// "谁呈现"的唯一记录（今天只有一条；分屏就是多声明几条），宿主要接手时也声明在这里。
TEST(RenderControlTest, TheControlsSurfacePresentsItsOwnViewByDefault)
{
    HostedControl host;
    host.show();
    ASSERT_TRUE(pumpUntil([&] { return host.control()->state() == RenderControl::SurfaceState::Presenting; }, 3000));

    auto*      control = host.control();
    const auto surface = control->area();
    ASSERT_NE(surface, nullptr);
    ASSERT_TRUE(surface->hasPresentation());
    EXPECT_EQ(surface->presentedView(), control->view());
    EXPECT_NE(surface->presentingPass(), nullptr);

    // 那块 pass 就是该视图默认管线里那条窗口 pass（视图重建时表跟着走 —— 见 RenderAreaTest）。
    ASSERT_NE(control->view()->chain(), nullptr);
    EXPECT_EQ(surface->presentingPass(), control->view()->chain()->presentingPass());
    // 这块表面的**唯一一口清屏**留在要清的那条 pass 上（默认画面照旧清成窗口灰）：区不碰它的清屏策略。
    EXPECT_TRUE(surface->presentingPass()->isClearEnabled());

    // 一块区只画一幅画：再挂一个视图是**被拒**的（而且说出来 —— 以前第二条会静默丢掉自己那个 clearColor，或者
    // 悄悄擦掉第一条画的东西）。
    auto right = secondPane(control->engine());
    const vn::graphics::PresentationOutcome refused = surface->present(*right);
    EXPECT_TRUE(refused.refused());
    EXPECT_EQ(refused.refusal, vn::graphics::PresentationOutcome::Refusal::AnotherPresentation);
    EXPECT_EQ(surface->presentedView(), control->view());
    EXPECT_TRUE(surface->presentingPass()->isClearEnabled());
    control->renderFrame();
}

// 延迟配方 + 非 Lit 档：模式是**几何阶段**的覆盖，而延迟链的 picture pass 是全屏光照 —— 查看器**拒绝**这对请求，
// 而且什么都不改（没有"按前向建"的修复路径了）。回到前向之后，同一档是一次声明diff：不重建。
TEST(RenderControlTest, ADeferredViewerRefusesANonLitModeAndKeepsItsPicture)
{
    HostedControl host;
    auto*         control = host.control();
    ASSERT_NE(control, nullptr);

    vn::appfw::gui::PipelineRecipe recipe; // 宿主要的是延迟画面
    recipe.path = vn::graphics::ShadingPath::Deferred;
    ASSERT_TRUE(control->setRecipe(recipe));
    const auto pipeline = control->view()->chain();
    ASSERT_NE(pipeline, nullptr);
    EXPECT_NE(pipeline->target(vn::String(vn::graphics::BuiltinPipeline::kGBufferTarget)), nullptr) << "deferred = it draws a G-buffer";
    EXPECT_EQ(control->viewerOptions().recipe.path, vn::graphics::ShadingPath::Deferred);

    // 非 Lit 档：延迟链表达不了它 ⇒ **拒绝**，请求、链、样式都不动（请求与画面不许各说各的）。
    const auto held = pipeline;
    EXPECT_FALSE(control->setShadingMode(vn::graphics::ShadingMode::Unlit));
    EXPECT_EQ(control->view()->chain(), held.get()) << "a refusal rebuilds nothing";
    EXPECT_EQ(control->viewerOptions().style.mode, vn::graphics::ShadingMode::Lit) << "and becomes nothing";
    EXPECT_NE(held->target(vn::String(vn::graphics::BuiltinPipeline::kGBufferTarget)), nullptr) << "still the deferred picture";

    // 换到前向后，同一档是一次声明 diff：链还是那一条，画面的意思变了。
    recipe.path = vn::graphics::ShadingPath::Forward;
    ASSERT_TRUE(control->setRecipe(recipe));
    const auto forward = control->view()->chain();
    ASSERT_NE(forward, nullptr);
    EXPECT_EQ(forward->target(vn::String(vn::graphics::BuiltinPipeline::kGBufferTarget)), nullptr) << "forward = no G-buffer";
    const auto forward_held = forward;
    EXPECT_TRUE(control->setShadingMode(vn::graphics::ShadingMode::Unlit));
    EXPECT_EQ(control->view()->chain(), forward_held.get()) << "a style change never builds";
    EXPECT_EQ(forward->shadingMode(), vn::graphics::ShadingMode::Unlit);
    EXPECT_EQ(control->viewerOptions().style.mode, vn::graphics::ShadingMode::Unlit) << "and is remembered";

    // 同一份 recipe 再送一次：什么都不做（幂等）。
    EXPECT_TRUE(control->setRecipe(recipe));
    EXPECT_EQ(control->view()->chain(), forward_held.get());
}

// 构造只组装：`new RenderControl()` 返回时**没有** attach（状态停在 Pending），配置写在它之后的同步代码里；// 第一拍兜底才 attach ——
// 而兜底用的正是宿主刚装上的那个后端（不是注册表里的默认）。这就是"配置窗口"， 也是 SDK 写的次序（构造 ⇒ setDevice() ⇒
// init()）不再依赖"构造那一刻注册表里有没有后端"的原因。
TEST(RenderControlTest, ConstructionOnlyComposesAndTheFirstTurnAttaches)
{
    HostedControl host; // 后端在构造之后才装

    // 构造返回时：引擎与视图在、会话没开始。
    ASSERT_NE(host.control()->engine(), nullptr);
    ASSERT_NE(host.control()->view(), nullptr);
    EXPECT_EQ(host.control()->state(), RenderControl::SurfaceState::Pending);
    EXPECT_EQ(host.stub()->initialize_calls, 0);

    // 不 show、不 init()：只让事件循环转一圈，兜底就把会话开起来（"有帧可看"不要求窗口可见）。
    ASSERT_TRUE(pumpUntil([&] { return host.control()->state() == RenderControl::SurfaceState::Presenting; }, 3000));
    EXPECT_GT(host.stub()->initialize_calls, 0);
    EXPECT_EQ(host.control()->engine()->device(), host.stub()); // 宿主自己装的后端赢，兜底只是补时机
}

// 尺寸与比例**一起**到视图：控件把自己的逻辑尺寸与 devicePixelRatio 推给视图，视图再从这一对推出它自己的
// 矩形（相机宽高比、窗口 pass 视口、离屏目标/HUD 尺寸）—— 宿主一个 DPR 都不用记，也不会出现"只推了尺寸"。
TEST(RenderControlTest, TheSurfaceSizeAndRatioReachTheViewTogether)
{
    HostedControl host;

    bool   got    = false;
    int    got_w  = 0;
    int    got_h  = 0;
    double got_pr = 0.0;
    host.control()->view()->addSurfaceResizeHandler([&](int w, int h, double ratio) {
        got    = true;
        got_w  = w;
        got_h  = h;
        got_pr = ratio;
    });

    host.show();
    host.resizeWindow(640, 480);

    ASSERT_TRUE(pumpUntil([&] { return got; }, 3000));
    EXPECT_GT(got_w, 0);
    EXPECT_GT(got_h, 0);
    EXPECT_DOUBLE_EQ(got_pr, host.control()->devicePixelRatio());
}

// A RESIZE THAT ARRIVES WHILE A FRAME IS IN FLIGHT WAITS THAT FRAME OUT (see SurfaceWindow::handleUpdate): the size
// reaches the view's chain, whose resize is a chain commit and waits for the frame in flight (PlanWait::Wait - the
// same wait the next frame() takes in FramePump::beginFrame), so the resize lands between frames with no
// protocol-violation report. A heavy frame outlasts any timeout, which is why there is none.
TEST(RenderControlTest, AResizeWaitsForTheFrameInFlightBeforeItRestatesTheChain)
{
    HostedControl host;
    host.show();
    ASSERT_TRUE(pumpUntil([&] { return host.control()->state() == RenderControl::SurfaceState::Presenting; }, 3000));

    auto* const control = host.control();
    // The FPS overlay is the chain row a resize re-lays out (a plain forward chain declares no viewport at all).
    vn::appfw::gui::PipelineRecipe recipe = control->viewerOptions().recipe;
    recipe.stats_overlay                  = true;
    ASSERT_TRUE(control->setRecipe(recipe));

    vn::sptr<vn::graphics::PassChain> chain = control->view()->chain();
    ASSERT_NE(chain, nullptr);
    const vn::sptr<vn::graphics::RenderPass> overlay = chain->passByRole(vn::String(vn::graphics::BuiltinPipeline::kStatsRole));
    ASSERT_NE(overlay, nullptr);
    const std::optional<vn::graphics::Viewport> laid_out = overlay->declaration().viewport;
    ASSERT_TRUE(laid_out.has_value());

    // PUT A FRAME IN FLIGHT AND HOLD IT THERE: the resize waits for the frame, however long it takes.
    const int frames_before = host.stub()->frames.load();
    host.stub()->armGate();
    control->renderFrame();
    host.stub()->waitInFrame();

    const std::size_t diagnostics_before = control->engine()->diagnosticCount();
    std::thread       releaser([stub = host.stub()] {
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        stub->releaseFrame();
    });
    host.resizeWindow(640, 480); // the resize event lands while the frame is gated
    const bool served = pumpUntil([&] { return host.stub()->frames.load() > frames_before && settle(control); }, 3000);
    releaser.join();
    ASSERT_TRUE(served) << "the window never served the resize and the frame after it";

    EXPECT_EQ(control->engine()->diagnosticCount(), diagnostics_before) << "the resize reported itself as a pass-table violation";
    ASSERT_TRUE(overlay->declaration().viewport.has_value());
    EXPECT_NE(overlay->declaration().viewport->x, laid_out->x) << "the chain's HUD box never followed the resize";
    EXPECT_NE(overlay->declaration().viewport->y, laid_out->y) << "the chain's HUD box never followed the resize";
}

// 一块区只画一幅画（多格已下线）：输入没有"路由"可谈 —— 每个事件都属于这个视图，而**按下捕获**仍然有用：
// 拖拽飞出控件也继续由它接管，松手之后下一次悬停不再转相机。两个按键各自捕获，互不打断。
TEST(RenderControlTest, TheViewReceivesInputAndADragKeepsSteeringIt)
{
    HostedControl host;
    host.show();
    ASSERT_TRUE(pumpUntil([&] { return host.control()->state() == RenderControl::SurfaceState::Presenting; }, 3000));
    host.resizeWindow(640, 480);

    auto* control = host.control();
    ASSERT_TRUE(pumpUntil([&] { return control->width() > 0 && control->height() > 0; }, 3000));

    auto own = vn::sptr<vn::graphics::SceneView>(control->view());

    QWindow* const surface = host.surface();
    ASSERT_NE(surface, nullptr);
    const auto send = [&](QEvent::Type type, int x, int y, Qt::MouseButton button, Qt::MouseButtons buttons) {
        QMouseEvent event(type, QPointF(x, y), surface->mapToGlobal(QPoint(x, y)), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(surface, &event);
    };
    // THE PICTURE, not the eye, is what this case witnesses: the default view looks straight down (the turntable's
    // pole), and a rotate there turns the picture about the pole - the eye stays and the up turns (the elevation is
    // clamped, `CameraManipulator::Mode::Orbit`). A pan moves the eye, a look moves neither, so comparing the three
    // look-at vectors asks the question this case is about: did the drag reach the view's camera?
    const auto picture = [](const vn::graphics::Camera& camera) {
        return std::array<vn::math::Vec3d, 3>{ camera.eye(), camera.target(), camera.up() };
    };
    const auto changed = [](const std::array<vn::math::Vec3d, 3>& a, const std::array<vn::math::Vec3d, 3>& b) {
        return (a[0] - b[0]).length() > 1.0e-9 || (a[1] - b[1]).length() > 1.0e-9 || (a[2] - b[2]).length() > 1.0e-9;
    };

    // 左键按下并拖动 ⇒ 这个视图的相机跟着动（事件确实到了它手上）。
    const auto before = picture(*own->camera());
    send(QEvent::MouseButtonPress, 100, 120, Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseMove, 140, 150, Qt::NoButton, Qt::LeftButton);
    ASSERT_TRUE(changed(picture(*own->camera()), before)) << "按下并拖动 ⇒ 视图接管这次拖拽";

    // 拖拽中的移动**飞出了控件**（负坐标）也继续由它接管：捕获的是按下时那个视图，不是位置。
    const auto dragged = picture(*own->camera());
    send(QEvent::MouseMove, -40, -30, Qt::NoButton, Qt::LeftButton);
    EXPECT_TRUE(changed(picture(*own->camera()), dragged)) << "捕获期间指针漂到控件外仍然steering这个视图";

    // 右键的拖拽同时进行，松开右键不打断左键那次。
    const auto both_held = picture(*own->camera());
    send(QEvent::MouseButtonPress, 200, 140, Qt::RightButton, Qt::LeftButton | Qt::RightButton);
    send(QEvent::MouseMove, 230, 170, Qt::NoButton, Qt::LeftButton | Qt::RightButton);
    send(QEvent::MouseButtonRelease, 230, 170, Qt::RightButton, Qt::LeftButton);
    EXPECT_TRUE(changed(picture(*own->camera()), both_held)) << "右键的拖拽会动相机（另一档操作）";

    // 左键也松开 ⇒ 之后没有任何键按下的悬停不许再动相机。
    send(QEvent::MouseButtonRelease, 230, 170, Qt::LeftButton, Qt::NoButton);
    const auto settled = picture(*own->camera());
    send(QEvent::MouseMove, 260, 190, Qt::NoButton, Qt::NoButton);
    EXPECT_FALSE(changed(picture(*own->camera()), settled)) << "松手之后纯悬停不该再转相机";
}

// 按需渲染是默认（每帧都由"有变化"触发），连续渲染是另一档：开着一滴答一帧，关掉就回到按需。
// 两件事同时被钉住：开着真的会自己出帧（不需要任何输入），关掉之后**一点都不再出**（不是"变慢"）。
TEST(RenderControlTest, ContinuousRenderingDrivesFramesWithoutInput)
{
    HostedControl host;
    host.show();
    ASSERT_TRUE(pumpUntil([&] { return host.control()->state() == RenderControl::SurfaceState::Presenting; }, 3000));
    host.resizeWindow(640, 480);
    ASSERT_TRUE(pumpUntil([&] { return host.control()->width() > 0; }, 3000));

    // 先安静一会儿：按需模式下没有输入就没有帧（这条本身也是"按需"的判据）。
    const int idle_before = host.stub()->surface_half.presents.load();
    pumpUntil([] { return false; }, 150);
    EXPECT_EQ(host.stub()->surface_half.presents.load(), idle_before) << "按需模式：没人输入就不出帧";

    host.control()->setContinuousRendering(true, 10);
    EXPECT_TRUE(pumpUntil([&] { return host.stub()->surface_half.presents.load() >= idle_before + 3; }, 3000)) << "连续渲染开着时应当自己出帧（不需要任何输入）";

    // 关掉计时器不会召回在途的那一帧：先等计数安静下来（一次采样内不再变化），再钉住之后的窗口里一点都不再出。
    // 计时器没停时计数永远追不上自己，循环跑满后下面的窗口仍会长出十几帧，用例照样红。
    host.control()->setContinuousRendering(false);
    int stopped_at = host.stub()->surface_half.presents.load();
    for (int i = 0; i < 10; ++i) {
        pumpUntil([] { return false; }, 20);
        const int now = host.stub()->surface_half.presents.load();
        if (now == stopped_at) {
            break;
        }
        stopped_at = now;
    }
    pumpUntil([] { return false; }, 120);
    EXPECT_EQ(host.stub()->surface_half.presents.load(), stopped_at) << "关掉之后不该再出帧";

    // 可以再开一次（幂等：重复调用不叠计时器、换周期按新的跑）。
    host.control()->setContinuousRendering(true, 5);
    EXPECT_TRUE(pumpUntil([&] { return host.stub()->surface_half.presents.load() >= stopped_at + 2; }, 3000));
    host.control()->setContinuousRendering(false);
}

// initAsync() 不挂起 —— 它返回时 attach 已经结束，宿主的内容装配天然排在它之后，不需要任何等待。
TEST(RenderControlTest, ALostPictureIsRepairedByReannouncingTheSize)
{
    // A SURFACE THAT CANNOT TAKE A PICTURE is not a reason to re-attach: the size is what a swapchain is rebuilt from,
    // so the ENGINE forgets the extent it announced and the next frame hands the target the same numbers again (design
    // graphics-threading.md F9). The control's half is to stop claiming a picture is in the surface.
    HostedControl host;
    host.show();
    ASSERT_TRUE(pumpUntil([&] { return host.control()->state() == RenderControl::SurfaceState::Presenting; }, 3000));

    const int resizes_before  = host.stub()->surface_half.resize_calls.load();
    const int presents_before = host.stub()->surface_half.presents.load();

    host.stub()->surface_half.outcome = vn::graphics::PresentOutcome::Lost;
    host.control()->setContinuousRendering(true, 5);
    EXPECT_TRUE(pumpUntil([&] { return host.stub()->surface_half.resize_calls.load() > resizes_before; }, 3000))
        << "a lost picture makes the next frame re-announce the extent - that is the repair";
    // THE AREA IS NOT TAKEN DOWN: its last picture is still what is on screen, and hiding it would stop the frames that
    // repair the surface (a hidden window asks for none). So the state stays Presenting and the drive keeps running.
    EXPECT_EQ(host.control()->state(), RenderControl::SurfaceState::Presenting)
        << "a lost picture is not a reason to hide an area that is showing the last one";

    // The rebuilt swapchain takes the next picture, and frames keep reaching it - no attach, no state dance.
    host.stub()->surface_half.outcome = vn::graphics::PresentOutcome::Presented;
    EXPECT_TRUE(pumpUntil([&] { return host.stub()->surface_half.presents.load() > presents_before + 2; }, 3000))
        << "the surface is presenting again on its own";
    EXPECT_EQ(host.control()->state(), RenderControl::SurfaceState::Presenting);
    host.control()->setContinuousRendering(false);
}

TEST(RenderControlTest, InitAsyncCompletesWithoutSuspending)
{
    HostedControl host;
    host.show();

    bool done     = false;
    bool attached = false;

    // DetachedTask 是急启动的（`initial_suspend = suspend_never`）：这一句返回时整个 attach 已经跑完了。
    auto task = [](RenderControl* control, bool* done, bool* attached) -> vn::async::DetachedTask {
        *attached = co_await control->initAsync();
        *done     = true;
    }(host.control(), &done, &attached);
    static_cast<void>(task);

    EXPECT_TRUE(done) << "initAsync() 不该挂起：attach 就在调用它的那一段里做";
    EXPECT_TRUE(attached);
    EXPECT_EQ(host.control()->state(), RenderControl::SurfaceState::Presenting);
    EXPECT_GT(host.stub()->initialize_calls, 0);
}

TEST(RenderControlTest, ReportsTheLifecycleThroughStateChanges)
{
    HostedControl host;

    std::vector<RenderControl::SurfaceState> seen;
    auto subscription = host.control()->state_changed.connect([&seen](RenderControl::SurfaceState state) { seen.push_back(state); });

    host.show();
    ASSERT_TRUE(pumpUntil([&] { return host.control()->init(); }, 3000));
    ASSERT_TRUE(pumpUntil([&] { return host.control()->state() == RenderControl::SurfaceState::Presenting; }, 3000));

    ASSERT_GE(seen.size(), 1u);
    // 一帧落进表面就上屏：中间没有“绑上了但还没画面”那一格。
    EXPECT_EQ(seen[0], RenderControl::SurfaceState::Presenting);
    EXPECT_TRUE(seen.size() <= 2u); // 没有重复转换
}

// 后端拒绝 ⇒ init() 报 false、状态停在 Pending，由宿主决定什么时候再试（控件不排重试）。
TEST(RenderControlTest, RefusedAttachReportsFalseAndWaitsForTheHost)
{
    HostedControl host;
    host.stub()->failures = 1000;
    host.show();

    EXPECT_FALSE(pumpUntil([&] { return host.control()->init(); }, 300));
    EXPECT_EQ(host.control()->state(), RenderControl::SurfaceState::Pending);
    EXPECT_TRUE(host.control()->failureReason().empty());

    // 没有人在背后偷偷重试：不再调 init()，后端就不会再被碰。
    const int attempts = host.stub()->initialize_calls;
    pumpUntil([] { return false; }, 300);
    EXPECT_EQ(host.stub()->initialize_calls, attempts);
}

// 从拒绝里回来：宿主再调一次 init() 就行。
TEST(RenderControlTest, HostCanRetryAfterTheBackendRefused)
{
    HostedControl host;
    host.stub()->failures = 1000;
    host.show();
    EXPECT_FALSE(pumpUntil([&] { return host.control()->init(); }, 300));

    host.stub()->failures = 0;
    EXPECT_TRUE(host.control()->init());
    EXPECT_NE(host.control()->state(), RenderControl::SurfaceState::Pending);
}

// 没有可用的后端插件 ⇒ Failed（等下去也不会变），原因交给宿主。
TEST(RenderControlTest, ReportsFailedWhenNoRenderBackendIsRegistered)
{
    if (!vn::graphics::RenderBackendRegistry::instance().entries().empty()) {
        GTEST_SKIP() << "a render backend plugin is registered in this binary";
    }

    HostedControl host(/* with_backend */ false);
    host.show();

    EXPECT_FALSE(pumpUntil([&] { return host.control()->init(); }, 300));
    EXPECT_EQ(host.control()->state(), RenderControl::SurfaceState::Failed);
    EXPECT_FALSE(host.control()->failureReason().empty());

    // 之后后端来了（插件晚加载 / 宿主自己设）：下一次 attach 就成功，而**旧判决要一起消失** ——
    // failureReason() 只在 Failed 那一格上是答案，会话起来了还留着它，宿主会一直显示一个早就不成立的失败原因。
    const auto late_engine = host.control()->engine();
    late_engine->setDevice(vn::make_shared<StubBackend>());

    ASSERT_TRUE(pumpUntil([&] { return host.control()->init(); }, 3000));
    EXPECT_EQ(host.control()->state(), RenderControl::SurfaceState::Presenting);
    EXPECT_TRUE(host.control()->failureReason().empty()) << "会话起来了，旧判决就该清掉";
}

// The application named a backend that is not registered ⇒ Failed, and the reason names it. The attach does NOT fall
// back to whatever is installed: a misspelt name would otherwise switch the renderer in silence (see
// BackendChoiceTest for the rule itself, which needs neither a window nor a registry).
TEST(RenderControlTest, AStatedBackendThatIsNotRegisteredFailsTheAttachAndNamesIt)
{
    // The name is process-wide (a host states it once), so the case puts back whatever it found: the app shell sets
    // "vk" when a sandbox case loads it, and a later case must not inherit this one's typo.
    const vn::String previous = RenderControl::defaultBackendName();
    struct RestoreName {
        vn::String previous;
        ~RestoreName()
        {
            RenderControl::setDefaultBackendName(previous);
        }
    } restore{ previous };

    RenderControl::setDefaultBackendName(u8"no_such_backend");

    HostedControl host(/* with_backend */ false);
    host.show();

    EXPECT_FALSE(pumpUntil([&] { return host.control()->init(); }, 300));
    EXPECT_EQ(host.control()->state(), RenderControl::SurfaceState::Failed);
    const vn::String reason = host.control()->failureReason();
    EXPECT_NE(reason.find(u8"no_such_backend"), vn::String::npos) << "理由要点出那个名字，宿主才知道自己写错了什么";
}

// 没有会话就没有帧：attach 之前的 fitToScreen() / renderFrame() 不得把表面推离 Pending —— Pending 之外的任何一格
// （Presenting、Warming）都是"有帧在面里"，也是控件把渲染区域显示出来的依据（没有会话还显示，等于给宿主留一个空洞）。
TEST(RenderControlTest, AFrameAskedForBeforeAnySessionDoesNotPutTheSurfaceOnScreen)
{
    HostedControl host; // 有后端，但还没人 attach（构造只组装）

    // 判据要在事件循环给兜底机会之前取：兜底（"第一拍 attach"）本身就是设计的一部分，show() 之后它随时可能开会话，
    // 那时"没有会话"这个前提已经不成立了。
    EXPECT_EQ(host.control()->state(), RenderControl::SurfaceState::Pending);

    host.control()->fitToScreen();
    host.control()->renderFrame();

    EXPECT_EQ(host.control()->state(), RenderControl::SurfaceState::Pending) << "没有会话就不算有画面";
    EXPECT_FALSE(host.surface()->isVisible()) << "区域不该在没画面的时候显示出来";
    EXPECT_EQ(host.stub()->initialize_calls, 0) << "这两句也不该顺手 attach";

    // 同一句在 attach 之后就真的出帧了：区别只在会话在不在。
    host.show();
    ASSERT_TRUE(pumpUntil([&] { return host.control()->init(); }, 3000));
    EXPECT_TRUE(host.control()->hasPresented()) << "attach 那一帧就是第一张画面";
    EXPECT_GE(host.stub()->surface_half.presents.load(), 1) << "attach 那一帧就是第一张画面";
}

// 适应屏幕是"取景"，不是"换视角"：视图取不到景（没有场景 / 空包围盒）时，fitToScreen() 必须是空操作，
// 不能回退 home() —— 那会把用户调好的视角换回构造时的视角，看起来就是"适应屏幕改了视角"。
TEST(RenderControlTest, AFitThatFramesNothingLeavesTheViewAlone)
{
    HostedControl host;
    const auto   view = host.control()->view();
    ASSERT_NE(view, nullptr);

    const auto camera      = view->camera();
    auto       manipulator = vn::make_shared<RecordingManipulator>(camera.get());
    view->setManipulator(manipulator);

    host.control()->fitToScreen();

    EXPECT_EQ(manipulator->fits, 1) << "the control must ask the view to fit";
    EXPECT_EQ(manipulator->homes, 0) << "a refused fit must leave the camera where the user left it";
}

// 请求一帧 ≠ 立即出帧：requestFrame() 只把这一帧排进显示同步，调用返回时还没画；同一拍里的多次请求合成一帧。
// 这是"改完状态不必卡在帧耗时上"的路径（模型的着色命令就是这么用的）。
TEST(RenderControlTest, ARequestedFrameIsDrawnByTheNextUpdateNotInsideTheCall)
{
    HostedControl host;
    host.show();
    ASSERT_TRUE(pumpUntil([&] { return host.control()->state() == RenderControl::SurfaceState::Presenting; }, 3000));

    // 让布局/attach 剩下的一次性更新落完再取基线：否则它们也会在这段等待里出帧，把"合成一帧"数乱。
    pumpUntil([] { return false; }, 100);
    const int before = host.stub()->frames;

    host.control()->requestFrame();
    host.control()->requestFrame();
    EXPECT_EQ(host.stub()->frames, before) << "requestFrame() 是请求：帧不该在调用里就画出来";

    ASSERT_TRUE(pumpUntil([&] { return host.stub()->frames > before; }, 3000)) << "事件循环该把这一帧画出来";
    EXPECT_EQ(host.stub()->frames, before + 1) << "同一拍里的两次请求只画一帧";
}

// 一帧就是一帧：attach 就在调用它的那一段里出一帧，所以窗口还没 show 时 init() 也让表面就位 —— 判据是
// “有帧可看”，不是“窗口可见”。
TEST(RenderControlTest, TheFrameTheAttachRendersPutsTheSurfaceOnScreen)
{
    HostedControl host; // 布局好了，但窗口还没 show()

    ASSERT_TRUE(pumpUntil([&] { return host.control()->init(); }, 3000));

    // 有帧可看就够，这正是 hasPresented() 的契约：attach 那一帧落了地；布局若随后报了另一个尺寸，状态会落到
    // Warming（"面里的图不是当前尺寸的图"），由服务那次 resize 的帧再推回 Presenting —— 两格都是"有画面"。
    EXPECT_TRUE(host.control()->hasPresented());
    EXPECT_NE(host.control()->state(), RenderControl::SurfaceState::Pending);
    EXPECT_NE(host.control()->state(), RenderControl::SurfaceState::Failed) << "hasPresented() 也含 Failed，这里要的是真有帧";
    EXPECT_GT(host.stub()->initialize_calls, 0);
    EXPECT_FALSE(host.surface()->isVisible()); // 顶层窗口还没显示，表面上不了屏

    // 上屏是窗口的事：窗口一显示，表面就在了（控件早就把区域标成可显示了）。
    host.show();
    ASSERT_TRUE(pumpUntil([&] { return host.surface()->isVisible(); }, 3000));
}

// 宿主把控件丢进窗口后可以立刻 init()：此刻表面的尺寸还是退化值，真实尺寸等布局下落，
// 之后由 resize 路径把 swapchain 对齐过去 —— 没有任何定时器兜底，把这件事做成的是控件自己的事件
// （控件的 show 与容器的 resize）。
TEST(RenderControlTest, HostCanAttachRightAfterEmbeddingBeforeTheLayoutSettles)
{
    HostedControl host; // 控件在布局里，但窗口还没 show()
    host.show();

    // 没等布局/事件循环，直接 attach：设备与管线在这个同步调用里就建好了。
    EXPECT_TRUE(host.control()->init());
    EXPECT_GE(host.stub()->initialize_calls, 1);
    EXPECT_NE(host.control()->state(), RenderControl::SurfaceState::Pending);

    // 布局落下后尺寸被对齐：swapchain 按真实尺寸重建，随后首帧呈现。
    host.resizeWindow(640, 480);
    ASSERT_TRUE(
        pumpUntil([&] { return host.stub()->surface_half.width == host.surface()->width() && host.stub()->surface_half.height == host.surface()->height(); },
                  3000));
    EXPECT_GT(host.stub()->surface_half.width, 1);
    EXPECT_TRUE(pumpUntil([&] { return host.control()->state() == RenderControl::SurfaceState::Presenting; }, 3000));
}

// 平台窗口被重建（换屏 / reparent / 把 dock 拖出去）：控件的已建立会话自己把新句柄重新公告给
// 后端，宿主一次 init() 都不用调。
TEST(RenderControlTest, FollowsARecreatedSurfaceWithoutTheHost)
{
    HostedControl host;
    host.show();

    ASSERT_TRUE(pumpUntil([&] { return host.control()->init(); }, 3000));
    ASSERT_TRUE(pumpUntil([&] { return host.control()->state() == RenderControl::SurfaceState::Presenting; }, 3000));
    ASSERT_NE(host.surface(), nullptr);

    const vn::windowing::NativeWindowHandle first_handle = host.stub()->surface_half.last_handle;
    ASSERT_TRUE(first_handle.isValid());
    const int handle_calls_before = host.stub()->surface_half.handle_calls.load();

    std::vector<RenderControl::SurfaceState> seen;
    auto subscription = host.control()->state_changed.connect([&seen](RenderControl::SurfaceState state) { seen.push_back(state); });

    // 平台窗口重建，就是 RenderControl 钩子里的那三件事（换屏/reparent 在测试里无法按需触发）。
    QWindow* surface = host.surface();
    surface->destroy();
    surface->create();
    surface->show();

    ASSERT_TRUE(
        pumpUntil([&] { return host.stub()->surface_half.last_handle != first_handle && host.control()->state() == RenderControl::SurfaceState::Presenting; },
                  3000));
    EXPECT_GT(host.stub()->surface_half.handle_calls.load(), handle_calls_before);
    EXPECT_TRUE(surface->isVisible()); // 新窗口里重新落一帧之后才再上屏

    // 重建期间状态回到 Pending（窗口没了就不该声称"在出画面"），然后落一帧重新上屏。
    ASSERT_EQ(seen.size(), 2u);
    EXPECT_EQ(seen[0], RenderControl::SurfaceState::Pending);
    EXPECT_EQ(seen[1], RenderControl::SurfaceState::Presenting);
}

// 查看器（`RenderControl::viewer()`）是"这块区画什么"的**请求半边**：一条请求 = 一条链，建好、采纳、声明，全在
// 同一个引擎（同一个设备、同一个会话）上。一块区只画一幅画（多格已下线）—— 第二条呈现是被拒的。
TEST(RenderControlTest, TheViewerDrawsTheAreaFromItsRequest)
{
    HostedControl host;
    host.show();
    ASSERT_TRUE(pumpUntil([&] { return host.control()->state() == RenderControl::SurfaceState::Presenting; }, 3000));

    auto*      control = host.control();
    auto*      viewer  = control->viewer();
    const auto surface = control->area();
    ASSERT_NE(viewer, nullptr);
    ASSERT_NE(surface, nullptr);
    EXPECT_TRUE(viewer->isActive()) << "默认路径：这块区由查看器的视图呈现";
    EXPECT_EQ(viewer->view(), control->view());
    EXPECT_EQ(surface->presentedView(), control->view());

    const int sessions_before = host.stub()->initialize_calls; // 设备 = 会话：换请求不该多一个设备

    // 一条请求：要坐标轴、不要读数。它建的链就采纳在视图上（并仍然是这块区的呈现）。
    vn::appfw::gui::PipelineRecipe wanted;
    wanted.gizmo_overlay = true;
    ASSERT_TRUE(viewer->setRecipe(wanted));
    const auto pipeline = control->view()->chain();
    ASSERT_NE(pipeline, nullptr);
    EXPECT_NE(obj_cast<vn::graphics::AxisGizmo>(pipeline->overlayContent(vn::graphics::BuiltinPipeline::kGizmoRole)), nullptr) << "请求要的是坐标轴";
    EXPECT_EQ(obj_cast<vn::graphics::FpsOverlay>(pipeline->overlayContent(vn::graphics::BuiltinPipeline::kStatsRole)), nullptr) << "请求没有读数这一档";
    EXPECT_EQ(viewer->viewerOptions().recipe.gizmo_overlay, true) << "请求被记着：下一次重建从它开始";
    EXPECT_TRUE(viewer->isActive());

    // 一条链、一个设备：换请求是**同一个引擎**上重建，不是再来一份设备/会话。
    EXPECT_EQ(host.stub()->initialize_calls, sessions_before);

    // 一块区只画一幅画：这个没有链的视图被拒（NoChain 先于"已有呈现"答，因为它根本指不出要放的 pass），
    // 查看器的呈现保持不变。
    auto second = barePane(control->engine());
    const vn::graphics::PresentationOutcome refused = surface->present(*second);
    EXPECT_TRUE(refused.refused());
    EXPECT_EQ(refused.refusal, vn::graphics::PresentationOutcome::Refusal::NoChain);
    EXPECT_EQ(surface->presentedView(), control->view());
    control->renderFrame();
}

// ViewCube 属于查看器而不是配方构建器：重建链复用同一个实例，显隐切换同步撤销/恢复输入控件，释放视图时撤销控件。
TEST(RenderControlTest, TheViewerKeepsOneViewCubeAndGatesItsControlByLiveVisibility)
{
    HostedControl host;
    host.show();
    ASSERT_TRUE(pumpUntil([&] { return host.control()->state() == RenderControl::SurfaceState::Presenting; }, 3000));

    auto*      control = host.control();
    auto*      viewer  = control->viewer();
    const auto view    = control->view();
    ASSERT_NE(viewer, nullptr);
    ASSERT_NE(view, nullptr);
    EXPECT_FALSE(view->hasNavigationChrome());
    ASSERT_NE(view->chain(), nullptr);
    EXPECT_EQ(view->chain()->overlayContent(vn::graphics::BuiltinPipeline::kViewCubeRole), nullptr)
      << "the default recipe declares no ViewCube";

    vn::appfw::gui::PipelineRecipe wanted;
    wanted.view_cube_overlay = true;
    ASSERT_TRUE(viewer->setRecipe(wanted));
    const auto first_chain = view->chain();
    ASSERT_NE(first_chain, nullptr);
    auto* cube = obj_cast<vn::graphics::ViewCube>(first_chain->overlayContent(vn::graphics::BuiltinPipeline::kViewCubeRole));
    ASSERT_NE(cube, nullptr);
    EXPECT_EQ(view->navigationChrome(), cube);
    EXPECT_TRUE(first_chain->isPassEnabled(vn::graphics::BuiltinPipeline::kViewCubeRole));

    // A rebuild keeps the same cube instance and re-registers it after adopting the new chain.
    wanted.shadows = !wanted.shadows;
    ASSERT_TRUE(viewer->setRecipe(wanted));
    const auto second_chain = view->chain();
    ASSERT_NE(second_chain, nullptr);
    EXPECT_NE(second_chain, first_chain);
    EXPECT_EQ(obj_cast<vn::graphics::ViewCube>(second_chain->overlayContent(vn::graphics::BuiltinPipeline::kViewCubeRole)), cube);
    EXPECT_EQ(view->navigationChrome(), cube);

    // Hiding the cube in the live chain withdraws the control; showing returns the same control.
    auto style = viewer->viewerOptions().style;
    style.show_view_cube = false;
    ASSERT_TRUE(viewer->setStyle(style));
    EXPECT_FALSE(second_chain->isPassEnabled(vn::graphics::BuiltinPipeline::kViewCubeRole));
    EXPECT_FALSE(view->hasNavigationChrome());
    style.show_view_cube = true;
    ASSERT_TRUE(viewer->setStyle(style));
    EXPECT_TRUE(second_chain->isPassEnabled(vn::graphics::BuiltinPipeline::kViewCubeRole));
    EXPECT_EQ(view->navigationChrome(), cube);

    // A host chain adopted on the view withdraws the chrome and makes the viewer refuse its own recipe verbs.
    vn::graphics::BuiltinPipelineDesc host_desc;
    host_desc.camera  = view->camera();
    host_desc.content = view->scene();
    auto host_chain   = vn::graphics::BuiltinPipeline::build(control->engine(), host_desc);
    ASSERT_NE(host_chain, nullptr);
    view->setChain(host_chain);
    EXPECT_FALSE(view->hasNavigationChrome());
    EXPECT_FALSE(viewer->setRecipe(wanted));
    EXPECT_FALSE(view->hasNavigationChrome());

    // Releasing the view withdraws the borrowed control and drops the viewer's view.
    EXPECT_TRUE(viewer->release(view));
    EXPECT_FALSE(view->hasNavigationChrome());
    EXPECT_EQ(viewer->view(), nullptr);
    control->renderFrame();
}

// 宿主自建 pass 就是"接管这块表面"（见 RenderArea）：查看器一条都不声明（次序 = demo_plugin 那样，声明先落、
// attach 后到），已经上线之后再接管也立刻为 false —— 判据是表，不是查看器自己记的一个开关。
TEST(RenderControlTest, AHostPassTakesTheAreaAndTheViewerStandsDown)
{
    // 前半：声明先落、attach 后到 —— 查看器连链都不建（默认画面不许在主人的 pass 旁边再画一遍）。
    HostedControl host;
    auto*      control = host.control();
    const auto surface = control->area();
    const auto view    = control->view();
    ASSERT_NE(control->viewer(), nullptr);

    vn::graphics::BuiltinPipelineDesc options;
    options.camera     = view->camera();
    options.content    = view->scene();
    auto host_pipeline = vn::graphics::BuiltinPipeline::build(control->engine(), options);
    ASSERT_NE(host_pipeline, nullptr);
    ASSERT_TRUE(surface->present(host_pipeline->presentingPass()).declared());

    host.show();
    ASSERT_TRUE(pumpUntil([&] { return control->state() == RenderControl::SurfaceState::Presenting; }, 3000));
    EXPECT_FALSE(control->viewer()->isActive()) << "有宿主自建的 pass 在 ⇒ 查看器不是这块表面的呈现者";
    EXPECT_EQ(surface->presentedView(), nullptr) << "呈现者是宿主自建的 pass，没有视图";
    EXPECT_EQ(surface->presentingPass(), host_pipeline->presentingPass());
    EXPECT_EQ(view->chain(), nullptr) << "主人自己搭 pass 时，默认链不该被建出来";

    // 后半：先让查看器上线，再接管 —— 一块区一次只画一幅画，所以接管是"查看器先放手，宿主再声明"（第二条呈现会被
    // 拒并说出来，这正是"谁在这块窗口上"只能有一个答案的意思）。
    HostedControl live;
    live.show();
    ASSERT_TRUE(pumpUntil([&] { return live.control()->state() == RenderControl::SurfaceState::Presenting; }, 3000));
    EXPECT_TRUE(live.control()->viewer()->isActive());

    const auto              live_view = live.control()->view();
    vn::graphics::BuiltinPipelineDesc live_options;
    live_options.camera  = live_view->camera();
    live_options.content = live_view->scene();
    auto taken_over      = vn::graphics::BuiltinPipeline::build(live.control()->engine(), live_options);
    ASSERT_NE(taken_over, nullptr);
    const vn::graphics::PresentationOutcome refused = live.control()->area()->present(taken_over->presentingPass());
    EXPECT_TRUE(refused.refused()) << "查看器还在呈现这块区：第二条呈现是被拒的";
    EXPECT_EQ(refused.refusal, vn::graphics::PresentationOutcome::Refusal::AnotherPresentation);
    ASSERT_TRUE(live.control()->viewer()->release(live_view)) << "查看器放手";
    ASSERT_TRUE(live.control()->area()->present(taken_over->presentingPass()).declared());
    EXPECT_FALSE(live.control()->viewer()->isActive()) << "接管之后：呈现者是宿主自建的 pass";
    EXPECT_EQ(live.control()->area()->presentedView(), nullptr);
    EXPECT_EQ(live.control()->area()->presentingPass(), taken_over->presentingPass());
}

// 宿主在查看器第一次建链之前就采纳了自己的链（demo 的顺序：先装 pass 与管线，再建会话）：画面不是查看器的。
// 判据必须是“视图现在画的是谁的链”，不能只是“查看器记得的那条链”—— 否则第一次建链前的宿主画面会被 setRecipe 换掉。
TEST(RenderControlTest, AHostChainAdoptedBeforeTheFirstBuildIsNotTheViewers)
{
    HostedControl host;
    auto*      control = host.control();
    const auto view    = control->view();
    ASSERT_NE(view, nullptr);
    ASSERT_NE(control->viewer(), nullptr);

    vn::graphics::BuiltinPipelineDesc options;
    options.camera  = view->camera();
    options.content = view->scene();
    auto host_chain = vn::graphics::BuiltinPipeline::build(control->engine(), options);
    ASSERT_NE(host_chain, nullptr);
    view->setChain(host_chain);

    EXPECT_FALSE(control->viewer()->ownsPicture()) << "视图已经画着一幅查看器没建的画面";

    vn::appfw::gui::PipelineRecipe deferred;
    deferred.path = vn::graphics::ShadingPath::Deferred;
    EXPECT_FALSE(control->viewer()->setRecipe(deferred)) << "配方动词拒绝：画面是宿主的";
    EXPECT_EQ(view->chain(), host_chain.get()) << "宿主的链仍是采纳的那条";
    EXPECT_EQ(control->viewer()->viewerOptions().recipe.path, vn::graphics::ShadingPath::Forward)
        << "请求没有把宿主的画面说成自己的";

    host.show();
    ASSERT_TRUE(pumpUntil([&] { return control->state() == RenderControl::SurfaceState::Presenting; }, 3000));
    EXPECT_EQ(view->chain(), host_chain.get()) << "attach 只是声明宿主的链，不会另建一条";
}

// takeArea 只建"属于自己的画面"：这块区已经由另一个视图呈现时，第二个查看器一条链都不建 —— 省下的不止一次建链，
// 还有一条"第二条呈现被拒"的噪音；它也不会为别人的画面去声明。
TEST(RenderControlTest, ASecondViewersTakeAreaBuildsNothingOnAnAreaAnotherViewOwns)
{
    HostedControl host;
    host.show();
    ASSERT_TRUE(pumpUntil([&] { return host.control()->state() == RenderControl::SurfaceState::Presenting; }, 3000));

    auto*      control = host.control();
    const auto engine  = control->engine();
    ASSERT_EQ(control->area()->presentedView(), control->view());

    auto second = barePane(engine);
    vn::appfw::gui::Viewer other(engine, control->area(), second);
    other.takeArea();

    EXPECT_EQ(second->chain(), nullptr) << "这块区画的是别人的画面：不为它建链";
    EXPECT_EQ(control->area()->presentedView(), control->view()) << "呈现者没变，也没有第二次声明";
    EXPECT_FALSE(other.isActive());
}

// release(view)：撤掉查看器为这个视图做的那条声明 —— 表里没有它，isActive() 也立刻为 false。还给宿主的只是这个
// 视图：它采纳的那条链仍是它的（链属于视图）。
TEST(RenderControlTest, ReleasingTheViewTakesItOutOfTheArea)
{
    HostedControl host;
    host.show();
    ASSERT_TRUE(pumpUntil([&] { return host.control()->state() == RenderControl::SurfaceState::Presenting; }, 3000));

    auto*      control = host.control();
    auto*      viewer  = control->viewer();
    const auto surface = control->area();
    const auto view    = control->view();

    EXPECT_TRUE(viewer->isActive());
    ASSERT_TRUE(surface->hasPresentation());
    EXPECT_EQ(surface->presentedView(), view.get());

    EXPECT_TRUE(viewer->release(view)) << "这个视图是查看器的";
    EXPECT_EQ(viewer->view(), nullptr);
    EXPECT_FALSE(viewer->isActive()) << "撤掉的就是它那条声明";
    EXPECT_FALSE(surface->hasPresentation());
    EXPECT_EQ(surface->presentedView(), nullptr);
    EXPECT_NE(view->chain(), nullptr) << "链是视图的：还给宿主的是那个视图，不是它的画";
    EXPECT_FALSE(viewer->release(view)) << "已经不是查看器的视图了";
}

// 重建把整份 STYLE 重放到新链（S7 的账，现在记在 `ViewStyle` 上）：关掉的读数由 style 记着（不是靠读活着的链），所以
// 一次重建之后它仍然关着；没被动过的坐标轴照旧亮着。`N12`：style 是记忆，链只是当下。
TEST(RenderControlTest, ARebuildReplaysTheWholeStyleOnTheNewChain)
{
    HostedControl host;
    auto*         control = host.control();
    auto*         viewer  = control->viewer();
    ASSERT_NE(viewer, nullptr);

    // 一条 recipe：两个 HUD 档都要；样式从默认开始（都显示）。
    vn::appfw::gui::PipelineRecipe recipe;
    recipe.gizmo_overlay = true;
    recipe.stats_overlay = true;
    ASSERT_TRUE(control->setRecipe(recipe));
    const auto first = control->view()->chain();
    ASSERT_NE(first, nullptr);
    ASSERT_NE(obj_cast<vn::graphics::AxisGizmo>(first->overlayContent(vn::graphics::BuiltinPipeline::kGizmoRole)), nullptr);
    ASSERT_NE(obj_cast<vn::graphics::FpsOverlay>(first->overlayContent(vn::graphics::BuiltinPipeline::kStatsRole)), nullptr);

    // 运行期：把读数关掉（零重建的一行声明）。
    vn::appfw::gui::ViewStyle style = control->viewerOptions().style;
    style.show_stats                = false;
    ASSERT_TRUE(control->setStyle(style));
    EXPECT_EQ(control->view()->chain(), first) << "a style change never builds";
    EXPECT_FALSE(first->isPassEnabled(vn::graphics::BuiltinPipeline::kStatsRole));

    // 一次重建（recipe 变了）⇒ 整份 style 被重放：读数仍然关着，坐标轴仍然亮着。
    const auto held = first;
    recipe.samples = 1; // 任何 recipe 字段都行：这里换一条 recipe 的声明
    recipe.shadows = false;
    ASSERT_TRUE(control->setRecipe(recipe));
    const auto rebuilt = control->view()->chain();
    ASSERT_NE(rebuilt, nullptr);
    ASSERT_NE(rebuilt, held.get()) << "recipe 变了就得重建";
    EXPECT_TRUE(rebuilt->isPassEnabled(vn::graphics::BuiltinPipeline::kGizmoRole)) << "没被动过的档照旧亮着";
    EXPECT_FALSE(rebuilt->isPassEnabled(vn::graphics::BuiltinPipeline::kStatsRole)) << "使用者关掉的读数不许跟着重建回来";
    EXPECT_EQ(control->viewerOptions().style.show_stats, false) << "记忆在 style 里，不在链上";

    // 同一份 recipe 再送一次是空操作。
    const auto rebuilt_held = rebuilt;
    ASSERT_TRUE(control->setRecipe(recipe));
    EXPECT_EQ(control->view()->chain(), rebuilt_held.get()) << "同一份 recipe 不重建";
}

// The backface-culling switch is the third style field (`ViewStyle::cull_backfaces`): `setStyle` states it as ONE
// declaration diff on the picture's geometry passes and never builds; true maps `state.cullMode` to `CullMode::Back`,
// false RESETS the override (not `CullMode::None`); and a rebuild replays it like the rest of the style (`N12`).
TEST(RenderControlTest, AStyleCullSwitchStatesThePicturePassAndNeverBuilds)
{
    HostedControl host;
    auto*         control = host.control();
    auto*         viewer  = control->viewer();
    ASSERT_NE(viewer, nullptr);

    // A recipe (any recipe) builds the viewer's picture; the cull switch is stated on its picture's geometry pass.
    vn::appfw::gui::PipelineRecipe recipe;
    ASSERT_TRUE(control->setRecipe(recipe));
    const auto chain = control->view()->chain();
    ASSERT_NE(chain, nullptr);
    ASSERT_NE(chain->picturePass(), nullptr);
    EXPECT_FALSE(chain->style().cull_backfaces) << "off by default: the content's cull state is the content's word";

    vn::appfw::gui::ViewStyle style = control->viewerOptions().style;
    style.cull_backfaces            = true;
    ASSERT_TRUE(control->setStyle(style));
    EXPECT_EQ(control->view()->chain(), chain) << "a style change never builds";
    EXPECT_EQ(chain->picturePass()->declaration().state.cullMode, vn::graphics::CullMode::Back);
    EXPECT_TRUE(chain->style().cull_backfaces);
    EXPECT_TRUE(control->viewerOptions().style.cull_backfaces);

    // A mode change and the cull switch are the SAME plan (`restyle`): the cull override survives it.
    style.mode = vn::graphics::ShadingMode::Unlit;
    ASSERT_TRUE(control->setStyle(style));
    EXPECT_EQ(chain->picturePass()->declaration().state.cullMode, vn::graphics::CullMode::Back)
        << "the mode change must not drop the cull override";
    EXPECT_EQ(control->view()->chain(), chain) << "still no rebuild";

    // Off RESETS the override (absent, not CullMode::None), so a material's double_sided / a StateNode's word applies.
    style.cull_backfaces = false;
    ASSERT_TRUE(control->setStyle(style));
    EXPECT_FALSE(chain->picturePass()->declaration().state.cullMode.has_value());
    EXPECT_FALSE(chain->style().cull_backfaces);

    // A rebuild replays the whole style: the new chain culls back faces again.
    style.cull_backfaces = true;
    ASSERT_TRUE(control->setStyle(style));
    recipe.shadows = false;
    ASSERT_TRUE(control->setRecipe(recipe));
    const auto rebuilt = control->view()->chain();
    ASSERT_NE(rebuilt, nullptr);
    EXPECT_NE(rebuilt, chain) << "the recipe change rebuilds";
    EXPECT_TRUE(rebuilt->style().cull_backfaces) << "a rebuild replays the style's cull switch";
    EXPECT_EQ(rebuilt->picturePass()->declaration().state.cullMode, vn::graphics::CullMode::Back);
    EXPECT_EQ(control->viewerOptions().style.cull_backfaces, true);
}

// The picture background follows the window palette by default and across theme changes; a colour the host states
// through setStyle is its choice and survives a theme change until the host states the palette colour again.
TEST(RenderControlTest, TheThemeBackgroundFollowsThemeAndKeepsAHostColour)
{
    auto* app = dynamic_cast<vn::appfw::gui::GuiApplication*>(vn::appfw::Application::current());
    ASSERT_NE(app, nullptr);
    const vn::appfw::gui::Theme original = app->theme();
    struct RestoreTheme
    {
        vn::appfw::gui::GuiApplication* app;
        vn::appfw::gui::Theme           theme;
        ~RestoreTheme()
        {
            app->setTheme(theme);
        }
    } restore{ app, original };

    const auto palette_background = [] {
        const QColor colour = QGuiApplication::palette().color(QPalette::Window);
        return vn::Color(static_cast<std::uint8_t>(colour.red()), static_cast<std::uint8_t>(colour.green()),
                         static_cast<std::uint8_t>(colour.blue()), static_cast<std::uint8_t>(colour.alpha()))
          .toLinear();
    };

    app->setTheme(vn::appfw::gui::Theme::Light);
    HostedControl host;
    auto*         control = host.control();
    ASSERT_TRUE(control->setRecipe({}));
    const auto chain = control->view()->chain();
    ASSERT_NE(chain, nullptr);
    EXPECT_EQ(chain->style().background, palette_background());

    app->setTheme(vn::appfw::gui::Theme::Dark);
    EXPECT_EQ(chain->style().background, palette_background()) << "the live chain follows theme_changed";

    vn::appfw::gui::ViewStyle custom = control->viewerOptions().style;
    const vn::Colorf magenta = vn::Color(255, 0, 255).toLinear();
    custom.background        = magenta;
    ASSERT_TRUE(control->setStyle(custom));
    EXPECT_EQ(chain->style().background, magenta);

    app->setTheme(vn::appfw::gui::Theme::Light);
    EXPECT_EQ(chain->style().background, magenta) << "a host-stated background is not overwritten by a theme change";

    custom.background = palette_background();
    ASSERT_TRUE(control->setStyle(custom));
    app->setTheme(vn::appfw::gui::Theme::Dark);
    EXPECT_EQ(chain->style().background, palette_background()) << "stating the palette colour follows the theme again";
}

// 两格的路由与焦点（S8）已随多格一起下线；控件仍然向**设备**要这个窗口的目标，区持有它、引擎在帧尾经它呈现。
TEST(RenderControlTest, TheControlAsksItsDeviceForTheTargetOfTheWindowItGot)
{
    HostedControl host;
    auto*      control = host.control();
    ASSERT_TRUE(pumpUntil([&] { return control->state() == RenderControl::SurfaceState::Presenting; }, 3000));

    const auto surface = control->area();
    ASSERT_NE(surface, nullptr);
    ASSERT_NE(surface->target(), nullptr) << "区持有设备为这个窗口造的那把目标";
    EXPECT_EQ(surface->target(), &host.stub()->surface_half);
    EXPECT_EQ(host.stub()->target_calls, 1) << "只问一次：控件所在的这个窗口";
    EXPECT_EQ(host.stub()->surface_half.handle_calls.load(), 1) << "窗口句柄是造目标时的输入";
    EXPECT_TRUE(surface->target()->nativeHandle().isValid()) << "设备拿到的就是宿主这个窗口";

    // 一帧解析到的是**区**那把目标：引擎交给执行器的 present_to 就是它，帧尾的 present 也走它。
    control->renderFrame();
    ASSERT_TRUE(settle(control)) << "the frame the control asked for is answered before its witnesses are read";
    ASSERT_FALSE(host.stub()->present_targets.empty());
    EXPECT_EQ(host.stub()->present_targets.back(), surface->target());
    EXPECT_GE(host.stub()->surface_half.presents.load(), 1);
}

// 造不出目标就是挂不上：设备"不呈现"的答案（SurfaceTargetStatus::NoPresentation）变成控件的失败理由，
// 而不是一个永远看不见的画面。
TEST(RenderControlTest, ADeviceThatPresentsNothingFailsTheAttachWithItsReason)
{
    HostedControl host;
    auto*         control         = host.control();
    host.stub()->presents_nothing = true; // 这台设备没有窗口那一半（构造只组装，所以这一句赶在 attach 前）

    ASSERT_TRUE(pumpUntil([&] { return control->state() == RenderControl::SurfaceState::Failed; }, 3000));
    EXPECT_EQ(host.stub()->target_calls, 1) << "控件向设备要过目标：它问的就是这个窗口";
    EXPECT_EQ(host.stub()->initialize_calls, 0) << "没有窗口就没有会话：设备不白起一次";
    EXPECT_EQ(host.stub()->surface_half.presents.load(), 0);
    EXPECT_NE(control->failureReason().as_std_str().find("presents nothing"), std::string::npos) << "宿主读到的理由说了为什么（无呈现能力）";
}

// 内容掩码（`.ai/design/graphics-scene.md` 的 L1）在 appfw 这一侧的入口：`ViewerOptions::layer_mask` 原样进配方，
// 于是这条链的**内容** pass 都带它 —— 而 HUD 档（坐标轴 / 帧率读数）不受内容选择影响：藏内容不该把读者的工具
// 一起藏掉。这是"一块区画什么"的请求之一，所以它和 path / mode 一样是一次建链（见 ViewerOptions）。
TEST(RenderControlTest, TheViewerOptionsLayerMaskReachesTheContentPassesAndNotTheHud)
{
    HostedControl host;
    host.show();
    ASSERT_TRUE(pumpUntil([&] { return host.control()->state() == RenderControl::SurfaceState::Presenting; }, 3000));

    auto*      control = host.control();
    auto*      viewer  = control->viewer();
    const auto engine  = control->engine();
    ASSERT_NE(viewer, nullptr);
    ASSERT_NE(engine, nullptr);
    EXPECT_EQ(viewer->viewerOptions().recipe.layer_mask, vn::graphics::kAllLayers) << "默认不选层：一切照旧";

    vn::appfw::gui::PipelineRecipe wanted;
    wanted.layer_mask   = 1u << 1;
    wanted.gizmo_overlay = true; // 两个 HUD 档，用来钉"内容选择不碰 UI"
    wanted.stats_overlay = true;
    ASSERT_TRUE(viewer->setRecipe(wanted));
    EXPECT_EQ(viewer->viewerOptions().recipe.layer_mask, 1u << 1) << "请求被记着：下一次重建从它开始";

    std::size_t content_passes = 0;
    std::size_t hud_passes     = 0;
    for (const vn::graphics::PassRow& pass : engine->frameTable().passes) {
        if (pass.name == u8"axis_gizmo" || pass.name == u8"fps_overlay") {
            EXPECT_EQ(pass.layer_mask, vn::graphics::kAllLayers) << "HUD 是 UI，不受内容选择影响";
            ++hud_passes;
            continue;
        }
        if (pass.content != nullptr) {
            EXPECT_EQ(pass.layer_mask, 1u << 1) << "内容 pass 带的是配方的选择";
            ++content_passes;
        }
    }
    EXPECT_EQ(content_passes, 1u) << "前向路径只有那条窗口 pass 画内容";
    EXPECT_EQ(hud_passes, 2u) << "请求了坐标轴与读数，两条都在";
    control->renderFrame();
}

TEST(RenderControlTest, RightClickOpensTheMenuWithProductEntriesAndTheFrameworkAction)
{
    HostedControl host;
    auto* const   control = host.control();
    QWindow* const surface = host.surface();
    ASSERT_NE(surface, nullptr);

    vn::appfw::gui::Point seen{ -1, -1 };
    bool         product_action_ran = false;
    control->setContextMenuProvider([&](vn::appfw::gui::Menu& menu, const vn::appfw::gui::Point& point) {
        seen = point;
        menu.addAction(u8"Product action", [&product_action_ran] { product_action_ran = true; });
        menu.addSeparator();
        menu.addAction(u8"Second product action", [] {});
    });

    QStringList labels;
    bool        inspected = false;
    QTimer::singleShot(20, [&labels, &inspected] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (menu == nullptr) {
            return;
        }
        QAction* first = nullptr;
        for (QAction* action : menu->actions()) {
            if (action == nullptr) {
                continue;
            }
            if (action->isSeparator()) {
                labels.push_back(QStringLiteral("---"));
            }
            else {
                labels.push_back(action->text());
                if (first == nullptr) {
                    first = action;
                }
            }
        }
        inspected = true;
        if (first != nullptr) {
            first->trigger();
        }
        menu->close();
    });

    const auto send_right = [&](QEvent::Type type) {
        const Qt::MouseButton button    = Qt::RightButton;
        const Qt::MouseButtons buttons  = type == QEvent::MouseButtonPress ? Qt::RightButton : Qt::NoButton;
        QMouseEvent           event(type, QPointF(30, 40), surface->mapToGlobal(QPoint(30, 40)), button, buttons,
                                    Qt::NoModifier);
        QApplication::sendEvent(surface, &event);
    };
    send_right(QEvent::MouseButtonPress);
    send_right(QEvent::MouseButtonRelease);
    for (int tick = 0; tick < 200 && !inspected; ++tick) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }

    EXPECT_TRUE(inspected) << "a right click opens the context menu";
    EXPECT_EQ(seen.x, 30);
    EXPECT_EQ(seen.y, 40);
    EXPECT_TRUE(product_action_ran) << "choosing a product action runs its callback";
    const vn::String fit = vn::appfw::translate("appfw", "Fit to window");
    const QString  fit_text = QString::fromUtf8(fit.data(), static_cast<int>(fit.size()));
    EXPECT_EQ(labels, (QStringList{ QStringLiteral("Product action"), QStringLiteral("---"),
                                    QStringLiteral("Second product action"), QStringLiteral("---"), fit_text }));
}
