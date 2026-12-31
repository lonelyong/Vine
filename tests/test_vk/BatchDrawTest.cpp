/**
 * @brief VK batch content path: one indirect run draws several placements with the batch ABI and matches legacy pixels.
 */

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include <vine/Buffer.hpp>
#include <vine/Colorf.hpp>
#include <vine/Ptr.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/math/Transform3.hpp>

#include <vine/graphics/BuiltinShaders.hpp>
#include <vine/graphics/CameraSnapshot.hpp>
#include <vine/graphics/Capabilities.hpp>
#include <vine/graphics/DrawBatch.hpp>
#include <vine/graphics/DrawItem.hpp>
#include <vine/graphics/DepthPolicy.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/MatrixTransform.hpp>
#include <vine/graphics/Primitive.hpp>
#include <vine/graphics/RenderBackendRegistry.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/ShaderProgram.hpp>
#include <vine/graphics/View.hpp>

#include <vine/backend_vk/internal/Device.hpp>
#include <vine/backend_vk/internal/DeviceFacts.hpp>
#include <vine/backend_vk/internal/ShaderCompiler.hpp>
#include <vine/backend_vk/internal/DeviceReports.hpp>

#include "PlanTestSupport.hpp"

using vn::sptr;
using vn::graphics::AttachmentPolicy;
using vn::graphics::CameraSnapshot;
using vn::graphics::ColorReadback;
using vn::graphics::DrawBatchList;
using vn::graphics::DrawItem;
using vn::graphics::DrawKind;
using vn::graphics::DrawPacket;
using vn::graphics::FrameDescription;
using vn::graphics::Geometry;
using vn::graphics::Group;
using vn::graphics::Material;
using vn::graphics::MatrixTransform;
using vn::graphics::PassDraw;
using vn::graphics::PresentOutcome;
using vn::graphics::Primitive;
using vn::graphics::RenderBackendRegistry;
using vn::graphics::RenderTarget;
using vn::graphics::Scene;
using vn::graphics::ShaderProgram;
using vn::graphics::Topology;
using vn::graphics::View;

namespace
{

constexpr int kTargetSize = 64;

sptr<ShaderProgram> unlitProgram()
{
    return vn::graphics::unlitForwardProgram();
}

sptr<Material> solidMaterial(const vn::Colorf& color)
{
    auto material = vn::make_shared<Material>();
    material->setBaseColor(color);
    return material;
}

sptr<Geometry> smallTriangle()
{
    // Shared arena buffers, like a content loader's arena: all leaves name one upload each, so records of one recipe
    // share one geometry plan and therefore one indirect run.
    static const sptr<vn::Buffer<float>> positions = vn::make_shared<vn::Buffer<float>>(std::vector<float>{
      -0.25F, -0.25F, 0.5F, 0.25F, -0.25F, 0.5F, 0.0F, 0.25F, 0.5F,
    });
    static const sptr<vn::Buffer<float>> normals = vn::make_shared<vn::Buffer<float>>(std::vector<float>{
      0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 1.0F,
    });
    static const sptr<vn::Buffer<std::uint32_t>> indices = vn::make_shared<vn::Buffer<std::uint32_t>>(std::vector<std::uint32_t>{ 0U, 1U, 2U });
    auto geometry = vn::make_shared<Geometry>();
    geometry->setPositions(positions);
    geometry->setNormals(normals);
    geometry->clearPrimitives();
    Primitive primitive;
    primitive.topology = Topology::Triangles;
    primitive.indices  = Primitive::IndexSpan::whole(indices);
    geometry->addPrimitive(primitive);
    geometry->bumpRevision();
    return geometry;
}

sptr<Geometry> ownTriangle()
{
    // Distinct buffers per geometry, like an imported multi-part model: the records share a recipe but no streams,
    // so every record is its own indirect run and only the descriptor state can be reused across them.
    auto geometry = vn::make_shared<Geometry>();
    geometry->setPositions(vn::make_shared<vn::Buffer<float>>(std::vector<float>{
      -0.25F,
      -0.25F,
      0.5F,
      0.25F,
      -0.25F,
      0.5F,
      0.0F,
      0.25F,
      0.5F,
    }));
    geometry->setNormals(vn::make_shared<vn::Buffer<float>>(std::vector<float>{
      0.0F,
      0.0F,
      1.0F,
      0.0F,
      0.0F,
      1.0F,
      0.0F,
      0.0F,
      1.0F,
    }));
    geometry->clearPrimitives();
    Primitive primitive;
    primitive.topology = Topology::Triangles;
    primitive.indices  = Primitive::IndexSpan::whole(vn::make_shared<vn::Buffer<std::uint32_t>>(std::vector<std::uint32_t>{ 0U, 1U, 2U }));
    geometry->addPrimitive(primitive);
    geometry->bumpRevision();
    return geometry;
}

View identityView()
{
    View view;
    view.camera.present    = true;
    view.camera.view       = vn::math::Mat4d{};
    view.camera.projection = vn::math::Mat4d{};
    view.camera.eye        = vn::math::Vec3d(0.0, 0.0, 0.0);
    return view;
}

FrameDescription targetFrame(RenderTarget* target, View view, DrawPacket draw)
{
    FrameDescription frame;
    FrameDescription::Pass entry;
    entry.pass = vn::test::framePassForTest();
    PassDraw pass;
    pass.target                   = target;
    pass.attachment_policy        = AttachmentPolicy{};
    pass.attachment_policy->color = vn::Colorf(0.0F, 0.0F, 0.0F, 1.0F);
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

TEST(VkBatchDrawTest, OneIndirectRunDrawsEveryRecordAndMatchesLegacyPixels)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", vn::graphics::DeviceDesc{ vn::graphics::DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    if (!backend->capabilities().features.supports(vn::graphics::Features::Feature::BatchedDraws)) {
        GTEST_SKIP() << "this device does not offer the batch indirect features";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    const sptr<RenderTarget> target = vn::make_shared<RenderTarget>();
    target->setName(vn::String(u8"vk_batch_target"));
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->attachDepth(RenderTarget::DepthFormat::D24);
    target->setSize(kTargetSize, kTargetSize);

    Scene scene;
    auto  root = vn::make_shared<Group>();
    scene.setRoot(root);
    const sptr<ShaderProgram> program  = unlitProgram();
    const sptr<Material>      material = solidMaterial(vn::Colorf(1.0F, 0.0F, 0.0F, 1.0F));
    for (const double x : { -0.5, 0.5 }) {
        auto node     = vn::make_shared<MatrixTransform>();
        auto geometry = smallTriangle();
        geometry->setProgram(program);
        geometry->setMaterial(material);
        node->setMatrix(vn::math::translate(x, 0.0, 0.0));
        node->addChild(geometry);
        root->addChild(node);
    }
    ASSERT_TRUE(scene.publish().posted());

    const View view = identityView();
    const std::shared_ptr<const DrawBatchList> batches = scene.collectDrawBatches(view);
    ASSERT_NE(batches, nullptr);
    ASSERT_EQ(batches->batches().size(), 1U);
    ASSERT_EQ(batches->records().size(), 2U);
    ASSERT_EQ(batches->records().size(), 2U);

    const std::uint64_t runs_before = device->recordingNumbers().batch_runs;
    const std::uint64_t indirect_before = device->recordingNumbers().indirect_draws;
    DrawPacket draw;
    draw.kind    = DrawKind::Scene;
    draw.view    = view;
    draw.batches = batches;
    (void)backend->executeFrame(targetFrame(target.get(), view, std::move(draw)));

    const vn::backend_vk::RecordingNumbers numbers = device->recordingNumbers();
    EXPECT_EQ(numbers.batch_runs - runs_before, 1U) << "two records of one recipe are one indirect run";
    EXPECT_EQ(numbers.indirect_draws - indirect_before, 1U) << "one vkCmdDrawIndexedIndirect for the run";
    EXPECT_GE(numbers.batch_records, 2U);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U);

    const ColorReadback batched_read = backend->readColorImage(target, 0);
    ASSERT_TRUE(batched_read.ok());
    const std::array<int, 4> left  = pixelAt(batched_read.values, 16, 32);
    const std::array<int, 4> right = pixelAt(batched_read.values, 48, 32);
    const std::array<int, 4> clear = pixelAt(batched_read.values, 32, 32);
    EXPECT_GT(left[0], 128) << "the left record drew its own placement";
    EXPECT_GT(right[0], 128) << "the right record drew its own placement";
    EXPECT_EQ(clear, (std::array<int, 4>{ 0, 0, 0, 255 })) << "between the two placements is clear colour";

    // LEGACY PIXEL EQUALITY: the same scene through the DrawItem path on a second target.
    const sptr<RenderTarget> legacy_target = vn::make_shared<RenderTarget>();
    legacy_target->setName(vn::String(u8"vk_batch_legacy_target"));
    legacy_target->attachColor(RenderTarget::ColorFormat::RGBA8);
    legacy_target->attachDepth(RenderTarget::DepthFormat::D24);
    legacy_target->setSize(kTargetSize, kTargetSize);
    DrawPacket legacy;
    legacy.kind     = DrawKind::Scene;
    legacy.view     = view;
    legacy.commands = scene.collectDrawItems(view);
    (void)backend->executeFrame(targetFrame(legacy_target.get(), view, std::move(legacy)));
    const ColorReadback legacy_read = backend->readColorImage(legacy_target, 0);
    ASSERT_TRUE(legacy_read.ok());
    EXPECT_EQ(batched_read.values, legacy_read.values) << "the batch path must draw the legacy picture";

    backend->shutdown();
}

TEST(VkBatchDrawTest, MixedRecipesSplitIntoBatchesAndIndirectRuns)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", vn::graphics::DeviceDesc{ vn::graphics::DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    if (!backend->capabilities().features.supports(vn::graphics::Features::Feature::BatchedDraws)) {
        GTEST_SKIP() << "this device does not offer the batch indirect features";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    const sptr<RenderTarget> target = vn::make_shared<RenderTarget>();
    target->setName(vn::String(u8"vk_batch_mixed_target"));
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->attachDepth(RenderTarget::DepthFormat::D24);
    target->setSize(kTargetSize, kTargetSize);

    Scene scene;
    auto  root = vn::make_shared<Group>();
    scene.setRoot(root);
    const sptr<ShaderProgram> program = unlitProgram();
    const sptr<Material>      red     = solidMaterial(vn::Colorf(1.0F, 0.0F, 0.0F, 1.0F));
    const sptr<Material>      blue    = solidMaterial(vn::Colorf(0.0F, 0.0F, 1.0F, 1.0F));
    for (int index = 0; index < 4; ++index) {
        auto node     = vn::make_shared<MatrixTransform>();
        auto geometry = smallTriangle();
        geometry->setProgram(program);
        geometry->setMaterial(index % 2 == 0 ? red : blue);
        node->setMatrix(vn::math::translate(index % 2 == 0 ? -0.5 : 0.5, 0.0, 0.0));
        node->addChild(geometry);
        root->addChild(node);
    }
    ASSERT_TRUE(scene.publish().posted());
    const View                  view    = identityView();
    const std::shared_ptr<const DrawBatchList> batches = scene.collectDrawBatches(view);
    ASSERT_NE(batches, nullptr);
    ASSERT_EQ(batches->batches().size(), 2U);
    ASSERT_EQ(batches->records().size(), 4U);

    const std::uint64_t runs_before = device->recordingNumbers().batch_runs;
    DrawPacket draw;
    draw.kind    = DrawKind::Scene;
    draw.view    = view;
    draw.batches = batches;
    (void)backend->executeFrame(targetFrame(target.get(), view, std::move(draw)));
    EXPECT_EQ(device->recordingNumbers().batch_runs - runs_before, 2U) << "two recipes are two batches/runs";

    const ColorReadback read = backend->readColorImage(target, 0);
    ASSERT_TRUE(read.ok());
    const std::array<int, 4> left  = pixelAt(read.values, 16, 32);
    const std::array<int, 4> right = pixelAt(read.values, 48, 32);
    EXPECT_GT(left[0], 128) << "red left placement";
    EXPECT_GT(right[2], 128) << "blue right placement";
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U);
    backend->shutdown();
}

TEST(VkBatchDrawTest, HostProgramsWithoutTheBatchDeclarationsKeepTheLegacyFallbackPath)
{
    // A custom host program settles the legacy set 1 UBO and push range. The batch planner compiles it with the batch
    // define, reflects that it did not declare the record buffer, and records its records through the legacy fallback.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", vn::graphics::DeviceDesc{ vn::graphics::DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    if (!backend->capabilities().features.supports(vn::graphics::Features::Feature::BatchedDraws)) {
        GTEST_SKIP() << "this device does not offer the batch indirect features";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    auto program = vn::make_shared<ShaderProgram>();
    program->setName(vn::String(u8"vk_batch_host_program"));
    program->addStage(vn::graphics::ShaderStage{
      vn::graphics::ShaderStageType::Vertex,
      vn::String(u8R"(
#version 450
layout(location = 0) in vec3 in_position;
layout(push_constant) uniform PushConstants { mat4 projection; mat4 modelView; } vn_pc;
void main() { gl_Position = vn_pc.projection * vn_pc.modelView * vec4(in_position, 1.0); }
)"),
      vn::String(u8"main") });
    program->addStage(vn::graphics::ShaderStage{
      vn::graphics::ShaderStageType::Fragment,
      vn::String(u8R"(
#version 450
layout(location = 0) out vec4 out_color;
void main() { out_color = vec4(0.0, 1.0, 0.0, 1.0); }
)"),
      vn::String(u8"main") });

    const sptr<RenderTarget> target = vn::make_shared<RenderTarget>();
    target->setName(vn::String(u8"vk_batch_host_target"));
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->attachDepth(RenderTarget::DepthFormat::D24);
    target->setSize(kTargetSize, kTargetSize);

    Scene scene;
    auto  root = vn::make_shared<Group>();
    scene.setRoot(root);
    for (const double x : { -0.5, 0.5 }) {
        auto node     = vn::make_shared<MatrixTransform>();
        auto geometry = smallTriangle();
        geometry->setProgram(program);
        node->setMatrix(vn::math::translate(x, 0.0, 0.0));
        node->addChild(geometry);
        root->addChild(node);
    }
    ASSERT_TRUE(scene.publish().posted());

    const View view = identityView();
    const std::shared_ptr<const DrawBatchList> batches = scene.collectDrawBatches(view);
    ASSERT_NE(batches, nullptr);
    ASSERT_EQ(batches->records().size(), 2U) << "two records exercise the recipe-wide reflection fallback";
    const vn::backend_vk::RecordingNumbers before = device->recordingNumbers();
    DrawPacket draw;
    draw.kind    = DrawKind::Scene;
    draw.view    = view;
    draw.batches = batches;
    (void)backend->executeFrame(targetFrame(target.get(), view, std::move(draw)));

    const ColorReadback read = backend->readColorImage(target, 0);
    ASSERT_TRUE(read.ok());
    EXPECT_EQ(pixelAt(read.values, 16, 32), (std::array<int, 4>{ 0, 255, 0, 255 }))
        << "a host program without the batch declarations records through the legacy fallback";
    const vn::backend_vk::RecordingNumbers after = device->recordingNumbers();
    EXPECT_EQ(after.indirect_draws - before.indirect_draws, 0U) << "the host program recipe recorded no indirect draw";
    EXPECT_EQ(after.batch_runs - before.batch_runs, 0U);
    EXPECT_EQ(after.fallback_draws - before.fallback_draws, 2U) << "each record of the recipe used the legacy fallback";
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U);
    backend->shutdown();
}

TEST(VkBatchDrawTest, FallbackAndBatchRecipesKeepTheirDerivedOrder)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", vn::graphics::DeviceDesc{ vn::graphics::DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    if (!backend->capabilities().features.supports(vn::graphics::Features::Feature::BatchedDraws)) {
        GTEST_SKIP() << "this device does not offer the batch indirect features";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    auto host_program = vn::make_shared<ShaderProgram>();
    host_program->setName(vn::String(u8"vk_batch_order_host_program"));
    host_program->addStage(vn::graphics::ShaderStage{
      vn::graphics::ShaderStageType::Vertex,
      vn::String(u8R"(
#version 450
layout(location = 0) in vec3 in_position;
layout(push_constant) uniform PushConstants { mat4 projection; mat4 modelView; } vn_pc;
void main() { gl_Position = vn_pc.projection * vn_pc.modelView * vec4(in_position, 1.0); }
)"),
      vn::String(u8"main") });
    host_program->addStage(vn::graphics::ShaderStage{
      vn::graphics::ShaderStageType::Fragment,
      vn::String(u8R"(
#version 450
layout(location = 0) out vec4 out_color;
void main() { out_color = vec4(0.0, 1.0, 0.0, 1.0); }
)"),
      vn::String(u8"main") });

    const sptr<RenderTarget> target = vn::make_shared<RenderTarget>();
    target->setName(vn::String(u8"vk_batch_order_target"));
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->attachDepth(RenderTarget::DepthFormat::D24);
    target->setSize(kTargetSize, kTargetSize);

    Scene scene;
    auto  root = vn::make_shared<Group>();
    scene.setRoot(root);
    const sptr<ShaderProgram> batch_program = unlitProgram();
    const sptr<Material>      red           = solidMaterial(vn::Colorf(1.0F, 0.0F, 0.0F, 1.0F));
    for (const double x : { -0.5, 0.5 }) {
        auto node     = vn::make_shared<MatrixTransform>();
        auto geometry = smallTriangle();
        geometry->setProgram(batch_program);
        geometry->setMaterial(red);
        node->setDrawOrder(0);
        node->setMatrix(vn::math::translate(x, 0.0, 0.0));
        node->addChild(geometry);
        root->addChild(node);
    }
    for (const double x : { -0.5, 0.5 }) {
        auto node     = vn::make_shared<MatrixTransform>();
        auto geometry = smallTriangle();
        geometry->setProgram(host_program);
        node->setDrawOrder(1);
        node->setMatrix(vn::math::translate(x, 0.0, 0.0));
        node->addChild(geometry);
        root->addChild(node);
    }
    ASSERT_TRUE(scene.publish().posted());
    const View                  view    = identityView();
    const std::shared_ptr<const DrawBatchList> batches = scene.collectDrawBatches(view);
    ASSERT_NE(batches, nullptr);
    ASSERT_EQ(batches->batches().size(), 2U);

    FrameDescription frame = targetFrame(target.get(), view, DrawPacket{});
    frame.passes.front().draw->state.depth = vn::graphics::DepthPolicy::Disabled;
    DrawPacket& draw = frame.passes.front().draw->packets.front();
    draw.kind        = DrawKind::Scene;
    draw.view        = view;
    draw.batches     = batches;
    const vn::backend_vk::RecordingNumbers before = device->recordingNumbers();
    (void)backend->executeFrame(frame, nullptr);

    const vn::backend_vk::RecordingNumbers after = device->recordingNumbers();
    EXPECT_EQ(after.batch_runs - before.batch_runs, 1U);
    EXPECT_EQ(after.fallback_draws - before.fallback_draws, 2U);
    const ColorReadback read = backend->readColorImage(target, 0);
    ASSERT_TRUE(read.ok());
    EXPECT_EQ(pixelAt(read.values, 16, 32), (std::array<int, 4>{ 0, 255, 0, 255 }))
        << "the later host-program recipe must paint after the earlier indirect batch";
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U);
    backend->shutdown();
}

TEST(VkBatchDrawTest, BatchStagingBufferIsReusedAcrossFrames)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", vn::graphics::DeviceDesc{ vn::graphics::DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    if (!backend->capabilities().features.supports(vn::graphics::Features::Feature::BatchedDraws)) {
        GTEST_SKIP() << "this device does not offer the batch indirect features";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    const sptr<RenderTarget> target = vn::make_shared<RenderTarget>();
    target->setName(vn::String(u8"vk_batch_staging_target"));
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->attachDepth(RenderTarget::DepthFormat::D24);
    target->setSize(kTargetSize, kTargetSize);

    Scene scene;
    auto  root = vn::make_shared<Group>();
    scene.setRoot(root);
    const sptr<ShaderProgram> program  = unlitProgram();
    const sptr<Material>      material = solidMaterial(vn::Colorf(1.0F, 0.0F, 0.0F, 1.0F));
    for (const double x : { -0.5, 0.5 }) {
        auto node     = vn::make_shared<MatrixTransform>();
        auto geometry = smallTriangle();
        geometry->setProgram(program);
        geometry->setMaterial(material);
        node->setMatrix(vn::math::translate(x, 0.0, 0.0));
        node->addChild(geometry);
        root->addChild(node);
    }
    ASSERT_TRUE(scene.publish().posted());
    const View                  view    = identityView();
    const std::shared_ptr<const DrawBatchList> batches = scene.collectDrawBatches(view);
    ASSERT_NE(batches, nullptr);

    const auto run = [&]() {
        DrawPacket draw;
        draw.kind    = DrawKind::Scene;
        draw.view    = view;
        draw.batches = batches;
        (void)backend->executeFrame(targetFrame(target.get(), view, std::move(draw)));
        return device->recordingNumbers().batch_buffer_bytes;
    };
    const std::uint64_t first_bytes = run();
    EXPECT_GT(first_bytes, 0U);
    EXPECT_LT(first_bytes, 1024U * 1024U) << "a two-record frame must not pad its staging region to a whole device chunk";
    const std::uint64_t second_bytes = run();
    EXPECT_EQ(second_bytes, first_bytes) << "the retained staging/device buffer was reused at the same demand";

    // Two more placements increase the demand; the buffer grows without a diagnostic and still draws.
    for (const double x : { -0.75, 0.75 }) {
        auto node     = vn::make_shared<MatrixTransform>();
        auto geometry = smallTriangle();
        geometry->setProgram(program);
        geometry->setMaterial(material);
        node->setMatrix(vn::math::translate(x, 0.0, 0.0));
        node->addChild(geometry);
        root->addChild(node);
    }
    ASSERT_TRUE(scene.publish().posted());
    const std::shared_ptr<const DrawBatchList> more_batches = scene.collectDrawBatches(view);
    ASSERT_NE(more_batches, nullptr);
    DrawPacket draw;
    draw.kind    = DrawKind::Scene;
    draw.view    = view;
    draw.batches = more_batches;
    (void)backend->executeFrame(targetFrame(target.get(), view, std::move(draw)));
    EXPECT_GT(device->recordingNumbers().batch_buffer_bytes, first_bytes);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U);
    backend->shutdown();
}

TEST(VkBatchDrawTest, BatchBufferIsWrittenInPlaceWhenDeviceMemoryIsHostWritable)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", vn::graphics::DeviceDesc{ vn::graphics::DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    if (!backend->capabilities().features.supports(vn::graphics::Features::Feature::BatchedDraws)) {
        GTEST_SKIP() << "this device does not offer the batch indirect features";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    const sptr<RenderTarget> target = vn::make_shared<RenderTarget>();
    target->setName(vn::String(u8"vk_batch_direct_target"));
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->attachDepth(RenderTarget::DepthFormat::D24);
    target->setSize(kTargetSize, kTargetSize);

    Scene scene;
    auto  root = vn::make_shared<Group>();
    scene.setRoot(root);
    const sptr<ShaderProgram> program  = unlitProgram();
    const sptr<Material>      material = solidMaterial(vn::Colorf(1.0F, 0.0F, 0.0F, 1.0F));
    for (const double x : { -0.5, 0.5 }) {
        auto node     = vn::make_shared<MatrixTransform>();
        auto geometry = smallTriangle();
        geometry->setProgram(program);
        geometry->setMaterial(material);
        node->setMatrix(vn::math::translate(x, 0.0, 0.0));
        node->addChild(geometry);
        root->addChild(node);
    }
    ASSERT_TRUE(scene.publish().posted());
    const View                                 view    = identityView();
    const std::shared_ptr<const DrawBatchList> batches = scene.collectDrawBatches(view);
    ASSERT_NE(batches, nullptr);

    const auto run_batches = [&]() {
        DrawPacket draw;
        draw.kind    = DrawKind::Scene;
        draw.view    = view;
        draw.batches = batches;
        (void)backend->executeFrame(targetFrame(target.get(), view, std::move(draw)));
    };
    const auto run_legacy = [&]() {
        DrawPacket draw;
        draw.kind     = DrawKind::Scene;
        draw.view     = view;
        draw.commands = scene.collectDrawItems(view);
        (void)backend->executeFrame(targetFrame(target.get(), view, std::move(draw)));
    };

    // Warm both paths so their pipelines, streams and target layouts are resident before the measured frames.
    run_batches();
    run_legacy();

    const vn::backend_vk::RecordingNumbers before_legacy = device->recordingNumbers();
    run_legacy();
    const vn::backend_vk::RecordingNumbers after_legacy = device->recordingNumbers();

    const vn::backend_vk::RecordingNumbers before_batch = device->recordingNumbers();
    run_batches();
    const vn::backend_vk::RecordingNumbers after_batch = device->recordingNumbers();

    const std::uint64_t legacy_barriers = after_legacy.barriers - before_legacy.barriers;
    const std::uint64_t batch_barriers  = after_batch.barriers - before_batch.barriers;
    const std::uint64_t staging_cost    = after_batch.batch_buffer_direct ? 0U : 1U;
    EXPECT_EQ(batch_barriers, legacy_barriers + staging_cost)
        << (after_batch.batch_buffer_direct ? "a host-writable device buffer is written in place, with no transfer barrier"
                                            : "a staged device buffer pays one transfer-to-read barrier");

    const ColorReadback read = backend->readColorImage(target, 0);
    ASSERT_TRUE(read.ok());
    EXPECT_GT(pixelAt(read.values, 16, 32)[0], 128);
    EXPECT_GT(pixelAt(read.values, 48, 32)[0], 128);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U);
    backend->shutdown();
}

TEST(VkBatchDrawTest, ReflectionSeesTheBatchDrawRecordsBinding)
{
    const auto program = vn::graphics::forwardProgram();
    ASSERT_NE(program, nullptr);
    const vn::graphics::ShaderStage* vertex = nullptr;
    for (std::size_t index = 0U; index < program->stageCount(); ++index) {
        if (program->stage(index)->type == vn::graphics::ShaderStageType::Vertex) {
            vertex = program->stage(index);
            break;
        }
    }
    ASSERT_NE(vertex, nullptr);
    const std::vector<std::string> defines{ "VN_TEXCOORD_UV", "VN_BATCH_DRAW" };
    vn::backend_vk::SpirvModule module;
    vn::String why;
    ASSERT_TRUE(vn::backend_vk::compileStage(*vertex, defines, module, why)) << why.as_std_str();
    EXPECT_TRUE(module.batch_draw_declared);
}

TEST(VkBatchDeviceFactsTest, BatchRecordChunksFitStorageRangeAndAlignment)
{
    vn::backend_vk::DeviceFacts facts;
    facts.multi_draw_indirect           = true;
    facts.draw_indirect_first_instance  = true;
    facts.max_storage_buffer_range      = 1024U;
    facts.min_storage_buffer_offset_alignment = 256U;
    const vn::backend_vk::BatchRecordBufferLayout aligned = vn::backend_vk::batchRecordBufferLayout(facts);
    EXPECT_EQ(aligned.chunk_bytes, 1024U);
    EXPECT_EQ(aligned.records_per_chunk, 8U);
    EXPECT_EQ(aligned.chunk_bytes % facts.min_storage_buffer_offset_alignment, 0U);
    EXPECT_EQ(aligned.chunk_bytes % sizeof(vn::graphics::VineDrawBlock), 0U);
    EXPECT_EQ(aligned.chunkOffsetForSlot(0U), 0U);
    EXPECT_EQ(aligned.chunkOffsetForSlot(7U), 0U);
    EXPECT_TRUE(aligned.opensChunk(0U));
    EXPECT_FALSE(aligned.opensChunk(7U));
    EXPECT_EQ(aligned.chunkOffsetForSlot(8U), 1024U);
    EXPECT_TRUE(aligned.opensChunk(8U));
    EXPECT_EQ(aligned.localSlot(8U), 0U);
    EXPECT_EQ(aligned.localSlot(11U), 3U);
    EXPECT_TRUE(vn::backend_vk::batchedDrawsSupported(facts));

    // A non-multiple range rounds DOWN to the largest aligned whole-record chunk that fits.
    facts.max_storage_buffer_range = 1000U;
    const vn::backend_vk::BatchRecordBufferLayout rounded = vn::backend_vk::batchRecordBufferLayout(facts);
    EXPECT_EQ(rounded.chunk_bytes, 768U);
    EXPECT_EQ(rounded.records_per_chunk, 6U);
    EXPECT_LE(rounded.chunk_bytes, facts.max_storage_buffer_range);

    // A device whose range cannot hold one record offers no batch path.
    facts.max_storage_buffer_range = 64U;
    const vn::backend_vk::BatchRecordBufferLayout too_small = vn::backend_vk::batchRecordBufferLayout(facts);
    EXPECT_EQ(too_small.chunk_bytes, 0U);
    EXPECT_EQ(too_small.records_per_chunk, 0U);
    EXPECT_FALSE(vn::backend_vk::batchedDrawsSupported(facts));
}

TEST(VkBatchDrawTest, PreGroupedOpaqueBatchesAreRefusedUnderAnotherDepthPolicy)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", vn::graphics::DeviceDesc{ vn::graphics::DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    if (!backend->capabilities().features.supports(vn::graphics::Features::Feature::BatchedDraws)) {
        GTEST_SKIP() << "this device does not offer the batch indirect features";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    const sptr<RenderTarget> target = vn::make_shared<RenderTarget>();
    target->setName(vn::String(u8"vk_batch_depth_policy_target"));
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->attachDepth(RenderTarget::DepthFormat::D24);
    target->setSize(kTargetSize, kTargetSize);

    Scene scene;
    auto  root = vn::make_shared<Group>();
    scene.setRoot(root);
    const sptr<ShaderProgram> program = unlitProgram();
    const sptr<Material>      red     = solidMaterial(vn::Colorf(1.0F, 0.0F, 0.0F, 1.0F));
    const sptr<Material>      blue    = solidMaterial(vn::Colorf(0.0F, 0.0F, 1.0F, 1.0F));
    for (int index = 0; index < 4; ++index) {
        auto node     = vn::make_shared<MatrixTransform>();
        auto geometry = smallTriangle();
        geometry->setProgram(program);
        geometry->setMaterial(index % 2 == 0 ? red : blue);
        node->addChild(geometry);
        root->addChild(node);
    }
    ASSERT_TRUE(scene.publish().posted());
    const View                  view    = identityView();
    const std::shared_ptr<const DrawBatchList> batches = scene.collectDrawBatches(view);
    ASSERT_NE(batches, nullptr);
    ASSERT_TRUE(batches->requiresDepthTestAndWrite()) << "the fixture regroups interleaved opaque recipes";

    std::vector<vn::graphics::RenderDiagnostic> reported;
    backend->setDiagnosticSink([&reported](const vn::graphics::RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });

    FrameDescription frame = targetFrame(target.get(), view, DrawPacket{});
    frame.passes.front().draw->state.depth = vn::graphics::DepthPolicy::Disabled;
    DrawPacket& draw = frame.passes.front().draw->packets.front();
    draw.kind        = DrawKind::Scene;
    draw.view        = view;
    draw.batches     = batches;
    const vn::backend_vk::RecordingNumbers before = device->recordingNumbers();
    (void)backend->executeFrame(frame, nullptr);
    const vn::backend_vk::RecordingNumbers after = device->recordingNumbers();
    EXPECT_EQ(after.batch_runs - before.batch_runs, 0U) << "the unsupported pre-grouped list must not record";
    EXPECT_EQ(after.fallback_draws - before.fallback_draws, 0U);
    EXPECT_EQ(after.indirect_draws - before.indirect_draws, 0U);
    bool saw_refusal = false;
    for (const vn::graphics::RenderDiagnostic& diagnostic : reported) {
        if (diagnostic.code.std_u8str_view() == u8"vk.content.batch_depth_policy") {
            saw_refusal = true;
            EXPECT_EQ(diagnostic.category, vn::graphics::DiagnosticCategory::ContentSkipped);
        }
    }
    EXPECT_TRUE(saw_refusal) << "the refusal must carry its own code instead of silently reordering draws";
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::CompileFailed), 0U);
    backend->shutdown();
}

TEST(VkBatchDrawTest, ABatchCompileFailureFallsBackToTheLegacyProgram)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", vn::graphics::DeviceDesc{ vn::graphics::DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    if (!backend->capabilities().features.supports(vn::graphics::Features::Feature::BatchedDraws)) {
        GTEST_SKIP() << "this device does not offer the batch indirect features";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    auto program = vn::make_shared<ShaderProgram>();
    program->setName(vn::String(u8"vk_batch_preprocessor_fallback_program"));
    program->addStage(vn::graphics::ShaderStage{
      vn::graphics::ShaderStageType::Vertex,
      vn::String(u8R"(
#version 450
#ifdef VN_BATCH_DRAW
#error "this source only supports the legacy ABI"
#endif
layout(location = 0) in vec3 in_position;
layout(push_constant) uniform PushConstants { mat4 projection; mat4 modelView; } vn_pc;
void main() { gl_Position = vn_pc.projection * vn_pc.modelView * vec4(in_position, 1.0); }
)"),
      vn::String(u8"main") });
    program->addStage(vn::graphics::ShaderStage{
      vn::graphics::ShaderStageType::Fragment,
      vn::String(u8R"(
#version 450
layout(location = 0) out vec4 out_color;
void main() { out_color = vec4(0.0, 1.0, 0.0, 1.0); }
)"),
      vn::String(u8"main") });

    const sptr<RenderTarget> target = vn::make_shared<RenderTarget>();
    target->setName(vn::String(u8"vk_batch_preprocessor_target"));
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->attachDepth(RenderTarget::DepthFormat::D24);
    target->setSize(kTargetSize, kTargetSize);

    Scene scene;
    auto  root = vn::make_shared<Group>();
    scene.setRoot(root);
    for (const double x : { -0.5, 0.5 }) {
        auto node     = vn::make_shared<MatrixTransform>();
        auto geometry = smallTriangle();
        geometry->setProgram(program);
        node->setMatrix(vn::math::translate(x, 0.0, 0.0));
        node->addChild(geometry);
        root->addChild(node);
    }
    ASSERT_TRUE(scene.publish().posted());
    const View view = identityView();
    const std::shared_ptr<const DrawBatchList> batches = scene.collectDrawBatches(view);
    ASSERT_NE(batches, nullptr);
    ASSERT_EQ(batches->records().size(), 2U) << "two records attempt the batch compile before retrying legacy";

    const vn::backend_vk::RecordingNumbers before = device->recordingNumbers();
    DrawPacket draw;
    draw.kind    = DrawKind::Scene;
    draw.view    = view;
    draw.batches = batches;
    (void)backend->executeFrame(targetFrame(target.get(), view, std::move(draw)));

    const ColorReadback read = backend->readColorImage(target, 0);
    ASSERT_TRUE(read.ok());
    EXPECT_EQ(pixelAt(read.values, 16, 32), (std::array<int, 4>{ 0, 255, 0, 255 })) << "the legacy source compiled and recorded through the fallback path";
    const vn::backend_vk::RecordingNumbers after = device->recordingNumbers();
    EXPECT_EQ(after.batch_runs - before.batch_runs, 0U);
    EXPECT_EQ(after.indirect_draws - before.indirect_draws, 0U);
    EXPECT_EQ(after.fallback_draws - before.fallback_draws, 2U);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::CompileFailed), 0U)
        << "the legacy compile succeeded, so the recipe was not refused";
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U);
    backend->shutdown();
}

TEST(VkBatchDrawTest, SingleRecordBatchUsesLegacyRecording)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", vn::graphics::DeviceDesc{ vn::graphics::DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    if (!backend->capabilities().features.supports(vn::graphics::Features::Feature::BatchedDraws)) {
        GTEST_SKIP() << "this device does not offer the batch indirect features";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    const sptr<RenderTarget> target = vn::make_shared<RenderTarget>();
    target->setName(vn::String(u8"vk_batch_single_target"));
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->attachDepth(RenderTarget::DepthFormat::D24);
    target->setSize(kTargetSize, kTargetSize);

    Scene scene;
    auto  root = vn::make_shared<Group>();
    scene.setRoot(root);
    auto node     = vn::make_shared<MatrixTransform>();
    auto geometry = smallTriangle();
    geometry->setProgram(unlitProgram());
    geometry->setMaterial(solidMaterial(vn::Colorf(1.0F, 0.0F, 0.0F, 1.0F)));
    node->addChild(geometry);
    root->addChild(node);
    ASSERT_TRUE(scene.publish().posted());
    const View                                 view    = identityView();
    const std::shared_ptr<const DrawBatchList> batches = scene.collectDrawBatches(view);
    ASSERT_NE(batches, nullptr);
    ASSERT_EQ(batches->records().size(), 1U);

    const vn::backend_vk::RecordingNumbers before = device->recordingNumbers();
    DrawPacket                             draw;
    draw.kind    = DrawKind::Scene;
    draw.view    = view;
    draw.batches = batches;
    (void)backend->executeFrame(targetFrame(target.get(), view, std::move(draw)));

    const ColorReadback read = backend->readColorImage(target, 0);
    ASSERT_TRUE(read.ok());
    const std::array<int, 4> centre = pixelAt(read.values, 32, 32);
    EXPECT_GT(centre[0], 128) << "the single record still draws through the legacy path";

    const vn::backend_vk::RecordingNumbers after = device->recordingNumbers();
    EXPECT_EQ(after.batch_runs - before.batch_runs, 0U) << "one record gains nothing from an indirect run";
    EXPECT_EQ(after.indirect_draws - before.indirect_draws, 0U);
    EXPECT_EQ(after.fallback_draws - before.fallback_draws, 1U) << "the direct legacy draw is recorded instead";
    EXPECT_EQ(after.batch_buffer_bytes, 0U) << "the frame stages no batch records";
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U);
    backend->shutdown();
}

TEST(VkBatchDrawTest, BatchRecordsShareOneGeometryResolutionLookup)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", vn::graphics::DeviceDesc{ vn::graphics::DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    if (!backend->capabilities().features.supports(vn::graphics::Features::Feature::BatchedDraws)) {
        GTEST_SKIP() << "this device does not offer the batch indirect features";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    const sptr<RenderTarget> target = vn::make_shared<RenderTarget>();
    target->setName(vn::String(u8"vk_batch_shared_geometry_target"));
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->attachDepth(RenderTarget::DepthFormat::D24);
    target->setSize(kTargetSize, kTargetSize);

    constexpr std::uint32_t kPrimitiveCount = 32U;
    const sptr<vn::Buffer<float>> positions = vn::make_shared<vn::Buffer<float>>(std::vector<float>{
      -0.25F, -0.25F, 0.5F, 0.25F, -0.25F, 0.5F, 0.0F, 0.25F, 0.5F,
    });
    const sptr<vn::Buffer<float>> normals = vn::make_shared<vn::Buffer<float>>(std::vector<float>{
      0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 1.0F,
    });
    const sptr<vn::Buffer<std::uint32_t>> indices = vn::make_shared<vn::Buffer<std::uint32_t>>(std::vector<std::uint32_t>{ 0U, 1U, 2U });
    auto geometry = vn::make_shared<Geometry>();
    geometry->setPositions(positions);
    geometry->setNormals(normals);
    geometry->clearPrimitives();
    for (std::uint32_t primitive_index = 0U; primitive_index < kPrimitiveCount; ++primitive_index) {
        Primitive primitive;
        primitive.topology = Topology::Triangles;
        primitive.indices  = Primitive::IndexSpan::whole(indices);
        geometry->addPrimitive(primitive);
    }
    geometry->bumpRevision();
    geometry->setProgram(unlitProgram());
    geometry->setMaterial(solidMaterial(vn::Colorf(1.0F, 0.0F, 0.0F, 1.0F)));

    Scene scene;
    auto  root = vn::make_shared<Group>();
    scene.setRoot(root);
    auto node = vn::make_shared<MatrixTransform>();
    node->addChild(geometry);
    root->addChild(node);
    ASSERT_TRUE(scene.publish().posted());
    const View                                 view    = identityView();
    const std::shared_ptr<const DrawBatchList> batches = scene.collectDrawBatches(view);
    ASSERT_NE(batches, nullptr);
    ASSERT_EQ(batches->records().size(), kPrimitiveCount);
    ASSERT_EQ(batches->batches().size(), 1U);

    DrawPacket draw;
    draw.kind    = DrawKind::Scene;
    draw.view    = view;
    draw.batches = batches;
    (void)backend->executeFrame(targetFrame(target.get(), view, draw));
    ASSERT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U);

    const vn::backend_vk::RecordingNumbers before = device->recordingNumbers();
    (void)backend->executeFrame(targetFrame(target.get(), view, draw));
    const vn::backend_vk::RecordingNumbers after = device->recordingNumbers();
    EXPECT_EQ(after.batch_records - before.batch_records, kPrimitiveCount);
    EXPECT_LE(after.geometry_memo_probes - before.geometry_memo_probes, 8U)
        << "every batch record repeated the admissions/plan lookup for one shared geometry";
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U);
    backend->shutdown();
}

TEST(VkBatchDrawTest, DistinctStreamRunsReuseTheBoundDescriptorState)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", vn::graphics::DeviceDesc{ vn::graphics::DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    if (!backend->capabilities().features.supports(vn::graphics::Features::Feature::BatchedDraws)) {
        GTEST_SKIP() << "this device does not offer the batch indirect features";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    const sptr<RenderTarget> target = vn::make_shared<RenderTarget>();
    target->setName(vn::String(u8"vk_batch_distinct_streams_target"));
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->attachDepth(RenderTarget::DepthFormat::D24);
    target->setSize(kTargetSize, kTargetSize);

    Scene scene;
    auto  root = vn::make_shared<Group>();
    scene.setRoot(root);
    const sptr<ShaderProgram> program  = unlitProgram();
    const sptr<Material>      material = solidMaterial(vn::Colorf(1.0F, 0.0F, 0.0F, 1.0F));
    for (int index = 0; index < 4; ++index) {
        auto node     = vn::make_shared<MatrixTransform>();
        auto geometry = ownTriangle();
        geometry->setProgram(program);
        geometry->setMaterial(material);
        node->setMatrix(vn::math::translate((static_cast<double>(index) - 1.5) * 0.2, 0.0, 0.0));
        node->addChild(geometry);
        root->addChild(node);
    }
    ASSERT_TRUE(scene.publish().posted());
    const View                                 view    = identityView();
    const std::shared_ptr<const DrawBatchList> batches = scene.collectDrawBatches(view);
    ASSERT_NE(batches, nullptr);
    ASSERT_EQ(batches->records().size(), 4U);

    const vn::backend_vk::RecordingNumbers before = device->recordingNumbers();
    DrawPacket                             draw;
    draw.kind    = DrawKind::Scene;
    draw.view    = view;
    draw.batches = batches;
    (void)backend->executeFrame(targetFrame(target.get(), view, std::move(draw)));

    const vn::backend_vk::RecordingNumbers after = device->recordingNumbers();
    EXPECT_EQ(after.batch_runs - before.batch_runs, 4U) << "four own-buffer geometries are four runs";
    EXPECT_EQ(after.batch_records - before.batch_records, 4U);
    EXPECT_EQ(after.descriptor_binds - before.descriptor_binds, 1U) << "the material, packet and chunk descriptor state is bound once for all four runs";
    EXPECT_EQ(after.content_set_reuses - before.content_set_reuses, 3U) << "the first run builds the material entry's content set; the other three reuse it";
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U);
    backend->shutdown();
}
