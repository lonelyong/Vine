/**
 * @brief The vk backend's COST MODEL: one uniform ring bound through dynamic offsets, and a descriptor-set cache.
 *
 * WHY THIS FILE EXISTS. The before/after is recorded in `.ai/design/vk-backend.md` 2.4: the backend was creating and
 * destroying a buffer AND its memory per draw, and allocating a descriptor set per draw per
 * frame. The fix is an architectural one - a draw's constants are a SLICE of one persistent buffer (bound as dynamic
 * offsets), and a set is a BINDING OF RESOURCES (cached by the images it names) - and a change of that shape is only
 * worth anything if it is pinned: a later edit that goes back to "one buffer per draw" must fail here, not merely
 * look different in a profile.
 *
 * THE WITNESSES ARE THE BACKEND'S OWN (`Device::contentCacheCounters`), which is the same arrangement
 * `contentPipelines()` uses for "a resize must not recompile": the test asks the recorder what it did instead of
 * counting driver calls from outside.
 *
 * The device cases skip on a machine with no Vulkan device, like every device case in this repository.
 */

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <vine/Buffer.hpp>
#include <vine/Colorf.hpp>
#include <vine/String.hpp>
#include <vine/graphics/CameraSnapshot.hpp>
#include <vine/graphics/DepthPolicy.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/Primitive.hpp>
#include <vine/graphics/RenderBackendRegistry.hpp>
#include <vine/graphics/DrawItem.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/ShaderProgram.hpp>
#include <vine/math/Matrix4x4.hpp>

#include <vine/backend_vk/internal/Device.hpp>
#include <vine/backend_vk/internal/FrameHead.hpp>

#include "PlanTestSupport.hpp"

using vn::Colorf;
using vn::sptr;
using vn::String;
using vn::backend_vk::FrameHead;
using vn::graphics::AttachmentPolicy;
using vn::graphics::CameraSnapshot;
using vn::graphics::ColorReadback;
using vn::graphics::DeviceDesc;
using vn::graphics::DevicePresentation;
using vn::graphics::DrawItem;
using vn::graphics::DrawKind;
using vn::graphics::DrawPacket;
using vn::graphics::FrameDescription;
using vn::graphics::Geometry;
using vn::graphics::Material;
using vn::graphics::PassDraw;
using vn::graphics::Primitive;
using vn::graphics::RenderBackendRegistry;
using vn::graphics::RenderTarget;
using vn::graphics::ShaderProgram;

namespace
{

constexpr int kTargetSize = 64;

/// @brief The content ABI's vertex stage (the camera pair is the push, the draw block is set 1 binding 0).
constexpr const char8_t* kVertexStage = u8R"(
#version 450
layout(location = 0) in vec3 in_position;
layout(push_constant) uniform PushConstants
{
    mat4 projection;
    mat4 modelView;
} vn_pc;
layout(set = 1, binding = 0, std140) uniform VineDrawBlock
{
    mat4 model;
    vec4 params;
} vn_draw;
void main()
{
    gl_Position = vn_pc.projection * vn_pc.modelView * vec4(in_position, 1.0);
    gl_PointSize = vn_draw.params.y;
}
)";

/// @brief The content ABI's fragment stage: set 0 binding 0 is the material block.
constexpr const char8_t* kFragmentStage = u8R"(
#version 450
layout(set = 0, binding = 0, std140) uniform VineMaterialBlock
{
    vec4 base_color;
    vec4 emissive;
    vec4 params;
    vec4 params2;
    uvec4 flags;
} vn_material;
layout(location = 0) out vec4 out_color;
void main()
{
    out_color = vn_material.base_color;
}
)";

[[nodiscard]] sptr<RenderTarget> makeTarget()
{
    auto target = vn::make_shared<RenderTarget>();
    target->setName(String(u8"vk_ring_target"));
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->attachDepth(RenderTarget::DepthFormat::D24);
    target->setSize(kTargetSize, kTargetSize);
    return target;
}

CameraSnapshot identityCamera()
{
    CameraSnapshot camera;
    camera.present    = true;
    camera.view       = vn::math::Mat4d{};
    camera.projection = vn::math::Mat4d{};
    camera.eye        = vn::math::Vec3d(0.0, 0.0, 0.0);
    return camera;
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
    primitive.topology = vn::graphics::Topology::Triangles;
    primitive.indices  = Primitive::IndexSpan::whole(vn::make_shared<vn::Buffer<std::uint32_t>>(std::move(indices)));
    geometry->clearPrimitives();
    geometry->addPrimitive(primitive);
    geometry->bumpRevision();
    return geometry;
}

[[nodiscard]] sptr<ShaderProgram> makeProgram()
{
    auto program = vn::make_shared<ShaderProgram>();
    program->setName(u8"vk_ring_program");
    program->addStage(vn::graphics::ShaderStage{ vn::graphics::ShaderStageType::Vertex, String(kVertexStage), String(u8"main") });
    program->addStage(vn::graphics::ShaderStage{ vn::graphics::ShaderStageType::Fragment, String(kFragmentStage), String(u8"main") });
    return program;
}

/**
 * @brief One frame with one pass clearing @p target and drawing @p commands.
 */
FrameDescription drawingFrame(RenderTarget* target, std::shared_ptr<const std::vector<DrawItem>> commands)
{
    DrawPacket draw;
    draw.kind     = DrawKind::Scene;
    draw.view.camera   = identityCamera();
    draw.commands = std::move(commands);

    FrameDescription frame;
    FrameDescription::Pass entry;
    entry.pass = vn::test::framePassForTest();
    PassDraw pass;
    pass.target       = target;
    pass.attachment_policy        = AttachmentPolicy{};
    pass.attachment_policy->color = Colorf(0.0F, 0.0F, 0.0F, 1.0F);
    pass.packets.push_back(std::move(draw));
    entry.draw = std::move(pass);
    frame.passes.push_back(std::move(entry));
    return frame;
}

std::array<int, 4> pixelAt(const std::vector<std::uint8_t>& pixels, int x, int y)
{
    const std::size_t index = (static_cast<std::size_t>(y) * kTargetSize + static_cast<std::size_t>(x)) * 4U;
    return { pixels[index + 0U], pixels[index + 1U], pixels[index + 2U], pixels[index + 3U] };
}

} // namespace

TEST(VkUniformRingTest, ASteadyFrameCreatesNoRingAndBuildsNoSet)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr) << "the registry hands out the vk backend this case is about";

    const sptr<RenderTarget>  target   = makeTarget();
    const sptr<ShaderProgram> program  = makeProgram();
    const sptr<Geometry>      geometry = makeTriangle();
    const sptr<Material>      material = vn::make_shared<Material>();
    material->setBaseColor(Colorf(1.0F, 0.0F, 0.0F, 1.0F));

    DrawItem command(geometry, nullptr, vn::math::Mat4d{});
    command.program              = program;
    command.program_description  = program->description();
    command.material             = material;
    command.material_description = material->description();
    auto commands = std::make_shared<const std::vector<DrawItem>>(std::vector<DrawItem>{ std::move(command) });

    const FrameDescription frame = drawingFrame(target.get(), commands);

    // FRAME ONE: the ring and the sets this drawable needs come into existence.
    (void)backend->executeFrame(frame, nullptr);
    const vn::backend_vk::ContentCacheCounters first = device->contentCacheCounters();
    EXPECT_EQ(first.ring_builds, 1U) << "a frame must reuse the ring it came up with";
    EXPECT_GE(first.set_builds, 2U) << "a content draw binds a content set and the per-draw set";
    EXPECT_GE(first.sets_live, 2U);

    const ColorReadback before = backend->readColorImage(target, 0);
    ASSERT_TRUE(before.ok());
    EXPECT_EQ(pixelAt(before.values, kTargetSize / 2, kTargetSize / 2), (std::array<int, 4>{ 255, 0, 0, 255 }));

    // FRAMES TWO AND THREE: the same resources - so the ring is not rebuilt and no set is built again. THIS is the
    // regression: "one buffer per draw" and "one set per draw, per frame" both fail these two assertions.
    for (int frame_index = 0; frame_index < 2; ++frame_index) {
        (void)backend->executeFrame(frame, nullptr);
    }
    const vn::backend_vk::ContentCacheCounters steady = device->contentCacheCounters();
    EXPECT_EQ(steady.ring_builds, first.ring_builds) << "a steady frame replaced the uniform ring";
    EXPECT_EQ(steady.set_builds, first.set_builds) << "a steady frame built a descriptor set for a draw it had already served";
    EXPECT_EQ(steady.sets_live, first.sets_live) << "the cache grew across steady frames";

    // AND THE PICTURE IS STILL THE ONE THE FIRST FRAME DREW: the slices are rewritten every frame, so "no churn" must
    // not have been bought by drawing something else.
    const ColorReadback after = backend->readColorImage(target, 0);
    ASSERT_TRUE(after.ok());
    EXPECT_EQ(after.values, before.values) << "the steady frame drew a different picture";

    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U);
    backend->shutdown();
}

TEST(VkUniformRingTest, TwoDrawablesWithDifferentMaterialsShareTheRing)
{
    // THE OTHER HALF OF THE CACHE RULE: a second material names DIFFERENT resources, so it gets its own content set -
    // but the ring and the per-draw set are shared, which is what keeps a scene's cost from growing per draw.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    const sptr<RenderTarget>  target   = makeTarget();
    const sptr<ShaderProgram> program  = makeProgram();
    const sptr<Geometry>      geometry = makeTriangle();

    const auto make_command = [&](const Colorf& colour) {
        auto material = vn::make_shared<Material>();
        material->setBaseColor(colour);
        DrawItem command(geometry, nullptr, vn::math::Mat4d{});
        command.program              = program;
        command.program_description  = program->description();
        command.material             = material;
        command.material_description = material->description();
        return command;
    };

    const auto commands = std::make_shared<const std::vector<DrawItem>>(
        std::vector<DrawItem>{ make_command(Colorf(1.0F, 0.0F, 0.0F, 1.0F)), make_command(Colorf(0.0F, 1.0F, 0.0F, 1.0F)) });
    const FrameDescription frame = drawingFrame(target.get(), commands);

    (void)backend->executeFrame(frame, nullptr);
    const vn::backend_vk::ContentCacheCounters first = device->contentCacheCounters();
    // Two materials with no texture bind the SAME image views (the white stand-ins), so the cache is allowed to answer
    // one set for both - what must hold is that a second frame builds nothing new.
    (void)backend->executeFrame(frame, nullptr);
    const vn::backend_vk::ContentCacheCounters steady = device->contentCacheCounters();

    EXPECT_EQ(steady.ring_builds, 1U);
    EXPECT_EQ(steady.set_builds, first.set_builds) << "the second frame built a set it had already built";
    EXPECT_LE(steady.sets_live, 4U) << "the cache grows with resources, not with draws or frames";

    backend->shutdown();
}

TEST(VkUniformRingTest, AFrameWithMoreDrawsThanTheInitialRingSizesItBeforeRecording)
{
    // A FRAME THAT STATES ITS DRAW COUNT IS SIZED BEFORE IT RECORDS (see FrameScratch::beginFrame): the head knows
    // every command the frame draws, so a heavy frame must not overflow the ring's initial capacity and skip the rest
    // of its picture (`vk.content.uniform_ring_full`).
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    const sptr<RenderTarget>  target   = makeTarget();
    const sptr<ShaderProgram> program  = makeProgram();
    const sptr<Geometry>      geometry = makeTriangle();
    const sptr<Material>      material = vn::make_shared<Material>();
    material->setBaseColor(Colorf(1.0F, 0.0F, 0.0F, 1.0F));

    // 1200 draws outgrow the 256 KiB initial ring even after a draw slice shrank to one draw block (material and packet
    // slices are written once for the whole packet), so this case exercises the stated-count growth path.
    std::vector<DrawItem> commands;
    commands.reserve(1200U);
    for (std::size_t index = 0U; index < 1200U; ++index) {
        DrawItem command(geometry, nullptr, vn::math::Mat4d{});
        command.program              = program;
        command.program_description  = program->description();
        command.material             = material;
        command.material_description = material->description();
        commands.push_back(std::move(command));
    }
    const FrameDescription frame =
        drawingFrame(target.get(), std::make_shared<const std::vector<DrawItem>>(std::move(commands)));

    (void)backend->executeFrame(frame, nullptr);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U)
        << "the frame outgrew the initial ring and skipped draws instead of growing it first";

    const ColorReadback read = backend->readColorImage(target, 0);
    ASSERT_TRUE(read.ok());
    EXPECT_EQ(pixelAt(read.values, kTargetSize / 2, kTargetSize / 2), (std::array<int, 4>{ 255, 0, 0, 255 }));

    // AND THE RING STAYS: the same frame again rebuilds nothing.
    const vn::backend_vk::ContentCacheCounters first = device->contentCacheCounters();
    (void)backend->executeFrame(frame, nullptr);
    EXPECT_EQ(device->contentCacheCounters().ring_builds, first.ring_builds) << "a steady heavy frame replaced the ring";
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U);
    backend->shutdown();
}

TEST(VkUniformRingTest, AOnePacketOfManyDrawsSharesItsPacketConstants)
{
    // ONE PACKET'S LIGHTS AND SHADOW BLOCKS ARE PACKET FACTS, NOT PER-DRAW DATA (see FrameScratch): they are written
    // once into the packet slice and every draw slice's dynamic offsets point at it. The witness is the ring budget:
    // 400 draws in one packet fit the 256 KiB initial ring under the split layout (400 draw slices + one packet
    // slice), while the old per-draw four-block slice grew the ring mid-frame on the shipped alignment.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    const sptr<RenderTarget>  target   = makeTarget();
    const sptr<ShaderProgram> program  = makeProgram();
    const sptr<Geometry>      geometry = makeTriangle();
    const sptr<Material>      material = vn::make_shared<Material>();
    material->setBaseColor(Colorf(1.0F, 0.0F, 0.0F, 1.0F));

    std::vector<DrawItem> commands;
    commands.reserve(400U);
    for (std::size_t index = 0U; index < 400U; ++index) {
        DrawItem command(geometry, nullptr, vn::math::Mat4d{});
        command.program              = program;
        command.program_description  = program->description();
        command.material             = material;
        command.material_description = material->description();
        commands.push_back(std::move(command));
    }
    const FrameDescription frame =
        drawingFrame(target.get(), std::make_shared<const std::vector<DrawItem>>(std::move(commands)));

    const std::uint64_t rings_before = device->contentCacheCounters().ring_builds;
    (void)backend->executeFrame(frame, nullptr);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U);
    EXPECT_EQ(device->contentCacheCounters().ring_builds, rings_before) << "one packet of 400 draws grew the initial ring";
    const ColorReadback read = backend->readColorImage(target, 0);
    ASSERT_TRUE(read.ok());
    EXPECT_EQ(pixelAt(read.values, kTargetSize / 2, kTargetSize / 2), (std::array<int, 4>{ 255, 0, 0, 255 }));

    const vn::backend_vk::ContentCacheCounters first = device->contentCacheCounters();
    (void)backend->executeFrame(frame, nullptr);
    EXPECT_EQ(device->contentCacheCounters().ring_builds, first.ring_builds) << "a steady many-draw packet rebuilt the ring";
    EXPECT_EQ(device->contentCacheCounters().set_builds, first.set_builds) << "a steady many-draw packet built a set";
    backend->shutdown();
}

TEST(VkUniformRingTest, AManyDrawsOfOneMaterialShareOneMaterialSlice)
{
    // THE MATERIAL BLOCK BELONGS TO THE MATERIAL, NOT TO A DRAW (see FrameScratch / FrameHead::Material): a large
    // B-rep body's chunk placements all name one material, so its 80 B block is packed and written ONCE into one
    // material slice and every draw's dynamic offsets point at it. The content descriptor set belongs to the same
    // material entry and shadow pair, so the first draw builds its five-slot key and the rest reuse the handle. The
    // witnesses are the ring budget, the packing counter and the set-reuse counter: 1000 draws fit the 256 KiB initial
    // ring without a rebuild (a per-draw material block would need 256 KiB of material alone), one frame packs one
    // material block, and 999 of its 1000 draws reuse the first draw's set instead of re-keying it.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    const sptr<RenderTarget>  target   = makeTarget();
    const sptr<ShaderProgram> program  = makeProgram();
    const sptr<Geometry>      geometry = makeTriangle();
    const sptr<Material>      material = vn::make_shared<Material>();
    material->setBaseColor(Colorf(1.0F, 0.0F, 0.0F, 1.0F));

    std::vector<DrawItem> commands;
    commands.reserve(1000U);
    for (std::size_t index = 0U; index < 1000U; ++index) {
        DrawItem command(geometry, nullptr, vn::math::Mat4d{});
        command.program              = program;
        command.program_description  = program->description();
        command.material             = material;
        command.material_description = material->description();
        commands.push_back(std::move(command));
    }
    const FrameDescription frame =
        drawingFrame(target.get(), std::make_shared<const std::vector<DrawItem>>(std::move(commands)));

    const std::uint64_t                    rings_before = device->contentCacheCounters().ring_builds;
    const vn::backend_vk::RecordingNumbers before       = device->recordingNumbers();
    (void)backend->executeFrame(frame, nullptr);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U);
    EXPECT_EQ(device->contentCacheCounters().ring_builds, rings_before)
        << "1000 draws sharing one material grew the 256 KiB initial ring";
    const vn::backend_vk::RecordingNumbers after = device->recordingNumbers();
    EXPECT_EQ(after.material_packs - before.material_packs, 1U)
        << "one shared material was packed once per draw instead of once per frame";
    EXPECT_EQ(after.content_set_reuses - before.content_set_reuses, 999U)
        << "repeated draws of one material re-keyed or re-looked-up the content descriptor set";
    EXPECT_EQ(after.program_resolutions - before.program_resolutions, 1U)
        << "one program was resolved once per draw instead of once per head";
    EXPECT_EQ(after.pipeline_resolutions - before.pipeline_resolutions, 1U)
        << "one pipeline recipe was resolved once per draw instead of once per head";

    const ColorReadback read = backend->readColorImage(target, 0);
    ASSERT_TRUE(read.ok());
    EXPECT_EQ(pixelAt(read.values, kTargetSize / 2, kTargetSize / 2), (std::array<int, 4>{ 255, 0, 0, 255 }));

    const vn::backend_vk::ContentCacheCounters first = device->contentCacheCounters();
    (void)backend->executeFrame(frame, nullptr);
    EXPECT_EQ(device->contentCacheCounters().ring_builds, first.ring_builds) << "a steady many-draw frame rebuilt the ring";
    const vn::backend_vk::RecordingNumbers second = device->recordingNumbers();
    EXPECT_EQ(second.material_packs - after.material_packs, 1U)
        << "a steady many-draw frame packed its material once for the whole frame";
    EXPECT_EQ(second.content_set_reuses - after.content_set_reuses, 999U)
        << "a steady many-draw frame re-looked-up the same content set per draw";
    EXPECT_EQ(second.program_resolutions - after.program_resolutions, 1U)
        << "a steady frame did not retire the previous head's program memo";
    EXPECT_EQ(second.pipeline_resolutions - after.pipeline_resolutions, 1U)
        << "a steady frame did not retire the previous head's pipeline memo";
    backend->shutdown();
}

TEST(VkUniformRingTest, ManyDistinctChunkGeometriesResolveOneProgramAndPipeline)
{
    // THE LARGE-STEP SHAPE: BrepStudio converts each placement into its own Geometry (distinct identity and streams),
    // while a whole part's placements share one program, one material and one vertex layout. The frame head must keep
    // the per-command work to O(1) memo hits: program and pipeline resolve ONCE per head, material packs once and the
    // content set is reused by every later draw. Without the per-head memos 64 distinct chunks paid 64 program
    // lookups, 64 pipeline-key rebuilds and 64 pipeline hashes.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    constexpr std::size_t kChunks = 64U;
    const sptr<RenderTarget>  target   = makeTarget();
    const sptr<ShaderProgram> program  = makeProgram();
    const sptr<Material>      material = vn::make_shared<Material>();
    material->setBaseColor(Colorf(1.0F, 0.0F, 0.0F, 1.0F));

    std::vector<sptr<Geometry>> geometries;
    geometries.reserve(kChunks);
    std::vector<DrawItem> commands;
    commands.reserve(kChunks);
    for (std::size_t index = 0U; index < kChunks; ++index) {
        sptr<Geometry> geometry = makeTriangle();
        DrawItem       command(geometry, nullptr, vn::math::Mat4d{});
        command.program              = program;
        command.program_description  = program->description();
        command.material             = material;
        command.material_description = material->description();
        commands.push_back(std::move(command));
        geometries.push_back(std::move(geometry));
    }
    const FrameDescription frame =
        drawingFrame(target.get(), std::make_shared<const std::vector<DrawItem>>(std::move(commands)));

    const vn::backend_vk::RecordingNumbers before = device->recordingNumbers();
    (void)backend->executeFrame(frame, nullptr);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U);
    const vn::backend_vk::RecordingNumbers after = device->recordingNumbers();
    EXPECT_EQ(after.program_resolutions - before.program_resolutions, 1U)
        << "distinct chunk geometries re-resolved the shared program per command";
    EXPECT_EQ(after.pipeline_resolutions - before.pipeline_resolutions, 1U)
        << "distinct chunk geometries with one layout rebuilt the pipeline key per command";
    EXPECT_EQ(after.material_packs - before.material_packs, 1U)
        << "the shared material was packed once per chunk";
    EXPECT_EQ(after.content_set_reuses - before.content_set_reuses, kChunks - 1U)
        << "the shared content set was not reused across chunk geometries";

    const ColorReadback read = backend->readColorImage(target, 0);
    ASSERT_TRUE(read.ok());
    EXPECT_EQ(pixelAt(read.values, kTargetSize / 2, kTargetSize / 2), (std::array<int, 4>{ 255, 0, 0, 255 }));

    // A NEW HEAD IS A NEW FRAME: the memos retire, and the next frame resolves each recipe once again.
    (void)backend->executeFrame(frame, nullptr);
    const vn::backend_vk::RecordingNumbers second = device->recordingNumbers();
    EXPECT_EQ(second.program_resolutions - after.program_resolutions, 1U);
    EXPECT_EQ(second.pipeline_resolutions - after.pipeline_resolutions, 1U);
    EXPECT_EQ(second.material_packs - after.material_packs, 1U);
    EXPECT_EQ(second.content_set_reuses - after.content_set_reuses, kChunks - 1U);
    backend->shutdown();
}

TEST(VkUniformRingTest, DistinctTopologiesResolveSeparatePipelinesInOneHead)
{
    // THE MEMO KEY IS THE PIPELINE RECIPE, NOT THE MATERIAL OR PROGRAM: the same program and geometry drawn as
    // triangles and as lines needs two pipelines (topology is identity), while the program and material stay shared.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    const sptr<RenderTarget>  target   = makeTarget();
    const sptr<ShaderProgram> program  = makeProgram();
    const sptr<Material>      material = vn::make_shared<Material>();
    material->setBaseColor(Colorf(1.0F, 0.0F, 0.0F, 1.0F));

    const sptr<Geometry> triangles = makeTriangle();
    auto                 lines     = vn::make_shared<Geometry>();
    {
        std::vector<float> positions{
            -0.75F, -0.75F, 0.5F,
            0.75F,  -0.75F, 0.5F,
            0.0F,   0.75F,  0.5F,
        };
        std::vector<std::uint32_t> indices{ 0U, 1U, 1U, 2U, 2U, 0U };
        lines->setPositions(vn::make_shared<vn::Buffer<float>>(std::move(positions)));
        Primitive primitive;
        primitive.topology = vn::graphics::Topology::Lines;
        primitive.indices  = Primitive::IndexSpan::whole(vn::make_shared<vn::Buffer<std::uint32_t>>(std::move(indices)));
        lines->clearPrimitives();
        lines->addPrimitive(primitive);
        lines->bumpRevision();
    }

    std::vector<DrawItem> commands;
    commands.reserve(2U);
    for (const sptr<Geometry>& geometry : { triangles, lines }) {
        DrawItem command(geometry, nullptr, vn::math::Mat4d{});
        command.program              = program;
        command.program_description  = program->description();
        command.material             = material;
        command.material_description = material->description();
        commands.push_back(std::move(command));
    }
    const FrameDescription frame =
        drawingFrame(target.get(), std::make_shared<const std::vector<DrawItem>>(std::move(commands)));

    const vn::backend_vk::RecordingNumbers before = device->recordingNumbers();
    (void)backend->executeFrame(frame, nullptr);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U);
    const vn::backend_vk::RecordingNumbers after = device->recordingNumbers();
    EXPECT_EQ(after.program_resolutions - before.program_resolutions, 1U)
        << "one program was resolved twice for the two topologies";
    EXPECT_EQ(after.pipeline_resolutions - before.pipeline_resolutions, 2U)
        << "two topologies shared one pipeline memo entry";
    EXPECT_EQ(after.material_packs - before.material_packs, 1U);
    EXPECT_EQ(after.content_set_reuses - before.content_set_reuses, 1U);
    backend->shutdown();
}

TEST(VkUniformRingTest, AlternatingVertexLayoutsResolveOnePipelineEachPerHead)
{
    // THE MEMO KEY INCLUDES THE GEOMETRY LAYOUT. When the key omitted it, two commands alternating two vertex layouts
    // overwrote the one memo entry's layout snapshot on every command: every lookup was a miss, rebuilt the pipeline
    // key and reached `ensureContentPipeline` again, so the witness grew with command count instead of distinct
    // recipes.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    const sptr<RenderTarget>           target   = makeTarget();
    const sptr<ShaderProgram>          program  = makeProgram();
    const sptr<vn::graphics::Material> material = vn::make_shared<vn::graphics::Material>();
    material->setBaseColor(Colorf(1.0F, 0.0F, 0.0F, 1.0F));

    const auto geometry_with_channel = [](const std::uint32_t components) {
        auto geometry = makeTriangle();
        geometry->addBuffer(4U, vn::graphics::AttributeChannel::packed(std::vector<float>(3U * components, 0.0F), components));
        geometry->bumpRevision();
        return geometry;
    };
    const sptr<Geometry> first_layout  = geometry_with_channel(2U);
    const sptr<Geometry> second_layout = geometry_with_channel(4U);

    constexpr std::size_t kCommands = 8U;
    std::vector<DrawItem> commands;
    commands.reserve(kCommands);
    for (std::size_t index = 0U; index < kCommands; ++index) {
        const sptr<Geometry>& geometry = index % 2U == 0U ? first_layout : second_layout;
        DrawItem              command(geometry, nullptr, vn::math::Mat4d{});
        command.program              = program;
        command.program_description  = program->description();
        command.material             = material;
        command.material_description = material->description();
        commands.push_back(std::move(command));
    }
    const FrameDescription frame = drawingFrame(target.get(), std::make_shared<const std::vector<DrawItem>>(std::move(commands)));

    const vn::backend_vk::RecordingNumbers before = device->recordingNumbers();
    ASSERT_EQ(backend->executeFrame(frame, nullptr), vn::graphics::PresentOutcome::Skipped);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U);
    const vn::backend_vk::RecordingNumbers after = device->recordingNumbers();
    EXPECT_EQ(after.program_resolutions - before.program_resolutions, 1U) << "the two layouts shared one program but resolved it more than once per head";
    EXPECT_EQ(after.pipeline_resolutions - before.pipeline_resolutions, 2U)
        << "alternating vertex layouts overwrote one pipeline memo entry instead of keeping one per recipe";

    const ColorReadback read = backend->readColorImage(target, 0);
    ASSERT_TRUE(read.ok());
    EXPECT_EQ(pixelAt(read.values, kTargetSize / 2, kTargetSize / 2), (std::array<int, 4>{ 255, 0, 0, 255 }));

    // A NEW HEAD REBUILDS THE MEMO FOR THE SAME TWO RECIPES: still two, never one per command.
    const vn::backend_vk::RecordingNumbers second_before = device->recordingNumbers();
    ASSERT_EQ(backend->executeFrame(frame, nullptr), vn::graphics::PresentOutcome::Skipped);
    const vn::backend_vk::RecordingNumbers second_after = device->recordingNumbers();
    EXPECT_EQ(second_after.program_resolutions - second_before.program_resolutions, 1U);
    EXPECT_EQ(second_after.pipeline_resolutions - second_before.pipeline_resolutions, 2U);
    backend->shutdown();
}


TEST(VkUniformRingTest, TwoTargetsWithOneShapeShareOnePipelineMemoEntry)
{
    // THE MEMO KEY'S COMPATIBILITY IS A VALUE, NOT A TARGET RECORD'S ADDRESS: two off-screen targets with the same
    // attachment shape compile the same pipelines, so one frame drawing into both resolves each recipe once. A
    // pointer-keyed memo missed on the second target and reached `ensureContentPipeline` again for every draw.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    const sptr<RenderTarget>  first  = makeTarget();
    const sptr<RenderTarget>  second = makeTarget();
    const sptr<ShaderProgram> program  = makeProgram();
    const sptr<Geometry>      geometry = makeTriangle();
    const sptr<Material>      material = vn::make_shared<Material>();
    material->setBaseColor(Colorf(1.0F, 0.0F, 0.0F, 1.0F));

    DrawItem command(geometry, nullptr, vn::math::Mat4d{});
    command.program              = program;
    command.program_description  = program->description();
    command.material             = material;
    command.material_description = material->description();
    const auto commands =
        std::make_shared<const std::vector<DrawItem>>(std::vector<DrawItem>{ std::move(command) });

    FrameDescription frame;
    for (int index = 0; index < 2; ++index) {
        FrameDescription::Pass entry;
        entry.pass  = vn::test::framePassForTest();
        entry.order = index;

        DrawPacket draw;
        draw.kind        = DrawKind::Scene;
        draw.view.camera = identityCamera();
        draw.commands    = commands;

        PassDraw pass;
        pass.target                   = index == 0 ? first.get() : second.get();
        pass.attachment_policy        = AttachmentPolicy{};
        pass.attachment_policy->color = Colorf(0.0F, 0.0F, 0.0F, 1.0F);
        pass.packets.push_back(std::move(draw));
        entry.draw = std::move(pass);
        frame.passes.push_back(std::move(entry));
    }

    const vn::backend_vk::RecordingNumbers before = device->recordingNumbers();
    ASSERT_EQ(backend->executeFrame(frame, nullptr), vn::graphics::PresentOutcome::Skipped);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U);
    const vn::backend_vk::RecordingNumbers after = device->recordingNumbers();
    EXPECT_EQ(after.program_resolutions - before.program_resolutions, 1U);
    EXPECT_EQ(after.pipeline_resolutions - before.pipeline_resolutions, 1U)
        << "two targets of one shape resolved the same pipeline recipe twice";
    EXPECT_EQ(after.material_packs - before.material_packs, 1U);
    EXPECT_EQ(after.content_set_reuses - before.content_set_reuses, 1U);

    const ColorReadback first_read = backend->readColorImage(first, 0);
    ASSERT_TRUE(first_read.ok());
    EXPECT_EQ(pixelAt(first_read.values, kTargetSize / 2, kTargetSize / 2), (std::array<int, 4>{ 255, 0, 0, 255 }));
    const ColorReadback second_read = backend->readColorImage(second, 0);
    ASSERT_TRUE(second_read.ok());
    EXPECT_EQ(pixelAt(second_read.values, kTargetSize / 2, kTargetSize / 2), (std::array<int, 4>{ 255, 0, 0, 255 }));
    backend->shutdown();
}

TEST(VkDeviceClockTest, AFrameReportsItsDeviceTime)
{
    // THE FRAMEWORK'S `FrameReport::timing` (see FrameTiming): what a frame cost ON THE DEVICE, not on the CPU. This
    // backend writes one timestamp pair around the frame's command buffer and reads it once the fence signals, so the
    // answer describes the frame that just ended - and a device without the clock leaves the part disengaged rather
    // than answering a zero nobody measured.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    const sptr<RenderTarget>  target   = makeTarget();
    const sptr<ShaderProgram> program  = makeProgram();
    const sptr<Geometry>      geometry = makeTriangle();
    const sptr<Material>      material = vn::make_shared<Material>();
    material->setBaseColor(Colorf(1.0F, 0.0F, 0.0F, 1.0F));

    DrawItem command(geometry, nullptr, vn::math::Mat4d{});
    command.program              = program;
    command.program_description  = program->description();
    command.material             = material;
    command.material_description = material->description();
    auto       commands          = std::make_shared<const std::vector<DrawItem>>(std::vector<DrawItem>{ std::move(command) });
    const FrameDescription frame = drawingFrame(target.get(), commands);

    // THE CLOCK IS SAMPLED (see kTimestampSampleFrames in the backend): the first frame is measured, the frames in
    // between answer DISENGAGED - never the previous frame's value - and the thirty-first is measured again. A report
    // describes the frame that just ended, so "not sampled" must not read as "took 0 ms" or as a stale number.
    (void)backend->executeFrame(frame, nullptr);
    const vn::graphics::FrameReport first = backend->frameReport();
    if (!first.timing.has_value()) {
        GTEST_SKIP() << "this device reports no timestamp clock (its chosen queue family answers no timestamp bits, or the device no period)";
    }
    EXPECT_GT(first.timing->gpu_micros, 0U) << "a frame that ran cannot have cost no device time";

    // AND A FRAME THAT DID NOT RUN MEASURED NOTHING EITHER: its timestamp pair is only readable once
    // the fence signalled, so the frame answers DISENGAGED - never the sampled frame's time, which is what a
    // `books.timing` outliving its frame would hand a host asking about THIS one. The refusal is the backend's own
    // door (`Device::refuseNextSubmit`), and `FrameReport`'s rule is the absent part, not a zero.
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr) << "the registry hands out the vk backend this case is about";
    device->refuseNextSubmit();
    (void)backend->executeFrame(frame, nullptr);
    EXPECT_FALSE(backend->frameReport().timing.has_value())
        << "a frame that never reached the queue answered with the previous frame's device time";

    (void)backend->executeFrame(frame, nullptr);
    EXPECT_FALSE(backend->frameReport().timing.has_value()) << "an unsampled frame repeated a value it did not measure";

    // Frames 4..31 (three have run): the thirty-first is the next sample (see kTimestampSampleFrames).
    for (int frame_index = 0; frame_index < 28; ++frame_index) {
        (void)backend->executeFrame(frame, nullptr);
    }
    const vn::graphics::FrameReport sampled_again = backend->frameReport();
    ASSERT_TRUE(sampled_again.timing.has_value()) << "the sampling interval never came round";
    EXPECT_GT(sampled_again.timing->gpu_micros, 0U);
    EXPECT_LT(sampled_again.timing->gpu_micros, 10'000'000U) << "the value looks cumulative, not per frame";

    backend->shutdown();
    EXPECT_FALSE(backend->frameReport().timing.has_value()) << "a device that is down keeps no clock";
}

TEST(VkFrameHeadTest, AFramesCacheWorkDoesNotGrowWithItsDrawingCalls)
{
    // THE FRAME HEAD IS THE ONLY PLACE A FRAME CONSULTS THE DEVICE'S CACHES (S6c-1): a steady frame resolves every
    // program, stream, pipeline and texture slot under ONE hold, and the recording path then works from values (see
    // FrameHead::DrawPlan). The witness is the cache's own acquisition counter: if a later edit goes back to
    // resolving per draw packet, the delta below grows with the number of commands and this case fails.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr) << "the registry hands out the vk backend this case is about";

    const sptr<RenderTarget>  target   = makeTarget();
    const sptr<ShaderProgram> program  = makeProgram();
    const sptr<Geometry>      geometry = makeTriangle();
    const sptr<Material>      material = vn::make_shared<Material>();
    material->setBaseColor(Colorf(1.0F, 0.0F, 0.0F, 1.0F));

    const auto make_commands = [&](std::size_t count) {
        std::vector<DrawItem> commands;
        commands.reserve(count);
        for (std::size_t index = 0; index < count; ++index) {
            DrawItem command(geometry, nullptr, vn::math::Mat4d{});
            command.program              = program;
            command.program_description  = program->description();
            command.material             = material;
            command.material_description = material->description();
            commands.push_back(std::move(command));
        }
        return std::make_shared<const std::vector<DrawItem>>(std::move(commands));
    };

    const FrameDescription one_command = drawingFrame(target.get(), make_commands(1));
    const FrameDescription six_commands = drawingFrame(target.get(), make_commands(6));

    // FRAME ONE: every identity is a MISS (compile, upload, pipeline). The misses are built inside the head's one
    // hold, so they cost the same acquisitions a steady frame does.
    const std::uint64_t before_first = device->contentCacheCounters().cache_lock_acquisitions;
    (void)backend->executeFrame(one_command, nullptr);
    const std::uint64_t after_first = device->contentCacheCounters().cache_lock_acquisitions;
    const std::uint64_t first_delta = after_first - before_first;

    // FRAME TWO: one draw packet, STEADY (nothing to build).
    const std::uint64_t before_steady = device->contentCacheCounters().cache_lock_acquisitions;
    (void)backend->executeFrame(one_command, nullptr);
    const std::uint64_t steady_delta = device->contentCacheCounters().cache_lock_acquisitions - before_steady;

    // FRAME THREE: the same pass, SIX times the drawing commands. The recording path takes no lock, so the frame head's
    // cost must be identical - this is the assertion "one hold per frame" is shortened to.
    const std::uint64_t before_six = device->contentCacheCounters().cache_lock_acquisitions;
    (void)backend->executeFrame(six_commands, nullptr);
    const std::uint64_t six_delta = device->contentCacheCounters().cache_lock_acquisitions - before_six;

    EXPECT_EQ(six_delta, steady_delta) << "the cache work grew with the number of drawing commands";
    EXPECT_EQ(first_delta, steady_delta) << "a frame with misses paid the cache more than a steady one";
    EXPECT_LE(six_delta, 8U) << "the per-frame cache work is the head plus the two book reads and the frame end";

    // AND THE SIX-COMMAND FRAME REALLY DREW: a cheaper head must not have been bought by skipping the picture.
    const ColorReadback read = backend->readColorImage(target, 0);
    ASSERT_TRUE(read.ok());
    EXPECT_EQ(pixelAt(read.values, kTargetSize / 2, kTargetSize / 2), (std::array<int, 4>{ 255, 0, 0, 255 }));

    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U);
    backend->shutdown();
}

TEST(VkFrameHeadTest, AFrameReportsWhatItSpentOnTheCacheLock)
{
    // THE THREE-PHASE RULE HAS A NUMBER (see FrameLocking): the frame says how many times its own phases took the
    // cache lock, and whether any of those had to wait. Two frames drawing different numbers of calls must report the
    // SAME acquisitions (the head's one hold, not one per call), and a serial loop must report NO waits - the number
    // that would move first if the recording path went back to taking the lock.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    EXPECT_FALSE(backend->frameReport().locking.has_value()) << "no frame has run yet";

    const sptr<RenderTarget>  target   = makeTarget();
    const sptr<ShaderProgram> program  = makeProgram();
    const sptr<Geometry>      geometry = makeTriangle();
    const sptr<Material>      material = vn::make_shared<Material>();
    material->setBaseColor(Colorf(1.0F, 0.0F, 0.0F, 1.0F));

    const auto make_commands = [&](std::size_t count) {
        std::vector<DrawItem> commands;
        commands.reserve(count);
        for (std::size_t index = 0; index < count; ++index) {
            DrawItem command(geometry, nullptr, vn::math::Mat4d{});
            command.program              = program;
            command.program_description  = program->description();
            command.material             = material;
            command.material_description = material->description();
            commands.push_back(std::move(command));
        }
        return std::make_shared<const std::vector<DrawItem>>(std::move(commands));
    };

    (void)backend->executeFrame(drawingFrame(target.get(), make_commands(1)), nullptr);
    const vn::graphics::FrameReport first = backend->frameReport();
    ASSERT_TRUE(first.locking.has_value()) << "a frame that ran measured its locks";
    EXPECT_GT(first.locking->acquisitions, 0U) << "the head takes the cache lock at least once";
    EXPECT_EQ(first.locking->waits, 0U) << "a serial frame never waits for another";

    (void)backend->executeFrame(drawingFrame(target.get(), make_commands(1)), nullptr);
    const vn::graphics::FrameReport steady = backend->frameReport();
    ASSERT_TRUE(steady.locking.has_value());
    EXPECT_EQ(steady.locking->acquisitions, first.locking->acquisitions) << "a steady frame costs the same as the first";

    (void)backend->executeFrame(drawingFrame(target.get(), make_commands(6)), nullptr);
    const vn::graphics::FrameReport six = backend->frameReport();
    ASSERT_TRUE(six.locking.has_value());
    EXPECT_EQ(six.locking->acquisitions, steady.locking->acquisitions)
        << "the cache-lock work grew with the number of draw packets";
    EXPECT_EQ(six.locking->waits, 0U) << "a serial loop waited for a lock nobody else held";

    backend->shutdown();
}

TEST(VkFrameHeadTest, ASteadyFrameDoesNotGrowTheHeadsStorage)
{
    // I-02's witness, at the claim's own scope: FrameHead's file note promises that a steady frame "resolves without
    // growing the vectors", and the number that moves when a slot is rebuilt instead of cleared is the head's own
    // growth count. Three warm-up frames may grow it freely; the five after them must leave it where it was.
    // WHAT THIS DOES AND DOES NOT PROVE: it proves the PASS/CALL storage is reused. It is NOT a claim that the whole
    // frame allocates nothing - the pipeline key and the content caches own allocations of their own, which this batch
    // neither measures nor fixes.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    const sptr<RenderTarget>  target   = makeTarget();
    const sptr<ShaderProgram> program  = makeProgram();
    const sptr<Geometry>      geometry = makeTriangle();
    const sptr<Material>      material = vn::make_shared<Material>();
    material->setBaseColor(Colorf(1.0F, 0.0F, 0.0F, 1.0F));

    std::vector<DrawItem> commands;
    for (std::size_t index = 0; index < 2; ++index) {
        DrawItem command(geometry, nullptr, vn::math::Mat4d{});
        command.program              = program;
        command.program_description  = program->description();
        command.material             = material;
        command.material_description = material->description();
        commands.push_back(std::move(command));
    }
    const FrameDescription frame =
        drawingFrame(target.get(), std::make_shared<const std::vector<DrawItem>>(std::move(commands)));

    // WARM-UP: the first frames compile, upload, build pipelines and size the head's slots. Only the frames AFTER that
    // are the promise.
    for (int warmup = 0; warmup < 3; ++warmup) {
        (void)backend->executeFrame(frame, nullptr);
    }
    const std::uint64_t grown = device->frameHeadStorageGrows();
    EXPECT_GT(grown, 0U) << "the counter never saw the warm-up grow anything, so this case would prove nothing";

    for (int steady = 0; steady < 5; ++steady) {
        (void)backend->executeFrame(frame, nullptr); // an off-screen frame presents nothing, so the outcome here is Skipped
    }
    EXPECT_EQ(device->frameHeadStorageGrows(), grown) << "a steady frame rebuilt the head's storage instead of clearing it";

    backend->shutdown();
}

TEST(VkFrameHeadTest, TheGrowthWitnessCountsOnlyStorageBeyondTheRetainedCapacity)
{
    // `storageGrows()` increases only when capacity is short: filling slots a prior reservation already holds is not
    // growth. The old `beginPass` counted every `emplace_back`, so a frame reserved for four passes reported four
    // 'grows' even though no vector reallocated.
    FrameHead head;
    EXPECT_EQ(head.storageGrows(), 0U);

    head.beginFrame(4U);
    const std::uint64_t reserved = head.storageGrows();
    EXPECT_EQ(reserved, 1U) << "beginFrame did not count its pass-capacity reservation";

    head.beginFrame(4U);
    EXPECT_EQ(head.storageGrows(), reserved) << "beginFrame counted a reservation that fit its capacity";

    for (int index = 0; index < 4; ++index) {
        (void)head.beginPass(0U);
    }
    EXPECT_EQ(head.storageGrows(), reserved) << "beginPass counted slots that fit the retained capacity";

    (void)head.beginPass(0U);
    EXPECT_EQ(head.storageGrows(), reserved + 1U) << "a pass beyond the reserved capacity was not counted";
}

TEST(VkFrameHeadTest, ABatchPacketReusesItsPlanRecordAndRunStorage)
{
    FrameHead head;
    const auto open = [&head]() -> FrameHead::Packet& {
        head.beginFrame(1U);
        FrameHead::Pass&   pass   = head.beginPass(1U);
        FrameHead::Packet& packet = pass.packets().front();
        (void)head.beginBatchPlans(packet, 1U);
        (void)head.beginRecordPlans(packet, 2U);
        (void)head.appendBatchRun(packet);
        (void)head.appendFallbackPlan(packet);
        (void)head.appendFallbackDraw(packet);
        return packet;
    };

    FrameHead::Packet& first = open();
    const FrameHead::BatchPlan* const  batch_data    = first.batchPlans().data();
    const FrameHead::RecordPlan* const record_data   = first.recordPlans().data();
    const FrameHead::BatchRun* const   run_data      = first.batchRuns().data();
    const FrameHead::DrawPlan* const   fallback_data = first.fallbackPlans().data();
    const vn::graphics::DrawItem* const draw_data    = first.fallbackDraws().data();
    const std::uint64_t                 grown         = head.storageGrows();
    ASSERT_GT(grown, 0U) << "the counter never saw the first frame grow anything, so this case would prove nothing";

    for (int steady = 0; steady < 3; ++steady) {
        head.clear();
        FrameHead::Packet& next = open();
        ASSERT_EQ(next.batchPlans().size(), 1U);
        ASSERT_EQ(next.recordPlans().size(), 2U);
        ASSERT_EQ(next.batchRuns().size(), 1U);
        ASSERT_EQ(next.fallbackPlans().size(), 1U);
        ASSERT_EQ(next.fallbackDraws().size(), 1U);
        EXPECT_EQ(next.batchPlans().data(), batch_data);
        EXPECT_EQ(next.recordPlans().data(), record_data);
        EXPECT_EQ(next.batchRuns().data(), run_data);
        EXPECT_EQ(next.fallbackPlans().data(), fallback_data);
        EXPECT_EQ(next.fallbackDraws().data(), draw_data);
        EXPECT_EQ(head.storageGrows(), grown) << "the growth witness moved on a frame whose batch storage fits";
    }
}

TEST(VkFrameHeadTest, AFrameHeadKeepsItsPacketAndPlanStorageAcrossFrames)
{
    // I-02's witness at its widest scope: the file note promises a steady frame "resolves without growing the
    // vectors", and the containers under test are not only the pass list - the packet slots and the plan slots (with
    // the vertex-stream bindings inside each plan) must be reused too. `Pass::clear()` once destroyed the packet
    // slots and `Packet::clear()` destroyed the plans, so a steady frame re-allocated one plan array and one
    // stream-binding array per packet while `storageGrows()` stayed flat. The pointers below are the witness: a
    // rebuilt vector moves, and the head's growth counter must not move either.
    FrameHead head;
    const auto open_frame = [&head]() -> FrameHead::Packet& {
        head.beginFrame(1U);
        FrameHead::Pass&   pass   = head.beginPass(1U);
        FrameHead::Packet& packet = pass.packets().front();
        (void)head.beginPlans(packet, 2U);
        return packet;
    };

    const std::array<FrameHead::GeometryBinding, 3U> geometry_bindings{
        FrameHead::GeometryBinding{ reinterpret_cast<const void*>(1U), VK_NULL_HANDLE, 0U, 3U },
        FrameHead::GeometryBinding{ reinterpret_cast<const void*>(2U), VK_NULL_HANDLE, 0U, 3U },
        FrameHead::GeometryBinding{ reinterpret_cast<const void*>(3U), VK_NULL_HANDLE, 0U, 3U },
    };
    FrameHead::Packet& first = open_frame();
    (void)head.geometryPlanFor(geometry_bindings);
    const FrameHead::DrawPlan* const                 plan_data   = first.plans().data();
    const FrameHead::DrawPlan::VertexBinding* const stream_data = head.geometryPlan(0U).vertex_streams.data();
    const std::uint64_t                              grown       = head.storageGrows();
    ASSERT_GT(grown, 0U) << "the counter never saw the first frame grow anything, so this case would prove nothing";

    for (int steady = 0; steady < 3; ++steady) {
        head.clear();
        FrameHead::Packet& next = open_frame();
        ASSERT_EQ(next.plans().size(), 2U);
        EXPECT_EQ(head.geometryPlanFor(geometry_bindings), 0U);
        EXPECT_EQ(next.plans().data(), plan_data) << "a steady frame rebuilt the plan slots instead of clearing them";
        EXPECT_EQ(head.geometryPlan(0U).vertex_streams.data(), stream_data) << "a steady frame freed a plan's stream storage";
        EXPECT_GE(head.geometryPlan(0U).vertex_streams.capacity(), 3U);
        EXPECT_EQ(head.storageGrows(), grown) << "the growth witness moved on a frame whose storage fits";
    }
}
