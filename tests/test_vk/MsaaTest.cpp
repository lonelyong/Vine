/**
 * @brief M11's acceptance: multi-sampled off-screen targets.
 *
 * WHAT THE THREE CASES PIN, and why each is a different question:
 *   - THE LIMIT IS THE DEVICE'S ANSWER: `Capabilities::max_samples` is a sample COUNT (not a set of bits) and it is
 *     above 1 on a device that can multisample at all - the number a host reads before it chooses `setSamples`.
 *   - THE PICTURE SURVIVES THE RESOLVE: a 64x64 RGBA8 + D24 target drawn with `samples = 4` (or the largest count
 *     the device offers) hands back the fragment stage's colour at the centre AND at a corner through
 *     `readColorImage`, which reads the RESOLVE image - so a target whose resolve never ran, or whose pass attached
 *     the sample buffers to the wrong location, answers the clear instead.
 *   - THE SAME FRAME, SINGLE-SAMPLED, IS THE SAME PICTURE: the two targets are drawn with one program and one
 *     camera, and the centre pixels must be equal - multisampling changes edges, never the colour of a covered pixel.
 *   - A COUNT THE DEVICE CANNOT BUILD IS REFUSED, NEVER LOWERED (ADR-2026-11-14): asking above the device's limit,
 *     or for a number that is not one of the counts (three), builds nothing, reports it ONCE (`UnsupportedRequest`),
 *     answers `NotReady` from `readColorImage` and records no draw packet - running the same frame again must not
 *     report it a second time.
 *   - A DEPTH A SHADER SAMPLES RESOLVES WITH THE COLOUR (backlog T40): a multisampled target whose depth may be sampled
 *     builds, draws and reads back; the DEPTH side of that promise is pinned where a shader can actually read it - see
 *     `VkShadowTest.AMultisampledMapCastsTheSameShadow`.
 *
 * THE SCENE IS STATED IN CLIP SPACE on purpose (identity camera, identity model): every number below is then the
 * value the hardware sees, with no camera derivation in the way. The triangle sits at clip z = 0.5 because the pass
 * policy TESTS depth and this backend is reverse-Z (the far plane is 0, which is what depth is cleared to).
 *
 * The device cases skip on a machine with no Vulkan device, like every device case in this repository.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#include <vine/Buffer.hpp>
#include <vine/String.hpp>
#include <vine/graphics/CameraSnapshot.hpp>
#include <vine/graphics/Capabilities.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/FrameReport.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/RenderBackendRegistry.hpp>
#include <vine/graphics/DrawItem.hpp>
#include <vine/graphics/RenderDiagnostic.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/ShaderProgram.hpp>
#include <vine/graphics/StateResolution.hpp>
#include <vine/math/Matrix4x4.hpp>

#include "PlanTestSupport.hpp"

using vn::Colorf;
using vn::sptr;
using vn::String;
using vn::graphics::AttachmentPolicy;
using vn::graphics::CameraSnapshot;
using vn::graphics::ColorReadback;
using vn::graphics::DeviceDesc;
using vn::graphics::DevicePresentation;
using vn::graphics::DiagnosticCategory;
using vn::graphics::DiagnosticSeverity;
using vn::graphics::DrawItem;
using vn::graphics::DrawKind;
using vn::graphics::DrawPacket;
using vn::graphics::FrameDescription;
using vn::graphics::FrameReport;
using vn::graphics::Geometry;
using vn::graphics::PassDraw;
using vn::graphics::PresentOutcome;
using vn::graphics::ReadbackStatus;
using vn::graphics::RenderBackendRegistry;
using vn::graphics::RenderDiagnostic;
using vn::graphics::RenderTarget;
using vn::graphics::ShaderProgram;
using vn::graphics::ShaderStage;
using vn::graphics::ShaderStageType;

namespace
{

constexpr int kTargetSize = 64;

/// @brief The M4 content ABI's camera push: identities make the clip-space triangle BE the picture.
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

/// @brief A fragment stage writing ONE constant colour: no material, texture or light block is involved.
constexpr const char8_t* kConstantFragment = u8R"(
#version 450
layout(location = 0) out vec4 out_color;

void main()
{
    out_color = vec4(0.2, 0.4, 0.6, 1.0);
}
)";

/// @brief The fragment stage's colour in packed RGBA8 (0.2 / 0.4 / 0.6 are exact in UNORM8).
constexpr std::array<int, 4> kFragmentColor{ 51, 102, 153, 255 };

/**
 * @brief The sample count the picture cases ask for: four, or the largest the device offers when that is lower.
 */
std::uint32_t pictureSamples(const std::uint32_t max_samples) noexcept
{
    return std::min<std::uint32_t>(4U, max_samples);
}

/**
 * @brief Builds the two-stage program above (fresh object per call, like every SDK factory).
 */
[[nodiscard]] sptr<ShaderProgram> makeProgram()
{
    auto program = vn::make_shared<ShaderProgram>();
    program->setName(u8"vk_m11_program");
    program->addStage(ShaderStage{ ShaderStageType::Vertex, String(kVertexStage), String(u8"main") });
    program->addStage(ShaderStage{ ShaderStageType::Fragment, String(kConstantFragment), String(u8"main") });
    return program;
}

/**
 * @brief A full-screen COPY program: it samples the source colour at the centre of the picture.
 *
 * A FRAGMENT-ONLY program is a whole full-screen program for this backend (the vertex stage is the engine's own, and
 * the full-screen ABI puts the source's colour attachments at bindings 0..C-1), which is exactly what the built-in
 * forward recipe's `present` pass draws with (BuiltinShaders::fullscreenCopyProgram).
 */
[[nodiscard]] sptr<ShaderProgram> makeCopyProgram()
{
    auto program = vn::make_shared<ShaderProgram>();
    program->setName(u8"vk_m11_copy");
    program->addStage(ShaderStage{ ShaderStageType::Fragment,
                                   String(u8R"(
#version 450
layout(binding = 0) uniform sampler2D vn_source;
layout(location = 0) out vec4 out_color;

void main()
{
    out_color = texture(vn_source, vec2(0.5, 0.5));
}
)"),
                                   String(u8"main") });
    return program;
}

/**
 * @brief A triangle in clip space that covers the whole viewport, so centre AND corner are inside it.
 */
[[nodiscard]] sptr<Geometry> makeFullScreenTriangle()
{
    auto geometry = vn::make_shared<Geometry>();
    geometry->setPositions(vn::make_shared<vn::Buffer<float>>(std::vector<float>{
        -1.0F, -1.0F, 0.5F, // bottom left
        3.0F,  -1.0F, 0.5F, // bottom right, beyond the right edge
        -1.0F, 3.0F,  0.5F, // top, beyond the top edge
    }));
    geometry->bumpRevision();
    return geometry;
}

/**
 * @brief A triangle in clip space that covers the CENTRE of the viewport only.
 */
[[nodiscard]] sptr<Geometry> makeCentreTriangle()
{
    auto geometry = vn::make_shared<Geometry>();
    geometry->setPositions(vn::make_shared<vn::Buffer<float>>(std::vector<float>{
        -0.5F, -0.5F, 0.5F, // bottom left
        0.5F,  -0.5F, 0.5F, // bottom right
        0.0F,  0.5F,  0.5F, // top
    }));
    geometry->bumpRevision();
    return geometry;
}

/**
 * @brief A 64x64 RGBA8 + D24 target drawn with @p samples samples per pixel.
 */
[[nodiscard]] sptr<RenderTarget> makeTarget(const std::uint32_t samples)
{
    auto target = vn::make_shared<RenderTarget>();
    target->setName(String(u8"vk_m11_target"));
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->attachDepth(RenderTarget::DepthFormat::D24);
    target->setSize(kTargetSize, kTargetSize);
    target->setSamples(samples);
    return target;
}

/**
 * @brief A camera whose matrices are identities, so the triangle's clip-space positions ARE the picture.
 */
CameraSnapshot identityCamera()
{
    CameraSnapshot camera;
    camera.present    = true;
    camera.view       = vn::math::Mat4d{};
    camera.projection = vn::math::Mat4d{};
    camera.eye        = vn::math::Vec3d(0.0, 0.0, 0.0);
    return camera;
}

/**
 * @brief One scene draw of the full-screen triangle through @p program.
 */
DrawPacket constantDraw(const sptr<ShaderProgram>& program, const sptr<Geometry>& geometry)
{
    DrawItem command(geometry, nullptr, vn::math::Mat4d{});
    command.program             = program;
    command.program_description = program->description();

    auto commands = std::make_shared<std::vector<DrawItem>>();
    commands->push_back(std::move(command));

    DrawPacket draw;
    draw.kind     = DrawKind::Scene;
    draw.view.camera   = identityCamera();
    draw.commands = std::move(commands);
    return draw;
}

/**
 * @brief A frame with ONE pass that clears @p target and issues @p draw.
 */
FrameDescription drawingFrame(RenderTarget* target, DrawPacket draw)
{
    FrameDescription frame;

    FrameDescription::Pass entry;
    entry.pass  = vn::test::framePassForTest();
    entry.order = 0;

    PassDraw pass;
    pass.target                         = target;
    pass.attachment_policy              = AttachmentPolicy{};
    pass.attachment_policy->color       = Colorf(0.0F, 0.0F, 0.0F, 1.0F);
    pass.attachment_policy->clear_depth = true;
    pass.packets.push_back(std::move(draw));
    entry.draw = std::move(pass);

    frame.passes.push_back(std::move(entry));
    return frame;
}

/**
 * @brief The RGBA8 pixel at (@p x, @p y) of a packed readback.
 */
std::array<int, 4> pixelAt(const std::vector<std::uint8_t>& pixels, int x, int y)
{
    const std::size_t index = (static_cast<std::size_t>(y) * kTargetSize + static_cast<std::size_t>(x)) * 4U;
    return { pixels[index + 0U], pixels[index + 1U], pixels[index + 2U], pixels[index + 3U] };
}

/**
 * @brief Prints a pixel under the test's own prefix.
 */
void printPixel(const char* label, const std::array<int, 4>& pixel)
{
    std::printf("[vk-msaa] %s: r=%d g=%d b=%d a=%d\n", label, pixel[0], pixel[1], pixel[2], pixel[3]);
}

/**
 * @brief Asserts that @p pixel is the fragment stage's colour (the UNORM conversion may round by one).
 */
void expectFragmentColor(const std::array<int, 4>& pixel, const char* label)
{
    for (std::size_t channel = 0; channel < kFragmentColor.size(); ++channel) {
        EXPECT_LE(std::abs(pixel[channel] - kFragmentColor[channel]), 1)
            << label << " is not the fragment stage's colour in channel " << channel;
    }
}

} // namespace

TEST(VkMsaaTest, TheDeviceReportsTheSampleCountItCanBuild)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    const vn::graphics::Capabilities capabilities = backend->capabilities();
    std::printf("[vk-msaa] capabilities().limits.max_samples = %u\n", capabilities.limits.max_samples);

    if (capabilities.limits.max_samples <= 1U) {
        GTEST_SKIP() << "this device genuinely reports no multisampling (Capabilities::max_samples is 1)";
    }

    // A COUNT, not a set of bits: Capabilities::max_samples is the largest count a target may ask for, so the value a
    // host hands to RenderTarget::setSamples has to be one of the counts Vulkan offers (a power of two).
    EXPECT_GT(capabilities.limits.max_samples, 1U) << "this device reports no multisampling";
    EXPECT_EQ(capabilities.limits.max_samples & (capabilities.limits.max_samples - 1U), 0U)
        << "Capabilities::limits.max_samples is documented as a sample COUNT, and " << capabilities.limits.max_samples << " is not one";

    backend->shutdown();
}

TEST(VkMsaaTest, AMultisampledTargetResolvesTheSamePicture)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    const vn::graphics::Capabilities capabilities = backend->capabilities();
    const std::uint32_t              samples      = pictureSamples(capabilities.limits.max_samples);
    if (samples <= 1U) {
        GTEST_SKIP() << "this device genuinely reports no multisampling (Capabilities::limits.max_samples is 1)";
    }
    std::printf("[vk-msaa] drawing the picture with %u samples (device limit %u)\n", samples, capabilities.limits.max_samples);

    // WHAT THE DRIVER SAYS WHILE THE FRAME RUNS: a resolve, a multisampled framebuffer and a pipeline whose
    // rasterisation sample count must match the render pass are legal-or-not facts, and this is the only instrument
    // for them.
    std::vector<RenderDiagnostic> driver_messages;
    backend->setDiagnosticSink([&driver_messages](const RenderDiagnostic& diagnostic) { driver_messages.push_back(diagnostic); });

    const sptr<RenderTarget>  multisampled = makeTarget(samples);
    const sptr<RenderTarget>  single       = makeTarget(1U);
    const sptr<ShaderProgram> program      = makeProgram();
    const sptr<Geometry>      geometry     = makeFullScreenTriangle();

    // THE SAME FRAME VALUE, DRAWN INTO BOTH TARGETS: the only difference between the two pictures is the sample
    // count, so a colour difference is the sample count's doing.
    const PresentOutcome multisampled_outcome =
        backend->executeFrame(drawingFrame(multisampled.get(), constantDraw(program, geometry)), nullptr);
    EXPECT_EQ(multisampled_outcome, PresentOutcome::Skipped)
        << "a device with no window presents nothing; a target is not a surface";

    const PresentOutcome single_outcome = backend->executeFrame(drawingFrame(single.get(), constantDraw(program, geometry)), nullptr);
    EXPECT_EQ(single_outcome, PresentOutcome::Skipped);

    const ColorReadback multisampled_read = backend->readColorImage(multisampled, 0);
    ASSERT_TRUE(multisampled_read.ok()) << "the multisampled target's readback was refused: " << static_cast<int>(multisampled_read.status)
                                        << " (readColorImage reads the RESOLVE image)";
    const std::vector<std::uint8_t>& multisampled_pixels = multisampled_read.values;
    ASSERT_EQ(multisampled_pixels.size(), static_cast<std::size_t>(kTargetSize * kTargetSize) * 4U);

    const ColorReadback single_read = backend->readColorImage(single, 0);
    ASSERT_TRUE(single_read.ok()) << "the single-sampled target's readback was refused: " << static_cast<int>(single_read.status);
    const std::vector<std::uint8_t>& single_pixels = single_read.values;
    ASSERT_EQ(single_pixels.size(), static_cast<std::size_t>(kTargetSize * kTargetSize) * 4U);

    const std::array<int, 4> multisampled_centre = pixelAt(multisampled_pixels, kTargetSize / 2, kTargetSize / 2);
    const std::array<int, 4> multisampled_corner = pixelAt(multisampled_pixels, 0, 0);
    const std::array<int, 4> single_centre      = pixelAt(single_pixels, kTargetSize / 2, kTargetSize / 2);
    printPixel("multisampled centre", multisampled_centre);
    printPixel("multisampled corner", multisampled_corner);
    printPixel("single-sampled centre", single_centre);

    // THE RESOLVE ANSWERED THE FRAGMENT STAGE'S COLOUR, at the centre and at the corner (the triangle covers both).
    expectFragmentColor(multisampled_centre, "the multisampled centre");
    expectFragmentColor(multisampled_corner, "the multisampled corner");

    // A FULLY COVERED PIXEL IS THE SAME COLOUR WITH AND WITHOUT MULTISAMPLING: the resolve averages samples, and every
    // sample of this pixel carries the same value.
    EXPECT_EQ(multisampled_centre, single_centre)
        << "multisampling changed the colour of a fully covered pixel: the resolve, the framebuffer order or the "
           "pipeline's rasterisation sample count is wrong";

    EXPECT_EQ(backend->diagnosticCount(DiagnosticCategory::CompileFailed), 0U)
        << "the constant-colour program has to compile on this backend";
    EXPECT_EQ(backend->diagnosticCount(DiagnosticCategory::ContentSkipped), 0U)
        << "a draw packet into the multisampled target was skipped";
    for (const RenderDiagnostic& message : driver_messages) {
        EXPECT_NE(message.severity, DiagnosticSeverity::Error)
            << "the driver rejected an object of the multisampled frame: "
            << std::string(reinterpret_cast<const char*>(message.message.data()), message.message.size());
    }

    backend->shutdown();
}

TEST(VkMsaaTest, AMultisampledPictureIsWhatTheFullScreenCopyShows)
{
    // THE COMPOSITION BuiltinPipelineDesc::samples BUILDS, end to end: an off-screen multisampled picture, shown by one
    // full-screen copy. `AMultisampledTargetResolvesTheSamePicture` pins the resolve through the READBACK; a copy reaches
    // the same picture through a different door - the frame's source binding - and that is the door a window sees. A copy
    // that bound the sample buffers instead of the resolved image, or a resolve that never ran, would leave the
    // destination holding its clear colour.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    const std::uint32_t samples = pictureSamples(backend->capabilities().limits.max_samples);
    if (samples <= 1U) {
        GTEST_SKIP() << "this device genuinely reports no multisampling (Capabilities::limits.max_samples is 1)";
    }

    const sptr<RenderTarget>  source      = makeTarget(samples);
    const sptr<RenderTarget>  destination = makeTarget(1U);
    const sptr<Geometry>      geometry    = makeFullScreenTriangle();
    const sptr<ShaderProgram> program     = makeProgram();
    const sptr<ShaderProgram> copy        = makeCopyProgram();

    // A PICTURE IN THE SOURCE first (the constant colour over the clear), then the copy that shows it.
    ASSERT_EQ(backend->executeFrame(drawingFrame(source.get(), constantDraw(program, geometry)), nullptr), PresentOutcome::Skipped);

    DrawPacket show;
    show.kind                = DrawKind::Fullscreen;
    show.view.camera         = identityCamera();
    show.source              = source.get();
    show.program_description = copy->description();
    ASSERT_EQ(backend->executeFrame(drawingFrame(destination.get(), std::move(show)), nullptr), PresentOutcome::Skipped);

    const ColorReadback read = backend->readColorImage(destination, 0);
    ASSERT_TRUE(read.ok()) << "the copy's destination was refused: " << static_cast<int>(read.status);
    ASSERT_EQ(read.values.size(), static_cast<std::size_t>(kTargetSize * kTargetSize) * 4U);

    const std::array<int, 4> centre = pixelAt(read.values, kTargetSize / 2, kTargetSize / 2);
    const std::array<int, 4> corner = pixelAt(read.values, 0, 0);
    printPixel("copy centre", centre);
    printPixel("copy corner", corner);

    // THE COPY SAMPLED THE RESOLVED PICTURE, not the clear and not a sample buffer only the rasteriser can read.
    expectFragmentColor(centre, "the copy's centre");
    expectFragmentColor(corner, "the copy's corner");
    EXPECT_EQ(backend->diagnosticCount(DiagnosticCategory::ContentSkipped), 0U) << "the copy packet was skipped";

    backend->shutdown();
}

TEST(VkMsaaTest, ASecondPassIntoOneMultisampledPictureKeepsWhatTheFirstDrew)
{
    // THE FRAME THE FORWARD RECIPE BUILDS: ONE multisampled target, several passes into it (main, background,
    // transparent). The resolve belongs to the frame's LAST writer, so every earlier pass' sample buffers are stored
    // and the pass after it loads them. A store dropped on an earlier pass - the rule that read "this target resolves"
    // instead of "this pass resolves" - makes the second pass blend onto undefined sample content, which an
    // immediate-mode driver hides (the bytes survive) and a tiler does not.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    const std::uint32_t samples = pictureSamples(backend->capabilities().limits.max_samples);
    if (samples <= 1U) {
        GTEST_SKIP() << "this device genuinely reports no multisampling (Capabilities::limits.max_samples is 1)";
    }
    std::printf("[vk-msaa] two passes into one %u-sample picture\n", samples);

    const sptr<RenderTarget>  target   = makeTarget(samples);
    const sptr<ShaderProgram> program  = makeProgram();
    const sptr<Geometry>      geometry = makeCentreTriangle();
    // One pass object per entry: a pass is the identity a backend keys per-pass state by (see FrameDescription::Pass).
    const sptr<vn::graphics::RenderPass> first_pass = vn::make_shared<vn::graphics::RenderPass>();
    const sptr<vn::graphics::RenderPass> second_pass = vn::make_shared<vn::graphics::RenderPass>();

    FrameDescription frame;
    {
        FrameDescription::Pass entry;
        entry.pass  = first_pass.get();
        entry.order = 0;
        PassDraw clear_pass;
        clear_pass.target                         = target.get();
        clear_pass.attachment_policy              = AttachmentPolicy{};
        clear_pass.attachment_policy->color       = Colorf(1.0F, 0.0F, 0.0F, 1.0F); // RED
        clear_pass.attachment_policy->clear_depth = true;
        entry.draw                                = std::move(clear_pass);
        frame.passes.push_back(std::move(entry));
    }
    {
        FrameDescription::Pass entry;
        entry.pass  = second_pass.get();
        entry.order = 1;
        PassDraw draw_pass;
        draw_pass.target = target.get();
        // KEEP THE PICTURE, OWN THE DEPTH (the HUD spelling): the colour this pass blends onto is the first pass'.
        draw_pass.attachment_policy = AttachmentPolicy::depthOnly();
        draw_pass.packets.push_back(constantDraw(program, geometry));
        entry.draw = std::move(draw_pass);
        frame.passes.push_back(std::move(entry));
    }

    ASSERT_EQ(backend->executeFrame(frame, nullptr), PresentOutcome::Skipped);

    const ColorReadback read = backend->readColorImage(target, 0);
    ASSERT_TRUE(read.ok()) << "the multisampled target's readback was refused: " << static_cast<int>(read.status);
    ASSERT_EQ(read.values.size(), static_cast<std::size_t>(kTargetSize * kTargetSize) * 4U);

    const std::array<int, 4> centre = pixelAt(read.values, kTargetSize / 2, kTargetSize / 2);
    const std::array<int, 4> corner = pixelAt(read.values, 0, 0);
    printPixel("second-pass centre", centre);
    printPixel("second-pass corner", corner);

    // THE CENTRE IS THE SECOND PASS' TRIANGLE AND THE CORNER IS WHAT THE FIRST PASS CLEARED: the resolve averaged
    // samples the earlier pass had STORED, so both passes are in the picture.
    expectFragmentColor(centre, "the second pass' centre");
    EXPECT_LE(std::abs(corner[0] - 255), 1) << "the corner is not the red the first pass cleared: the samples the "
                                                "second pass loaded were not the ones the first pass wrote";
    EXPECT_LE(std::abs(corner[1] - 0), 1);
    EXPECT_LE(std::abs(corner[2] - 0), 1);
    EXPECT_EQ(backend->diagnosticCount(DiagnosticCategory::ContentSkipped), 0U) << "a pass of the frame was skipped";

    backend->shutdown();
}

TEST(VkMsaaTest, AFirstPassOfAFrameDoesNotLoadSamplesAnEarlierFrameDiscarded)
{
    // A MULTISAMPLED SET DOES NOT CARRY SAMPLES ACROSS FRAMES: the last writer of a frame resolves and stores its
    // sample buffers DontCare, so the next frame's first pass has nothing of those samples to load. A policy that
    // asks to keep the colour (depthOnly) on that first pass must still clear the sample buffer (the group rule
    // turns Load on a set with no picture into Clear), while an earlier pass of the SAME frame still keeps what it
    // drew (pinned by `ASecondPassIntoOneMultisampledPictureKeepsWhatTheFirstDrew`). Before the frame-scoped write
    // ledger, the load read the set's frame-spanning `fresh` flag, which stayed false after frame one, so frame two
    // loaded samples the previous frame's resolve had discarded (undefined on a tiler; red survives on lavapipe).
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    const std::uint32_t samples = pictureSamples(backend->capabilities().limits.max_samples);
    if (samples <= 1U) {
        GTEST_SKIP() << "this device genuinely reports no multisampling (Capabilities::limits.max_samples is 1)";
    }

    const sptr<RenderTarget>              target = makeTarget(samples);
    const sptr<vn::graphics::RenderPass> first_pass  = vn::make_shared<vn::graphics::RenderPass>();
    const sptr<vn::graphics::RenderPass> second_pass = vn::make_shared<vn::graphics::RenderPass>();

    FrameDescription first_frame;
    {
        FrameDescription::Pass entry;
        entry.pass  = first_pass.get();
        entry.order = 0;
        PassDraw clear_pass;
        clear_pass.target                         = target.get();
        clear_pass.attachment_policy              = AttachmentPolicy{};
        clear_pass.attachment_policy->color       = Colorf(1.0F, 0.0F, 0.0F, 1.0F); // RED
        clear_pass.attachment_policy->clear_depth = true;
        entry.draw                                = std::move(clear_pass);
        first_frame.passes.push_back(std::move(entry));
    }
    FrameDescription second_frame;
    {
        FrameDescription::Pass entry;
        entry.pass  = second_pass.get();
        entry.order = 0;
        PassDraw keep_pass;
        keep_pass.target           = target.get();
        keep_pass.attachment_policy = AttachmentPolicy::depthOnly(); // keep colour, clear depth
        keep_pass.attachment_policy->color = Colorf(0.0F, 0.0F, 0.0F, 1.0F); // BLACK clear if the load cannot be kept
        entry.draw                 = std::move(keep_pass);
        second_frame.passes.push_back(std::move(entry));
    }

    ASSERT_EQ(backend->executeFrame(first_frame, nullptr), PresentOutcome::Skipped);
    const ColorReadback first_read = backend->readColorImage(target, 0);
    ASSERT_TRUE(first_read.ok()) << "the first frame's clear was not readable: " << static_cast<int>(first_read.status);
    EXPECT_EQ(pixelAt(first_read.values, kTargetSize / 2, kTargetSize / 2), (std::array<int, 4>{ 255, 0, 0, 255 }));

    ASSERT_EQ(backend->executeFrame(second_frame, nullptr), PresentOutcome::Skipped);
    const ColorReadback second_read = backend->readColorImage(target, 0);
    ASSERT_TRUE(second_read.ok()) << "the second frame's picture was not readable: " << static_cast<int>(second_read.status);
    EXPECT_EQ(pixelAt(second_read.values, kTargetSize / 2, kTargetSize / 2), (std::array<int, 4>{ 0, 0, 0, 255 }))
        << "the first pass of a new frame loaded sample buffers the earlier frame's resolve discarded";
    EXPECT_EQ(backend->diagnosticCount(DiagnosticCategory::ContentSkipped), 0U);
    backend->shutdown();
}

TEST(VkMsaaTest, AnOverLimitRequestIsRefusedNotLowered)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    const vn::graphics::Capabilities capabilities = backend->capabilities();
    // ABOVE THE LIMIT ON PURPOSE: twice the largest count the device offers. Nothing is built at another count (see
    // ADR-2026-11-14-sample-count-refused-not-lowered) - `RenderTarget::samples()` must never say a number the images
    // are not drawn with - so the target stays unbuilt and the passes that name it are skipped.
    const std::uint32_t requested = capabilities.limits.max_samples * 2U;
    std::printf("[vk-msaa] asking for %u samples where the device's limit is %u\n", requested, capabilities.limits.max_samples);

    std::vector<RenderDiagnostic> driver_messages;
    backend->setDiagnosticSink([&driver_messages](const RenderDiagnostic& diagnostic) { driver_messages.push_back(diagnostic); });
    const std::size_t reported_before = backend->diagnosticCount(DiagnosticCategory::UnsupportedRequest);

    const sptr<RenderTarget>  target   = makeTarget(requested);
    const sptr<ShaderProgram> program  = makeProgram();
    const sptr<Geometry>      geometry = makeFullScreenTriangle();

    // THE FIRST FRAME: the target is refused (one sentence), and NOTHING is recorded for it.
    (void)backend->executeFrame(drawingFrame(target.get(), constantDraw(program, geometry)), nullptr);

    const std::size_t reported_once = backend->diagnosticCount(DiagnosticCategory::UnsupportedRequest);
    EXPECT_EQ(reported_once, reported_before + 1U) << "an unbuildable sample count is reported exactly once";

    // NOTHING WAS BUILT, SO NOTHING WAS DRAWN: the frame's own counters say so, and the readback has no picture.
    const FrameReport report = backend->frameReport();
    ASSERT_TRUE(report.counters.has_value());
    EXPECT_EQ(report.counters->draw_packets, 0U) << "a pass whose target was not built recorded a draw packet";
    const ColorReadback read = backend->readColorImage(target, 0);
    EXPECT_FALSE(read.ok()) << "a target that was not built answered pixels";
    EXPECT_EQ(read.status, ReadbackStatus::NotReady);

    // A SECOND FRAME OF THE SAME REQUEST: refused again (still nothing drawn), but SAID only once.
    (void)backend->executeFrame(drawingFrame(target.get(), constantDraw(program, geometry)), nullptr);
    EXPECT_EQ(backend->diagnosticCount(DiagnosticCategory::UnsupportedRequest), reported_once)
        << "the same unbuildable request was reported again: the report is supposed to happen ONCE per device";
    const FrameReport again = backend->frameReport();
    ASSERT_TRUE(again.counters.has_value());
    EXPECT_EQ(again.counters->draw_packets, 0U);

    EXPECT_EQ(backend->diagnosticCount(DiagnosticCategory::CompileFailed), 0U);
    for (const RenderDiagnostic& message : driver_messages) {
        EXPECT_NE(message.severity, DiagnosticSeverity::Error)
            << "the driver rejected an object of the refused frame: "
            << std::string(reinterpret_cast<const char*>(message.message.data()), message.message.size());
    }

    backend->shutdown();
}

TEST(VkMsaaTest, ACountTheDeviceDoesNotOfferIsRefusedToo)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    // THREE IS BETWEEN TWO COUNTS: the legal ones are powers of two (see Capabilities::max_samples), so no device offers
    // it. Rounding it down would leave `samples()` and the images at two different numbers, which is why it is refused.
    constexpr std::uint32_t kNotACount = 3U;
    std::printf("[vk-msaa] asking for %u samples, which is not a sample count\n", kNotACount);

    std::vector<RenderDiagnostic> driver_messages;
    backend->setDiagnosticSink([&driver_messages](const RenderDiagnostic& diagnostic) { driver_messages.push_back(diagnostic); });
    const std::size_t reported_before = backend->diagnosticCount(DiagnosticCategory::UnsupportedRequest);

    const sptr<RenderTarget>  target   = makeTarget(kNotACount);
    const sptr<ShaderProgram> program  = makeProgram();
    const sptr<Geometry>      geometry = makeFullScreenTriangle();

    (void)backend->executeFrame(drawingFrame(target.get(), constantDraw(program, geometry)), nullptr);

    EXPECT_EQ(backend->diagnosticCount(DiagnosticCategory::UnsupportedRequest), reported_before + 1U)
        << "a count the device does not offer has to be reported";
    const FrameReport report = backend->frameReport();
    ASSERT_TRUE(report.counters.has_value());
    EXPECT_EQ(report.counters->draw_packets, 0U) << "the pass recorded a draw packet into a target that was not built";

    const ColorReadback read = backend->readColorImage(target, 0);
    EXPECT_FALSE(read.ok());
    EXPECT_EQ(read.status, ReadbackStatus::NotReady);

    // THE SENTENCE NAMES THE NUMBER, because "why was my target not built" is answered by the message or not at all.
    const bool named = std::any_of(driver_messages.begin(), driver_messages.end(), [](const RenderDiagnostic& message) {
        const std::string text(reinterpret_cast<const char*>(message.message.data()), message.message.size());
        return text.find("3 samples per pixel") != std::string::npos;
    });
    EXPECT_TRUE(named) << "the diagnostic did not name the count that was refused";

    EXPECT_EQ(backend->diagnosticCount(DiagnosticCategory::CompileFailed), 0U);
    backend->shutdown();
}

TEST(VkMsaaTest, ASampleableDepthResolvesWithTheColour)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    const vn::graphics::Capabilities capabilities = backend->capabilities();
    const std::uint32_t              samples      = pictureSamples(capabilities.limits.max_samples);
    if (samples <= 1U) {
        GTEST_SKIP() << "this device genuinely reports no multisampling (Capabilities::limits.max_samples is 1)";
    }

    // A DEPTH A SHADER SAMPLES PLUS MULTISAMPLING (backlog T40): the target BUILDS, the pass runs and the colour is
    // the fragment stage's - the depth half of the same shape is proved by `VkShadowTest.AMultisampledMapCastsThe-
    // SameShadow`, which samples the resolved picture and compares it against a single-sampled map's.
    std::printf("[vk-msaa] asking for %u samples with a sampleable depth (limit %u)\n", samples, capabilities.limits.max_samples);
    std::vector<RenderDiagnostic> driver_messages;
    backend->setDiagnosticSink([&driver_messages](const RenderDiagnostic& diagnostic) { driver_messages.push_back(diagnostic); });
    const std::size_t reported_before = backend->diagnosticCount(DiagnosticCategory::UnsupportedRequest);

    const sptr<RenderTarget>  target   = makeTarget(samples); // the SDK default: the depth may be sampled
    ASSERT_TRUE(target->isDepthPromoted()) << "this case exists because the default asks for a sampleable depth";
    const sptr<ShaderProgram> program  = makeProgram();
    const sptr<Geometry>      geometry = makeFullScreenTriangle();

    (void)backend->executeFrame(drawingFrame(target.get(), constantDraw(program, geometry)), nullptr);

    EXPECT_EQ(backend->diagnosticCount(DiagnosticCategory::UnsupportedRequest), reported_before)
        << "a multisampled target with a depth attachment is served now (see TargetObjects::depthPicture)";
    const FrameReport report = backend->frameReport();
    ASSERT_TRUE(report.counters.has_value());
    EXPECT_EQ(report.counters->draw_packets, 1U) << "the pass into the multisampled depth-attached target was skipped";

    const ColorReadback read = backend->readColorImage(target, 0);
    ASSERT_TRUE(read.ok()) << "the resolved colour readback was refused: " << static_cast<int>(read.status);
    ASSERT_EQ(read.values.size(), static_cast<std::size_t>(kTargetSize * kTargetSize) * 4U);
    expectFragmentColor(pixelAt(read.values, kTargetSize / 2, kTargetSize / 2), "the multisampled centre");

    EXPECT_EQ(backend->diagnosticCount(DiagnosticCategory::CompileFailed), 0U);
    for (const RenderDiagnostic& message : driver_messages) {
        EXPECT_NE(message.severity, DiagnosticSeverity::Error)
            << "the driver rejected an object of the multisampled frame: "
            << std::string(reinterpret_cast<const char*>(message.message.data()), message.message.size());
    }

    backend->shutdown();
}
