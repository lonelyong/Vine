/**
 * @brief M3's acceptance: MRT clears/writes per attachment, a resize keeps the pipelines, and the pass' depth policy
 *        decides which fragment survives.
 *
 * What each case pins:
 *   - MRT: every colour attachment is its own image, cleared to its OWN colour (`AttachmentPolicy::extra_colors`) and
 *     written by its own fragment output location - two facts a single-attachment target cannot tell apart;
 *   - RESIZE: an extent change replaces the images but not the SHAPE (formats, depth, samples), so the pipeline is
 *     REUSED (`Device::contentPipelines()` does not move); a SHAPE change does rebuild it. That is `planTarget`'s
 *     ResizeInPlace vs Rebuild, observed from outside;
 *   - DEPTH: the default pass policy tests and writes depth (the SDK projection puts the near plane at clip z = -1,
 *     and the backend stores it as the larger device depth), so a farther fragment drawn later must be rejected;
 *     with `DepthPolicy::Disabled` the later fragment wins.
 *
 * The device cases skip on a machine with no Vulkan device, like every device case in this repository.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <future>
#include <memory>
#include <optional>
#include <string_view>
#include <thread>
#include <vector>

#include <vine/Buffer.hpp>
#include <vine/String.hpp>
#include <vine/graphics/CameraSnapshot.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Primitive.hpp>
#include <vine/graphics/RenderBackendRegistry.hpp>
#include <vine/graphics/DrawItem.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/Readback.hpp>
#include <vine/graphics/ShaderProgram.hpp>
#include <vine/graphics/StateResolution.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/math/Vector3.hpp>

#include <vine/backend_vk/internal/Device.hpp>
#include <vine/backend_vk/internal/PassTarget.hpp>
#include <vine/backend_vk/internal/TargetObjects.hpp>

#include "PlanTestSupport.hpp"

using vn::Colorf;
using vn::sptr;
using vn::String;
using vn::graphics::AttachmentPolicy;
using vn::graphics::CameraSnapshot;
using vn::graphics::ColorReadback;
using vn::graphics::DepthPolicy;
using vn::graphics::DepthReadback;
using vn::graphics::DeviceDesc;
using vn::graphics::DevicePresentation;
using vn::graphics::DrawItem;
using vn::graphics::DrawKind;
using vn::graphics::DrawPacket;
using vn::graphics::FrameDescription;
using vn::graphics::Geometry;
using vn::graphics::PassDraw;
using vn::graphics::PassRenderState;
using vn::graphics::Primitive;
using vn::graphics::ReadbackStatus;
using vn::graphics::RenderBackendRegistry;
using vn::graphics::RenderTarget;
using vn::graphics::ShaderProgram;
using vn::graphics::ShaderStage;
using vn::graphics::ShaderStageType;
using vn::graphics::Topology;

namespace
{

/// @brief The M4 content ABI: the camera pair is the 128-byte push (what the draw block used to carry is derived
///        inside it).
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

/// @brief A fragment stage writing one opaque colour.
constexpr const char8_t* kRedFragment = u8R"(
#version 450
layout(location = 0) out vec4 out_color;
void main() { out_color = vec4(1.0, 0.0, 0.0, 1.0); }
)";

constexpr const char8_t* kGreenFragment = u8R"(
#version 450
layout(location = 0) out vec4 out_color;
void main() { out_color = vec4(0.0, 1.0, 0.0, 1.0); }
)";

/// @brief A fragment stage writing three attachments - the MRT case.
constexpr const char8_t* kMrFragment = u8R"(
#version 450
layout(location = 0) out vec4 out_color0;
layout(location = 1) out vec4 out_color1;
layout(location = 2) out vec4 out_color2;
void main()
{
    out_color0 = vec4(1.0, 0.0, 0.0, 1.0);
    out_color1 = vec4(0.0, 1.0, 0.0, 1.0);
    out_color2 = vec4(0.0, 0.0, 1.0, 1.0);
}
)";

/// @brief A vertex stage that ALSO states a point size: a POINT_LIST pipeline is invalid without one
///        (VUID-VkGraphicsPipelineCreateInfo-topology-00737), which is the layer's way of saying the size is
///        authored by the shader and not by the pipeline.
constexpr const char8_t* kPointVertexStage = u8R"(
#version 450
layout(location = 0) in vec3 in_position;

layout(push_constant) uniform PushConstants
{
    mat4 projection;
    mat4 modelView;
} vn_pc;

void main()
{
    gl_Position  = vn_pc.projection * vn_pc.modelView * vec4(in_position, 1.0);
    gl_PointSize = 6.0;
}
)";

[[nodiscard]] sptr<ShaderProgram> makeProgram(const char8_t* fragment_source)
{
    auto program = vn::make_shared<ShaderProgram>();
    program->setName(u8"vk_m3_program");
    program->addStage(ShaderStage{ ShaderStageType::Vertex, String(kVertexStage), String(u8"main") });
    program->addStage(ShaderStage{ ShaderStageType::Fragment, String(fragment_source), String(u8"main") });
    return program;
}

/**
 * @brief Builds a two-stage program with an explicit vertex stage (see kPointVertexStage).
 */
[[nodiscard]] sptr<ShaderProgram> makeProgramWithVertex(const char8_t* vertex_source, const char8_t* fragment_source)
{
    auto program = vn::make_shared<ShaderProgram>();
    program->setName(u8"vk_m3_program_with_vertex");
    program->addStage(ShaderStage{ ShaderStageType::Vertex, String(vertex_source), String(u8"main") });
    program->addStage(ShaderStage{ ShaderStageType::Fragment, String(fragment_source), String(u8"main") });
    return program;
}

/**
 * @brief Builds an indexed triangle in clip space at depth @p z (a SMALLER z is nearer: the SDK projection puts the near plane at clip z = -1, which the
 *   backend stores as the larger device depth).
 */
[[nodiscard]] sptr<Geometry> makeTriangle(float z)
{
    std::vector<float> positions{
        -0.75F, -0.75F, z,
        0.75F,  -0.75F, z,
        0.0F,   0.75F,  z,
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

/**
 * @brief Builds a target with @p color_count RGBA8 attachments and D24 depth.
 */
[[nodiscard]] sptr<RenderTarget> makeTarget(int color_count, int width = 64, int height = 64)
{
    auto target = vn::make_shared<RenderTarget>();
    target->setName(String(u8"vk_m3_target"));
    for (int index = 0; index < color_count; ++index) {
        target->attachColor(RenderTarget::ColorFormat::RGBA8);
    }
    target->attachDepth(RenderTarget::DepthFormat::D24);
    target->setSize(width, height);
    return target;
}

/**
 * @brief Builds a 64x64-style target with one RGBA8 attachment and a depth attachment of @p format.
 *
 * D32F is the format a depth READBACK can decode: D24 is Vulkan's COMBINED depth/stencil image, which has no plain
 * depth copy (see the refusal case at the end of this file, and the SDK's own `depthBytesPerTexel`).
 */
[[nodiscard]] sptr<RenderTarget> makeDepthTarget(int width, int height, RenderTarget::DepthFormat format, std::uint32_t samples = 1U)
{
    auto target = vn::make_shared<RenderTarget>();
    target->setName(String(u8"vk_m3_depth_target"));
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->attachDepth(format);
    target->setSize(width, height);
    target->setSamples(samples);
    return target;
}

/**
 * @brief Builds an indexed quad in clip space at depth @p z, covering x in [-1, 0] and y in [0, 1].
 *
 * The SDK's clip space is y-UP and the backend folds y down, so this quad is the image's TOP-LEFT quarter. One
 * readback can then pin two facts about the packed copy at once: row-major (the depth sits in the first half of the
 * rows) and row length (the first half of the columns, not wrapped).
 */
[[nodiscard]] sptr<Geometry> makeCornerQuad(float z)
{
    std::vector<float> positions{
        -1.0F, 0.0F, z,
        0.0F,  0.0F, z,
        0.0F,  1.0F, z,
        -1.0F, 1.0F, z,
    };
    std::vector<std::uint32_t> indices{ 0U, 1U, 2U, 0U, 2U, 3U };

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

/**
 * @brief Builds an indexed quad in clip space at depth @p z, covering x in [@p x0, @p x1] and y in [@p y0, @p y1].
 *
 * The general form of makeCornerQuad: a case that needs "this pass covered THIS region and no other" states the
 * region rather than reusing a quarter and hunting for pixels near its edge.
 */
[[nodiscard]] sptr<Geometry> makeRectQuad(float x0, float y0, float x1, float y1, float z)
{
    std::vector<float> positions{
        x0, y0, z,
        x1, y0, z,
        x1, y1, z,
        x0, y1, z,
    };
    std::vector<std::uint32_t> indices{ 0U, 1U, 2U, 0U, 2U, 3U };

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

/**
 * @brief A camera with identity matrices, so the triangle's clip-space positions ARE the picture.
 */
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
 * @brief One command drawing @p geometry with @p program.
 */
DrawItem commandOf(const sptr<Geometry>& geometry, const sptr<ShaderProgram>& program)
{
    DrawItem command(geometry, nullptr, vn::math::Mat4d{});
    command.program             = program;
    command.program_description = program->description();
    return command;
}

/**
 * @brief A frame with ONE pass that clears @p target (with @p clear) and issues @p commands.
 */
FrameDescription drawingFrame(RenderTarget* target, const AttachmentPolicy& clear, PassRenderState state, std::vector<DrawItem> commands)
{
    auto list = std::make_shared<std::vector<DrawItem>>(std::move(commands));

    DrawPacket draw;
    draw.kind     = DrawKind::Scene;
    draw.view.camera   = identityCamera();
    draw.commands = list;

    FrameDescription frame;
    FrameDescription::Pass entry;
    entry.pass = vn::test::framePassForTest();
    PassDraw pass;
    pass.target = target;
    pass.attachment_policy = clear;
    pass.state  = state;
    pass.packets.push_back(std::move(draw));
    entry.draw = std::move(pass);
    frame.passes.push_back(std::move(entry));
    return frame;
}

/**
 * @brief The RGBA8 pixel at (@p x, @p y) of a packed readback of @p width pixels per row.
 */
std::array<int, 4> pixelAt(const std::vector<std::uint8_t>& pixels, int width, int x, int y)
{
    const std::size_t index = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4U;
    return { pixels[index + 0U], pixels[index + 1U], pixels[index + 2U], pixels[index + 3U] };
}

/**
 * @brief The packed byte a linear colour component writes (one UNORM step of rounding is allowed by callers).
 */
int byteOf(float value)
{
    return static_cast<int>(value * 255.0F + 0.5F);
}

/**
 * @brief Asserts one pixel is @p expected within one UNORM step.
 */
void expectPixel(const std::vector<std::uint8_t>& pixels, int width, int x, int y, const std::array<int, 4>& expected, const char* what)
{
    const std::array<int, 4> actual = pixelAt(pixels, width, x, y);
    for (int channel = 0; channel < 4; ++channel) {
        EXPECT_LE(std::abs(actual[channel] - expected[channel]), 1) << what << ": channel " << channel << " is " << actual[channel] << ", expected " << expected[channel];
    }
}

} // namespace

TEST(VkContentTargetTest, EveryColourAttachmentIsClearedAndWrittenOnItsOwn)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    ASSERT_GE(backend->capabilities().limits.max_color_attachments, 3U) << "M3 serves MRT up to four attachments";

    const sptr<RenderTarget>  target   = makeTarget(3);
    const sptr<ShaderProgram> program  = makeProgram(kMrFragment);
    const sptr<Geometry>      geometry = makeTriangle(0.5F);

    AttachmentPolicy clear;
    clear.color        = Colorf(0.25F, 0.5F, 0.75F, 1.0F);
    clear.extra_colors = { Colorf(0.1F, 0.2F, 0.3F, 1.0F), Colorf(0.4F, 0.5F, 0.6F, 1.0F) };

    const vn::graphics::PresentOutcome outcome =
        backend->executeFrame(drawingFrame(target.get(), clear, PassRenderState{}, { commandOf(geometry, program) }));
    EXPECT_EQ(outcome, vn::graphics::PresentOutcome::Skipped);

    // EVERY ATTACHMENT, READ ON ITS OWN. The centre is where the triangle is; the corner is where only the clear is.
    const std::array<std::array<int, 4>, 3> written{ { { 255, 0, 0, 255 }, { 0, 255, 0, 255 }, { 0, 0, 255, 255 } } };
    const std::array<Colorf, 3>             cleared{ clear.color, clear.extra_colors[0], clear.extra_colors[1] };
    for (int attachment = 0; attachment < 3; ++attachment) {
        const ColorReadback read = backend->readColorImage(target, attachment);
        ASSERT_TRUE(read.ok()) << "attachment " << attachment << " refused: " << static_cast<int>(read.status);
        const std::vector<std::uint8_t>& pixels = read.values;
        ASSERT_EQ(pixels.size(), std::size_t{ 64U * 64U } * 4U);

        expectPixel(pixels, 64, 32, 32, written[attachment], "the attachment's fragment output");
        expectPixel(pixels,
                    64,
                    2,
                    2,
                    { byteOf(cleared[attachment].r), byteOf(cleared[attachment].g), byteOf(cleared[attachment].b), byteOf(cleared[attachment].a) },
                    "the attachment's own clear colour");
    }

    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U);
    backend->shutdown();
}

TEST(VkContentTargetTest, EachColourAttachmentLoadsOrClearsOnItsOwn)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    ASSERT_GE(backend->capabilities().limits.max_color_attachments, 3U) << "this case states three attachments";

    const sptr<RenderTarget>  target   = makeTarget(3);
    const sptr<ShaderProgram> program  = makeProgram(kMrFragment);
    const sptr<Geometry>      geometry = makeTriangle(0.5F);

    // FIRST FRAME: every attachment holds a distinct colour, so a later LOAD has something visible to keep.
    AttachmentPolicy first;
    first.color        = Colorf(0.25F, 0.5F, 0.75F, 1.0F);
    first.extra_colors = { Colorf(0.1F, 0.2F, 0.3F, 1.0F), Colorf(0.4F, 0.5F, 0.6F, 1.0F) };
    ASSERT_EQ(backend->executeFrame(drawingFrame(target.get(), first, PassRenderState{}, { commandOf(geometry, program) })),
              vn::graphics::PresentOutcome::Skipped);

    // SECOND FRAME: ONE pass, THREE answers - attachment 0 clears, attachment 1 keeps frame one's picture, attachment 2
    // is discarded (see AttachmentPolicy::color_ops). A per-role pair could not express this.
    AttachmentPolicy second;
    second.color     = Colorf(1.0F, 0.0F, 1.0F, 1.0F);
    second.color_ops = {
        vn::graphics::AttachmentOps{ vn::graphics::LoadOp::Clear,    vn::graphics::StoreOp::Store    },
        vn::graphics::AttachmentOps{ vn::graphics::LoadOp::Load,     vn::graphics::StoreOp::Store    },
        vn::graphics::AttachmentOps{ vn::graphics::LoadOp::DontCare, vn::graphics::StoreOp::DontCare }
    };
    ASSERT_EQ(backend->executeFrame(drawingFrame(target.get(), second, PassRenderState{}, { commandOf(geometry, program) })),
              vn::graphics::PresentOutcome::Skipped);

    // THE CORNER: the triangle never reaches it, so it shows only what the load/clear did. Attachment 0 is magenta;
    // attachment 1 still holds frame one's own clear; attachment 2's contents are undefined and are not asserted.
    const ColorReadback attachment0 = backend->readColorImage(target, 0);
    ASSERT_TRUE(attachment0.ok()) << "attachment 0 refused: " << static_cast<int>(attachment0.status);
    expectPixel(attachment0.values, 64, 2, 2, { 255, 0, 255, 255 }, "attachment 0's own Clear");
    const ColorReadback attachment1 = backend->readColorImage(target, 1);
    ASSERT_TRUE(attachment1.ok()) << "attachment 1 refused: " << static_cast<int>(attachment1.status);
    expectPixel(attachment1.values, 64, 2, 2, { byteOf(0.1F), byteOf(0.2F), byteOf(0.3F), 255 }, "attachment 1's Load of frame one");

    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U);
    backend->shutdown();
}

TEST(VkContentTargetTest, AResizeKeepsThePipelinesAndAShapeChangeRebuildsThem)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    const sptr<RenderTarget>  target   = makeTarget(1);
    const sptr<ShaderProgram> program  = makeProgram(kRedFragment);
    const sptr<Geometry>      geometry = makeTriangle(0.5F);
    const std::vector<DrawItem>   commands{ commandOf(geometry, program) };

    AttachmentPolicy clear;
    clear.color = Colorf(0.0F, 0.0F, 0.0F, 1.0F);

    const auto drawAndProbeCentre = [&](int width, int height) {
        const vn::graphics::PresentOutcome outcome = backend->executeFrame(drawingFrame(target.get(), clear, PassRenderState{}, commands));
        EXPECT_EQ(outcome, vn::graphics::PresentOutcome::Skipped);
        const ColorReadback read = backend->readColorImage(target, 0);
        EXPECT_TRUE(read.ok()) << "readback refused: " << static_cast<int>(read.status);
        const std::vector<std::uint8_t>& pixels = read.values;
        if (pixels.size() == static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U) {
            expectPixel(pixels, width, width / 2, height / 2, { 255, 0, 0, 255 }, "the triangle after the frame");
        }
        else {
            EXPECT_EQ(pixels.size(), static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U);
        }
    };

    drawAndProbeCentre(64, 64);
    const std::uint64_t afterFirstFrame = device->contentPipelines();
    EXPECT_EQ(afterFirstFrame, 1U) << "one program, one layout: the first frame builds one pipeline";

    // RESIZE IN PLACE: new images and a new framebuffer, the SAME render passes - so the pipeline is reused.
    target->setSize(96, 48);
    drawAndProbeCentre(96, 48);
    EXPECT_EQ(device->contentPipelines(), afterFirstFrame) << "an extent change recompiled the content pipeline";

    // SHAPE CHANGE: a second colour attachment is a different render pass, so a different pipeline.
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->setSize(64, 64);
    drawAndProbeCentre(64, 64);
    EXPECT_EQ(device->contentPipelines(), afterFirstFrame + 1U) << "a shape change must rebuild the pipeline";

    // And a steady frame after that leaves it alone again.
    drawAndProbeCentre(64, 64);
    EXPECT_EQ(device->contentPipelines(), afterFirstFrame + 1U);

    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U);
    backend->shutdown();
}

TEST(VkContentTargetTest, ThePassDepthPolicyDecidesWhichFragmentSurvives)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    const sptr<ShaderProgram> green_program = makeProgram(kGreenFragment);
    const sptr<ShaderProgram> red_program   = makeProgram(kRedFragment);
    const sptr<Geometry>      near_geometry = makeTriangle(0.25F); // near: SMALLER clip z
    const sptr<Geometry>      far_geometry  = makeTriangle(0.75F);

    // NEAR first, FAR second: the default policy tests and writes depth, so the far fragment is rejected.
    const std::vector<DrawItem> ordered{ commandOf(near_geometry, green_program), commandOf(far_geometry, red_program) };

    AttachmentPolicy clear;
    clear.color = Colorf(0.0F, 0.0F, 0.0F, 1.0F);

    {
        const sptr<RenderTarget> target = makeTarget(1);
        backend->executeFrame(drawingFrame(target.get(), clear, PassRenderState{}, ordered));

        const ColorReadback read = backend->readColorImage(target, 0);
        ASSERT_TRUE(read.ok());
        expectPixel(read.values, 64, 32, 32, { 0, 255, 0, 255 }, "the nearer fragment drawn first must keep the pixel");
    }

    // THE SAME ORDER with depth disabled: nothing is tested, so the later fragment wins.
    {
        PassRenderState no_depth;
        no_depth.depth = DepthPolicy::Disabled;

        const sptr<RenderTarget> target = makeTarget(1);
        backend->executeFrame(drawingFrame(target.get(), clear, no_depth, ordered));

        const ColorReadback read = backend->readColorImage(target, 0);
        ASSERT_TRUE(read.ok());
        expectPixel(read.values, 64, 32, 32, { 255, 0, 0, 255 }, "a pass with depth disabled must let the later draw win");
    }

    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U);
    backend->shutdown();
}

/**
 * @brief The depth attachment reads back as normalised, row-major values - one per texel, the picture the frame left.
 *
 * WHY A CORNER QUAD. The geometry covers the image's top-left quarter only, so one readback says both things a packed
 * copy can get wrong: the ROW ORDER (a flipped read would report the depth at the bottom) and the ROW LENGTH (a short
 * stride would wrap the columns). The depth value is exact: clip z = 0.5 folds to `0.5 - 0.5 z` = 0.25, and D32F
 * stores the float the fragment wrote.
 */
TEST(VkContentTargetTest, TheDepthAttachmentReadsBackAsNormalisedRowMajorValues)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    const sptr<RenderTarget>  target   = makeDepthTarget(64, 64, RenderTarget::DepthFormat::D32F);
    const sptr<ShaderProgram> program  = makeProgram(kGreenFragment);
    const sptr<Geometry>      geometry = makeCornerQuad(0.5F);

    AttachmentPolicy clear;
    clear.color = Colorf(0.0F, 0.0F, 0.0F, 1.0F);
    clear.clear_depth = true;

    EXPECT_EQ(backend->executeFrame(drawingFrame(target.get(), clear, PassRenderState{}, { commandOf(geometry, program) })),
              vn::graphics::PresentOutcome::Skipped);

    const DepthReadback read = backend->readDepthImage(target);
    ASSERT_TRUE(read.ok()) << "the depth readback was refused: " << static_cast<int>(read.status);
    const std::vector<float>& depths = read.values;
    ASSERT_EQ(depths.size(), std::size_t{ 64U * 64U }) << "one value per texel";

    const auto depthAt = [&depths](int x, int y) { return depths[static_cast<std::size_t>(y) * 64U + static_cast<std::size_t>(x)]; };
    EXPECT_NEAR(depthAt(16, 16), 0.25F, 0.002F) << "the covered quarter carries the fragment's depth (clip z = 0.5 folds to 0.25)";
    EXPECT_FLOAT_EQ(depthAt(48, 16), 0.0F) << "outside the quad is the depth the pass cleared: the reverse-Z far plane";
    EXPECT_FLOAT_EQ(depthAt(16, 48), 0.0F) << "a vertically flipped read would see the quad's depth here";
    EXPECT_FLOAT_EQ(depthAt(48, 48), 0.0F);
    for (const float value : depths) {
        EXPECT_GE(value, 0.0F) << "a depth is a normalised value";
        EXPECT_LE(value, 1.0F);
    }

    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::TargetBuildFailed), 0U)
        << "a D32F depth attachment is a shape this device builds";
    backend->shutdown();
}

/**
 * @brief A depth readback describes the image the device BUILT, not a format the host declared afterwards.
 *
 * @details
 * - THE WINDOW IS REAL: `attachDepth` states what a target should be, and the images only follow at the next frame's
 *   announce. A read inside that window sized its copy from the host's NEW declaration, so a D16 image was copied
 *   through a D32-sized buffer: the copy wrote half of it, the decode read the other half as floats, and the answer
 *   was a picture that looked plausible and was not. The value check below is what tells a D16 decode (the quantised
 *   0.25) from that half-undefined one, and the range check is what a stray float past the picture cannot pass.
 */
TEST(VkContentTargetTest, ADepthReadbackAnswersAboutTheImageThatExistsNotALaterDeclaration)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    const sptr<RenderTarget>  target   = makeDepthTarget(64, 64, RenderTarget::DepthFormat::D16);
    const sptr<ShaderProgram> program  = makeProgram(kGreenFragment);
    const sptr<Geometry>      geometry = makeCornerQuad(0.5F);

    AttachmentPolicy clear;
    clear.color       = Colorf(0.0F, 0.0F, 0.0F, 1.0F);
    clear.clear_depth = true;

    EXPECT_EQ(backend->executeFrame(drawingFrame(target.get(), clear, PassRenderState{}, { commandOf(geometry, program) })),
              vn::graphics::PresentOutcome::Skipped);

    // THE DECLARATION CHANGES, THE IMAGE DOES NOT: no frame runs between the two lines, so the build still holds D16.
    target->attachDepth(RenderTarget::DepthFormat::D32F);

    const DepthReadback read = backend->readDepthImage(target);
    ASSERT_TRUE(read.ok()) << "the image that exists is still readable: " << static_cast<int>(read.status);
    const std::vector<float>& depths = read.values;
    ASSERT_EQ(depths.size(), std::size_t{ 64U * 64U }) << "one value per texel of the D16 image that was built";

    const auto depthAt = [&depths](int x, int y) { return depths[static_cast<std::size_t>(y) * 64U + static_cast<std::size_t>(x)]; };
    EXPECT_NEAR(depthAt(16, 16), 0.25F, 0.002F) << "the D16 image's own value (the quad's 0.25, quantised to 16 bits)";
    EXPECT_FLOAT_EQ(depthAt(48, 16), 0.0F) << "and the clear outside it";
    for (const float value : depths) {
        EXPECT_GE(value, 0.0F);
        EXPECT_LE(value, 1.0F) << "a D32-sized buffer over a D16 image would decode stray bytes past the picture";
    }

    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U);
    backend->shutdown();
}

/**
 * @brief A multisampled target's depth reads back as its RESOLVED picture, not the sample buffer.
 *
 * The render pass resolves the depth into a single-sample image (`TargetObjects::depthPicture`, `sample0`, backlog
 * T40), and that image is what a reader sees - so the depths are the single-sampled ones, one per pixel. Reading the
 * sample buffer instead would be a multi-texels-per-pixel copy, which the packed size below (width * height) rules out.
 */
TEST(VkContentTargetTest, AMultisampledTargetsDepthReadsItsResolvePicture)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    const std::uint32_t samples = std::min<std::uint32_t>(4U, backend->capabilities().limits.max_samples);
    if (samples <= 1U) {
        GTEST_SKIP() << "this device offers no multisampling (Capabilities::max_samples is 1)";
    }

    const sptr<RenderTarget>  target   = makeDepthTarget(64, 64, RenderTarget::DepthFormat::D32F, samples);
    const sptr<ShaderProgram> program  = makeProgram(kGreenFragment);
    const sptr<Geometry>      geometry = makeCornerQuad(0.5F);

    AttachmentPolicy clear;
    clear.color = Colorf(0.0F, 0.0F, 0.0F, 1.0F);
    clear.clear_depth = true;

    EXPECT_EQ(backend->executeFrame(drawingFrame(target.get(), clear, PassRenderState{}, { commandOf(geometry, program) })),
              vn::graphics::PresentOutcome::Skipped);

    const DepthReadback read = backend->readDepthImage(target);
    ASSERT_TRUE(read.ok()) << "a multisampled target's resolved depth is served now (see TargetObjects::depthPicture), refused: "
                           << static_cast<int>(read.status);
    const std::vector<float>& depths = read.values;
    ASSERT_EQ(depths.size(), std::size_t{ 64U * 64U }) << "one value per PIXEL, not per sample";

    const auto depthAt = [&depths](int x, int y) { return depths[static_cast<std::size_t>(y) * 64U + static_cast<std::size_t>(x)]; };
    // sample0 is the resolve mode, and the quad's depth is the same in every sample, so the resolved picture IS the
    // single-sampled one - at the covered quarter and at the clear alike.
    EXPECT_NEAR(depthAt(16, 16), 0.25F, 0.002F) << "the resolved picture carries the fragment's depth";
    EXPECT_FLOAT_EQ(depthAt(48, 16), 0.0F) << "and the clear outside the quad";
    EXPECT_FLOAT_EQ(depthAt(48, 48), 0.0F);

    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U);
    backend->shutdown();
}

/**
 * @brief A multisampled target that declares its depth UNREAD draws its colour, owns no depth picture, refuses a readback.
 *
 * THE DECLARATION IS `RenderTarget::setDepthPromotion(false)`, and it is what a picture drawn for humans uses (see
 * `BuiltinPipelineDesc::samples`): the sample buffer is a draw target and nothing else. So nothing is resolved at the end
 * of a pass, the record has no single-sample depth for a reader to name, and a device that can multisample colour but
 * cannot resolve a depth still draws this target - the feature is asked for only by the shape that uses it. The COLOUR
 * resolve is untouched: that is what multisampling is for, so the picture is still the averaged one.
 */
TEST(VkContentTargetTest, AnUnreadMultisampledDepthDrawsItsColourAndHasNoPicture)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    const std::uint32_t samples = std::min<std::uint32_t>(4U, backend->capabilities().limits.max_samples);
    if (samples <= 1U) {
        GTEST_SKIP() << "this device offers no multisampling (Capabilities::max_samples is 1)";
    }

    const sptr<RenderTarget>  target   = makeDepthTarget(64, 64, RenderTarget::DepthFormat::D32F, samples);
    const sptr<ShaderProgram> program  = makeProgram(kGreenFragment);
    const sptr<Geometry>      geometry = makeTriangle(0.5F);
    target->setDepthPromotion(false);

    AttachmentPolicy clear;
    clear.color       = Colorf(0.0F, 0.0F, 0.0F, 1.0F);
    clear.clear_depth = true;

    EXPECT_EQ(backend->executeFrame(drawingFrame(target.get(), clear, PassRenderState{}, { commandOf(geometry, program) })),
              vn::graphics::PresentOutcome::Skipped)
        << "declaring the depth unread must not stop the target from being built or drawn";

    // THE COLOUR IS THE PICTURE: the colour resolve still happens, so the centre holds the fragment's own green.
    const ColorReadback colour = backend->readColorImage(target, 0);
    ASSERT_TRUE(colour.ok()) << "the colour picture refused: " << static_cast<int>(colour.status);
    expectPixel(colour.values, 64, 32, 32, { 0, 255, 0, 255 }, "a multisampled colour is resolved whether or not its depth is");

    // AND THE DEPTH HAS NO PICTURE: the only image is the sample buffer, which no copy may name - a permanent answer for
    // this declaration, so `Unsupported` rather than `NotReady`.
    EXPECT_EQ(backend->readDepthImage(target).status, ReadbackStatus::Unsupported) << "an unread depth has nothing a reader may copy";

    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U);
    backend->shutdown();
}

TEST(VkContentTargetTest, DepthReadbackRefusalsKeepTheirReasons)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    AttachmentPolicy clear;
    clear.color = Colorf(0.0F, 0.0F, 0.0F, 1.0F);
    clear.clear_depth = true;

    // A BUILT D24 target: the SDK's table says a combined depth/stencil image has no plain depth copy, so this
    // backend refuses the read instead of decoding bytes that look like depths and are not.
    const sptr<RenderTarget> combined = makeDepthTarget(32, 32, RenderTarget::DepthFormat::D24);
    EXPECT_EQ(backend->executeFrame(drawingFrame(combined.get(), clear, PassRenderState{}, {})), vn::graphics::PresentOutcome::Skipped);

    const DepthReadback combined_read = backend->readDepthImage(combined);
    EXPECT_EQ(combined_read.status, ReadbackStatus::Unsupported) << "D24 is combined depth/stencil: no plain depth copy exists";
    EXPECT_TRUE(combined_read.values.empty()) << "a refused read hands back no picture";

    // A BUILT target WITHOUT a depth attachment: the request names nothing (Invalid, not Unsupported - no format could
    // ever make it servable). Built by hand: `makeTarget` always attaches a depth.
    const sptr<RenderTarget> colour_only = vn::make_shared<RenderTarget>();
    colour_only->attachColor(RenderTarget::ColorFormat::RGBA8);
    colour_only->setSize(32, 32);
    EXPECT_EQ(backend->executeFrame(drawingFrame(colour_only.get(), clear, PassRenderState{}, {})), vn::graphics::PresentOutcome::Skipped);
    EXPECT_EQ(backend->readDepthImage(colour_only).status, ReadbackStatus::Invalid);

    // A target this device never built: nothing to read YET.
    const sptr<RenderTarget> unknown = makeDepthTarget(8, 8, RenderTarget::DepthFormat::D32F);
    EXPECT_EQ(backend->readDepthImage(unknown).status, ReadbackStatus::NotReady);

    // No target at all: the request itself is wrong.
    EXPECT_EQ(backend->readDepthImage(nullptr).status, ReadbackStatus::Invalid);

    // A BORROWED depth is the lender's to read (the SDK's rule): the borrower answers Invalid - the request names an
    // image that target does not have - and the LENDER answers its own depths. The borrower is drawn into first so it
    // is BUILT, so the refusal is the borrow itself rather than a missing attachment set. (What a borrower ATTACHES is
    // the lender's picture - see ABorrowedDepthRejectsTheFragmentTheLenderAlreadyCovered; what is pinned here is the
    // READBACK rule, which is the SDK's and the same for every backend.)
    const sptr<RenderTarget> lender = makeDepthTarget(16, 16, RenderTarget::DepthFormat::D32F);
    EXPECT_EQ(backend->executeFrame(drawingFrame(lender.get(), clear, PassRenderState{}, {})), vn::graphics::PresentOutcome::Skipped);
    const sptr<RenderTarget> borrower = makeTarget(1, 16, 16);
    borrower->shareDepth(depthViewOf(lender));
    EXPECT_EQ(backend->executeFrame(drawingFrame(borrower.get(), clear, PassRenderState{}, {})), vn::graphics::PresentOutcome::Skipped);
    EXPECT_EQ(backend->readDepthImage(borrower).status, ReadbackStatus::Invalid) << "read it through the source target";
    const DepthReadback lender_read = backend->readDepthImage(lender);
    ASSERT_TRUE(lender_read.ok()) << "the lender's own depth is served, refused: " << static_cast<int>(lender_read.status);
    ASSERT_EQ(lender_read.values.size(), std::size_t{ 16U * 16U });
    for (const float value : lender_read.values) {
        EXPECT_FLOAT_EQ(value, 0.0F) << "the lender's pass cleared its depth and drew nothing";
    }

    // A RELEASED target is NotReady again (a later frame announcing it can make it readable - this is residency, not
    // a capability).
    backend->releaseRenderTarget(combined.get());
    EXPECT_EQ(backend->readDepthImage(combined).status, ReadbackStatus::NotReady);

    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U);
    backend->shutdown();
}

/**
 * @brief A borrowed depth is the LENDER's image: the fragment the lender already covered is rejected.
 *
 * @details
 * - THE PIXELS ARE THE ONLY PROOF. "This target draws against that target's depth" is a claim about objects, and only
 *   a fragment whose fate depends on it can settle the claim. The lender covers the LEFT half at clip z = 0 (device
 *   depth 0.5 under the SDK's reverse-Z fold) and writes its depth; the borrower covers the WHOLE target at clip
 *   z = 0.25 (device depth 0.375, i.e. farther) against the borrowed image. With the GREATER comparison the borrower's
 *   fragments are rejected where the lender wrote and accepted where it did not - so a borrower that had built its own
 *   CLEARED depth would paint both halves, and one that drew nothing at all would leave the right half at its clear.
 * - THE LENDER'S DEPTH, READ BACK AFTERWARDS, tells the two halves apart by VALUE: 0.5 where the lender drew, 0.375
 *   where the borrower's fragment won. A borrower with a private depth image would leave the lender's right half at
 *   the clear value (0.0), so this is the same fact seen from the other side.
 */
TEST(VkContentTargetTest, ABorrowedDepthRejectsTheFragmentTheLenderAlreadyCovered)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    const sptr<RenderTarget> lender = makeDepthTarget(32, 32, RenderTarget::DepthFormat::D32F);

    // THE BORROWER OWNS NO DEPTH: one colour attachment and an edge to the lender's image (RenderTarget::shareDepth).
    const sptr<RenderTarget> borrower = vn::make_shared<RenderTarget>();
    borrower->setName(String(u8"vk_shared_depth_borrower"));
    borrower->attachColor(RenderTarget::ColorFormat::RGBA8);
    borrower->setSize(32, 32);
    borrower->shareDepth(vn::graphics::depthViewOf(lender));

    const sptr<ShaderProgram> red         = makeProgram(kRedFragment);
    const sptr<ShaderProgram> green       = makeProgram(kGreenFragment);
    const sptr<Geometry>      left_half   = makeRectQuad(-1.0F, -1.0F, 0.0F, 1.0F, 0.0F);
    const sptr<Geometry>      everywhere  = makeRectQuad(-1.0F, -1.0F, 1.0F, 1.0F, 0.25F);

    AttachmentPolicy lender_clear;
    lender_clear.color = Colorf(0.0F, 0.0F, 0.0F, 1.0F);
    lender_clear.clear_depth = true;
    AttachmentPolicy borrower_clear;
    borrower_clear.color = Colorf(0.0F, 0.0F, 1.0F, 1.0F); // BLUE: what a REJECTED fragment leaves behind
    // A BORROWER MAY NEITHER CLEAR NOR DISCARD THE LENDER'S IMAGE. The worst pair an author can state is the one that
    // proves both overrides: if the load were honoured, the lender's depth would be gone and the fragment would win;
    // if the store were honoured, the depth the lender still needs would be discarded.
    borrower_clear.depth_op = vn::graphics::AttachmentOps{ vn::graphics::LoadOp::DontCare, vn::graphics::StoreOp::DontCare };

    const auto passOf =
        [](RenderTarget* target, const AttachmentPolicy& clear, const sptr<Geometry>& geometry, const sptr<ShaderProgram>& program) {
            auto list = std::make_shared<std::vector<DrawItem>>();
            list->push_back(commandOf(geometry, program));

            DrawPacket draw;
            draw.kind        = DrawKind::Scene;
            draw.view.camera = identityCamera();
            draw.commands    = list;

            PassDraw pass;
            pass.target            = target;
            pass.attachment_policy = clear;
            pass.packets.push_back(std::move(draw));

            FrameDescription::Pass entry;
            entry.pass = vn::test::framePassForTest();
            entry.draw = std::move(pass);
            return entry;
        };

    // ONE FRAME, LENDER FIRST: the SDK's shareDepth rule is that the source renders earlier in the same frame.
    FrameDescription frame;
    frame.passes.push_back(passOf(lender.get(), lender_clear, left_half, red));
    frame.passes.push_back(passOf(borrower.get(), borrower_clear, everywhere, green));
    ASSERT_EQ(backend->executeFrame(frame, nullptr), vn::graphics::PresentOutcome::Skipped);

    const ColorReadback borrower_read = backend->readColorImage(borrower, 0);
    ASSERT_TRUE(borrower_read.ok()) << "borrower readback refused: " << static_cast<int>(borrower_read.status);
    ASSERT_EQ(borrower_read.values.size(), std::size_t{ 32U * 32U } * 4U);
    // (8, 16) is inside the lender's half and (24, 16) is not; both are well away from every edge.
    EXPECT_EQ(pixelAt(borrower_read.values, 32, 8, 16), (std::array<int, 4>{ 0, 0, 255, 255 }))
        << "the lender's depth rejected the borrower's farther fragment - a borrower with its OWN cleared depth would paint here";
    EXPECT_EQ(pixelAt(borrower_read.values, 32, 24, 16), (std::array<int, 4>{ 0, 255, 0, 255 }))
        << "nothing covered the right half, so the borrower's fragment reached its colour attachment";

    // THE LENDER'S OWN COLOUR: the half it drew is red, the other half keeps its clear colour - a borrower writes its
    // own attachments, never the lender's colour.
    const ColorReadback lender_colour = backend->readColorImage(lender, 0);
    ASSERT_TRUE(lender_colour.ok()) << "lender readback refused: " << static_cast<int>(lender_colour.status);
    EXPECT_EQ(pixelAt(lender_colour.values, 32, 8, 16), (std::array<int, 4>{ 255, 0, 0, 255 }));
    EXPECT_EQ(pixelAt(lender_colour.values, 32, 24, 16), (std::array<int, 4>{ 0, 0, 0, 255 }));

    // THE SAME IMAGE, SEEN AS DEPTH: 0.5 where the lender drew, 0.375 where the borrower's fragment won.
    const DepthReadback lender_depths = backend->readDepthImage(lender);
    ASSERT_TRUE(lender_depths.ok()) << "lender depth readback refused: " << static_cast<int>(lender_depths.status);
    ASSERT_EQ(lender_depths.values.size(), std::size_t{ 32U * 32U });
    const auto depthAt = [&lender_depths](int x, int y) { return lender_depths.values[static_cast<std::size_t>(y) * 32U + static_cast<std::size_t>(x)]; };
    EXPECT_NEAR(depthAt(8, 16), 0.5F, 0.002F) << "the lender's own depth, written by its own pass";
    EXPECT_NEAR(depthAt(24, 16), 0.375F, 0.002F) << "the borrower wrote its depth INTO the lender's image";

    // The borrow's own refusal, unchanged: a borrowed depth is read through the lender (see RenderBackend).
    EXPECT_EQ(backend->readDepthImage(borrower).status, ReadbackStatus::Invalid);

    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U);
    backend->shutdown();
}

TEST(VkContentTargetTest, DepthReadbackFollowsTheBuiltRecordNotTheCurrentBorrowDeclaration)
{
    // A depth readback is answered by the BUILT record. Checking the live `RenderTarget::depthSource()`
    // before the gate let a stale declaration skip the borrow refusal and copy a null `VkImage`; the same mismatch in
    // the other direction refused a readable owned depth.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    AttachmentPolicy clear;
    clear.color = Colorf(0.0F, 0.0F, 0.0F, 1.0F);
    clear.clear_depth = true;

    const sptr<RenderTarget> lender = makeDepthTarget(16, 16, RenderTarget::DepthFormat::D32F);
    const sptr<RenderTarget> borrower = makeDepthTarget(16, 16, RenderTarget::DepthFormat::D32F);
    borrower->shareDepth(depthViewOf(lender));
    backend->setRenderTarget(lender.get());
    backend->setRenderTarget(borrower.get());
    ASSERT_EQ(backend->executeFrame(drawingFrame(borrower.get(), clear, PassRenderState{}, {})), vn::graphics::PresentOutcome::Skipped);
    ASSERT_TRUE(device->targetTable().peek(borrower.get()).built);

    // THE HOST DROPS THE BORROW EDGE WITHOUT A FRAME REBUILDING THE RECORD: the built record still borrows, so the
    // read refuses by the record's own fact instead of handing a null image to vkCmdCopyImageToBuffer.
    borrower->shareDepth({});
    EXPECT_EQ(backend->readDepthImage(borrower).status, ReadbackStatus::Invalid);

    // A FRAME REBUILDS IT AS AN OWN-DEPTH TARGET, AND THEN IT IS READABLE AGAIN.
    ASSERT_EQ(backend->executeFrame(drawingFrame(borrower.get(), clear, PassRenderState{}, {})), vn::graphics::PresentOutcome::Skipped);
    const DepthReadback own_depth = backend->readDepthImage(borrower);
    EXPECT_TRUE(own_depth.ok()) << "the rebuilt owned depth was refused: " << static_cast<int>(own_depth.status);
    EXPECT_EQ(own_depth.values.size(), std::size_t{ 16U * 16U });

    // AND THE OTHER DIRECTION: declaring a borrow on an already-built owned record does not make its existing depth
    // unreadable before the next frame rebuilds it.
    const sptr<RenderTarget> owned = makeDepthTarget(16, 16, RenderTarget::DepthFormat::D32F);
    ASSERT_EQ(backend->executeFrame(drawingFrame(owned.get(), clear, PassRenderState{}, {})), vn::graphics::PresentOutcome::Skipped);
    owned->shareDepth(depthViewOf(lender));
    EXPECT_TRUE(backend->readDepthImage(owned).ok()) << "the built owned depth should be read from its own record";

    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U);
    backend->shutdown();
}

TEST(VkContentTargetTest, ABorrowChainAndASelfBorrowAreRefused)
{
    // A borrow edge that points at a target which itself borrows (or at itself) cannot hand out a
    // single-sample picture; accepting it built a record whose depth attachment was null, and a self borrow recursed
    // forever in `built()` and leaked through a shared_ptr cycle of the record.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    std::vector<vn::graphics::RenderDiagnostic> reported;
    backend->setDiagnosticSink([&reported](const vn::graphics::RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });

    const sptr<RenderTarget> lender = makeDepthTarget(16, 16, RenderTarget::DepthFormat::D32F);
    const sptr<RenderTarget> middle = makeTarget(1, 16, 16);
    middle->shareDepth(depthViewOf(lender));
    backend->setRenderTarget(lender.get());
    backend->setRenderTarget(middle.get());
    ASSERT_TRUE(device->targetTable().peek(middle.get()).built);

    const sptr<RenderTarget> last = makeTarget(1, 16, 16);
    last->shareDepth(depthViewOf(middle));
    backend->setRenderTarget(last.get());
    EXPECT_FALSE(device->targetTable().peek(last.get()).built) << "a borrow chain built a target with no depth picture";
    EXPECT_TRUE(std::any_of(reported.begin(), reported.end(), [](const vn::graphics::RenderDiagnostic& diagnostic) {
        return diagnostic.code == vn::String(u8"vk.target.borrow_source_unreadable");
    })) << "the chained lender was not refused";

    // A SELF BORROW ON A BUILT TARGET IS REFUSED BEFORE IT CAN BECOME A RECORD CYCLE; the next peek must return.
    lender->shareDepth(depthViewOf(lender));
    backend->setRenderTarget(lender.get());
    EXPECT_NO_FATAL_FAILURE((void)device->targetTable().peek(lender.get()));
    EXPECT_TRUE(std::any_of(reported.begin(), reported.end(), [](const vn::graphics::RenderDiagnostic& diagnostic) {
        return diagnostic.code == vn::String(u8"vk.target.borrow_source_missing") &&
               diagnostic.message.std_u8str_view().find(u8"own depth") != std::u8string_view::npos;
    })) << "the self borrow was not refused by name";
    lender->shareDepth({}); // break the host's self reference so the target can be destroyed

    backend->setDiagnosticSink({});
    backend->shutdown();
}

TEST(VkContentTargetTest, ALenderWithALiveBorrowerCannotBecomeABorrower)
{
    // A BORROW EDGE FIXES BOTH ENDS: while A borrows B's depth, B owns the one picture A attaches. Rebuilding B as a
    // borrower of C makes B.built() true through C while B's borrower A sees a null depth attachment, and A's layout
    // write would land on C's record. The reverse check refuses B's rebuild until no live target borrows from it.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    std::vector<vn::graphics::RenderDiagnostic> reported;
    backend->setDiagnosticSink([&reported](const vn::graphics::RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });
    const auto count_refusals = [&reported] {
        return std::count_if(reported.begin(), reported.end(), [](const vn::graphics::RenderDiagnostic& diagnostic) {
            return diagnostic.code == vn::String(u8"vk.target.borrow_source_in_use");
        });
    };

    const sptr<RenderTarget> source   = makeDepthTarget(16, 16, RenderTarget::DepthFormat::D32F);
    const sptr<RenderTarget> lender   = makeDepthTarget(16, 16, RenderTarget::DepthFormat::D32F);
    const sptr<RenderTarget> borrower = makeTarget(1, 16, 16);
    borrower->shareDepth(depthViewOf(lender));
    backend->setRenderTarget(lender.get());
    backend->setRenderTarget(borrower.get());
    backend->setRenderTarget(source.get());
    ASSERT_TRUE(device->targetTable().peek(lender.get()).built);
    ASSERT_FALSE(device->targetTable().peek(lender.get()).borrowed_depth);
    ASSERT_TRUE(device->targetTable().peek(borrower.get()).built);

    const std::shared_ptr<vn::backend_vk::TargetObjects> lender_record = device->targetTable().lookup(lender.get());
    const std::shared_ptr<vn::backend_vk::TargetObjects> borrower_record = device->targetTable().lookup(borrower.get());
    const std::shared_ptr<vn::backend_vk::TargetObjects> source_record = device->targetTable().lookup(source.get());
    ASSERT_NE(lender_record, nullptr);
    ASSERT_NE(borrower_record, nullptr);
    ASSERT_NE(source_record, nullptr);
    const VkImageView lender_picture = lender_record->depthAttachmentView();
    ASSERT_NE(lender_picture, VK_NULL_HANDLE);
    ASSERT_EQ(borrower_record->depthAttachmentView(), lender_picture);

    // THE LENDER IS REWIRED TO BORROW FROM SOURCE WHILE THE BORROWER IS STILL LIVE.
    lender->shareDepth(depthViewOf(source));
    backend->setRenderTarget(lender.get());
    EXPECT_TRUE(device->targetTable().peek(lender.get()).built);
    EXPECT_FALSE(device->targetTable().peek(lender.get()).borrowed_depth)
        << "a target another live target borrows from was rebuilt as a borrower";
    EXPECT_EQ(lender_record->depthAttachmentView(), lender_picture)
        << "the refused rebuild replaced the picture its live borrower attaches";
    EXPECT_EQ(borrower_record->depthAttachmentView(), lender_picture)
        << "the live borrower's depth attachment became null";
    EXPECT_EQ(count_refusals(), 1) << "the reverse-edge refusal was not reported exactly once";

    // THE SAME REFUSAL IS ONE EPISODE, NOT ONE LINE PER ENSURE.
    backend->setRenderTarget(lender.get());
    EXPECT_EQ(count_refusals(), 1) << "a repeated refusal in the same episode was reported again";

    // ONCE THE BORROWER EDGE IS GONE THE LENDER CAN BORROW IN TURN.
    backend->releaseRenderTarget(borrower.get());
    backend->setRenderTarget(lender.get());
    EXPECT_TRUE(device->targetTable().peek(lender.get()).borrowed_depth)
        << "the lender could not borrow after its borrower was released";
    ASSERT_NE(device->targetTable().lookup(lender.get()), nullptr);
    EXPECT_EQ(device->targetTable().lookup(lender.get())->depthAttachmentView(), source_record->depthAttachmentView());

    // RE-OPEN THE EPISODE: make the lender own its depth again, lend to a new borrower, then rewire it to borrow.
    lender->shareDepth({});
    backend->setRenderTarget(lender.get());
    ASSERT_TRUE(device->targetTable().peek(lender.get()).built);
    ASSERT_FALSE(device->targetTable().peek(lender.get()).borrowed_depth);
    const sptr<RenderTarget> next_borrower = makeTarget(1, 16, 16);
    next_borrower->shareDepth(depthViewOf(lender));
    backend->setRenderTarget(next_borrower.get());
    ASSERT_TRUE(device->targetTable().peek(next_borrower.get()).built);
    lender->shareDepth(depthViewOf(source));
    backend->setRenderTarget(lender.get());
    EXPECT_FALSE(device->targetTable().peek(lender.get()).borrowed_depth);
    EXPECT_EQ(count_refusals(), 2) << "the reverse-edge episode did not re-arm after the refusal ended";

    backend->setDiagnosticSink({});
    backend->shutdown();
}

TEST(VkContentTargetTest, ALiveBorrowerKeepsItsLendersOwnedDepthPicture)
{
    // A LENT LENDER STAYS A LENDER: changing it to a multisampled depth declared unread would remove the single-sample
    // picture its live borrower attaches, so the rebuild is refused while the borrower still names it.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    if (backend->capabilities().limits.max_samples < 4U) {
        backend->shutdown();
        GTEST_SKIP() << "this device does not offer the four samples this case needs";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    std::vector<vn::graphics::RenderDiagnostic> reported;
    backend->setDiagnosticSink([&reported](const vn::graphics::RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });

    const sptr<RenderTarget> lender   = makeDepthTarget(16, 16, RenderTarget::DepthFormat::D32F);
    const sptr<RenderTarget> borrower = makeTarget(1, 16, 16);
    borrower->shareDepth(depthViewOf(lender));
    backend->setRenderTarget(lender.get());
    backend->setRenderTarget(borrower.get());
    ASSERT_TRUE(device->targetTable().peek(borrower.get()).built);

    const std::shared_ptr<vn::backend_vk::TargetObjects> lender_record = device->targetTable().lookup(lender.get());
    const std::shared_ptr<vn::backend_vk::TargetObjects> borrower_record = device->targetTable().lookup(borrower.get());
    ASSERT_NE(lender_record, nullptr);
    ASSERT_NE(borrower_record, nullptr);
    const VkImageView lender_picture = lender_record->depthAttachmentView();
    ASSERT_NE(lender_picture, VK_NULL_HANDLE);

    // A MULTISAMPLED DEPTH DECLARED UNREAD HAS NO PICTURE TO LEND: refused while the borrower is live.
    lender->setSamples(4);
    lender->setDepthPromotion(false);
    backend->setRenderTarget(lender.get());
    EXPECT_EQ(device->targetTable().peek(lender.get()).shape.samples, 1U)
        << "the lent lender was rebuilt without the picture its borrower attaches";
    EXPECT_EQ(lender_record->depthAttachmentView(), lender_picture);
    EXPECT_EQ(borrower_record->depthAttachmentView(), lender_picture);
    EXPECT_EQ(std::count_if(reported.begin(), reported.end(), [](const vn::graphics::RenderDiagnostic& diagnostic) {
                  return diagnostic.code == vn::String(u8"vk.target.borrow_source_in_use");
              }),
              1)
        << "the lender's picture-dropping rebuild was not refused by name";

    // ONCE THE BORROWER IS RELEASED THE REBUILD RUNS AND THE LENDER OWNS ITS NEW PICTURE SHAPE.
    backend->releaseRenderTarget(borrower.get());
    backend->setRenderTarget(lender.get());
    EXPECT_TRUE(device->targetTable().peek(lender.get()).built);
    EXPECT_EQ(device->targetTable().peek(lender.get()).shape.samples, 4U);

    backend->setDiagnosticSink({});
    backend->shutdown();
}

TEST(VkContentTargetTest, ABorrowExtentIsCheckedAgainstTheBuiltLender)
{
    // The extent check compared the two host declarations, so moving both sizes before the lender rebuilt
    // let the borrower resize in place and attach the lender's still-old depth image.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    std::vector<vn::graphics::RenderDiagnostic> reported;
    backend->setDiagnosticSink([&reported](const vn::graphics::RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });

    const sptr<RenderTarget> lender   = makeDepthTarget(16, 16, RenderTarget::DepthFormat::D32F);
    const sptr<RenderTarget> borrower = makeTarget(1, 16, 16);
    borrower->shareDepth(depthViewOf(lender));
    backend->setRenderTarget(lender.get());
    backend->setRenderTarget(borrower.get());
    ASSERT_TRUE(device->targetTable().peek(borrower.get()).built);

    lender->setSize(32, 32);
    borrower->setSize(32, 32);
    backend->setRenderTarget(borrower.get()); // lender is STILL built at 16x16
    const std::shared_ptr<vn::backend_vk::TargetObjects> stale = device->targetTable().lookup(borrower.get());
    ASSERT_NE(stale, nullptr);
    EXPECT_EQ(stale->width(), 16) << "the borrower resized against the lender's old depth image";
    EXPECT_TRUE(std::any_of(reported.begin(), reported.end(), [](const vn::graphics::RenderDiagnostic& diagnostic) {
        return diagnostic.code == vn::String(u8"vk.target.borrow_extent_mismatch");
    })) << "the built lender's old extent was not refused";

    // Once the lender is rebuilt at 32x32 the borrower follows it.
    backend->setRenderTarget(lender.get());
    backend->setRenderTarget(borrower.get());
    const std::shared_ptr<vn::backend_vk::TargetObjects> resized = device->targetTable().lookup(borrower.get());
    ASSERT_NE(resized, nullptr);
    EXPECT_EQ(resized->width(), 32);
    EXPECT_EQ(resized->height(), 32);

    backend->setDiagnosticSink({});
    backend->shutdown();
}

TEST(VkContentTargetTest, ATargetWithNoAttachmentsIsNeverHandedBackAsABootstrapRecord)
{
    // An invalid shape matching the record's stored shape fell into Repair/Bootstrap, which returned a
    // non-null record that had never been built. Every ensure of it must refuse instead.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    const sptr<RenderTarget> empty = vn::make_shared<RenderTarget>();
    EXPECT_EQ(device->targetTable().ensure(*empty), nullptr);
    EXPECT_EQ(device->targetTable().ensure(*empty), nullptr) << "a never-built record was returned on the second ensure";
    EXPECT_FALSE(device->targetTable().peek(empty.get()).built);

    backend->shutdown();
}

TEST(VkContentTargetTest, ReleasingALenderTargetDoesNotPinItsImagesBehindABorrower)
{
    // A borrower's record held a STRONG share of its lender, so releasing the lender parked its record
    // forever while any borrower entry remained: the park's use_count probe stayed above one. The table keeps only a
    // weak observation; a frame claiming the borrower keeps the lender strong until that frame ends.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    AttachmentPolicy clear;
    clear.color = Colorf(0.0F, 0.0F, 0.0F, 1.0F);
    clear.clear_depth = true;

    const sptr<RenderTarget> lender   = makeDepthTarget(16, 16, RenderTarget::DepthFormat::D32F);
    const sptr<RenderTarget> borrower = makeTarget(1, 16, 16);
    borrower->shareDepth(depthViewOf(lender));
    backend->setRenderTarget(lender.get());
    backend->setRenderTarget(borrower.get());
    ASSERT_TRUE(device->targetTable().peek(borrower.get()).built);

    backend->releaseRenderTarget(lender.get());
    // Enough submitted frames to pass the parked release's completion point; none of them names the borrower.
    const sptr<RenderTarget> probe = makeTarget(1);
    for (int frame = 0; frame < 3; ++frame) {
        ASSERT_EQ(backend->executeFrame(drawingFrame(probe.get(), clear, PassRenderState{}, {})), vn::graphics::PresentOutcome::Skipped);
    }
    EXPECT_FALSE(device->targetTable().peek(borrower.get()).built)
        << "the released lender's record is still pinned by a borrower that has no depth picture to attach";

    backend->shutdown();
}

TEST(VkContentTargetTest, AnAllocationReportMayReadAndReleaseTheTableWithoutDeadlocking)
{
    // A target build holds the target table's map lock, and an allocation failure inside it reports to the
    // device's diagnostic sink synchronously. The report is now captured and delivered after the lock is released, so a
    // host sink that asks the table (`peek` / `release`) cannot deadlock against the build that produced the report.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    const sptr<RenderTarget> target = makeTarget(1, 4096, 4096);
    std::atomic<bool>        report_seen{ false };
    std::atomic<bool>        peeked{ false };
    std::atomic<bool>        released{ false };
    backend->setDiagnosticSink([&](const vn::graphics::RenderDiagnostic& diagnostic) {
        if (diagnostic.code != vn::String(u8"vk.memory.out_of_memory")) {
            return;
        }
        device->targetTable().peek(target.get());
        peeked.store(true, std::memory_order_release);
        released.store(device->targetTable().release(target.get()), std::memory_order_release);
        report_seen.store(true, std::memory_order_release);
    });
    device->setMemoryBlockCreator([](VkDevice, const VkMemoryAllocateInfo&, VkDeviceMemory*) { return VK_ERROR_OUT_OF_DEVICE_MEMORY; });

    auto                 finished = std::make_shared<std::promise<void>>();
    const std::future<void> future = finished->get_future();
    auto                 backend_hold = backend;
    std::atomic<bool>    returned_null{ false };
    std::thread          worker([backend_hold, target, device, finished, &returned_null] {
        const std::shared_ptr<vn::backend_vk::TargetObjects> record = device->targetTable().ensure(*target);
        returned_null.store(record == nullptr, std::memory_order_release);
        finished->set_value();
    });

    const std::future_status status = future.wait_for(std::chrono::seconds(2));
    if (status != std::future_status::ready) {
        worker.detach(); // the old shape holds the map lock forever; leak the device rather than hang the suite
        FAIL() << "an allocation-failure report deadlocked when its sink read the table";
        return;
    }
    worker.join();
    device->setMemoryBlockCreator({});
    backend->setDiagnosticSink({});

    EXPECT_TRUE(returned_null.load(std::memory_order_acquire)) << "a failed allocation produced a target record";
    EXPECT_TRUE(report_seen.load(std::memory_order_acquire)) << "the allocation refusal never reached the host sink";
    EXPECT_TRUE(peeked.load(std::memory_order_acquire)) << "the sink did not re-enter peek";
    EXPECT_TRUE(released.load(std::memory_order_acquire)) << "the sink did not re-enter release";

    backend->shutdown();
}

/**
 * @brief A view switch the app offers is SERVED, not refused: wireframe, a thick line and a point view.
 *
 * @details
 * - These are the SDK's viewing switches (PassRenderState's polygonMode / lineWidth / topology / pointSize), and the
 *   app's Wireframe shading mode sets the first one. Each needs a DEVICE feature (`fillModeNonSolid`, `wideLines`,
 *   `largePoints`): with the feature off the pipeline is invalid, so the draw is refused with a ContentSkipped
 *   diagnostic and the model simply disappears - the amputated capability this case exists to catch.
 * - WHAT IS PINNED: the frame records the draw (it reached the queue), no ContentSkipped diagnostic appears, and the
 *   picture is not the clear colour - a wireframe paints its edges.
 */
TEST(VkContentTargetTest, TheViewSwitchesAreServedInsteadOfRefused)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    const sptr<RenderTarget>  target   = makeTarget(1);
    const sptr<ShaderProgram> program  = makeProgram(kRedFragment);
    const sptr<Geometry>      geometry = makeCornerQuad(0.0F);
    auto* device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    AttachmentPolicy clear;
    clear.color = Colorf(0.0F, 0.0F, 0.0F, 1.0F);
    clear.clear_depth = true;

    const auto paintedPixels = [&backend, &target]() {
        const ColorReadback read = backend->readColorImage(target, 0);
        EXPECT_TRUE(read.ok()) << "readback refused: " << static_cast<int>(read.status);
        std::size_t painted = 0U;
        for (std::size_t index = 0; index + 3U < read.values.size(); index += 4U) {
            painted += read.values[index] != 0U ? 1U : 0U;
        }
        return painted;
    };

    const std::size_t skipped_before = backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped);

    // 0. A FILLED frame first: the polygon mode is DYNAMIC state (`T54`), so the same compiled pipeline has to serve the
    //    filled and the wireframe picture - and the filled one covers far more pixels, which is what tells the two
    //    apart ("painted something" alone would also pass if the wireframe drew filled).
    ASSERT_EQ(backend->executeFrame(drawingFrame(target.get(), clear, PassRenderState{}, { commandOf(geometry, program) })),
              vn::graphics::PresentOutcome::Skipped);
    const std::size_t   filled_painted   = paintedPixels();
    const std::uint64_t pipelines_before = device->contentPipelines();
    ASSERT_GT(filled_painted, std::size_t{ 0 }) << "the fixture's filled quad paints";

    // 1. WIREFRAME at a width the device's range covers (`fillModeNonSolid` makes the mode legal, `wideLines` makes the
    //    width legal). Without them the pipeline is invalid, the draw is skipped and the model vanishes.
    PassRenderState wireframe;
    wireframe.polygonMode = vn::graphics::PolygonMode::Line;
    wireframe.lineWidth   = 4.0F;
    ASSERT_EQ(backend->executeFrame(drawingFrame(target.get(), clear, wireframe, { commandOf(geometry, program) })),
              vn::graphics::PresentOutcome::Skipped);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), skipped_before)
        << "a wireframe pass must be recorded, not refused (see Features::Feature::Wireframe)";
    const auto wireframe_report = backend->frameReport();
    ASSERT_TRUE(wireframe_report.counters.has_value());
    EXPECT_EQ(wireframe_report.counters->draw_packets, 1U) << "the draw reached the queue";
    const std::size_t wireframe_painted = paintedPixels();
    EXPECT_GT(wireframe_painted, std::size_t{ 0 }) << "a wireframe paints its edges";
    EXPECT_LT(wireframe_painted, filled_painted) << "the polygon mode reached the command buffer: edges only";
    EXPECT_EQ(device->contentPipelines(), pipelines_before)
        << "a polygon-mode change is dynamic state: it must not compile a pipeline (T54)";

    // 2. A POINT VIEW of the same geometry: the topology override is the switch, the point size is what `largePoints`
    //    lets the vertex stage honour.
    const sptr<ShaderProgram> point_program = makeProgramWithVertex(kPointVertexStage, kRedFragment);
    PassRenderState                    points;
    points.topology  = vn::graphics::Topology::Points;
    points.pointSize = 6.0F;
    ASSERT_EQ(backend->executeFrame(drawingFrame(target.get(), clear, points, { commandOf(geometry, point_program) })),
              vn::graphics::PresentOutcome::Skipped);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), skipped_before)
        << "a point view must be recorded, not refused";
    const auto points_report = backend->frameReport();
    ASSERT_TRUE(points_report.counters.has_value());
    EXPECT_EQ(points_report.counters->draw_packets, 1U);
    EXPECT_GT(paintedPixels(), std::size_t{ 4 }) << "the vertices are drawn as points, and `largePoints` lets the size through";

    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U) << "and the session stayed clean";
    backend->shutdown();
}

TEST(VkContentTargetTest, APassTargetBorrowsTheRecordsCompatibilityInsteadOfCopyingIt)
{
    // THE PER-PASS COMPATIBILITY IS A BORROWED VIEW OF THE RECORD IT KEEPS ALIVE: copying its format vectors per
    // claimed pass was two small heap allocations on the recording path for a value the record already owns. The
    // pointer identity is the witness; the record is held by the handle, so the reference stays valid for the pass.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    const sptr<RenderTarget> target = makeTarget(1);
    device->setRenderTarget(target.get());
    const std::shared_ptr<vn::backend_vk::TargetObjects> record = device->targetTable().lookup(target.get());
    ASSERT_NE(record, nullptr);
    ASSERT_TRUE(record->built());

    const vn::backend_vk::PassTarget handle = vn::backend_vk::PassTarget::forTarget(record);
    EXPECT_EQ(&handle.compatibility(), &record->desc.shape) << "PassTarget copied the compatibility instead of borrowing the record's";
    EXPECT_EQ(handle.colorCount(), 1U);

    backend->shutdown();
}

TEST(VkContentTargetTest, ATargetAboveTheReportedColourAttachmentLimitIsRefusedNotDrawn)
{
    // A LIMIT'S CEILING IS THE DEVICE'S: `Capabilities::limits.max_color_attachments` says how many
    // colour attachments a target may carry, and the contract is that a declaration asking for more is REFUSED with a
    // diagnostic naming the count (`Capabilities::Limits`). Vulkan only GUARANTEES 4, while the API's 8 is just the
    // recorder's array bound - a backend that checked 8 alone would hand a 5..8-attachment pass to a 4-attachment
    // device as an invalid `VkRenderingInfo`. The request is one over the REPORTED limit, so this case holds on any
    // device (on a 4-attachment device it pins the branch a hard-coded 8 would miss).
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    const std::uint32_t ceiling = backend->capabilities().limits.max_color_attachments;
    ASSERT_GE(ceiling, 1U) << "the limit is the device's own answer";
    const sptr<RenderTarget>  target   = makeTarget(static_cast<int>(ceiling) + 1);
    const sptr<ShaderProgram> program  = makeProgram(kRedFragment);
    const sptr<Geometry>      geometry = makeCornerQuad(0.0F);

    std::vector<vn::graphics::RenderDiagnostic> reported;
    backend->setDiagnosticSink([&reported](const vn::graphics::RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });

    AttachmentPolicy clear;
    clear.color = Colorf(0.0F, 0.0F, 0.0F, 1.0F);
    ASSERT_EQ(backend->executeFrame(drawingFrame(target.get(), clear, PassRenderState{}, { commandOf(geometry, program) })),
              vn::graphics::PresentOutcome::Skipped)
        << "a target this device cannot build skips its pass, it does not fail the frame";

    // NAMED ONCE, WITH THE PAIR A HOST ACTS ON: one warning per episode, and its `limit` states the request against
    // the ceiling the backend really applied.
    const auto refusal = std::find_if(reported.begin(), reported.end(), [](const vn::graphics::RenderDiagnostic& diagnostic) {
        return diagnostic.code == vn::String(u8"vk.target.too_many_colors");
    });
    ASSERT_NE(refusal, reported.end()) << "the refused target was not named";
    EXPECT_EQ(std::count_if(reported.begin(), reported.end(), [](const vn::graphics::RenderDiagnostic& diagnostic) {
                  return diagnostic.code == vn::String(u8"vk.target.too_many_colors");
              }),
              1)
        << "the refusal was reported more than once";
    ASSERT_TRUE(refusal->limit.has_value());
    EXPECT_EQ(refusal->limit->requested, static_cast<std::uint64_t>(ceiling) + 1U);
    EXPECT_EQ(refusal->limit->supported, static_cast<std::uint64_t>(ceiling));

    // AND NOTHING WAS BUILT: the target has no image to read back.
    const ColorReadback read = backend->readColorImage(target, 0);
    EXPECT_EQ(read.status, vn::graphics::ReadbackStatus::NotReady);

    backend->setDiagnosticSink({});
    backend->shutdown();
}

TEST(VkContentTargetTest, ATargetRefusalEpisodeRearmsInTheNextSession)
{
    // A NEW SESSION STARTS WITH NOTHING REPORTED (see TargetTable::Episodes::rearmAll). The borrow-unreadable episode
    // is the one a target table can leave open across shutdown/initialize when its session-reset list drifts from its
    // episode set: the second session's first refusal would be swallowed.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    if (backend->capabilities().limits.max_samples < 4U) {
        backend->shutdown();
        GTEST_SKIP() << "this device does not offer the four samples this case needs";
    }

    std::vector<vn::graphics::RenderDiagnostic> reported;
    backend->setDiagnosticSink([&reported](const vn::graphics::RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });
    const auto count_borrow_unreadable = [&reported] {
        return std::count_if(reported.begin(), reported.end(), [](const vn::graphics::RenderDiagnostic& diagnostic) {
            return diagnostic.code == vn::String(u8"vk.target.borrow_source_unreadable");
        });
    };

    const sptr<RenderTarget> lender = makeDepthTarget(16, 16, RenderTarget::DepthFormat::D32F, 4U);
    lender->setDepthPromotion(false); // multisampled depth declared UNREAD: no single-sample picture exists
    const sptr<RenderTarget> borrower = makeTarget(1, 16, 16);
    borrower->shareDepth(depthViewOf(lender));

    backend->setRenderTarget(lender.get());
    backend->setRenderTarget(borrower.get());
    EXPECT_EQ(count_borrow_unreadable(), 1) << "the first session's borrow refusal was not reported";
    backend->setRenderTarget(borrower.get());
    EXPECT_EQ(count_borrow_unreadable(), 1) << "a repeated refusal in the same session is the same episode";

    backend->shutdown();
    ASSERT_TRUE(backend->initialize()) << "the device did not come back up for the second session";
    reported.clear();
    backend->setDiagnosticSink([&reported](const vn::graphics::RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });
    backend->setRenderTarget(lender.get());
    backend->setRenderTarget(borrower.get());
    EXPECT_EQ(count_borrow_unreadable(), 1) << "the new session's first refusal was swallowed by the previous episode";

    backend->setDiagnosticSink({});
    backend->shutdown();
}

TEST(VkContentTargetTest, ATargetAboveTheReportedExtentLimitIsRefusedNotDrawn)
{
    // THE EXTENT CEILING IS THE DEVICE'S ANSWER: `Capabilities::limits.max_target_extent` is the largest
    // width or height one target may declare - the SMALLEST of the device's image, framebuffer and viewport
    // dimensions - and a declaration above it is REFUSED with both numbers, instead of reaching `vkCreateImage` as an
    // invalid extent whose failure shape is the driver's. The request is one past the REPORTED ceiling, so this case
    // holds on any device.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    const std::uint32_t ceiling = backend->capabilities().limits.max_target_extent;
    ASSERT_GE(ceiling, 4096U) << "Vulkan guarantees 4096 in either dimension";
    const sptr<RenderTarget>  target   = makeTarget(1, static_cast<int>(ceiling) + 1, 16);
    const sptr<ShaderProgram> program  = makeProgram(kRedFragment);
    const sptr<Geometry>      geometry = makeCornerQuad(0.0F);

    std::vector<vn::graphics::RenderDiagnostic> reported;
    backend->setDiagnosticSink([&reported](const vn::graphics::RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });

    AttachmentPolicy clear;
    clear.color = Colorf(0.0F, 0.0F, 0.0F, 1.0F);
    ASSERT_EQ(backend->executeFrame(drawingFrame(target.get(), clear, PassRenderState{}, { commandOf(geometry, program) })),
              vn::graphics::PresentOutcome::Skipped)
        << "a target this device cannot build skips its pass, it does not fail the frame";

    // NAMED ONCE, WITH THE PAIR A HOST ACTS ON: one warning per episode, and its `limit` states the request against
    // the ceiling the backend really applied (the larger side of the declaration).
    const auto refusal = std::find_if(reported.begin(), reported.end(), [](const vn::graphics::RenderDiagnostic& diagnostic) {
        return diagnostic.code == vn::String(u8"vk.target.extent_above_limit");
    });
    ASSERT_NE(refusal, reported.end()) << "the refused target was not named";
    EXPECT_EQ(std::count_if(reported.begin(), reported.end(), [](const vn::graphics::RenderDiagnostic& diagnostic) {
                  return diagnostic.code == vn::String(u8"vk.target.extent_above_limit");
              }),
              1)
        << "the refusal was reported more than once";
    ASSERT_TRUE(refusal->limit.has_value());
    EXPECT_EQ(refusal->limit->requested, static_cast<std::uint64_t>(ceiling) + 1U);
    EXPECT_EQ(refusal->limit->supported, static_cast<std::uint64_t>(ceiling));

    // AND NOTHING WAS BUILT: the target has no image to read back.
    const ColorReadback read = backend->readColorImage(target, 0);
    EXPECT_EQ(read.status, vn::graphics::ReadbackStatus::NotReady);

    backend->setDiagnosticSink({});
    backend->shutdown();
}

TEST(VkContentTargetTest, AColourFormatBuildsExactlyWhenTheDeviceBacksItAndTheEightBitFamilyReadsBack)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    // THE DEVICE'S OWN ANSWER, asked here the way the session asked it at open: a format is a target when it offers
    // colour attachment, sampling and transfer-source (`colorTargetFeatures`). The loop asserts the AGREEMENT between
    // this mask and what the build path does, so the case holds on any device rather than only on one that backs all
    // nine values.
    const std::uint32_t buildable = vn::backend_vk::buildableColorFormats(device->handles().physical);

    // THE GREYSCALE AND COLOUR PRODUCTS ARE NOT OPTIONAL (both are in Vulkan's mandatory colour-attachment set): the
    // assertion is what stops the agreement rule below from passing vacuously on a mapping that never reached a format.
    EXPECT_NE(buildable & (1U << static_cast<std::uint32_t>(RenderTarget::ColorFormat::RGBA8)), 0U);
    EXPECT_NE(buildable & (1U << static_cast<std::uint32_t>(RenderTarget::ColorFormat::R8)), 0U) << "the greyscale product";

    // A KNOWN, NON-TRIVIAL VALUE: the attachment keeps the channels it declares and drops the rest, which is why the
    // same fragment stage serves a mask, a velocity pair and a colour.
    constexpr const char8_t* product_fragment = u8R"(
#version 450
layout(location = 0) out vec4 out_color;
void main() { out_color = vec4(0.5, 0.25, 0.75, 1.0); }
)";

    const sptr<ShaderProgram> program  = makeProgram(product_fragment);
    const sptr<Geometry>      geometry = makeTriangle(0.5F);
    const std::array<int, 4>           written{ 128, 64, 191, 255 }; // 0.5 / 0.25 / 0.75 / 1.0 in 8-bit UNORM
    std::uint32_t                      refused = 0U;

    // ONE PASS (AND ONE PIPELINE) PER VALUE, because the attachment set is part of the pipeline's identity.
    for (const RenderTarget::ColorFormat format : vn::backend_vk::kColorFormats) {
        const std::string_view            name = vn::backend_vk::colorFormatName(format);
        const sptr<RenderTarget> target = vn::make_shared<RenderTarget>();
        target->setName(String(u8"vk_colour_format_target"));
        target->attachColor(format);
        target->attachDepth(RenderTarget::DepthFormat::D24);
        target->setSize(16, 16);

        AttachmentPolicy clear;
        clear.color = Colorf(0.0F, 0.0F, 0.0F, 1.0F);
        const vn::graphics::PresentOutcome outcome =
            backend->executeFrame(drawingFrame(target.get(), clear, PassRenderState{}, { commandOf(geometry, program) }));
        ASSERT_EQ(outcome, vn::graphics::PresentOutcome::Skipped) << "a pass that cannot build is skipped, not failed: " << name;

        const std::optional<std::uint32_t> texel_width = vn::graphics::colorBytesPerTexel(format);
        const ColorReadback                read        = backend->readColorImage(target, 0);
        if ((buildable & (1U << static_cast<std::uint32_t>(format))) == 0U) {
            // REFUSED BY NAME, NOT ATTEMPTED: the target was never built, so nothing can be read and the report says
            // which format this device does not back.
            ++refused;
            EXPECT_EQ(read.status, ReadbackStatus::NotReady) << "a refused format never built: " << name;
            continue;
        }

        // THE 8-BIT FAMILY IS ONE BYTE PER CHANNEL, so it reads back and its texel width IS its channel count; the
        // float family renders and samples but has no byte packing (`colorBytesPerTexel`), and that refusal is the
        // SDK's rule rather than this pass failing.
        if (!texel_width.has_value()) {
            EXPECT_EQ(read.status, ReadbackStatus::Unsupported) << "a float product has no byte-per-channel packing: " << name;
            continue;
        }
        ASSERT_TRUE(read.ok()) << "format " << name << " refused: " << static_cast<int>(read.status);
        ASSERT_EQ(read.values.size(), std::size_t{ 16U * 16U } * *texel_width) << name;
        EXPECT_TRUE(*texel_width == 1U || *texel_width == 2U || *texel_width == 4U) << "one byte per channel: 1, 2 or 4 (" << name << ")";

        // THE CENTRE IS THE TRIANGLE: its value survives in the channels the attachment keeps.
        for (std::uint32_t channel = 0; channel < *texel_width; ++channel) {
            const std::size_t texel = (std::size_t{ 8U } * 16U + 8U) * *texel_width + channel;
            EXPECT_LE(std::abs(static_cast<int>(read.values[texel]) - written[channel]), 1) << name << " channel " << channel;
        }
        // A CORNER SEES ONLY THE CLEAR: zero everywhere, and the clear's opaque alpha where the attachment has one.
        for (std::uint32_t channel = 0; channel < *texel_width; ++channel) {
            const std::size_t texel  = (std::size_t{ 1U } * 16U + 1U) * *texel_width + channel;
            const int         expect = (*texel_width == 4U && channel == 3U) ? 255 : 0;
            EXPECT_LE(std::abs(static_cast<int>(read.values[texel]) - expect), 1) << name << " channel " << channel << " (clear)";
        }
    }

    // ONE REPORT PER REFUSED VALUE: the capability is reported once per episode, and an episode is per value the
    // device answered "no" for - a mask with no "no" in it reports nothing, which is the usual case.
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::UnsupportedRequest), refused);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U);
    backend->shutdown();
}

TEST(VkContentTargetTest, ABorrowerRebuildsWhenItsLenderReplacesTheDepthPicture)
{
    // THE BORROW EDGE NAMES THE LENDER PICTURE TOKEN, NOT A COPIED VIEW: the lender can rebuild and replace its depth
    // picture while keeping one (a colour shape change does that), so the borrower must notice the new generation and
    // rebuild its own record before attaching or recording the lender's layout.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    const sptr<RenderTarget> lender   = makeDepthTarget(16, 16, RenderTarget::DepthFormat::D32F);
    const sptr<RenderTarget> borrower = makeTarget(1, 16, 16);
    borrower->shareDepth(depthViewOf(lender));
    backend->setRenderTarget(lender.get());
    backend->setRenderTarget(borrower.get());
    const std::shared_ptr<vn::backend_vk::TargetObjects> lender_record   = device->targetTable().lookup(lender.get());
    const std::shared_ptr<vn::backend_vk::TargetObjects> borrower_record = device->targetTable().lookup(borrower.get());
    ASSERT_NE(lender_record, nullptr);
    ASSERT_NE(borrower_record, nullptr);
    ASSERT_TRUE(device->targetTable().peek(borrower.get()).built);
    const vn::backend_vk::ResourceToken old_token = borrower_record->borrowedDepthToken();
    ASSERT_EQ(old_token, lender_record->depthPictureViewToken());

    // A COLOUR SHAPE CHANGE REBUILDS THE LENDER AND ITS DEPTH PICTURE, WHICH MINTS A NEW TOKEN.
    lender->attachColor(RenderTarget::ColorFormat::RGBA8);
    backend->setRenderTarget(lender.get());
    const vn::backend_vk::ResourceToken new_lender_token = lender_record->depthPictureViewToken();
    ASSERT_NE(new_lender_token, old_token) << "the lender rebuild did not replace its depth picture generation";
    ASSERT_NE(borrower_record->borrowedDepthToken(), new_lender_token)
        << "the borrower kept a stale lender picture token before ensure";

    backend->setRenderTarget(borrower.get());
    EXPECT_EQ(borrower_record->borrowedDepthToken(), new_lender_token)
        << "ensure did not rebuild the borrower against the lender's replacement picture";
    EXPECT_EQ(borrower_record->depthAttachmentView(), lender_record->depthPictureView());
    backend->shutdown();
}
