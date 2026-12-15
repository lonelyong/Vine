/**
 * @brief The last DevicePresentation the backend was missing: `Probe`, a device that brings up its own window.
 *
 * WHAT THIS PINS. `DeviceDesc{}` is the SDK's DEFAULT, and its presentation is `Probe`: a host that asks for a
 * backend and nothing else lets the DEVICE own the surface (see RenderDevice). Before this case the vk backend
 * answered that with `presentation == false` and a warning; now the device creates a window of its own, presents
 * through a target made for it, and destroys the window with the session.
 *
 * WHY THERE IS NO PIXEL ASSERTION HERE. The window's pixels belong to the display server, and this machine's
 * instrument cannot read them back even for a plain XCB fill (the M5 window case says so and skips that half). What
 * the case CAN measure is the lifecycle the SDK promises: a target comes out of an ask that names no window, the
 * frames through it reach the present call, a second ask is refused, and the session rebuilds (which is the only
 * way the window's destruction is observable from outside).
 *
 * A machine without a display cannot serve a Probe device at all: `initialize()` then answers false with a
 * diagnostic (the reference backend behaves the same), so the case skips.
 */

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <thread>
#include <vector>

#include <vine/Buffer.hpp>
#include <vine/Color.hpp>
#include <vine/String.hpp>
#include <vine/graphics/CameraSnapshot.hpp>
#include <vine/graphics/DepthPolicy.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/PresentTarget.hpp>
#include <vine/graphics/Primitive.hpp>
#include <vine/graphics/RenderBackendRegistry.hpp>
#include <vine/graphics/DrawItem.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/ShaderProgram.hpp>
#include <vine/graphics/StateResolution.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/windowing/NativeWindowHandle.hpp>
#include <vine/backend_vk/internal/WindowTarget.hpp>

#include "PlanTestSupport.hpp"

// THE WINDOW INSTRUMENT (the fixture the other window cases use): one case delivers the close request a window manager
// sends, so it needs a connection to the display. Without it that case compiles out and skips.
#if defined(_WIN32) || defined(VN_TEST_HAVE_XCB)
#    define VN_TEST_HAVE_WINDOW_INSTRUMENT 1
#    include "TestHostWindow.hpp"
#endif

using vn::Colorf;
using vn::intrusive_ptr;
using vn::String;
using vn::graphics::AttachmentPolicy;
using vn::graphics::CameraSnapshot;
using vn::graphics::DepthPolicy;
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

/// @brief The M4+ content ABI: camera push (two matrices) and a fragment that writes one colour.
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

[[nodiscard]] intrusive_ptr<ShaderProgram> makeProgram()
{
    auto program = intrusive_ptr<ShaderProgram>(new ShaderProgram());
    program->setName(u8"vk_probe_window");
    program->addStage(ShaderStage{ ShaderStageType::Vertex, String(kVertexStage), String(u8"main") });
    program->addStage(ShaderStage{ ShaderStageType::Fragment, String(kGreenFragment), String(u8"main") });
    return program;
}

/**
 * @brief Builds a triangle in clip space, indexed, as the one primitive of its geometry.
 */
[[nodiscard]] intrusive_ptr<Geometry> makeTriangle()
{
    std::vector<float> positions{
        -0.75F, -0.75F, 0.5F,
        0.75F,  -0.75F, 0.5F,
        0.0F,   0.75F,  0.5F,
    };
    std::vector<std::uint32_t> indices{ 0U, 1U, 2U };

    auto geometry = intrusive_ptr<Geometry>(new Geometry());
    geometry->setPositions(intrusive_ptr<const vn::Buffer<float>>(new vn::Buffer<float>(std::move(positions))));

    Primitive primitive;
    primitive.topology = Topology::Triangles;
    primitive.indices  = Primitive::IndexSpan::whole(intrusive_ptr<const vn::Buffer<std::uint32_t>>(new vn::Buffer<std::uint32_t>(std::move(indices))));
    geometry->clearPrimitives();
    geometry->addPrimitive(primitive);
    geometry->bumpRevision();
    return geometry;
}

/**
 * @brief A frame with ONE window pass (target null = the default framebuffer the frame is presented through).
 */
[[nodiscard]] FrameDescription windowFrame()
{
    const intrusive_ptr<ShaderProgram> program  = makeProgram();
    const intrusive_ptr<Geometry>      geometry = makeTriangle();

    DrawItem command(geometry, nullptr, vn::math::Mat4d{});
    command.program             = program;
    command.program_description = program->description();

    auto commands = std::make_shared<std::vector<DrawItem>>();
    commands->push_back(std::move(command));

    CameraSnapshot camera;
    camera.present    = true;
    camera.view       = vn::math::Mat4d{};
    camera.projection = vn::math::Mat4d{};

    DrawPacket draw;
    draw.kind     = DrawKind::Scene;
    draw.view.camera   = camera;
    draw.commands = commands;

    FrameDescription frame;
    FrameDescription::Pass entry;
    entry.pass = vn::test::framePassForTest();
    PassDraw pass;
    pass.target       = nullptr; // the window the frame is presented through
    pass.attachment_policy        = AttachmentPolicy{};
    pass.attachment_policy->color = Colorf(1.0F, 0.0F, 0.0F, 1.0F);
    pass.state.depth  = DepthPolicy::TestAndWrite;
    pass.packets.push_back(std::move(draw));
    entry.draw = std::move(pass);
    frame.passes.push_back(std::move(entry));
    return frame;
}

/**
 * @brief Runs @p frame until it presents (a freshly mapped window's first acquires may answer Lost while the surface settles), or answers the last
 *   outcome after @p attempts frames.
 */
[[nodiscard]] PresentOutcome presentUntilReady(vn::graphics::RenderBackend& backend, const FrameDescription& frame, vn::raw_ptr<vn::graphics::WindowPresentTarget> target, int attempts)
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

} // namespace

TEST(VkProbeTest, AProbeDeviceBringsUpItsOwnWindowAndPresents)
{
    // THE SDK'S DEFAULT DESC is Probe: a host that names no window lets the device own the surface.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{});
    ASSERT_NE(backend, nullptr);

    // WHAT IT ANSWERS BEFORE ANY SESSION EXISTS is the CREATION INTENT (see RenderDevice::capabilities).
    EXPECT_TRUE(backend->capabilities().presentation) << "a Probe device is created to present";

    // THE SDK'S ORDER: the host asks for what it wants presented BEFORE initialize(). An invalid handle is answered
    // by the device's own window, which is brought up by this call.
    const SurfaceTargetResult answer = backend->createSurfaceTarget({});
    if (!answer.ok()) {
        GTEST_SKIP() << "this machine cannot bring a device-owned window up (result " << static_cast<int>(answer.status) << ")";
    }
    ASSERT_EQ(answer.status, SurfaceTargetStatus::Ok);
    const vn::raw_ptr<vn::graphics::WindowPresentTarget> target = answer.target;

    // THE WINDOW IS THE MODULE'S (`windowing::createWindow()`), and its handle states which API created it: Xlib on
    // an X11 build (the module's X11 half is Xlib), Win32 on a Win32 build. A bare pointer could not say that.
    const vn::windowing::NativeWindowHandle probe_handle = target->nativeHandle();
    EXPECT_TRUE(probe_handle.isValid()) << "a Probe target presents through the window the module created";
#if defined(_WIN32)
    EXPECT_EQ(probe_handle.api, vn::windowing::NativeApi::Win32);
#elif !defined(__APPLE__)
    EXPECT_EQ(probe_handle.api, vn::windowing::NativeApi::Xlib);
#endif

    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no display a Probe window can be brought up on";
    }
    EXPECT_TRUE(backend->capabilities().presentation);

    // THE FIRST CHAIN IS OWED TO THE FIRST FRAME (see WindowTarget): binding the window and obtaining an image are two
    // facts, so a temporarily unpresentable window would be retried instead of failing the session.
    auto* const bound_target = dynamic_cast<vn::backend_vk::WindowTarget*>(target);
    ASSERT_NE(bound_target, nullptr);
    EXPECT_EQ(bound_target->presentationState(), vn::backend_vk::WindowTarget::PresentationState::NoSwapchain)
        << "initialize() bound the window; the first frame owes it the chain";

    // THE FRAME REACHES THE PRESENT CALL: the picture is the display server's from here, and the OUTCOME is what
    // this case can measure (see the file note on the pixel half).
    EXPECT_EQ(presentUntilReady(*backend, windowFrame(), target, 40), PresentOutcome::Presented)
        << "a frame through the device's own window did not reach the present call";

    // PREPARING A WINDOW FRAME touches neither the swapchain nor the queue (see RenderFrameExecutor::prepareFrame).
    const PrepareReport prepared = backend->prepareFrame(windowFrame(), target);
    EXPECT_TRUE(prepared.prepared()) << "outcome " << static_cast<int>(prepared.outcome);
    EXPECT_EQ(prepared.passes, 1U);
    EXPECT_EQ(prepared.draw_packets, 1U);

    // THE SWAPCHAIN FOLLOWS THE SURFACE: a resize is another presenting frame, not a new target.
    target->resize(640, 360);
    EXPECT_EQ(presentUntilReady(*backend, windowFrame(), target, 40), PresentOutcome::Presented);

    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U)
        << "the validation layer reported something on the device-owned window path";

    // A REBUILT SESSION MEANS A REBUILT WINDOW: shutdown() destroyed the window with the surface made on it, so
    // bringing the device up again creates a new one (the only way that teardown is observable from outside). The
    // ask comes BEFORE the session again - the SDK's documented order, and the one that answers the target (a
    // device that already brought its window up answers the second ask with WindowOccupied, see
    // AWindowAlreadyServedIsRefusedWithItsReason).
    backend->shutdown();
    const SurfaceTargetResult rebuilt_answer = backend->createSurfaceTarget({});
    ASSERT_TRUE(rebuilt_answer.ok()) << "the rebuilt session did not bring its window up (result "
                                     << static_cast<int>(rebuilt_answer.status) << ")";
    const vn::raw_ptr<vn::graphics::WindowPresentTarget> rebuilt = rebuilt_answer.target;
    ASSERT_TRUE(backend->initialize()) << "a Probe device has to come up again after shutdown()";
    EXPECT_EQ(presentUntilReady(*backend, windowFrame(), rebuilt, 40), PresentOutcome::Presented);

    backend->shutdown();
}

TEST(VkProbeTest, AWindowAlreadyServedIsRefusedWithItsReason)
{
    // CAP-44, THE SENTENCE BOTH BACKENDS SAY (the reference backend's case has the same name): one window carries
    // one live swapchain, so the second ask hands out nothing and answers WindowOccupied - and the host has to HEAR
    // it. createSurfaceTarget promises that the two refusals which are not "this device presents nothing" are
    // reported once per episode, so this case counts reports, not just result codes.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{});
    ASSERT_NE(backend, nullptr);

    // The device's own window, asked for with an invalid handle: the first ask is not an episode.
    const SurfaceTargetResult first = backend->createSurfaceTarget({});
    if (!first.ok()) {
        GTEST_SKIP() << "this machine cannot bring a device-owned window up (result " << static_cast<int>(first.status) << ")";
    }
    ASSERT_EQ(first.status, SurfaceTargetStatus::Ok);
    const vn::raw_ptr<vn::graphics::WindowPresentTarget> target = first.target;
    EXPECT_EQ(backend->diagnosticCount(), 0U) << "the first window is not an episode";

    // THE SECOND ASK: refused, and said once.
    const SurfaceTargetResult occupied = backend->createSurfaceTarget({});
    EXPECT_FALSE(occupied.ok());
    EXPECT_EQ(occupied.status, SurfaceTargetStatus::WindowOccupied);
    EXPECT_EQ(occupied.target, nullptr) << "a refusal carries no target";
    ASSERT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::UnsupportedRequest), 1U)
        << "a host that asked for a window it cannot have has to hear why no picture appears";

    // ONCE PER EPISODE, however often the same ask comes.
    const SurfaceTargetResult again = backend->createSurfaceTarget({});
    EXPECT_FALSE(again.ok());
    EXPECT_EQ(again.status, SurfaceTargetStatus::WindowOccupied);
    EXPECT_EQ(again.target, nullptr);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::UnsupportedRequest), 1U);

    backend->shutdown();
}

TEST(VkProbeTest, AProbeDeviceRefusesAWindowItDidNotMake)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{});
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no display a Probe window can be brought up on";
    }

    // A HANDLE THE DEVICE DID NOT CREATE is a window this mode does not serve: a Probe device serves the window it
    // created, and a host with a window of its own states that with DevicePresentation::Handle (see DeviceDesc).
    const SurfaceTargetResult answer = backend->createSurfaceTarget(
        vn::windowing::NativeWindowHandle{ reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x1234U)), vn::windowing::NativeApi::Xlib });
    EXPECT_FALSE(answer.ok());
    EXPECT_EQ(answer.status, SurfaceTargetStatus::UnsupportedSurface);
    EXPECT_EQ(answer.target, nullptr);
    EXPECT_GT(backend->diagnosticCount(vn::graphics::DiagnosticCategory::UnsupportedRequest), 0U)
        << "a host that asked for a window it cannot have has to hear it";

    backend->shutdown();
}

/**
 * @brief A move whose surface cannot be created drops the binding, and the same window can be announced again.
 *
 * @details
 * - `WindowPresentTarget::setWindowHandle` is a MOVE, not a creation: a handle whose API this build cannot create a
 *   surface for leaves the target detached AND drops the binding, so `nativeHandle()` answers an invalid handle (see
 *   WindowPresentTarget) and the next announcement - the same window included - is a fresh attempt instead of the
 *   no-op an unchanged handle would otherwise be (the defect review F3 names).
 * - A surface that IS created owes its swapchain to the next acquire - the same rule a failed rebuild follows - so
 *   the re-announced window presents on the next frame without a new target.
 */
TEST(VkProbeTest, AFailedMoveDropsTheBindingAndTheSameWindowCanBeAnnouncedAgain)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{});
    ASSERT_NE(backend, nullptr);

    const SurfaceTargetResult answer = backend->createSurfaceTarget({});
    if (!answer.ok()) {
        GTEST_SKIP() << "this machine cannot bring a device-owned window up (result " << static_cast<int>(answer.status) << ")";
    }
    ASSERT_EQ(answer.status, SurfaceTargetStatus::Ok);
    const vn::raw_ptr<vn::graphics::WindowPresentTarget> target = answer.target;
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no display a Probe window can be brought up on";
    }
    ASSERT_EQ(presentUntilReady(*backend, windowFrame(), target, 40), PresentOutcome::Presented);

    const vn::windowing::NativeWindowHandle probe_handle = target->nativeHandle();
    ASSERT_TRUE(probe_handle.isValid());

    // THE API THIS BUILD DOES NOT SERVE FOR THIS WINDOW: no surface can be created from it, so the move detaches.
#if defined(_WIN32)
    const vn::windowing::NativeApi foreign_api = vn::windowing::NativeApi::Xlib;
#else
    const vn::windowing::NativeApi foreign_api = vn::windowing::NativeApi::Win32;
#endif
    target->setWindowHandle(vn::windowing::NativeWindowHandle{ probe_handle.value, foreign_api });
    auto* const window_target = dynamic_cast<vn::backend_vk::WindowTarget*>(target);
    ASSERT_NE(window_target, nullptr);
    EXPECT_EQ(window_target->presentationState(), vn::backend_vk::WindowTarget::PresentationState::Detached);
    EXPECT_FALSE(target->nativeHandle().isValid()) << "a detached target answers an invalid handle (see WindowPresentTarget)";

    // THE SAME WINDOW AGAIN: the binding was dropped, so this is a fresh surface and the chain is owed to the frame.
    target->setWindowHandle(probe_handle);
    EXPECT_EQ(presentUntilReady(*backend, windowFrame(), target, 40), PresentOutcome::Presented)
        << "the re-announced window did not present again";
    EXPECT_EQ(window_target->presentationState(), vn::backend_vk::WindowTarget::PresentationState::Ready);

    backend->shutdown();
}

/**
 * @brief The window a Probe device owns is pumped at each presenting frame's start: a close request ends it.
 *
 * @details
 * - THE MODULE STARTS NO THREAD AND NO LOOP (`windowing-design.md` N5): the device is the party that pumps the window
 *   it owns, and it does so at a presenting frame's start (`Device::FrameDriver::executeFrame`).
 * - THE OWNER DECIDES (N4): a close request does not tear the session down - it drops the window and DETACHES its
 *   target, so the frame that owed it a picture answers `Skipped` (there was no surface to present through) and the
 *   device stays up. A later ask brings a new window up.
 */
TEST(VkProbeTest, ACloseRequestOnTheProbeWindowEndsThePresentation)
{
#if !defined(VN_TEST_HAVE_WINDOW_INSTRUMENT)
    GTEST_SKIP() << "this build has no window instrument (the xcb development package is missing)";
#else
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{});
    ASSERT_NE(backend, nullptr);

    const SurfaceTargetResult answer = backend->createSurfaceTarget({});
    if (!answer.ok()) {
        GTEST_SKIP() << "this machine cannot bring a device-owned window up (result " << static_cast<int>(answer.status) << ")";
    }
    ASSERT_EQ(answer.status, SurfaceTargetStatus::Ok);
    const vn::raw_ptr<vn::graphics::WindowPresentTarget> target = answer.target;
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no display a Probe window can be brought up on";
    }
    ASSERT_EQ(presentUntilReady(*backend, windowFrame(), target, 40), PresentOutcome::Presented);

    const vn::windowing::NativeWindowHandle probe = target->nativeHandle();
    ASSERT_TRUE(probe.isValid());

#if defined(_WIN32)
    // THE MESSAGE THE TITLE BAR'S CLOSE BUTTON POSTS. The window belongs to this thread, so the pump posted below
    // retrieves it; a blocked window procedure would hold it, which is the same rule the module states.
    PostMessageW(static_cast<HWND>(probe.value), WM_CLOSE, 0, 0);
#else
    TestDisplay display;
    if (!display.open()) {
        GTEST_SKIP() << display.skipReason();
    }
    // THE SAME MESSAGE A WINDOW MANAGER SENDS (ICCCM WM_DELETE_WINDOW): the module's X11 half announces the protocol,
    // so a close button produces exactly this ClientMessage. Sent from the TEST's own connection, which is the point -
    // the message arrives on the module's connection without the test touching the device's window.
    const xcb_intern_atom_cookie_t protocols_cookie = xcb_intern_atom(display.connection(), 0, 12, "WM_PROTOCOLS");
    const xcb_intern_atom_cookie_t delete_cookie    = xcb_intern_atom(display.connection(), 0, 16, "WM_DELETE_WINDOW");
    xcb_intern_atom_reply_t* const protocols        = xcb_intern_atom_reply(display.connection(), protocols_cookie, nullptr);
    xcb_intern_atom_reply_t* const delete_atom      = xcb_intern_atom_reply(display.connection(), delete_cookie, nullptr);
    ASSERT_NE(protocols, nullptr);
    ASSERT_NE(delete_atom, nullptr);
    xcb_client_message_event_t event{};
    event.response_type  = XCB_CLIENT_MESSAGE;
    event.format         = 32;
    event.window         = static_cast<xcb_window_t>(reinterpret_cast<std::uintptr_t>(probe.value));
    event.type           = protocols->atom;
    event.data.data32[0] = delete_atom->atom;
    event.data.data32[1] = XCB_CURRENT_TIME;
    xcb_send_event(display.connection(), 0, event.window, XCB_EVENT_MASK_NO_EVENT, reinterpret_cast<const char*>(&event));
    // THE SEND IS ONE REQUEST AMONG MANY, AND THE PUMP RUNS ON ANOTHER CONNECTION: nothing orders the test's send
    // before the device's next `XPending`, and a suite that has just created and destroyed several windows is fast
    // enough to lose that race (measured: the case passed alone and failed after three Probe cases). One round trip on
    // the SENDING connection proves the server processed the send - the event is queued to the window's owner by the
    // time the reply arrives - so the frame below tests the pump, not the scheduler.
    xcb_get_input_focus_cookie_t focus = xcb_get_input_focus(display.connection());
    std::free(xcb_get_input_focus_reply(display.connection(), focus, nullptr));
    std::free(protocols);
    std::free(delete_atom);
#endif

    // THE PUMP RUNS AT THE FRAME'S START: this frame delivers the request, the window goes, and the frame that named
    // it has no surface to present through - `Skipped` (nothing to present), not a torn-down session.
    EXPECT_EQ(backend->executeFrame(windowFrame(), target), PresentOutcome::Skipped)
        << "a close request on the device's own window did not end the presentation";
    auto* const window_target = dynamic_cast<vn::backend_vk::WindowTarget*>(target);
    ASSERT_NE(window_target, nullptr);
    EXPECT_EQ(window_target->presentationState(), vn::backend_vk::WindowTarget::PresentationState::Detached);
    EXPECT_TRUE(backend->initialized()) << "the user closing a window is not a device loss";
    EXPECT_FALSE(backend->capabilities().presentation)
        << "the session has no window to present through until a host asks again (see Capabilities)";

    // AND THE NEXT ASK BRINGS UP A NEW WINDOW: dropping it is the device's answer, not the session's end.
    const SurfaceTargetResult rebuilt_answer = backend->createSurfaceTarget({});
    ASSERT_TRUE(rebuilt_answer.ok()) << "the device did not bring its window up again (result "
                                     << static_cast<int>(rebuilt_answer.status) << ")";
    const vn::raw_ptr<vn::graphics::WindowPresentTarget> rebuilt = rebuilt_answer.target;
    EXPECT_TRUE(backend->capabilities().presentation) << "a served window is a presenting session again";
    EXPECT_EQ(presentUntilReady(*backend, windowFrame(), rebuilt, 40), PresentOutcome::Presented);

    backend->shutdown();
#endif
}
