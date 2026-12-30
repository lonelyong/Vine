/**
 * @brief M5's acceptance: a frame that names a HOST window is drawn into its swapchain and the platform accepts it.
 *
 * What this pins:
 *   - `DeviceDesc{Handle, window}` plus `createSurfaceTarget` is the SDK's window path: the target exists before
 *     `initialize()` (a Vulkan surface is a creation input), and `capabilities().presentation` says so;
 *   - `executeFrame(frame, target)` draws a pass whose `target` is null into the acquired swapchain image and returns
 *     `Presented`; a later frame after `resize()` presents again (the swapchain follows the surface);
 *   - the WINDOW's pixels are what the frame drew: after the present, the test reads the window back through the
 *     host-window instrument `tests/test_vk/TestHostWindow.hpp`: an `XGetImage` on X11 and a `PrintWindow` /
 *     `PW_RENDERFULLCONTENT` compositor read on Win32, with that file's platform traps (P87-P89) in one home - and
 *     compares the centre with the triangle's colour. The vk backend never sees the instrument;
 *   - a WINDOW FRAME's passes load and clear by ONE rule (see AttachmentPolicy): a later pass keeps what an earlier
 *     one drew unless it resets the dimension - a later pass' colour clear CLEARS, nothing is refused - while the
 *     frame's FIRST pass clears both attachments whatever it states, because the acquired image holds nothing a
 *     pass may keep (`ALaterWindowPassKeepsOrResetsTheColourByItsOwnPolicy`).
 *
 * The cases skip when there is no Vulkan device, no desktop to create a window on, or no window instrument (a Linux
 * build without the xcb development package; the backend itself opens `libxcb.so.1` with dlopen and never links it).
 * Both platforms run the same assertions: the colours below are chosen so each one survives the window's own byte
 * order.
 */

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string_view>
#include <thread>
#include <vector>

#include <vine/Buffer.hpp>
#include <vine/String.hpp>
#include <vine/backend_vk/internal/Device.hpp>
#include <vine/backend_vk/internal/WindowTarget.hpp>
#include <vine/graphics/CameraSnapshot.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/FrameReport.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Primitive.hpp>
#include <vine/graphics/RenderBackendRegistry.hpp>
#include <vine/graphics/DrawItem.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/RenderDiagnostic.hpp>
#include <vine/graphics/ShaderProgram.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/windowing/NativeWindowHandle.hpp>

#include "PlanTestSupport.hpp"

// THE MEASURING INSTRUMENT, in one home. The host-window fixture is header-only and already carries the platform
// facts: an `XGetImage` through the xcb connection on X11, and on Win32 a `PrintWindow` `PW_RENDERFULLCONTENT`
// compositor read that pumps the thread's messages and waits for a composition pass (DwmFlush). It needs the xcb
// development package on Linux, so a build without it has no instrument and the window cases skip.
#if defined(_WIN32) || defined(VN_TEST_HAVE_XCB)
#    define VN_TEST_HAVE_WINDOW_INSTRUMENT 1
#    include "TestHostWindow.hpp"
#endif

using vn::Colorf;
using vn::sptr;
using vn::String;
using vn::graphics::AttachmentPolicy;
using vn::graphics::CameraSnapshot;
using vn::graphics::DeviceDesc;
using vn::graphics::DevicePresentation;
using vn::graphics::DrawItem;
using vn::graphics::DrawKind;
using vn::graphics::DrawPacket;
using vn::graphics::FrameDescription;
using vn::graphics::Geometry;
using vn::graphics::PassDraw;
using vn::graphics::PrepareReport;
using vn::graphics::PresentOutcome;
using vn::graphics::Primitive;
using vn::graphics::RenderBackendRegistry;
using vn::graphics::RenderTarget;
using vn::graphics::ShaderProgram;
using vn::graphics::ShaderStage;
using vn::graphics::ShaderStageType;
using vn::graphics::SurfaceTargetResult;
using vn::graphics::SurfaceTargetStatus;
using vn::graphics::Topology;

namespace
{

#if defined(VN_TEST_HAVE_WINDOW_INSTRUMENT)

/**
 * @brief The tagged handle of a window the fixture created.
 *
 * @details
 * - The fixture creates its window with the platform's own API (xcb on X11, USER32 on Win32), so the tag is a BUILD
 *   fact: the backend is told which library may interpret the handle, which is what `NativeWindowHandle` exists for.
 *
 * @param window The fixture's window.
 * @return `window.handle()` tagged with the API that created it (`isValid()` false when there is no window).
 */
vn::windowing::NativeWindowHandle testHandle(const TestHostWindow& window)
{
    if (window.handle() == nullptr) {
        return {};
    }
#if defined(_WIN32)
    return vn::windowing::NativeWindowHandle{ window.handle(), vn::windowing::NativeApi::Win32 };
#else
    return vn::windowing::NativeWindowHandle{ window.handle(), vn::windowing::NativeApi::Xcb };
#endif
}

constexpr int kWindowWidth  = 128;
constexpr int kWindowHeight = 96;

/**
 * @brief Paints the whole window white WITHOUT the backend: the instrument check that runs before a frame.
 *
 * @details
 * - X11 fills a rectangle through a GC on the test's own connection; Win32 fills through GDI, the same call the
 *   fixture's own case makes.
 * - WHITE is one of the three colours this file uses, and it is deliberately one whose red and blue bytes are
 *   equal: a Win32 read hands back the surface's own order (blue-green-red for a GDI window, the swapchain's for
 *   a Vulkan one), so a symmetric colour reads the same either way.
 * - A desktop that cannot show the test this fill cannot show it a presented frame either, which is what makes
 *   the result a SKIP condition rather than a failure.
 */
void paintInstrument(TestDisplay& display, TestHostWindow& window)
{
#if defined(_WIN32)
    (void)display;
    const HWND painted = static_cast<HWND>(window.handle());
    const HDC  dc      = GetDC(painted);
    if (dc == nullptr) {
        return;
    }
    const HBRUSH  brush    = CreateSolidBrush(RGB(255, 255, 255));
    const HGDIOBJ previous = SelectObject(dc, brush);
    RECT          client{};
    GetClientRect(painted, &client);
    FillRect(dc, &client, brush);
    SelectObject(dc, previous);
    DeleteObject(brush);
    ReleaseDC(painted, dc);
    GdiFlush();
#else
    const auto           painted  = static_cast<xcb_window_t>(reinterpret_cast<std::uintptr_t>(window.handle()));
    const xcb_gcontext_t gc       = xcb_generate_id(display.connection());
    const std::uint32_t  mask     = XCB_GC_FOREGROUND;
    const std::uint32_t  values[] = { 0x00FFFFFFU };
    xcb_create_gc(display.connection(), gc, painted, mask, values);
    const xcb_rectangle_t rectangle{ 0, 0, static_cast<std::uint16_t>(kWindowWidth), static_cast<std::uint16_t>(kWindowHeight) };
    xcb_poly_fill_rectangle(display.connection(), painted, gc, 1, &rectangle);
    xcb_free_gc(display.connection(), gc);
    xcb_flush(display.connection());
#endif
}

/// @brief The M4/M5 content ABI: camera push, draw block, and a fragment writing one colour.
constexpr const char8_t* kVertexStage = u8R"(
#version 450
layout(location = 0) in vec3 in_position;
layout(push_constant) uniform PushConstants
{
    mat4 projection;
    mat4 modelView;
} vn_pc;
void main()
{
    gl_Position = vn_pc.projection * vn_pc.modelView * vec4(in_position, 1.0);
}
)";

constexpr const char8_t* kGreenFragment = u8R"(
#version 450
layout(location = 0) out vec4 out_color;
void main()
{
    out_color = vec4(0.0, 1.0, 0.0, 1.0);
}
)";

[[nodiscard]] sptr<ShaderProgram> makeProgram()
{
    auto program = vn::make_shared<ShaderProgram>();
    program->setName(u8"vk_m5_window");
    program->addStage(ShaderStage{ ShaderStageType::Vertex, String(kVertexStage), String(u8"main") });
    program->addStage(ShaderStage{ ShaderStageType::Fragment, String(kGreenFragment), String(u8"main") });
    return program;
}

[[nodiscard]] sptr<Geometry> makeTriangle()
{
    std::vector<float> positions{
        -0.75F, -0.75F, 0.5F,
        0.75F,  -0.75F, 0.5F,
        0.0F,   0.75F,  0.5F,
    };
    std::vector<std::uint32_t> indices{ 0U, 1U, 2U };

    auto geometry = vn::make_shared<Geometry>();
    geometry->setPositions(vn::make_shared<vn::Buffer<float>>(std::move(positions)));

    Primitive primitive;
    primitive.topology = Topology::Triangles;
    primitive.indices  = Primitive::IndexSpan::whole(vn::make_shared<vn::Buffer<std::uint32_t>>(std::move(indices)));
    geometry->clearPrimitives();
    geometry->addPrimitive(primitive);
    geometry->bumpRevision();
    return geometry;
}

CameraSnapshot identityCamera()
{
    CameraSnapshot camera;
    camera.present    = true;
    camera.view       = vn::math::Mat4d{};
    camera.projection = vn::math::Mat4d{};
    camera.eye        = vn::math::Vec3d( 0.0, 0.0, 0.0 );
    return camera;
}

/**
 * @brief A frame with ONE window pass (target null) that clears MAGENTA and draws the green triangle.
 *
 * @details
 * - The clear is magenta rather than the old red for one reason: it has to be told apart from the triangle's green
 *   on a Win32 read that hands the surface's own byte order back, and magenta (red and blue loud, green quiet) is
 *   the same under either order while red is not.
 * - It is also not the colour a window shows on its own (black on X11, the class background on Win32), so a corner
 *   that reads magenta is the PASS' clear and not an untouched window.
 *
 * @param clear The pass' clear colour; magenta by default, and a two-window case passes its own so the windows
 *              carry pictures that cannot be confused (see TwoWindowsOnOneDeviceKeepTheirOwnPictures).
 */
FrameDescription windowFrame(Colorf clear = Colorf(1.0F, 0.0F, 1.0F, 1.0F))
{
    const sptr<ShaderProgram> program  = makeProgram();
    const sptr<Geometry>      geometry = makeTriangle();

    DrawItem command(geometry, nullptr, vn::math::Mat4d{});
    command.program             = program;
    command.program_description = program->description();

    auto commands = std::make_shared<std::vector<DrawItem>>();
    commands->push_back(std::move(command));

    DrawPacket draw;
    draw.kind     = DrawKind::Scene;
    draw.view.camera   = identityCamera();
    draw.commands = commands;

    FrameDescription frame;
    FrameDescription::Pass entry;
    entry.pass = vn::test::framePassForTest();
    PassDraw pass;
    pass.target       = nullptr; // the window
    pass.attachment_policy        = AttachmentPolicy{};
    pass.attachment_policy->color = clear;
    pass.packets.push_back(std::move(draw));
    entry.draw = std::move(pass);
    frame.passes.push_back(std::move(entry));
    return frame;
}

/**
 * @brief Runs @p frame until it presents (a freshly created swapchain's first acquires may answer Lost while the surface settles), or answers the last
 *   outcome after @p attempts frames.
 */
[[nodiscard]] PresentOutcome presentUntilReady(vn::graphics::RenderBackend& backend, const FrameDescription& frame, vn::rptr<vn::graphics::WindowPresentTarget> target, int attempts)
{
    PresentOutcome outcome = PresentOutcome::Lost;
    for (int attempt = 0; attempt < attempts; ++attempt) {
        outcome = backend.executeFrame(frame, target);
        if (outcome == PresentOutcome::Presented) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    return outcome;
}

#endif // VN_TEST_HAVE_WINDOW_INSTRUMENT

} // namespace

TEST(VkWindowPresentTest, AWindowFrameIsDrawnAndPresented)
{
#if !defined(VN_TEST_HAVE_WINDOW_INSTRUMENT)
    GTEST_SKIP() << "this build has no window instrument (the xcb development package is missing)";
#else
    TestDisplay display;
    if (!display.open()) {
        GTEST_SKIP() << display.skipReason();
    }
    TestHostWindow window(display, kWindowWidth, kWindowHeight);
    if (window.handle() == nullptr) {
        GTEST_SKIP() << "a host window could not be created on this desktop";
    }
    ASSERT_TRUE(window.wasViewableAtCreation()) << "the fixture waits for a viewable window before a case presents anything";

    // INSTRUMENT CHECK: paint the window white with plain GDI / X and read it back. A desktop that cannot show the
    // test this fill cannot show it a presented frame either, so that answer makes the pixel half UNMEASURED rather
    // than failed - the present outcome, the device-loss flag and validation still judge the frame.
    paintInstrument(display, window);
    const std::array<std::uint8_t, 3> instrument = window.waitForPixel(
        kWindowWidth / 2,
        kWindowHeight / 2,
        [](const std::array<std::uint8_t, 3>& pixel) { return pixel[0] > 200 && pixel[1] > 200 && pixel[2] > 200; },
        std::chrono::milliseconds{ 1000 });
    const bool can_read_pixels =
        window.readError() == 0 && instrument[0] > 200 && instrument[1] > 200 && instrument[2] > 200;

    const DeviceDesc desc{ DevicePresentation::Handle, testHandle(window) };
    auto             backend = RenderBackendRegistry::instance().create(u8"vk", desc);
    ASSERT_NE(backend, nullptr) << "the factory did not answer the vk backend";

    // THE SDK'S FLOW: the window is a CREATION input, so the target is asked for before initialize().
    const SurfaceTargetResult answer = backend->createSurfaceTarget(testHandle(window));
    ASSERT_TRUE(answer.ok()) << "createSurfaceTarget answered " << static_cast<int>(answer.status);
    EXPECT_EQ(answer.status, SurfaceTargetStatus::Ok);
    vn::rptr<vn::graphics::WindowPresentTarget> target = answer.target;

    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    ASSERT_TRUE(backend->capabilities().presentation) << "a Handle device that came up must present";
    EXPECT_EQ(target->nativeHandle(), testHandle(window)) << "the target did not stay on the host window";

    // FRAME 1: one window pass, presented.
    EXPECT_EQ(backend->executeFrame(windowFrame(), target), PresentOutcome::Presented);

    // A HEALTHY PRESENT IS NOT A LOSS: the classification only fires on `VK_ERROR_DEVICE_LOST` (see
    // WindowTarget::deviceLost and DeviceCore::noteDeviceLost), so a presented frame leaves the flag clear - which is what
    // keeps `initialized()` true for the next frame.
    auto* window_target = dynamic_cast<vn::backend_vk::WindowTarget*>(target);
    ASSERT_NE(window_target, nullptr);
    EXPECT_FALSE(window_target->deviceLost());
    EXPECT_TRUE(backend->initialized()) << "a frame that presented must leave the session up";

    // THE WINDOW'S PIXELS, read by the TEST: the triangle covers the centre and the corner keeps the clear. Both are
    // asked for as PURE colours whose red and blue bytes are equal (see windowFrame), so the assertion holds under
    // either byte order a platform hands back. A window system that cannot show its own painted pixels (the
    // instrument check above) makes this half UNMEASURED, not failed.
    if (!can_read_pixels) {
        std::fprintf(stderr,
                     "[window test] the window instrument reads rgb=%u,%u,%u for a plain white fill; the pixel half is skipped\n",
                     static_cast<unsigned>(instrument[0]),
                     static_cast<unsigned>(instrument[1]),
                     static_cast<unsigned>(instrument[2]));
    }
    else {
        const auto magenta = [](const std::array<std::uint8_t, 3>& pixel) { return pixel[0] > 200 && pixel[1] < 40 && pixel[2] > 200; };
        const auto green   = [](const std::array<std::uint8_t, 3>& pixel) { return pixel[0] < 40 && pixel[1] > 200 && pixel[2] < 40; };
        const std::array<std::uint8_t, 3> centre =
            window.waitForPixel(kWindowWidth / 2, kWindowHeight / 2, green, std::chrono::milliseconds{ 1000 });
        const std::array<std::uint8_t, 3> corner = window.waitForPixel(2, 2, magenta, std::chrono::milliseconds{ 1000 });
        // The CLEAR is magenta everywhere the triangle is not, and the FRAGMENT green inside it: that separates "the
        // present is readable" from "the draw is missing" with one picture.
        EXPECT_TRUE(green(centre)) << "the triangle's green did not reach the window's centre pixel (rgb = " << static_cast<unsigned>(centre[0]) << ", " << static_cast<unsigned>(centre[1]) << ", " << static_cast<unsigned>(centre[2]) << ")";
        EXPECT_TRUE(magenta(corner)) << "the window's corner is not the pass' clear (rgb = " << static_cast<unsigned>(corner[0]) << ", " << static_cast<unsigned>(corner[1]) << ", " << static_cast<unsigned>(corner[2]) << ")";

        // A STORE OF `DontCare` ON THE PRESENTED IMAGE IS NOT HONOURED: `WindowTarget::beginPass` forces `Store` for
        // the window's one colour attachment, because `DontCare` would discard the picture the compositor is about to
        // read. The pass states the worst pair (see `AttachmentPolicy::color_ops`) and the corner is still the clear.
        FrameDescription discarded = windowFrame();
        ASSERT_TRUE(discarded.passes.front().draw.has_value());
        ASSERT_TRUE(discarded.passes.front().draw->attachment_policy.has_value());
        discarded.passes.front().draw->attachment_policy->color_ops = {
            vn::graphics::AttachmentOps{ vn::graphics::LoadOp::Clear, vn::graphics::StoreOp::DontCare }
        };
        EXPECT_EQ(backend->executeFrame(discarded, target), PresentOutcome::Presented);
        const std::array<std::uint8_t, 3> kept = window.waitForPixel(2, 2, magenta, std::chrono::milliseconds{ 1000 });
        EXPECT_TRUE(magenta(kept)) << "a DontCare store discarded the presented image (rgb = " << static_cast<unsigned>(kept[0]) << ", " << static_cast<unsigned>(kept[1]) << ", " << static_cast<unsigned>(kept[2]) << ")";
    }

    // PREPARING A WINDOW FRAME touches neither the swapchain nor the queue: it is counted, it builds what the frame
    // would need, and nothing is acquired or presented (see RenderFrameExecutor::prepareFrame, P11). The pass builds
    // against the swapchain that already exists - preparing must not create one.
    const PrepareReport prepared = backend->prepareFrame(windowFrame(), target);
    EXPECT_TRUE(prepared.prepared()) << "outcome " << static_cast<int>(prepared.outcome);
    EXPECT_EQ(prepared.passes, 1U);
    EXPECT_EQ(prepared.draw_packets, 1U);

    // A SECOND ASK for the same window is refused: one live swapchain per window.
    const SurfaceTargetResult again = backend->createSurfaceTarget(testHandle(window));
    EXPECT_FALSE(again.ok());
    EXPECT_EQ(again.status, SurfaceTargetStatus::WindowOccupied);
    EXPECT_EQ(again.target, nullptr) << "a refusal carries no target";

    // EVERY SWAPCHAIN IMAGE IS REUSED EVENTUALLY, and the layout it starts a pass in is THAT IMAGE's fact - PRESENT_SRC
    // once it was presented, UNDEFINED before. Presenting more frames than the swapchain has images forces the
    // presentation engine to hand one back, so a recorder that assumed "undefined on every acquire" would state the
    // wrong old layout here and the validation layer would report it (dynamic rendering states the attachments, so
    // nothing else catches the mistake). See WindowTarget::beginPass.
    for (int frame = 0; frame < 6; ++frame) {
        ASSERT_EQ(backend->executeFrame(windowFrame(), target), PresentOutcome::Presented) << "frame " << frame;
    }

    // RESIZE: another frame still presents (the swapchain follows the surface).
    target->resize(kWindowWidth, kWindowHeight);
    EXPECT_EQ(backend->executeFrame(windowFrame(), target), PresentOutcome::Presented);

    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U)
        << "validation reported something on the window path";

    backend->shutdown();
#endif
}

TEST(VkWindowPresentTest, ALaterWindowPassKeepsOrResetsTheColourByItsOwnPolicy)
{
#if !defined(VN_TEST_HAVE_WINDOW_INSTRUMENT)
    GTEST_SKIP() << "this build has no window instrument (the xcb development package is missing)";
#else
    // THE WINDOW'S LOAD RULE (see AttachmentPolicy): ONE rule answers both target kinds, and the only input that
    // differs is "does the set already hold a picture a pass may keep". On a window that input is the FRAME's own
    // answer - the acquired image holds nothing until the frame's first window pass writes it - so the three blocks
    // below pin the three answers a host can meet:
    //   1. a LATER pass that resets only the depth keeps the colour an earlier pass drew;
    //   2. a LATER pass that states a colour clear CLEARS the image (a stated dimension is not a refusal);
    //   3. a FIRST pass that states "keep the colour" still clears it, because the acquired image's content belongs
    //      to the presentation engine and not to the host.
    TestDisplay display;
    if (!display.open()) {
        GTEST_SKIP() << display.skipReason();
    }
    TestHostWindow window(display, kWindowWidth, kWindowHeight);
    if (window.handle() == nullptr) {
        GTEST_SKIP() << "a host window could not be created on this desktop";
    }
    ASSERT_TRUE(window.wasViewableAtCreation()) << "the fixture waits for a viewable window before a case presents anything";

    // THE INSTRUMENT CHECK, and here it gates the WHOLE case: every assertion below is a window pixel.
    paintInstrument(display, window);
    const std::array<std::uint8_t, 3> instrument = window.waitForPixel(
        kWindowWidth / 2,
        kWindowHeight / 2,
        [](const std::array<std::uint8_t, 3>& pixel) { return pixel[0] > 200 && pixel[1] > 200 && pixel[2] > 200; },
        std::chrono::milliseconds{ 1000 });
    if (window.readError() != 0 || instrument[0] <= 200 || instrument[1] <= 200 || instrument[2] <= 200) {
        GTEST_SKIP() << "the window instrument reads rgb=" << static_cast<unsigned>(instrument[0]) << "," << static_cast<unsigned>(instrument[1])
                     << "," << static_cast<unsigned>(instrument[2]) << " for a plain white fill";
    }

    const DeviceDesc desc{ DevicePresentation::Handle, testHandle(window) };
    auto             backend = RenderBackendRegistry::instance().create(u8"vk", desc);
    ASSERT_NE(backend, nullptr) << "the factory did not answer the vk backend";

    const SurfaceTargetResult answer = backend->createSurfaceTarget(testHandle(window));
    ASSERT_TRUE(answer.ok()) << "createSurfaceTarget answered " << static_cast<int>(answer.status);
    ASSERT_EQ(answer.status, SurfaceTargetStatus::Ok);
    vn::rptr<vn::graphics::WindowPresentTarget> target = answer.target;
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    // The colours keep red and blue equal where they must be told apart (see windowFrame), so a read that hands back
    // the surface's own byte order reads the same answer either way.
    const Colorf magenta(1.0F, 0.0F, 1.0F, 1.0F);
    const Colorf white(1.0F, 1.0F, 1.0F, 1.0F);

    const sptr<ShaderProgram> program  = makeProgram();
    const sptr<Geometry>      geometry = makeTriangle();
    auto                               commands = std::make_shared<std::vector<DrawItem>>();
    DrawItem                           command(geometry, nullptr, vn::math::Mat4d{});
    command.program             = program;
    command.program_description = program->description();
    commands->push_back(std::move(command));

    DrawPacket draw;
    draw.kind        = DrawKind::Scene;
    draw.view.camera = identityCamera();
    draw.commands    = commands;

    // TWO PASSES ARE TWO IDENTITIES: a backend keys per-pass retained state by the object (see
    // ADepthOnlyClearKeepsTheDrawnPicture), so each role below owns its own.
    const sptr<vn::graphics::RenderPass> painting = vn::make_shared<vn::graphics::RenderPass>();
    const sptr<vn::graphics::RenderPass> overlay = vn::make_shared<vn::graphics::RenderPass>();

    const auto add_pass = [&](std::vector<FrameDescription::Pass>& passes,
                              const vn::graphics::RenderPass*     identity,
                              int                                 order,
                              std::optional<AttachmentPolicy>     policy,
                              bool                                with_draw) {
        FrameDescription::Pass entry;
        entry.pass  = identity;
        entry.order = order;
        PassDraw pass;
        pass.target            = nullptr; // the window
        pass.attachment_policy = std::move(policy);
        if (with_draw) {
            pass.packets.push_back(draw);
        }
        entry.draw = std::move(pass);
        passes.push_back(std::move(entry));
    };

    const auto magenta_pixels = [](const std::array<std::uint8_t, 3>& pixel) { return pixel[0] > 200 && pixel[1] < 40 && pixel[2] > 200; };
    const auto green_pixels   = [](const std::array<std::uint8_t, 3>& pixel) { return pixel[0] < 40 && pixel[1] > 200 && pixel[2] < 40; };
    const auto white_pixels   = [](const std::array<std::uint8_t, 3>& pixel) { return pixel[0] > 200 && pixel[1] > 200 && pixel[2] > 200; };
    const auto black_pixels   = [](const std::array<std::uint8_t, 3>& pixel) { return pixel[0] < 40 && pixel[1] < 40 && pixel[2] < 40; };

    // BLOCK 1: a LATER pass that resets only the depth keeps the picture (the HUD's own clear).
    FrameDescription kept;
    add_pass(kept.passes, painting.get(), 0, AttachmentPolicy{ magenta, true }, true);
    add_pass(kept.passes, overlay.get(), 1, AttachmentPolicy::depthOnly(), false);
    EXPECT_EQ(presentUntilReady(*backend, kept, target, 8), PresentOutcome::Presented);
    const std::array<std::uint8_t, 3> kept_centre =
        window.waitForPixel(kWindowWidth / 2, kWindowHeight / 2, green_pixels, std::chrono::milliseconds{ 1000 });
    const std::array<std::uint8_t, 3> kept_corner = window.waitForPixel(2, 2, magenta_pixels, std::chrono::milliseconds{ 1000 });
    EXPECT_TRUE(green_pixels(kept_centre)) << "the triangle's green did not reach the window's centre pixel (rgb = " << static_cast<unsigned>(kept_centre[0])
                                           << ", " << static_cast<unsigned>(kept_centre[1]) << ", " << static_cast<unsigned>(kept_centre[2]) << ")";
    EXPECT_TRUE(magenta_pixels(kept_corner)) << "a later depth-only pass cleared the colour an earlier pass drew (rgb = "
                                             << static_cast<unsigned>(kept_corner[0]) << ", " << static_cast<unsigned>(kept_corner[1]) << ", "
                                             << static_cast<unsigned>(kept_corner[2]) << ")";

    // BLOCK 2: a LATER pass that states a COLOUR clear clears the image. Presented more times than the swapchain has
    // images, so EVERY image holds this picture when block 3 runs - that is what makes block 3's answer exact on a
    // machine whose presentation engine hands the images back in any order.
    for (int frame = 0; frame < 6; ++frame) {
        FrameDescription reset;
        add_pass(reset.passes, painting.get(), 0, AttachmentPolicy{ magenta, true }, true);
        add_pass(reset.passes, overlay.get(), 1, AttachmentPolicy{ white, true }, false);
        ASSERT_EQ(backend->executeFrame(reset, target), PresentOutcome::Presented) << "frame " << frame;
    }
    const std::array<std::uint8_t, 3> reset_centre =
        window.waitForPixel(kWindowWidth / 2, kWindowHeight / 2, white_pixels, std::chrono::milliseconds{ 1000 });
    const std::array<std::uint8_t, 3> reset_corner = window.waitForPixel(2, 2, white_pixels, std::chrono::milliseconds{ 1000 });
    EXPECT_TRUE(white_pixels(reset_centre)) << "a later pass' colour clear did not erase the triangle drawn before it (rgb = "
                                            << static_cast<unsigned>(reset_centre[0]) << ", " << static_cast<unsigned>(reset_centre[1]) << ", "
                                            << static_cast<unsigned>(reset_centre[2]) << ")";
    EXPECT_TRUE(white_pixels(reset_corner)) << "a later pass' colour clear did not reach the window's corner (rgb = "
                                            << static_cast<unsigned>(reset_corner[0]) << ", " << static_cast<unsigned>(reset_corner[1]) << ", "
                                            << static_cast<unsigned>(reset_corner[2]) << ")";

    // BLOCK 3: the FIRST window pass has nothing it may keep, so it clears the colour WHATEVER it states - and this
    // pass states "keep the colour" on purpose. Every swapchain image holds block 2's white, so a corner that is NOT
    // white is the proof that the acquired image was not loaded.
    AttachmentPolicy keep_the_colour;
    keep_the_colour.clear_color = false; // "keep the colour" - which a first window pass cannot honour
    keep_the_colour.clear_depth = true;
    keep_the_colour.color       = Colorf(0.0F, 0.0F, 0.0F, 1.0F);
    FrameDescription first;
    add_pass(first.passes, painting.get(), 0, keep_the_colour, true);
    EXPECT_EQ(backend->executeFrame(first, target), PresentOutcome::Presented);
    const std::array<std::uint8_t, 3> first_centre =
        window.waitForPixel(kWindowWidth / 2, kWindowHeight / 2, green_pixels, std::chrono::milliseconds{ 1000 });
    const std::array<std::uint8_t, 3> first_corner = window.waitForPixel(2, 2, black_pixels, std::chrono::milliseconds{ 1000 });
    EXPECT_TRUE(green_pixels(first_centre)) << "the triangle's green did not reach the window's centre pixel (rgb = "
                                            << static_cast<unsigned>(first_centre[0]) << ", " << static_cast<unsigned>(first_centre[1]) << ", "
                                            << static_cast<unsigned>(first_centre[2]) << ")";
    EXPECT_TRUE(black_pixels(first_corner)) << "the frame's FIRST window pass KEPT the acquired image's colour (rgb = "
                                            << static_cast<unsigned>(first_corner[0]) << ", " << static_cast<unsigned>(first_corner[1]) << ", "
                                            << static_cast<unsigned>(first_corner[2]) << "); that image holds nothing a pass may keep";

    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U)
        << "validation reported something on the window path (a later colour clear is valid)";

    backend->shutdown();
#endif
}

TEST(VkWindowPresentTest, AFrameWhoseSubmitIsRefusedAnswersLostAndTheNextOnePresents)
{
#if !defined(VN_TEST_HAVE_WINDOW_INSTRUMENT)
    GTEST_SKIP() << "this build has no window instrument (the xcb development package is missing)";
#else
    // ONE FAILED WINDOW FRAME ANSWERS TWO FACTS, AND BOTH ARE PINNED HERE:
    // - the ACQUIRED IMAGE GOES BACK (see `FrameRecording::giveBackWindowImage`): a frame that dies after
    //   `vkAcquireNextImageKHR` - here the queue refuses the submit - hands it back through `WindowTarget::abandonFrame`,
    //   and the NEXT frame has to acquire again. That acquire hands `vkAcquireNextImageKHR` an UNSIGNALLED semaphore
    //   (VUID-vkAcquireNextImageKHR-semaphore-01286), which is why the chain - and the acquire semaphore with it - is
    //   rebuilt: the abandoned acquire's signal was never consumed by a submit.
    // - the ANSWER IS `Lost`, not `Skipped` (see `PresentOutcome`): there was a surface and the picture did not reach
    //   it, and that is the one answer the host acts on - the engine re-announces the size so the swapchain is
    //   rebuilt, and the surface logs the lost picture once. The give-back clears the HOLD, never the promise, which
    //   is what keeps this reachable; the assertion used to read `Skipped`, which is the defect this case pins.
    TestDisplay display;
    if (!display.open()) {
        GTEST_SKIP() << display.skipReason();
    }
    TestHostWindow window(display, kWindowWidth, kWindowHeight);
    if (window.handle() == nullptr) {
        GTEST_SKIP() << "a host window could not be created on this desktop";
    }
    ASSERT_TRUE(window.wasViewableAtCreation()) << "the fixture waits for a viewable window before a case presents anything";

    const DeviceDesc desc{ DevicePresentation::Handle, testHandle(window) };
    auto             backend = RenderBackendRegistry::instance().create(u8"vk", desc);
    ASSERT_NE(backend, nullptr) << "the factory did not answer the vk backend";

    const SurfaceTargetResult answer = backend->createSurfaceTarget(testHandle(window));
    ASSERT_TRUE(answer.ok()) << "createSurfaceTarget answered " << static_cast<int>(answer.status);
    vn::rptr<vn::graphics::WindowPresentTarget> target = answer.target;
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    // 1. A FRAME THAT NEVER REACHED THE QUEUE gives its image back AND reports the picture lost: both facts are this
    //    frame's, and a give-back that erased the second would tell the host there was nothing to present.
    device->refuseNextSubmit();
    EXPECT_EQ(backend->executeFrame(windowFrame(), target), PresentOutcome::Lost)
        << "a frame that owed the surface a picture and never reached the queue must say the picture did not arrive";
    EXPECT_TRUE(backend->initialized()) << "a refused submit is not a lost device";

    // 2. THE NEXT FRAME ACQUIRES AGAIN and presents. The semaphore state is what this pins: re-signalling the one the
    //    abandoned acquire left signalled is the illegal reuse, and the validation layer names it here.
    EXPECT_EQ(backend->executeFrame(windowFrame(), target), PresentOutcome::Presented)
        << "an abandoned acquire left the window unusable for the frame after it";
    EXPECT_EQ(backend->executeFrame(windowFrame(), target), PresentOutcome::Presented);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U)
        << "validation reported something on the window path after an abandoned frame";

    // 3. THE SAME CONTRACT FOR A FRAME WHOSE COMPLETION FENCE COULD NOT BE ACQUIRED: it never reached the queue either,
    //    so the image goes back and the answer is Lost with the fence failure named as its own cause.
    std::vector<vn::graphics::RenderDiagnostic> reported;
    backend->setDiagnosticSink([&reported](const vn::graphics::RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });
    device->refuseNextCompletionFence();
    EXPECT_EQ(backend->executeFrame(windowFrame(), target), PresentOutcome::Lost)
        << "a frame whose fence could not be acquired must report the picture did not arrive";
    EXPECT_TRUE(backend->initialized()) << "a failed fence allocation is not a lost device";
    bool fence_failed = false;
    for (const vn::graphics::RenderDiagnostic& diagnostic : reported) {
        fence_failed |= diagnostic.code == u8"vk.frame.fence_failed";
    }
    EXPECT_TRUE(fence_failed) << "the failed fence acquisition was not reported";
    EXPECT_EQ(backend->executeFrame(windowFrame(), target), PresentOutcome::Presented)
        << "an abandoned acquire after a fence failure left the window unusable for the next frame";
    backend->setDiagnosticSink({});

    backend->shutdown();
#endif
}

TEST(VkWindowPresentTest, ARebuildThatFailsIsRetriedByTheNextFrame)
{
#if !defined(VN_TEST_HAVE_WINDOW_INSTRUMENT)
    GTEST_SKIP() << "this build has no window instrument (the xcb development package is missing)";
#else
    // `createSwapchain` destroys the old chain as its FIRST act, so every way a rebuild can fail - a
    // zero extent, a refused `vkCreateSwapchainKHR`, a refused depth-image allocation - leaves the target ATTACHED WITH
    // NO CHAIN. None of those facts is about the window: it still has one, and the pool may serve the next attempt. The
    // state used to be terminal anyway, because `acquire` asked `ready()` (does a chain exist?) before `needs_recreate`
    // (build one), and the frame walk asked `ready()` before it called the acquire at all - so the only call that could
    // repair the target was the call both guards stopped, and the window answered `Skipped` for the rest of the
    // session. This case reaches that state through the door the failure class has (`Device::setMemoryBlockCreator`)
    // and requires the next frame to present.
    TestDisplay display;
    if (!display.open()) {
        GTEST_SKIP() << display.skipReason();
    }
    TestHostWindow window(display, kWindowWidth, kWindowHeight);
    if (window.handle() == nullptr) {
        GTEST_SKIP() << "a host window could not be created on this desktop";
    }
    ASSERT_TRUE(window.wasViewableAtCreation()) << "the fixture waits for a viewable window before a case presents anything";

    const DeviceDesc desc{ DevicePresentation::Handle, testHandle(window) };
    auto             backend = RenderBackendRegistry::instance().create(u8"vk", desc);
    ASSERT_NE(backend, nullptr) << "the factory did not answer the vk backend";

    const SurfaceTargetResult answer = backend->createSurfaceTarget(testHandle(window));
    ASSERT_TRUE(answer.ok()) << "createSurfaceTarget answered " << static_cast<int>(answer.status);
    vn::rptr<vn::graphics::WindowPresentTarget> target = answer.target;
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);
    auto* const window_target = dynamic_cast<vn::backend_vk::WindowTarget*>(target);
    ASSERT_NE(window_target, nullptr);

    const FrameDescription frame = windowFrame();
    ASSERT_EQ(presentUntilReady(*backend, frame, target, 40), PresentOutcome::Presented);
    ASSERT_EQ(window_target->presentationState(), vn::backend_vk::WindowTarget::PresentationState::Ready);

    // THE REBUILD IS MADE TO FAIL, AND THE DEPTH IMAGE IS WHERE IT FAILS (see MemoryBlockSizes): the pool creates a
    // block only when none of its free runs can hold the request, and that `vkAllocateMemory` is the one step of a
    // rebuild a test can make fail. 4096x4096 D24S8 is 64 MiB - the pool's LARGEST first-fill block - and the block the
    // first chain built has been used since, so the request is a block creation, which the installed creator refuses.
    constexpr int kBigWindow = 4096;
    ASSERT_TRUE(window.resize(kBigWindow, kBigWindow))
        << "the fixture could not resize its window: a surface that keeps its size never asks for a new chain";
    target->resize(kBigWindow, kBigWindow);

    // TWO WINDOW PASSES IN ONE FRAME: the first acquire's refusal is the frame's answer, so the second pass must
    // skip without asking for an image again (a retried acquire could rebuild the chain a second time and
    // report another device wait for a refusal the frame already owns).
    FrameDescription two_pass = frame;
    two_pass.passes.push_back(frame.passes.front());
    ASSERT_EQ(two_pass.passes.size(), 2U);

    int refusals = 0;
    std::vector<vn::graphics::RenderDiagnostic> reported;
    backend->setDiagnosticSink([&reported](const vn::graphics::RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });
    device->setMemoryBlockCreator([&refusals](VkDevice, const VkMemoryAllocateInfo&, VkDeviceMemory*) {
        ++refusals;
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    });
    const PresentOutcome refused = backend->executeFrame(two_pass, target);
    device->setMemoryBlockCreator({});
    backend->setDiagnosticSink({});
    ASSERT_GT(refusals, 0) << "the injected refusal was never reached: the rebuild's depth image fitted an open block";
    EXPECT_EQ(refusals, 1) << "a later window pass retried the acquire the first pass had already refused";
    EXPECT_NE(refused, PresentOutcome::Presented) << "a frame whose chain could not be built presented a picture";
    bool rebuild_cause_reported = false;
    for (const vn::graphics::RenderDiagnostic& diagnostic : reported) {
        if (diagnostic.code == vn::String(u8"vk.window.acquire_failed") &&
            diagnostic.message.std_u8str_view().find(u8"pool could not serve") != std::u8string_view::npos) {
            rebuild_cause_reported = true;
        }
    }
    EXPECT_TRUE(rebuild_cause_reported)
        << "the failed rebuild's own sentence (the pool refused the depth image) was replaced by a generic acquire sentence";
    EXPECT_EQ(window_target->presentationState(), vn::backend_vk::WindowTarget::PresentationState::NeedsSwapchain)
        << "the refused rebuild was supposed to leave the target attached with no chain (the old one is destroyed "
           "before the new one is built) - that is the state this case is about";

    // THE REPAIR IS THE NEXT FRAME: the target is still attached, so it owes a chain, and the pool serves it again.
    EXPECT_EQ(presentUntilReady(*backend, frame, target, 40), PresentOutcome::Presented)
        << "one failed rebuild ended the window for the session: the frame walk never asked the target for the chain "
           "it owed";
    EXPECT_EQ(window_target->presentationState(), vn::backend_vk::WindowTarget::PresentationState::Ready);

    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U)
        << "validation reported something on the repair path";

    backend->shutdown();
#endif
}

TEST(VkWindowPresentTest, AWindowHandleMovesWithoutRebuildingTheDevice)
{
#if !defined(VN_TEST_HAVE_WINDOW_INSTRUMENT)
    GTEST_SKIP() << "this build has no window instrument (the xcb development package is missing)";
#else
    // CAP-45: a platform may destroy and recreate a host window under the application, and the SDK's answer is one
    // announcement ON THE TARGET (WindowPresentTarget::setWindowHandle) - not a new target, not a new device. This is
    // the fact the vk side never had a named case for (the reference backend has SessionMoveTest).
    TestDisplay display;
    if (!display.open()) {
        GTEST_SKIP() << display.skipReason();
    }
    TestHostWindow first(display, kWindowWidth, kWindowHeight);
    TestHostWindow second(display, kWindowWidth, kWindowHeight);
    if (first.handle() == nullptr || second.handle() == nullptr) {
        GTEST_SKIP() << "host windows could not be created on this desktop";
    }

    const DeviceDesc desc{ DevicePresentation::Handle, testHandle(first) };
    auto             backend = RenderBackendRegistry::instance().create(u8"vk", desc);
    ASSERT_NE(backend, nullptr) << "the factory did not answer the vk backend";

    const SurfaceTargetResult answer = backend->createSurfaceTarget(testHandle(first));
    ASSERT_TRUE(answer.ok()) << "createSurfaceTarget answered " << static_cast<int>(answer.status);
    vn::rptr<vn::graphics::WindowPresentTarget> target = answer.target;
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    // ONE FRAME VALUE, RUN TWICE: the content it names is what residency is about, so a rebuilt device would show up
    // as an upload on the second frame (see the report half below).
    const FrameDescription frame = windowFrame();
    EXPECT_EQ(presentUntilReady(*backend, frame, target, 40), PresentOutcome::Presented);
    EXPECT_EQ(presentUntilReady(*backend, frame, target, 40), PresentOutcome::Presented)
        << "the steady frame through the original handle did not present";

    // THE WINDOW IS RECREATED UNDER THE APPLICATION: the host announces the new handle on the target it already holds.
    target->setWindowHandle(testHandle(second));
    EXPECT_EQ(target->nativeHandle(), testHandle(second)) << "the target did not follow the handle";

    // THE DEVICE IS STILL THE SAME DEVICE: no shutdown()/initialize() happened, so it is up, it still presents, and
    // what it built for this content is still resident.
    EXPECT_TRUE(backend->initialized()) << "moving a window handle is not a session rebuild";
    EXPECT_TRUE(backend->capabilities().presentation);

    EXPECT_EQ(presentUntilReady(*backend, frame, target, 40), PresentOutcome::Presented)
        << "a frame through the moved handle did not reach the present call";

    const vn::graphics::FrameReport after = backend->frameReport();
    ASSERT_TRUE(after.uploads.has_value()) << "this backend keeps upload counters";
    EXPECT_EQ(after.uploads->stream_uploads, 0U) << "the geometry stayed resident: a rebuilt device would re-upload it";
    EXPECT_EQ(after.uploads->texture_uploads, 0U);

    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U)
        << "validation reported something on the move path";

    backend->shutdown();
#endif
}

TEST(VkWindowPresentTest, ADetachedPresenterAnswersItsOwnReasonInsteadOfAccusingTheHost)
{
#if !defined(VN_TEST_HAVE_WINDOW_INSTRUMENT)
    GTEST_SKIP() << "this build has no window instrument (the xcb development package is missing)";
#else
    // `vk.window.presenter_missing` is the answer for "the host named no presenter this device handed
    // out". A target whose own swapchain went away is NOT that: it is the device's own presenter, and the window knows
    // why it cannot run (detached / never attached / rebuild failed). The old check folded both into one sentence and
    // accused the host of a foreign presenter - this pins the split.
    TestDisplay display;
    if (!display.open()) {
        GTEST_SKIP() << display.skipReason();
    }
    TestHostWindow window(display, kWindowWidth, kWindowHeight);
    if (window.handle() == nullptr) {
        GTEST_SKIP() << "a host window could not be created on this desktop";
    }

    const DeviceDesc desc{ DevicePresentation::Handle, testHandle(window) };
    auto             backend = RenderBackendRegistry::instance().create(u8"vk", desc);
    ASSERT_NE(backend, nullptr) << "the factory did not answer the vk backend";

    const SurfaceTargetResult answer = backend->createSurfaceTarget(testHandle(window));
    ASSERT_TRUE(answer.ok()) << "createSurfaceTarget answered " << static_cast<int>(answer.status);
    vn::rptr<vn::graphics::WindowPresentTarget> target = answer.target;
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    ASSERT_TRUE(backend->capabilities().presentation);

    const FrameDescription frame = windowFrame();
    EXPECT_EQ(presentUntilReady(*backend, frame, target, 40), PresentOutcome::Presented);

    // THE WINDOW GOES AWAY UNDER THE TARGET: a state the target owns and can name, and a frame that must report it under
    // its own code instead of `presenter_missing`.
    target->setWindowHandle({});
    auto* window_target = dynamic_cast<vn::backend_vk::WindowTarget*>(target);
    ASSERT_NE(window_target, nullptr);
    EXPECT_EQ(window_target->presentationState(), vn::backend_vk::WindowTarget::PresentationState::Detached)
        << "the target cannot say it has no window";
    EXPECT_FALSE(window_target->ready());

    std::vector<vn::graphics::RenderDiagnostic> reported;
    backend->setDiagnosticSink([&reported](const vn::graphics::RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });
    const std::size_t before = backend->diagnosticCount(vn::graphics::DiagnosticCategory::UnsupportedRequest);
    (void)backend->executeFrame(frame, target);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::UnsupportedRequest), before + 1U)
        << "the refused window pass was not reported";

    bool missing   = false;
    bool not_ready = false;
    for (const vn::graphics::RenderDiagnostic& diagnostic : reported) {
        missing |= diagnostic.code == u8"vk.window.presenter_missing";
        not_ready |= diagnostic.code == u8"vk.window.not_ready";
    }
    EXPECT_FALSE(missing) << "a detached presenter was reported as one the host never named";
    EXPECT_TRUE(not_ready) << "the window's own refusal was not reported";

    backend->setDiagnosticSink({});
    backend->shutdown();
#endif
}

TEST(VkWindowPresentTest, TwoWindowsOnOneDeviceKeepTheirOwnPictures)
{
#if !defined(VN_TEST_HAVE_WINDOW_INSTRUMENT)
    GTEST_SKIP() << "this build has no window instrument (the xcb development package is missing)";
#else
    // ONE DEVICE, SEVERAL WINDOWS. The retired reference backend's case asserted target identity
    // plus a counter; the
    // capability the engine promises - a device is not a window, many windows are many engines on ONE device
    // (graphics-architecture.md 2.4, ADR-2026-11-13) - needs a stronger fact: two live swapchains, and each
    // window keeps the picture ITS OWN frame drew.
    TestDisplay display;
    if (!display.open()) {
        GTEST_SKIP() << display.skipReason();
    }
    TestHostWindow first(display, kWindowWidth, kWindowHeight);
    TestHostWindow second(display, kWindowWidth, kWindowHeight);
    if (first.handle() == nullptr || second.handle() == nullptr) {
        GTEST_SKIP() << "two host windows could not be created on this desktop";
    }
    ASSERT_TRUE(first.wasViewableAtCreation() && second.wasViewableAtCreation())
        << "the fixture waits for a viewable window before a case presents anything";

    // The instrument check on BOTH windows: a desktop that cannot read one of them leaves the pixel half
    // unmeasured rather than failed (see AWindowFrameIsDrawnAndPresented).
    paintInstrument(display, first);
    paintInstrument(display, second);
    const auto white = [](const std::array<std::uint8_t, 3>& pixel) {
        return pixel[0] > 200 && pixel[1] > 200 && pixel[2] > 200;
    };
    const std::array<std::uint8_t, 3> first_instrument =
        first.waitForPixel(kWindowWidth / 2, kWindowHeight / 2, white, std::chrono::milliseconds{ 1000 });
    const std::array<std::uint8_t, 3> second_instrument =
        second.waitForPixel(kWindowWidth / 2, kWindowHeight / 2, white, std::chrono::milliseconds{ 1000 });
    const bool can_read_pixels =
        first.readError() == 0 && second.readError() == 0 && white(first_instrument) && white(second_instrument);

    const DeviceDesc desc{ DevicePresentation::Handle, testHandle(first) };
    auto             backend = RenderBackendRegistry::instance().create(u8"vk", desc);
    ASSERT_NE(backend, nullptr) << "the factory did not answer the vk backend";

    // TWO TARGETS, each on its own handle, both asked for BEFORE initialize() (a surface is a creation input).
    const SurfaceTargetResult first_answer = backend->createSurfaceTarget(testHandle(first));
    ASSERT_TRUE(first_answer.ok()) << "createSurfaceTarget answered " << static_cast<int>(first_answer.status);
    EXPECT_EQ(first_answer.status, SurfaceTargetStatus::Ok);
    const vn::rptr<vn::graphics::WindowPresentTarget> first_target = first_answer.target;
    const SurfaceTargetResult second_answer = backend->createSurfaceTarget(testHandle(second));
    ASSERT_TRUE(second_answer.ok()) << "the second window was refused: " << static_cast<int>(second_answer.status);
    EXPECT_EQ(second_answer.status, SurfaceTargetStatus::Ok);
    const vn::rptr<vn::graphics::WindowPresentTarget> second_target = second_answer.target;
    EXPECT_NE(first_target, second_target) << "two windows are two targets, not one target twice";
    EXPECT_EQ(first_target->nativeHandle(), testHandle(first));
    EXPECT_EQ(second_target->nativeHandle(), testHandle(second));

    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    ASSERT_TRUE(backend->capabilities().presentation) << "a Handle device that came up must present";

    // A CARRIES MAGENTA, B CARRIES GREEN (the triangle is green on both, so only the clear tells them apart).
    EXPECT_EQ(presentUntilReady(*backend, windowFrame(Colorf(1.0F, 0.0F, 1.0F, 1.0F)), first_target, 40),
              PresentOutcome::Presented);
    EXPECT_EQ(presentUntilReady(*backend, windowFrame(Colorf(0.0F, 1.0F, 0.0F, 1.0F)), second_target, 40),
              PresentOutcome::Presented);

    // THE ORDER IS THE POINT: the first window is read AFTER the second presented. One swapchain shared by both
    // windows would show the second window's picture on the first - green in the corner, where the first
    // window's own pass cleared magenta.
    if (!can_read_pixels) {
        std::fprintf(stderr,
                     "[window test] the instruments read rgb=%u,%u,%u / %u,%u,%u for a plain white fill; the pixel "
                     "half is skipped\n",
                     static_cast<unsigned>(first_instrument[0]),
                     static_cast<unsigned>(first_instrument[1]),
                     static_cast<unsigned>(first_instrument[2]),
                     static_cast<unsigned>(second_instrument[0]),
                     static_cast<unsigned>(second_instrument[1]),
                     static_cast<unsigned>(second_instrument[2]));
    }
    else {
        const auto magenta = [](const std::array<std::uint8_t, 3>& pixel) {
            return pixel[0] > 200 && pixel[1] < 40 && pixel[2] > 200;
        };
        const auto green = [](const std::array<std::uint8_t, 3>& pixel) {
            return pixel[0] < 40 && pixel[1] > 200 && pixel[2] < 40;
        };
        const std::array<std::uint8_t, 3> first_centre =
            first.waitForPixel(kWindowWidth / 2, kWindowHeight / 2, green, std::chrono::milliseconds{ 1000 });
        const std::array<std::uint8_t, 3> first_corner =
            first.waitForPixel(2, 2, magenta, std::chrono::milliseconds{ 1000 });
        const std::array<std::uint8_t, 3> second_corner =
            second.waitForPixel(2, 2, green, std::chrono::milliseconds{ 1000 });
        EXPECT_TRUE(green(first_centre)) << "the first window's triangle did not reach its centre";
        EXPECT_TRUE(magenta(first_corner))
            << "the first window no longer shows its OWN pass' clear after the second presented (rgb = "
            << static_cast<unsigned>(first_corner[0]) << ", " << static_cast<unsigned>(first_corner[1]) << ", "
            << static_cast<unsigned>(first_corner[2]) << ")";
        EXPECT_TRUE(green(second_corner)) << "the second window is not its own pass' clear (rgb = "
                                          << static_cast<unsigned>(second_corner[0]) << ", "
                                          << static_cast<unsigned>(second_corner[1]) << ", "
                                          << static_cast<unsigned>(second_corner[2]) << ")";
    }

    // ONE LIVE SWAPCHAIN PER WINDOW: both handles stay occupied, and the second ask is refused for each.
    const SurfaceTargetResult first_again = backend->createSurfaceTarget(testHandle(first));
    EXPECT_FALSE(first_again.ok());
    EXPECT_EQ(first_again.status, SurfaceTargetStatus::WindowOccupied);
    EXPECT_EQ(first_again.target, nullptr) << "a refusal carries no target";
    const SurfaceTargetResult second_again = backend->createSurfaceTarget(testHandle(second));
    EXPECT_FALSE(second_again.ok());
    EXPECT_EQ(second_again.status, SurfaceTargetStatus::WindowOccupied);
    EXPECT_EQ(second_again.target, nullptr) << "a refusal carries no target";
    EXPECT_TRUE(backend->initialized()) << "serving a second window is not a device stop";

    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U)
        << "validation reported something on the two-window path";

    backend->shutdown();
#endif
}

TEST(VkWindowPresentTest, ADeviceWithNoPresentationRefusesAWindow)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, {} });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    EXPECT_FALSE(backend->capabilities().presentation);

    const SurfaceTargetResult answer = backend->createSurfaceTarget(
        vn::windowing::NativeWindowHandle{ reinterpret_cast<void*>(static_cast<std::uintptr_t>(1U)), vn::windowing::NativeApi::Xlib });
    EXPECT_FALSE(answer.ok());
    EXPECT_EQ(answer.status, SurfaceTargetStatus::NoPresentation) << "a display-less device refuses silently, not with a report";
    EXPECT_EQ(answer.target, nullptr) << "a refusal carries no target";

    backend->shutdown();
}

TEST(VkWindowPresentTest, AHandleDeviceWithoutAHandleWarnsOnceAndRunsOffScreen)
{
    // A Handle device names the host's window as its CREATION input; an invalid handle is wiring the device cannot
    // repair, so the session keeps running off-screen (see RenderDevice's DeviceDesc). ONE CODE, ONE EPISODE, ONE
    // SEVERITY: bring-up reports the Warning once, and the target ask that follows does not repeat it.
    const DeviceDesc desc{ DevicePresentation::Handle, {} };
    auto             backend = RenderBackendRegistry::instance().create(u8"vk", desc);
    ASSERT_NE(backend, nullptr);
    EXPECT_TRUE(backend->capabilities().presentation) << "before a session the answer is the creation intent";

    std::vector<vn::graphics::RenderDiagnostic> diagnostics;
    backend->setDiagnosticSink([&diagnostics](const vn::graphics::RenderDiagnostic& diagnostic) { diagnostics.push_back(diagnostic); });

    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    EXPECT_FALSE(backend->capabilities().presentation) << "a Handle device with no window presents nothing";
    ASSERT_EQ(diagnostics.size(), 1U) << "the bring-up handle refusal is one report";
    EXPECT_EQ(diagnostics[0].severity, vn::graphics::DiagnosticSeverity::Warning)
        << "a Handle device keeps its session; only a Probe promise fails initialization";
    EXPECT_EQ(diagnostics[0].category, vn::graphics::DiagnosticCategory::UnsupportedRequest);
    EXPECT_EQ(diagnostics[0].code, u8"vk.window.handle_missing");

    // THE EPISODE STAYS OPEN: a target ask with the same missing handle is refused without a second report.
    const SurfaceTargetResult answer = backend->createSurfaceTarget({});
    EXPECT_FALSE(answer.ok());
    EXPECT_EQ(answer.status, SurfaceTargetStatus::UnsupportedSurface);
    EXPECT_EQ(answer.target, nullptr);
    EXPECT_EQ(diagnostics.size(), 1U);

    backend->shutdown();
}

TEST(VkWindowPresentTest, AValidWindowAfterAnInvalidHandleCanStillPresent)
{
#if !defined(VN_TEST_HAVE_WINDOW_INSTRUMENT)
    GTEST_SKIP() << "this build has no window instrument (the xcb development package is missing)";
#else
    // An invalid creation handle used to make prepare() stop presenting before the instance existed, so
    // the instance/device were created without surface/swapchain extensions; a valid window supplied afterwards could
    // never attach to that live session. Surface capability is now enabled independently of the temporary handle.
    TestDisplay display;
    if (!display.open()) {
        GTEST_SKIP() << display.skipReason();
    }
    TestHostWindow window(display, kWindowWidth, kWindowHeight);
    if (window.handle() == nullptr) {
        GTEST_SKIP() << "a host window could not be created on this desktop";
    }
    ASSERT_TRUE(window.wasViewableAtCreation()) << "the fixture waits for a viewable window before a case presents anything";

    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::Handle, {} });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    EXPECT_FALSE(backend->capabilities().presentation);

    const SurfaceTargetResult answer = backend->createSurfaceTarget(testHandle(window));
    ASSERT_TRUE(answer.ok()) << "a valid handle supplied after bring-up was refused: " << static_cast<int>(answer.status);
    ASSERT_NE(answer.target, nullptr);
    EXPECT_TRUE(backend->capabilities().presentation);

    const FrameDescription frame = windowFrame();
    EXPECT_EQ(presentUntilReady(*backend, frame, answer.target, 40), PresentOutcome::Presented);
    auto* const window_target = dynamic_cast<vn::backend_vk::WindowTarget*>(answer.target);
    ASSERT_NE(window_target, nullptr);
    EXPECT_EQ(window_target->presentationState(), vn::backend_vk::WindowTarget::PresentationState::Ready);

    backend->shutdown();
#endif
}

TEST(VkWindowPresentTest, AHandleDeviceAskedBeforeBringUpWarnsOnce)
{
    // THE OTHER ORDER THE SDK DOCUMENTS: a host may create its target before initialize() (the creation input of
    // DevicePresentation::Handle). The ask and the bring-up share ONE code, ONE EPISODE and ONE severity:
    // the ask reports the Warning, the bring-up reads the same episode and does not repeat it, and
    // the session still runs off-screen.
    const DeviceDesc desc{ DevicePresentation::Handle, {} };
    auto             backend = RenderBackendRegistry::instance().create(u8"vk", desc);
    ASSERT_NE(backend, nullptr);
    EXPECT_TRUE(backend->capabilities().presentation) << "before a session the answer is the creation intent";

    std::vector<vn::graphics::RenderDiagnostic> diagnostics;
    backend->setDiagnosticSink([&diagnostics](const vn::graphics::RenderDiagnostic& diagnostic) { diagnostics.push_back(diagnostic); });

    const SurfaceTargetResult answer = backend->createSurfaceTarget({});
    EXPECT_FALSE(answer.ok());
    EXPECT_EQ(answer.status, SurfaceTargetStatus::UnsupportedSurface);
    EXPECT_EQ(answer.target, nullptr);
    ASSERT_EQ(diagnostics.size(), 1U) << "the target ask's refusal is one report";
    EXPECT_EQ(diagnostics[0].severity, vn::graphics::DiagnosticSeverity::Warning);
    EXPECT_EQ(diagnostics[0].category, vn::graphics::DiagnosticCategory::UnsupportedRequest);
    EXPECT_EQ(diagnostics[0].code, u8"vk.window.handle_missing");

    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    EXPECT_FALSE(backend->capabilities().presentation) << "a Handle device with no window presents nothing";
    EXPECT_EQ(diagnostics.size(), 1U) << "the bring-up read the same episode the ask had consumed";

    backend->shutdown();
}
