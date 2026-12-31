#include <vine/graphics/Camera.hpp>
#include <vine/imaging/PixelFormat.hpp>
#include <vine/graphics/Texture.hpp>
#include <vine/graphics/ShaderProgram.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/PresentTarget.hpp>
#include <vine/graphics/RenderBackend.hpp>
#include <vine/graphics/RenderDevice.hpp>
#include <vine/graphics/RenderDiagnostic.hpp>
#include <vine/graphics/RenderEngine.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/RenderArea.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/WindowPresentTarget.hpp>
#include <vine/Ptr.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <memory>
#include <vector>

#include "PlanTestSupport.hpp"
#include "RenderPassExecute.hpp"

using namespace vn::graphics;
using vn::sptr;
using vn::rptr;

namespace
{

/**
 * @brief A tagged handle around a case's marker: the fakes here copy it and never interpret it.
 *
 * @param marker The value a case compares back (an address, never a real window).
 * @return The marker tagged with an API value no fake looks at.
 */
vn::windowing::NativeWindowHandle testHandle(void* marker)
{
    return vn::windowing::NativeWindowHandle{ marker, vn::windowing::NativeApi::Xlib };
}

/**
 * @brief A device with NO window half at all: what an offline bake / a display-less CI run looks like.
 *
 * It implements the device contract plus the frame contract and nothing else - no target to hand out, no size to
 * follow, nothing to present - because createSurfaceTarget() answers "no presentation" (the answer the base class
 * gives, which this double only counts). That this double COMPILES is half of what the split claims: the window
 * half is the DEVICE's to hand out, so a device that has none overrides nothing instead of spelling out four
 * methods it has nothing to say about.
 */
class HeadlessBackend : public RenderBackend {
  public:
    bool initialize() override
    {
        return ok = up = true;
    }

    void shutdown() override
    {
        ok = up = false;
    }

    /**
     * @brief A BORROWED device is up unless a case says otherwise (see RenderDevice::initialized): an engine attaches to a device its creator brought up, and
     *   never brings one up itself.
     */
    bool initialized() const noexcept override
    {
        return up;
    }

    RenderFrameExecutor& executor() override
    {
        return *this;
    }

    /**
     * @brief The answer that makes this device windowless, counted: it presents nothing, through anything.
     */
    [[nodiscard]] SurfaceTargetResult createSurfaceTarget(vn::windowing::NativeWindowHandle native_handle) override
    {
        ++targets_asked;
        return RenderDevice::createSurfaceTarget(native_handle);
    }

    PresentOutcome executeFrame(const FrameDescription& frame, PresentTarget* present_to = nullptr) override
    {
        ++frames;
        present_targets.push_back(present_to);
        executed_passes = static_cast<std::uint32_t>(frame.passes.size());
        for (const FrameDescription::Pass& entry : frame.passes) {
            if (!entry.draw.has_value()) {
                continue; // a pass that ran and issued nothing
            }
            targets.push_back(entry.draw->target);
            draws += entry.draw->packets.size();
        }
        // The frame's tail, exactly as the contract states it (RenderFrameExecutor::executeFrame): the executor
        // presents through the target the frame named, and a frame that named none presents nowhere.
        return present_to != nullptr ? present_to->present() : PresentOutcome::Skipped;
    }

    /**
     * @brief The warm-up half of the frame contract (see RenderFrameExecutor::prepareFrame): it records the value it was handed - which is what the case
     *   compares - and says nothing was executed.
     */
    [[nodiscard]] PrepareReport prepareFrame(const FrameDescription& frame, PresentTarget* present_to = nullptr) override
    {
        ++prepares;
        prepared_passes = static_cast<std::uint32_t>(frame.passes.size());
        prepared_present_targets.push_back(present_to);
        PrepareReport report;
        report.status = PrepareReport::Status::Prepared;
        report.passes  = prepared_passes;
        return report;
    }

    void setRenderTarget(RenderTarget*) override
    {}

    /**
     * @brief A content release is a device announcement: this double records it like the real backend dispatches it.
     */
    void releaseContent(const Geometry& content) override
    {
        recordRelease(content);
    }

    void releaseContent(const ShaderProgram& content) override
    {
        recordRelease(content);
    }

    void releaseContent(const Texture& content) override
    {
        recordRelease(content);
    }

    void releaseContent(const vn::Buffer<float>&) override {}
    void releaseContent(const vn::Buffer<std::uint32_t>&) override {}

    /**
     * @brief Answers the capability the frame path is driven by: this double honours every target it is handed.
     */
    Capabilities capabilities() const noexcept override
    {
        return Capabilities{ .render_targets = true };
    }

    bool ok                                          = false;
    /// Whether this double answers initialized() with true (see RenderDevice::initialized).
    bool up                                          = true;
    int  frames                                      = 0;
    /// How many times the device was asked for a window half (see createSurfaceTarget).
    int                                targets_asked = 0;
    std::vector<rptr<RenderTarget>> targets;
    std::vector<PresentTarget*>        present_targets; // What each frame named (see executeFrame).
    std::size_t                        draws    = 0;
    /// How many warm-ups the engine asked for, and the frame each one handed over (see RenderEngine::prepare).
    int                         prepares        = 0;
    std::uint32_t               prepared_passes = 0;
    std::vector<PresentTarget*> prepared_present_targets;
    /// How many passes the last executed frame carried, so a case can say the warm-up saw the same value.
    std::uint32_t executed_passes           = 0;
    /// What releaseContent() was asked to drop (see RenderDevice::releaseContent).
    std::size_t            released      = 0;
    rptr<const vn::Object> last_released = nullptr;

  private:
    void recordRelease(const vn::Object& content)
    {
        ++released;
        last_released = &content;
    }
};

/**
 * @brief A device WITH a window half, the plugin's shape in miniature: it hands ITSELF out as the target.
 *
 * One window is served at a time (a window carries one live swapchain), so the second ask is the "occupied"
 * episode - which is what the real backend answers too, and what a host has to hear rather than discover as a
 * picture that never appears. A refusal is reported ONCE per episode; the first ask is answered silently.
 */
class WindowedBackend : public RenderBackend, public WindowPresentTarget {
  public:
    bool initialize() override
    {
        ++initializes;
        return up = true;
    }

    void shutdown() override
    {
        up = false;
    }

    /**
     * @brief Whether this device is up (see RenderDevice::initialized): its creator brings it up, the engine borrows it.
     */
    bool initialized() const noexcept override
    {
        return up;
    }

    RenderFrameExecutor& executor() override
    {
        return *this;
    }

    [[nodiscard]] SurfaceTargetResult createSurfaceTarget(vn::windowing::NativeWindowHandle native_handle) override
    {
        ++target_creations;
        if (target_taken) {
            if (occupied_reports.shouldReport()) {
                reportDiagnostic(DiagnosticSeverity::Warning,
                                 DiagnosticCategory::UnsupportedRequest,
                                 u8"a second window was asked of a device that serves one");
            }
            return SurfaceTargetResult(SurfaceTargetStatus::WindowOccupied, nullptr);
        }
        target_taken   = true;
        adopted_handle = native_handle;
        return SurfaceTargetResult(SurfaceTargetStatus::Ok, this);
    }

    PresentOutcome executeFrame(const FrameDescription&, PresentTarget* present_to = nullptr) override
    {
        ++frames;
        present_targets.push_back(present_to);
        // The frame's tail: the executor presents through the target the frame named (see RenderFrameExecutor).
        return present_to != nullptr ? present_to->present() : PresentOutcome::Skipped;
    }

    void setRenderTarget(RenderTarget*) override
    {}

    /**
     * @brief This device presents (it has a window half) and honours the targets a pass names.
     */
    Capabilities capabilities() const noexcept override
    {
        return Capabilities{ .render_targets = true, .presentation = true };
    }

    void setWindowHandle(vn::windowing::NativeWindowHandle handle) override
    {
        adopted_handle = handle;
    }

    vn::windowing::NativeWindowHandle nativeHandle() const override
    {
        return adopted_handle;
    }

    void resize(int width, int height) override
    {
        ++resize_calls;
        last_width  = width;
        last_height = height;
    }

    PresentOutcome present() override
    {
        ++presents;
        return PresentOutcome::Presented;
    }

    int                                      frames           = 0;
    int                                      presents         = 0;
    int                                      target_creations = 0;
    int                                      initializes      = 0;
    int                                      resize_calls     = 0;
    int                                      last_width       = 0;
    int                                      last_height      = 0;
    vn::windowing::NativeWindowHandle        adopted_handle{};
    bool                                     target_taken     = false;
    bool                                     up               = true; // The device is up (see RenderDevice::initialized).
    std::vector<PresentTarget*>              present_targets;         // What each frame named (see executeFrame).

  private:
    ReportOnce occupied_reports;
};

/**
 * @brief A device that serves SEVERAL windows: one target per window, made on demand, owned by the device.
 *
 * The target shape the contracts describe (Device : Target = 1 : N) in miniature: the device keeps what it made
 * (the areas BORROW their targets), each target remembers the window it was made for and the size it followed,
 * and the presents are counted per target - which is what makes "two areas, one device, one frame each, each
 * presented through ITS own window" checkable without a GPU.
 */
class FleetBackend : public RenderBackend {
  public:
    class FleetTarget : public WindowPresentTarget {
      public:
        explicit FleetTarget(vn::windowing::NativeWindowHandle handle)
          : handle_(handle)
        {}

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
            width_  = width;
            height_ = height;
        }

        PresentOutcome present() override
        {
            ++presents;
            return PresentOutcome::Presented;
        }

        int presents = 0;
        int width_   = 0;
        int height_  = 0;

      private:
        vn::windowing::NativeWindowHandle handle_{};
    };

    bool initialize() override
    {
        ++initializes;
        return up = true;
    }

    void shutdown() override
    {
        up = false;
    }

    /**
     * @brief Whether this device is up (see RenderDevice::initialized): one device, several engines - none of them drives this.
     */
    bool initialized() const noexcept override
    {
        return up;
    }

    RenderFrameExecutor& executor() override
    {
        return *this;
    }

    [[nodiscard]] SurfaceTargetResult createSurfaceTarget(vn::windowing::NativeWindowHandle native_handle) override
    {
        targets.push_back(std::make_unique<FleetTarget>(native_handle));
        return SurfaceTargetResult(SurfaceTargetStatus::Ok, targets.back().get());
    }

    PresentOutcome executeFrame(const FrameDescription&, PresentTarget* present_to = nullptr) override
    {
        ++frames;
        present_targets.push_back(present_to);
        // One frame, one present - through THAT frame's target (see RenderFrameExecutor::executeFrame).
        return present_to != nullptr ? present_to->present() : PresentOutcome::Skipped;
    }

    void setRenderTarget(RenderTarget*) override
    {}

    Capabilities capabilities() const noexcept override
    {
        return Capabilities{ .render_targets = true, .presentation = true };
    }

    int                                       frames      = 0;
    int                                       initializes = 0;
    bool                                      up          = true; // See RenderDevice::initialized.
    std::vector<std::unique_ptr<FleetTarget>> targets;            // What this device made (it owns them).
    std::vector<PresentTarget*>               present_targets;
};

} // namespace

/**
 * @brief A frame is complete without a target: a device that presents nothing is driven for whole frames.
 *
 * The window half is the device's to hand out (see RenderDevice::createSurfaceTarget), and "optional" has to mean
 * "absent": the engine asks the device for a target when its area holds none, the device answers "no presentation"
 * (silently - a display-less device is a first-class state, not a fault), and the frame that follows runs a pass
 * that draws into the off-screen target it names with nothing acquired and nothing presented.
 */
TEST(HeadlessBackendTest, AFrameIsCompleteWithoutATarget)
{
    auto backend = vn::make_shared<HeadlessBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    auto area = engine->createArea(engine);

    area->resize(320, 240); // a size the passes lay themselves out on - not a surface to follow
    const int asks_before_attach = backend->targets_asked;
    ASSERT_TRUE(engine->initialize());
    EXPECT_EQ(backend->targets_asked, asks_before_attach + 1) << "the engine asked the device for a target of its own (the area held none)";
    EXPECT_FALSE(area->hasTarget()) << "this device makes none, so the area has nothing to present through";
    EXPECT_EQ(engine->areaWidth(), 320) << "the size stays in the frame context: there is no window half to take it";

    auto target = vn::make_shared<RenderTarget>();
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->setSize(320, 240);

    auto scene  = vn::make_shared<Scene>();
    auto camera = vn::make_shared<Camera>();
    camera->setAspect(320.0 / 240.0); // shaped for the rectangle it draws into: nothing to report about the picture
    vn::graphics::PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.target  = vn::graphics::Target::explicitTarget(target);
    pass_desc.content = scene;
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);

    (void)scene->publish(); // the host's verb (see Scene::publish)
    engine->frame();

    EXPECT_EQ(backend->frames, 1);
    ASSERT_EQ(backend->targets.size(), 1u);
    EXPECT_EQ(backend->targets.front(), target.get()) << "the frame reached the target the pass names";
    EXPECT_EQ(backend->draws, 1u);
    ASSERT_EQ(backend->present_targets.size(), 1u);
    EXPECT_EQ(backend->present_targets.front(), nullptr) << "the frame named no target: there was nothing to resolve, acquire or present";
    EXPECT_EQ(engine->diagnosticCount(), 0u) << "a windowless device is not a problem";
    EXPECT_FALSE(engine->capabilities().presentation) << "the DEVICE answers it: nothing to present through";
}

/**
 * @brief `prepare()` hands the device the SAME frame the next frame() runs, and runs nothing itself.
 *
 * The warm-up is a query with a side effect (see RenderFrameExecutor::prepareFrame): it takes the value the engine
 * compiles and hands it over, exactly as `frame()` does - one wire, two verbs. So the frame the backend sees must have
 * the same shape as the one the next `frame()` produces (same entries, same pass), while nothing is executed,
 * presented, or given a frame number: a warm-up that "ran a frame and threw it away" would starve a windowed session
 * of its acquired image (P11), and a warm-up that took a frame number would answer a host's waitForFrame with a frame
 * that never reached a surface.
 */
TEST(HeadlessBackendTest, PrepareHandsOverTheSameFrameTheNextFrameRunsAndRunsNothing)
{
    auto backend = vn::make_shared<HeadlessBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    auto area = engine->createArea(engine);
    area->resize(320, 240);
    ASSERT_TRUE(engine->initialize());

    auto target = vn::make_shared<RenderTarget>();
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->setSize(320, 240);

    auto scene  = vn::make_shared<Scene>();
    auto camera = vn::make_shared<Camera>();
    camera->setAspect(320.0 / 240.0);
    vn::graphics::PassDesc pass_desc;
    pass_desc.camera  = camera;
    pass_desc.target  = vn::graphics::Target::explicitTarget(target);
    pass_desc.content = scene;
    (void)vn::test::applyPassForTest(engine, std::move(pass_desc), 0);
    (void)scene->publish(); // the host's verb (see Scene::publish): a warm-up compiles what a frame would draw

    // THE WARM-UP: the value the next frame would build, compiled and collected - and nothing else.
    const PrepareReport warmed = engine->prepare();
    EXPECT_EQ(warmed.status, PrepareReport::Status::Prepared);
    EXPECT_EQ(warmed.passes, 1u) << "the one pass the next frame would run";
    EXPECT_EQ(backend->prepares, 1);
    EXPECT_EQ(backend->prepared_passes, 1u);
    ASSERT_EQ(backend->prepared_present_targets.size(), 1u);
    EXPECT_EQ(backend->prepared_present_targets.front(), nullptr) << "this device presents nothing: there is no target to name";
    EXPECT_EQ(backend->frames, 0) << "nothing was executed";
    EXPECT_EQ(backend->draws, 0u) << "and nothing was recorded";
    EXPECT_TRUE(backend->present_targets.empty());
    EXPECT_EQ(engine->frameNumber(), 0u) << "prepare takes no frame number: it is not a frame";
    EXPECT_EQ(engine->presentRecord().frame, 0u) << "and it answers nothing about a picture";

    // THE FRAME: the same shape the warm-up saw, this time executed.
    EXPECT_TRUE(engine->frame().ran());
    EXPECT_EQ(backend->frames, 1);
    EXPECT_EQ(backend->draws, 1u);
    EXPECT_EQ(backend->prepared_passes, backend->executed_passes) << "the warm-up saw the frame the engine then ran";
    ASSERT_EQ(backend->targets.size(), 1u);
    EXPECT_EQ(backend->targets.front(), target.get()) << "the frame reached the target the pass names";
    EXPECT_EQ(engine->frameNumber(), 1u);
    EXPECT_EQ(engine->diagnosticCount(), 0u);
}

/**
 * @brief A presenter that is NOT a window can be named by a frame (PresentTarget vs WindowPresentTarget).
 *
 * What a FRAME needs from the thing a picture is handed to is two verbs: the announced size and the present. That is
 * the whole of `PresentTarget`, and a presenter that has no window - an encoder, a network sink, a host recording its
 * own frames - implements exactly those, so the frame path never asks it about a native handle: the window's own two
 * questions (which handle, re-announce it) live on `WindowPresentTarget`, which a host that OWNS a window asks.
 *
 * A host that drives one pass itself is the shortest path to that: it hands its presenter over
 * (the internal single-pass helper) and the pass presents through it - no window, no device factory, no area.
 */
TEST(HeadlessBackendTest, APresenterThatIsNotAWindowIsNamedByTheFrameItsHostDrives)
{
    class RecordingSink : public PresentTarget {
      public:
        void resize(int width, int height) override
        {
            (void)width;
            (void)height;
            ++resizes;
        }

        PresentOutcome present() override
        {
            ++presents;
            return PresentOutcome::Presented;
        }

        int resizes  = 0;
        int presents = 0;
    };

    auto backend = vn::make_shared<HeadlessBackend>();
    auto scene   = vn::make_shared<Scene>();
    auto camera  = vn::make_shared<Camera>();
    camera->setAspect(16.0 / 9.0);
    vn::graphics::PassDesc pass_desc;
    pass_desc.camera = camera;
    RenderPass pass;
    vn::graphics::detail::PassNode::adopt(pass, std::move(pass_desc));

    RecordingSink sink;
    vn::graphics::detail::executeSinglePass(pass, scene.get(), backend.get(), &sink);

    EXPECT_EQ(backend->frames, 1) << "the pass handed the device the frame its host built";
    ASSERT_EQ(backend->present_targets.size(), 1u);
    EXPECT_EQ(backend->present_targets.front(), static_cast<PresentTarget*>(&sink)) << "the frame named the presenter it was given";
    EXPECT_EQ(sink.presents, 1) << "the driver's tail presented through it - there is no window in this path";
    EXPECT_EQ(sink.resizes, 0) << "a size comes from whoever owns the surface, not from the frame's tail";
}

/**
 * @brief A device that presents nothing answers "no presentation", and says nothing else.
 *
 * The machine-readable answer is what a host plans around (RenderDevice::createSurfaceTarget): it decides to draw
 * off-screen, or to bring up a device that can present - which is a HOST's decision, so the device does not spend
 * anybody's diagnostic budget on it. A window is not what a frame needs either: the same device is driven for
 * whole frames with the window it never got.
 */
TEST(HeadlessBackendTest, ADeviceThatPresentsNothingAnswersNoTargetSilently)
{
    auto backend = vn::make_shared<HeadlessBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);

    std::vector<RenderDiagnostic> reported;
    engine->setDiagnosticSink([&reported](const RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });

    int   marker = 0;
    const vn::windowing::NativeWindowHandle handle = testHandle(&marker);

    const SurfaceTargetResult answer = backend->createSurfaceTarget(handle);
    EXPECT_FALSE(answer.ok()) << "no window half to hand one out";
    EXPECT_FALSE(static_cast<bool>(answer));
    EXPECT_EQ(answer.status, SurfaceTargetStatus::NoPresentation);
    EXPECT_EQ(answer.target, nullptr) << "a refusal carries no target";
    EXPECT_EQ(engine->diagnosticCount(), 0u) << "a first-class state is answered, not reported";
    EXPECT_TRUE(reported.empty());

    ASSERT_TRUE(engine->initialize());
    engine->frame();
    EXPECT_EQ(backend->frames, 1) << "the frame is what the device is for: the window was never part of it";
    EXPECT_EQ(engine->diagnosticCount(), 0u);
}

/**
 * @brief A window that is already served is refused, with the reason, once.
 *
 * One window carries one live swapchain, so a device that already serves one answers the second ask with
 * WindowOccupied - and reports it, because a host that asked has to hear it rather than discover a picture that
 * never appears. It is an EPISODE: asking twice says it once, and the first ask says nothing at all.
 */
TEST(HeadlessBackendTest, AWindowAlreadyServedIsRefusedWithItsReasonOnce)
{
    auto backend = vn::make_shared<WindowedBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);

    std::vector<RenderDiagnostic> reported;
    engine->setDiagnosticSink([&reported](const RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });

    int                 first  = 0;
    int                 second = 0;
    const SurfaceTargetResult first_answer = backend->createSurfaceTarget(testHandle(&first));
    EXPECT_TRUE(first_answer.ok());
    EXPECT_EQ(first_answer.status, SurfaceTargetStatus::Ok);
    EXPECT_NE(first_answer.target, nullptr);
    EXPECT_EQ(backend->target_creations, 1);
    EXPECT_EQ(engine->diagnosticCount(), 0u) << "the first window is not an episode";

    const SurfaceTargetResult second_answer = backend->createSurfaceTarget(testHandle(&second));
    EXPECT_FALSE(second_answer.ok());
    EXPECT_EQ(second_answer.status, SurfaceTargetStatus::WindowOccupied);
    EXPECT_EQ(second_answer.target, nullptr) << "a refusal carries no target";
    ASSERT_EQ(engine->diagnosticCount(DiagnosticCategory::UnsupportedRequest), 1u);
    ASSERT_EQ(reported.size(), 1u);
    EXPECT_EQ(reported.front().severity, DiagnosticSeverity::Warning);
    EXPECT_EQ(backend->adopted_handle, testHandle(&first)) << "the window it already serves was left alone";

    const SurfaceTargetResult again = backend->createSurfaceTarget(testHandle(&second));
    EXPECT_FALSE(again.ok());
    EXPECT_EQ(again.status, SurfaceTargetStatus::WindowOccupied);
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::UnsupportedRequest), 1u) << "one report per episode, however often the same ask comes";
}

/**
 * @brief A target the host made on its device reaches it, unreported, and every frame presents through it.
 *
 * The complement that makes the cases above mean something: the device is not refusing "a window", it is answering
 * "no presentation" or "already occupied". Where it does present, the host asks it for the target of the window it
 * has, the AREA holds it, the size follows it, and every frame the engine runs names it and is presented through
 * it once.
 */
TEST(HeadlessBackendTest, ATargetTheHostMadeReachesTheFrameUnreported)
{
    auto backend = vn::make_shared<WindowedBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);

    auto  area   = engine->createArea(engine);
    int   marker = 0;
    const vn::windowing::NativeWindowHandle handle = testHandle(&marker);

    const SurfaceTargetResult answer = backend->createSurfaceTarget(handle);
    ASSERT_TRUE(answer.ok());
    EXPECT_EQ(answer.status, SurfaceTargetStatus::Ok);
    rptr<WindowPresentTarget> target = answer.target;
    ASSERT_NE(target, nullptr);
    area->bindTarget(target);
    area->resize(640, 480);

    const int creations_before_attach = backend->target_creations;
    ASSERT_TRUE(engine->initialize());

    EXPECT_EQ(backend->target_creations, creations_before_attach) << "the area held a target: the device was not asked for a second one";
    EXPECT_EQ(backend->adopted_handle, handle) << "the window was a creation input, not a later announcement";
    EXPECT_EQ(target->nativeHandle(), handle);
    // NOT YET: the swapchain follows the FRAME (design 2.12). An announcement is a number the area records; the frame
    // it is laid out on is what hands it to the target, at that frame's head.
    EXPECT_EQ(backend->resize_calls, 0) << "no frame has run: the window half is still the device's own size";
    EXPECT_EQ(engine->diagnosticCount(), 0u);
    EXPECT_TRUE(engine->capabilities().presentation) << "this device CAN present: the value says so";

    engine->frame();
    EXPECT_EQ(backend->resize_calls, 1) << "the first frame hands over the size it was laid out on";
    EXPECT_EQ(backend->last_width, 640);
    EXPECT_EQ(backend->last_height, 480);
    engine->frame();
    EXPECT_EQ(backend->resize_calls, 1) << "and a frame whose size did not change costs no device wait";
    EXPECT_EQ(backend->frames, 2);
    EXPECT_EQ(backend->presents, 2) << "one present per frame, through the area's target";
    ASSERT_EQ(backend->present_targets.size(), 2u);
    EXPECT_EQ(backend->present_targets.back(), target) << "the frame names the target the AREA holds";
}

/**
 * @brief A stopped engine unbinds the area's target, and leaves the device it borrowed alone.
 *
 * The target belongs to the DEVICE (see RenderDevice::createSurfaceTarget): what it hands out lives until that device
 * is destroyed or the area is unbound, and shutdown() is the unbinding - after it, the area names no object the
 * device may destroy, and nothing the host does afterwards can reach into one (a resize is the cheapest way to look).
 * The DEVICE itself is not shut down (see RenderDevice::initialize): it is borrowed, and another engine may still be
 * driving it.
 */
TEST(HeadlessBackendTest, AStoppedEngineUnbindsTheAreasTargetFirst)
{
    auto backend = vn::make_shared<WindowedBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);

    auto area = engine->createArea(engine);
    ASSERT_TRUE(engine->initialize());
    ASSERT_TRUE(area->hasTarget()) << "the engine asked its device for the area's window target";

    area->resize(320, 240);
    engine->frame(); // the frame is what hands the size to the window half (design 2.12)
    const int resize_calls_before = backend->resize_calls;
    ASSERT_EQ(resize_calls_before, 1) << "the area feeds the target while it is bound";

    engine->shutdown();

    EXPECT_FALSE(area->hasTarget()) << "the area does not name an object the device may destroy";
    area->resize(640, 480);
    engine->frame(); // ... and with no target there is nobody to hand it to
    EXPECT_EQ(backend->resize_calls, resize_calls_before) << "and a later resize does not reach the target";
    EXPECT_EQ(engine->areaWidth(), 640) << "the frame size is still the area's to announce: the device was never this engine's to take down";

    // Coming back is the documented path: a host that lost its device initializes again, and the engine asks its
    // device for a target again rather than resurrecting the object the area let go of. This double hands one window
    // out once (see createSurfaceTarget), so the second ask is refused - what the host does about that is its own
    // decision (SurfaceWindow asks its device at every attach).
    const int creations_before = backend->target_creations;
    EXPECT_TRUE(engine->initialize());
    EXPECT_EQ(backend->target_creations, creations_before + 1) << "the engine asks again instead of keeping the old one";
}

/**
 * @brief A re-announced window MOVES the target; the device (and what was compiled on it) stays.
 *
 * The platform recreating the native window (a reparent, a screen change) is the same area on a new handle: the
 * host announces it ON THE TARGET (WindowPresentTarget::setWindowHandle), which is what moves an established
 * session onto the new window - not a second target, and not a rebuilt device.
 */
TEST(HeadlessBackendTest, AReAnnouncedWindowMovesTheTargetAndTheDeviceStays)
{
    auto backend = vn::make_shared<WindowedBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    auto area = engine->createArea(engine);
    area->resize(320, 240);

    const auto pass = vn::test::applyPassForTest(engine, vn::graphics::PassDesc{}, 42);

    int first  = 0;
    int second = 0;
    const SurfaceTargetResult first_answer = backend->createSurfaceTarget(testHandle(&first));
    ASSERT_TRUE(first_answer.ok());
    area->bindTarget(first_answer.target);
    ASSERT_TRUE(backend->initialize()); // the creator brings the device up (RenderDevice::initialize)
    ASSERT_TRUE(engine->initialize());
    engine->frame();
    EXPECT_EQ(backend->presents, 1);

    // The window the platform shows now is another one: the same target is re-announced (rule 5 of the axis).
    area->target()->setWindowHandle(testHandle(&second));
    // The host re-attaches, and THE DEVICE IS THE HOST'S TO DRIVE (RenderDevice::initialize): bringing it up again
    // is what follows the re-announced window, and the engine - which only borrows it - attaches afterwards.
    ASSERT_TRUE(backend->initialize());
    ASSERT_TRUE(engine->initialize());
    engine->frame();

    EXPECT_EQ(backend->nativeHandle(), testHandle(&second)) << "the target moved onto the new window";
    EXPECT_EQ(backend->target_creations, 1) << "a re-announced window is not a second target";
    EXPECT_EQ(backend->presents, 2) << "the same device keeps presenting";
    EXPECT_EQ(backend->initializes, 2) << "the device was re-initialized, not replaced";
    EXPECT_EQ(engine->passCount(), 1u) << "what was registered on the device is still registered";
    EXPECT_EQ(engine->device(), backend.get()) << "the device identity: the same object, moved onto the new window";
    EXPECT_EQ(engine->diagnosticCount(), 0u);
}

/**
 * @brief ONE device serves several areas, one window each: the frames do not cross.
 *
 * Device : Target is 1 : N and Device : Engine is 1 : N (the cardinalities this axis settles), so what has to hold
 * is that nothing crosses: each area holds ITS target, each frame names the target of ITS area, and the device that
 * made both is one object. What a shared device then compiles once and uploads once is the real-device battery's
 * question (the plugin's content world moves onto the device later); this is the wiring beneath it.
 */
TEST(HeadlessBackendTest, OneDeviceServesSeveralAreasWithoutCrossingThem)
{
    auto device = vn::make_shared<FleetBackend>();
    ASSERT_TRUE(device->initialize()) << "the device's CREATOR brings it up (RenderDevice::initialize)";

    auto engine_a = vn::make_shared<RenderEngine>();
    auto engine_b = vn::make_shared<RenderEngine>();
    engine_a->setDevice(device);
    engine_b->setDevice(device);

    auto area_a = engine_a->createArea(engine_a);
    auto area_b = engine_b->createArea(engine_b);

    int handle_a = 0;
    int handle_b = 0;
    const SurfaceTargetResult answer_a = device->createSurfaceTarget(testHandle(&handle_a));
    const SurfaceTargetResult answer_b = device->createSurfaceTarget(testHandle(&handle_b));
    ASSERT_TRUE(answer_a.ok());
    ASSERT_TRUE(answer_b.ok());
    area_a->bindTarget(answer_a.target);
    area_b->bindTarget(answer_b.target);
    ASSERT_NE(area_a->target(), nullptr);
    ASSERT_NE(area_b->target(), nullptr);
    EXPECT_NE(area_a->target(), area_b->target()) << "one target per window, both made by the same device";

    ASSERT_TRUE(engine_a->initialize());
    ASSERT_TRUE(engine_b->initialize());
    area_a->resize(320, 200);
    area_b->resize(640, 400);

    engine_a->frame();
    engine_b->frame();

    EXPECT_EQ(device->targets.size(), 2u) << "the device made both targets and owns them (Device : Target = 1 : N)";
    ASSERT_EQ(device->present_targets.size(), 2u);
    EXPECT_EQ(device->present_targets[0], area_a->target()) << "each frame resolves to ITS area's target";
    EXPECT_EQ(device->present_targets[1], area_b->target());
    EXPECT_EQ(device->targets[0]->width_, 320);
    EXPECT_EQ(device->targets[1]->width_, 640) << "and each target followed the size of its own area";
    EXPECT_EQ(device->targets[0]->presents, 1);
    EXPECT_EQ(device->targets[1]->presents, 1);
    EXPECT_EQ(engine_a->diagnosticCount() + engine_b->diagnosticCount(), 0u);
}

/**
 * @brief The engine asks the device for a target only when the area holds none - never over a host's.
 *
 * A host that bound the target of its window is not overridden by the frame path, and the window it bound is what
 * the session comes up on, however late that announcement was made (the window comes first: an application opens
 * its window and then picks what renders into it).
 */
TEST(HeadlessBackendTest, TheEngineForwardsAContentReleaseToItsDevice)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto device = vn::make_shared<HeadlessBackend>();
    engine->setDevice(device);

    const auto program = vn::make_shared<ShaderProgram>();
    engine->releaseContent(*program);
    EXPECT_EQ(device->released, 1U) << "the engine's entry is the device's entry, not a second cache";
    EXPECT_EQ(device->last_released, program.get());

    const auto geometry = vn::make_shared<Geometry>();
    engine->releaseContent(*geometry);
    EXPECT_EQ(device->released, 2U) << "the typed geometry overload forwards its own kind";
    EXPECT_EQ(device->last_released, geometry.get());

    const auto texture = vn::make_shared<Texture2D>(1, 1, vn::imaging::PixelFormat::Rgba8Unorm);
    engine->releaseContent(*texture);
    EXPECT_EQ(device->released, 3U) << "the typed texture overload forwards its own kind";
    EXPECT_EQ(device->last_released, texture.get());

    // No device means no GPU residency to release: the engine accepts the call as a no-op.
    auto detached = vn::make_shared<RenderEngine>();
    detached->releaseContent(*program);
    EXPECT_EQ(device->released, 3U);
}

TEST(HeadlessBackendTest, TheDeviceIsAskedForItsOwnTargetOnlyWhenTheAreaHoldsNone)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto area   = engine->createArea(engine);
    area->resize(800, 600);

    auto backend = vn::make_shared<WindowedBackend>();
    engine->setDevice(backend);

    int first  = 0;
    int second = 0;
    const SurfaceTargetResult first_answer = backend->createSurfaceTarget(testHandle(&first));
    ASSERT_TRUE(first_answer.ok());
    area->bindTarget(first_answer.target);
    ASSERT_NE(area->target(), nullptr);
    area->target()->setWindowHandle(testHandle(&second)); // the host follows a window the platform recreated before the attach

    ASSERT_TRUE(engine->initialize());
    EXPECT_EQ(backend->target_creations, 1) << "the area held a target: the device was not asked for another";
    EXPECT_EQ(backend->nativeHandle(), testHandle(&second)) << "the attach hands over what the TARGET says now, never a copy of the engine's";
    // Whatever target the frame ends up naming gets the size the frame was laid out on, at its head (design 2.12).
    engine->frame();
    EXPECT_EQ(backend->last_width, 800);
    EXPECT_EQ(backend->last_height, 600);
}
