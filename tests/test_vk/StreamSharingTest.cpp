/**
 * @brief T74's residency case: the uploaded bytes of a `Buffer` revision are the unit, shared by every reader.
 *
 * What this pins (`.ai/design/vk-backend.md` F9 / `graphics-content-lifecycle.md` 2.5, and the plan
 * `.ai/research/graphics-2026-12-03-t74-uploaded-bytes-are-shared.md`):
 *   - TWO GEOMETRIES READING ONE BUFFER SHARE ONE UPLOAD, so the second reader copies nothing;
 *   - TWO CHANNELS SLICING ONE ARENA SHARE ONE UPLOAD and bind at their own offsets - the picture is each geometry's
 *     own vertices, which is what keeps sharing from being a wrong read;
 *   - A SHAPE EDIT REPLACES ONE BUFFER AND PAYS FOR ONE UPLOAD: the in-tree host that does this is
 *     `FpsOverlay::writePattern` (a fresh positions buffer plus `bumpRevision()` per published rate), and the case below
 *     measures exactly its cost.
 *
 * The device cases skip on a machine with no Vulkan device, like every device case in this repository.
 */

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include <vine/Buffer.hpp>
#include <vine/String.hpp>
#include <vine/graphics/BuiltinShaders.hpp>
#include <vine/graphics/CameraSnapshot.hpp>
#include <vine/graphics/DrawItem.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/FrameReport.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/Primitive.hpp>
#include <vine/graphics/RenderBackendRegistry.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/ShaderProgram.hpp>

#include <vine/backend_vk/internal/ContentGeometry.hpp>
#include <vine/backend_vk/internal/DeviceFacts.hpp>
#include <vine/backend_vk/internal/ContentLock.hpp>
#include <vine/backend_vk/internal/Device.hpp>
#include <vine/backend_vk/internal/FrameAdmissions.hpp>
#include <vine/backend_vk/internal/MemoryAllocator.hpp>

#include "PlanTestSupport.hpp"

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
using vn::graphics::FrameReport;
using vn::graphics::Geometry;
using vn::graphics::PassDraw;
using vn::graphics::PresentOutcome;
using vn::graphics::Primitive;
using vn::graphics::RenderBackendRegistry;
using vn::graphics::RenderTarget;
using vn::graphics::ResidencyKind;
using vn::graphics::ResidencyRow;
using vn::graphics::ShaderProgram;
using vn::graphics::ShaderStage;
using vn::graphics::ShaderStageType;
using vn::graphics::Topology;

namespace
{

constexpr int kTargetSize = 64;

/// @brief The M4 content ABI's vertex stage: the camera push plus the draw block (it reads location 0 only).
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

/// @brief Writes the material's base colour: set 0 binding 0 is the material block.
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
    out_color = vec4(vn_material.base_color.rgb, 1.0);
}
)";

/// @brief Builds the two-stage program every case shades with.
[[nodiscard]] sptr<ShaderProgram> makeProgram()
{
    auto program = vn::make_shared<ShaderProgram>();
    program->setName(u8"vk_share_program");
    program->addStage(ShaderStage{ ShaderStageType::Vertex, String(kVertexStage), String(u8"main") });
    program->addStage(ShaderStage{ ShaderStageType::Fragment, String(kFragmentStage), String(u8"main") });
    return program;
}

/// @brief An opaque material of one colour.
[[nodiscard]] sptr<vn::graphics::Material> makeMaterial(const Colorf& color)
{
    auto material = vn::make_shared<vn::graphics::Material>();
    material->setBaseColor(color);
    return material;
}

/**
 * @brief A triangle geometry reading a segment of @p positions and every index of @p indices.
 *
 * @details
 * - THE SEGMENT IS THE ARENA CASE: `first_vertex` / `vertex_count` state which vertices of the shared buffer this geometry
 *   owns, and the backend turns that into a BIND OFFSET on one upload (see `ContentGeometry`'s fill).
 * - The indices are absolute vertex indices INTO THE BOUND SEGMENT, so one index buffer serves every segment.
 */
[[nodiscard]] sptr<Geometry> triangleOver(const sptr<const vn::Buffer<float>>&        positions,
                                                   const sptr<const vn::Buffer<std::uint32_t>>& indices,
                                                   const std::size_t                                     first_vertex  = 0U,
                                                   const std::size_t                                     vertex_count  = 0U)
{
    auto geometry = vn::make_shared<Geometry>();
    geometry->setPositions(positions, first_vertex, vertex_count);
    Primitive primitive;
    primitive.topology = Topology::Triangles;
    primitive.indices  = Primitive::IndexSpan::whole(indices);
    geometry->clearPrimitives();
    geometry->addPrimitive(primitive);
    geometry->bumpRevision();
    return geometry;
}

/**
 * @brief A real device and pool for the unit-level stream-release case, with its own command pool.
 */
struct GeometryDevice {
    sptr<vn::graphics::RenderBackend>   backend;
    vn::backend_vk::Handles             handles{};
    VolkDeviceTable                     table{};
    vn::backend_vk::MemoryAllocator     allocator;
    VkCommandPool                       pool{ VK_NULL_HANDLE };
    bool                                ready{ false };

    GeometryDevice()
    {
        backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
        if (backend == nullptr || !backend->initialize()) {
            return;
        }
        auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
        if (device == nullptr) {
            return;
        }
        handles = device->handles();
        if (handles.device == VK_NULL_HANDLE || handles.physical == VK_NULL_HANDLE) {
            return;
        }
        volkLoadDeviceTable(&table, handles.device);
        VkPhysicalDeviceMemoryProperties memory{};
        vkGetPhysicalDeviceMemoryProperties(handles.physical, &memory);
        if (!allocator.open(table, handles.device, memory, 0U, 0U, 1U)) {
            return;
        }
        VkCommandPoolCreateInfo info{};
        info.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        info.queueFamilyIndex = handles.graphics_family;
        if (table.vkCreateCommandPool(handles.device, &info, nullptr, &pool) != VK_SUCCESS) {
            pool = VK_NULL_HANDLE;
            return;
        }
        ready = true;
    }

    ~GeometryDevice()
    {
        if (pool != VK_NULL_HANDLE) {
            table.vkDestroyCommandPool(handles.device, pool, nullptr);
        }
        allocator.close();
        if (backend != nullptr) {
            backend->shutdown();
        }
    }

    [[nodiscard]] VkCommandBuffer beginCommand() const
    {
        VkCommandBufferAllocateInfo allocate{};
        allocate.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocate.commandPool        = pool;
        allocate.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1U;
        VkCommandBuffer commands    = VK_NULL_HANDLE;
        if (table.vkAllocateCommandBuffers(handles.device, &allocate, &commands) != VK_SUCCESS) {
            return VK_NULL_HANDLE;
        }
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (table.vkBeginCommandBuffer(commands, &begin) != VK_SUCCESS) {
            return VK_NULL_HANDLE;
        }
        return commands;
    }
};

/// @brief A 64x64 RGBA8 + D24 target.
[[nodiscard]] sptr<RenderTarget> makeTarget()
{
    auto target = vn::make_shared<RenderTarget>();
    target->setName(String(u8"vk_share_target"));
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->attachDepth(RenderTarget::DepthFormat::D24);
    target->setSize(kTargetSize, kTargetSize);
    return target;
}

/// @brief A camera whose matrices are identities, so the triangle's clip-space positions ARE the picture.
CameraSnapshot identityCamera()
{
    CameraSnapshot camera;
    camera.present    = true;
    camera.view       = vn::math::Mat4d{};
    camera.projection = vn::math::Mat4d{};
    camera.eye        = vn::math::Vec3d( 0.0, 0.0, 0.0 );
    return camera;
}

/// @brief A scene packet drawing @p geometries, in order, under @p program and @p material.
DrawPacket geometryPacket(const std::vector<sptr<Geometry>>&         geometries,
                                        const sptr<ShaderProgram>&                  program,
                                        const sptr<vn::graphics::Material>&          material)
{
    auto commands = std::make_shared<std::vector<DrawItem>>();
    for (const sptr<Geometry>& geometry : geometries) {
        DrawItem command(geometry, material, vn::math::Mat4d{});
        command.program             = program;
        command.program_description = program->description();
        command.material            = material;
        command.material_description = material->description();
        commands->push_back(std::move(command));
    }

    DrawPacket draw;
    draw.kind        = DrawKind::Scene;
    draw.view.camera = identityCamera();
    draw.commands    = commands;
    return draw;
}

/// @brief A frame with ONE pass that clears @p target and issues @p draw.
FrameDescription drawingFrame(RenderTarget* target, DrawPacket draw)
{
    FrameDescription frame;

    FrameDescription::Pass entry;
    entry.pass  = vn::test::framePassForTest();
    entry.order = 0;

    PassDraw pass;
    pass.target                  = target;
    pass.attachment_policy       = AttachmentPolicy{};
    pass.attachment_policy->color = Colorf(0.0F, 0.0F, 0.0F, 1.0F);
    pass.packets.push_back(std::move(draw));
    entry.draw = std::move(pass);

    frame.passes.push_back(std::move(entry));
    return frame;
}

/// @brief The row @p kind of a report's ledger, or nothing when the report keeps no such row.
std::optional<ResidencyRow> rowOf(const FrameReport& report, const ResidencyKind kind)
{
    if (!report.retention.has_value() || !report.retention->residency.has_value()) {
        return std::nullopt;
    }
    for (const ResidencyRow& row : report.retention->residency->rows()) {
        if (row.kind == kind) {
            return row;
        }
    }
    return std::nullopt;
}

/// @brief The RGBA8 pixel at (@p x, @p y) of a packed readback.
std::array<int, 4> pixelAt(const std::vector<std::uint8_t>& pixels, const int x, const int y)
{
    const std::size_t index = (static_cast<std::size_t>(y) * kTargetSize + static_cast<std::size_t>(x)) * 4U;
    return { pixels[index + 0U], pixels[index + 1U], pixels[index + 2U], pixels[index + 3U] };
}

/// @brief The constant every "this pixel is the drawn colour" assertion compares against.
constexpr std::array<int, 4> kRed{ 255, 0, 0, 255 };
/// @brief The constant every "nothing was drawn here" assertion compares against (the pass' clear colour).
constexpr std::array<int, 4> kClear{ 0, 0, 0, 255 };

} // namespace

TEST(VkResidencyTest, TwoGeometriesReadingOneBufferShareOneUpload)
{
    // T74: ONE UPLOAD PER `(Buffer, revision)`, NOT ONE PER READER. Two shapes that draw the same bytes are two geometry
    // entries (two identities, two bindings) over ONE uploaded buffer - the defect this case was written for paid four
    // uploads for them, and paid them again on a shape edit.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    const sptr<const vn::Buffer<float>> positions = vn::make_shared<vn::Buffer<float>>(std::vector<float>{ -0.75F, -0.75F, 0.5F, 0.75F, -0.75F, 0.5F, 0.0F, 0.75F, 0.5F });
    const sptr<const vn::Buffer<std::uint32_t>> indices =
        vn::make_shared<vn::Buffer<std::uint32_t>>(std::vector<std::uint32_t>{ 0U, 1U, 2U });

    // TWO DIFFERENT GEOMETRY IDENTITIES over the same two buffers.
    const sptr<Geometry> first  = triangleOver(positions, indices);
    const sptr<Geometry> second = triangleOver(positions, indices);
    const sptr<ShaderProgram> program = makeProgram();
    const sptr<vn::graphics::Material> material = makeMaterial(Colorf(1.0F, 0.0F, 0.0F, 1.0F));
    const sptr<RenderTarget> target = makeTarget();

    ASSERT_EQ(backend->executeFrame(drawingFrame(target.get(), geometryPacket({ first, second }, program, material))), PresentOutcome::Skipped);
    const FrameReport built = backend->frameReport();
    ASSERT_TRUE(built.uploads.has_value());
    EXPECT_EQ(built.uploads->stream_uploads, 2U) << "the two readers uploaded the same two buffers twice";
    EXPECT_EQ(built.uploads->stream_bytes, 36U + 12U) << "the shared bytes were copied once each";

    const std::optional<ResidencyRow> resident = rowOf(built, ResidencyKind::Geometry);
    ASSERT_TRUE(resident.has_value());
    EXPECT_EQ(resident->live, 2U) << "residency counts uploaded buffers, not readers";
    EXPECT_EQ(resident->bytes.value_or(0U), 36U + 12U) << "the shared bytes were counted once";

    // THE SECOND FRAME OF THE SAME TWO SHAPES UPLOADS NOTHING: both entries alias the same two uploads.
    ASSERT_EQ(backend->executeFrame(drawingFrame(target.get(), geometryPacket({ first, second }, program, material))), PresentOutcome::Skipped);
    const FrameReport steady = backend->frameReport();
    ASSERT_TRUE(steady.uploads.has_value());
    EXPECT_EQ(steady.uploads->stream_uploads, 0U) << "a steady frame uploaded bytes it already had";

    // AND THE PICTURE IS THE TRIANGLE, twice drawn: sharing is an ownership change, never a different read.
    const vn::graphics::ColorReadback read = backend->readColorImage(target, 0);
    ASSERT_TRUE(read.ok());
    EXPECT_EQ(pixelAt(read.values, kTargetSize / 2, kTargetSize / 2), kRed);

    backend->shutdown();
}

TEST(VkResidencyTest, AnArenaSlicesOneUpload)
{
    // T74's arena half: ONE buffer holds two geometries' vertices, each geometry states its segment, and the device
    // uploads the ARENA once - the segment is a BIND OFFSET (`ChannelBinding::offset`), not a second copy. The picture is
    // the proof that the offsets are right: the left shape is the left triangle and the right shape is the right one.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    // LEFT TRIANGLE (x in [-0.8, -0.2]) THEN RIGHT TRIANGLE (x in [0.2, 0.8]), both spanning y in [-0.5, 0.5].
    const sptr<const vn::Buffer<float>> arena = vn::make_shared<vn::Buffer<float>>(std::vector<float>{
        -0.8F, -0.5F, 0.5F, -0.2F, -0.5F, 0.5F, -0.5F, 0.5F, 0.5F,
        0.8F,  -0.5F, 0.5F, 0.2F,  -0.5F, 0.5F, 0.5F,  0.5F, 0.5F,
    });
    const sptr<const vn::Buffer<std::uint32_t>> indices =
        vn::make_shared<vn::Buffer<std::uint32_t>>(std::vector<std::uint32_t>{ 0U, 1U, 2U });

    // ONE INDEX BUFFER, TWO SEGMENTS: an index is relative to the BOUND segment, so { 0, 1, 2 } is right for both.
    const sptr<Geometry> left  = triangleOver(arena, indices, 0U, 3U);
    const sptr<Geometry> right = triangleOver(arena, indices, 3U, 3U);
    const sptr<ShaderProgram> program = makeProgram();
    const sptr<vn::graphics::Material> material = makeMaterial(Colorf(1.0F, 0.0F, 0.0F, 1.0F));
    const sptr<RenderTarget> target = makeTarget();

    ASSERT_EQ(backend->executeFrame(drawingFrame(target.get(), geometryPacket({ left }, program, material))), PresentOutcome::Skipped);
    const FrameReport built = backend->frameReport();
    ASSERT_TRUE(built.uploads.has_value());
    EXPECT_EQ(built.uploads->stream_uploads, 2U) << "the arena and the index buffer are two uploads";
    EXPECT_EQ(built.uploads->stream_bytes, 72U + 12U) << "the arena was copied once, whole";
    {
        const vn::graphics::ColorReadback read = backend->readColorImage(target, 0);
        ASSERT_TRUE(read.ok());
        EXPECT_EQ(pixelAt(read.values, 16, 32), kRed) << "the first segment's triangle is not where it states";
        EXPECT_EQ(pixelAt(read.values, 48, 32), kClear) << "the first segment drew the second segment's vertices";
    }

    // THE SECOND SEGMENT: nothing is uploaded, because the arena is ONE buffer at ONE revision - and the bind offset
    // moves the fetch to the other half of it.
    ASSERT_EQ(backend->executeFrame(drawingFrame(target.get(), geometryPacket({ right }, program, material))), PresentOutcome::Skipped);
    const FrameReport sliced = backend->frameReport();
    ASSERT_TRUE(sliced.uploads.has_value());
    EXPECT_EQ(sliced.uploads->stream_uploads, 0U) << "the second segment uploaded the arena again";
    const vn::graphics::ColorReadback read = backend->readColorImage(target, 0);
    ASSERT_TRUE(read.ok());
    EXPECT_EQ(pixelAt(read.values, 48, 32), kRed) << "the second segment's triangle is not where it states";
    EXPECT_EQ(pixelAt(read.values, 16, 32), kClear) << "the second segment drew the first segment's vertices";

    backend->shutdown();
}

TEST(VkResidencyTest, AShapeEditPaysOnlyForTheBufferThatChanged)
{
    // T74's measured case, modelled on `FpsOverlay::writePattern` (the in-tree host that regenerates a positions buffer
    // and bumps the geometry revision per published rate): 504 vertices of positions (6048 B), the same again of
    // normals, 756 indices (3024 B). A rate change used to upload all 15120 B; it must now upload the 6048 B that moved.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    constexpr std::size_t kVertexCount = 504U;
    constexpr std::size_t kIndexCount  = 756U;

    const auto makePositions = [&](const float x) {
        std::vector<float> values(kVertexCount * 3U, 0.5F);
        for (std::size_t vertex = 0U; vertex < kVertexCount; ++vertex) {
            values[vertex * 3U + 0U] = x;
        }
        return vn::make_shared<vn::Buffer<float>>(std::move(values));
    };
    const sptr<const vn::Buffer<float>> normals =
        vn::make_shared<vn::Buffer<float>>(std::vector<float>(kVertexCount * 3U, 0.0F));
    std::vector<std::uint32_t> index_values(kIndexCount);
    for (std::size_t index = 0U; index < kIndexCount; ++index) {
        index_values[index] = static_cast<std::uint32_t>(index % kVertexCount);
    }
    const sptr<const vn::Buffer<std::uint32_t>> indices =
        vn::make_shared<vn::Buffer<std::uint32_t>>(std::move(index_values));

    auto readout = vn::make_shared<Geometry>();
    readout->setPositions(makePositions(-0.75F));
    readout->setNormals(normals);
    Primitive primitive;
    primitive.topology = Topology::Triangles;
    primitive.indices  = Primitive::IndexSpan::whole(indices);
    readout->clearPrimitives();
    readout->addPrimitive(primitive);
    readout->bumpRevision();

    const sptr<ShaderProgram> program = makeProgram();
    const sptr<vn::graphics::Material> material = makeMaterial(Colorf(1.0F, 0.0F, 0.0F, 1.0F));
    const sptr<RenderTarget> target = makeTarget();

    ASSERT_EQ(backend->executeFrame(drawingFrame(target.get(), geometryPacket({ readout }, program, material))), PresentOutcome::Skipped);
    const FrameReport opened = backend->frameReport();
    ASSERT_TRUE(opened.uploads.has_value());
    EXPECT_EQ(opened.uploads->stream_uploads, 3U) << "positions, normals and indices are three buffers";
    EXPECT_EQ(opened.uploads->stream_bytes, 6048U + 6048U + 3024U);

    // THE RATE CHANGES: a FRESH positions buffer (a regenerated mesh may not keep its vertex count) and the shape
    // announcement that goes with it. Nothing else is touched.
    readout->setPositions(makePositions(-0.25F));
    readout->bumpRevision();
    ASSERT_EQ(backend->executeFrame(drawingFrame(target.get(), geometryPacket({ readout }, program, material))), PresentOutcome::Skipped);
    const FrameReport changed = backend->frameReport();
    ASSERT_TRUE(changed.uploads.has_value());
    EXPECT_EQ(changed.uploads->stream_uploads, 1U) << "the shape edit re-uploaded a channel whose buffer never moved";
    EXPECT_EQ(changed.uploads->stream_bytes, 6048U) << "an edit that moves positions pays for positions, not for the normals or indices";

    // AND THE SUPERSEDED POSITIONS LEFT AS THE NEW ONE ARRIVED: residency does not grow with a regeneration - the three
    // uploads are the new positions, the shared normals and the shared indices, where a stale entry would make four.
    const std::optional<ResidencyRow> resident = rowOf(changed, ResidencyKind::Geometry);
    ASSERT_TRUE(resident.has_value());
    EXPECT_EQ(resident->live, 3U) << "the superseded positions upload stayed resident beside the new one";
    EXPECT_EQ(resident->bytes.value_or(0U), 6048U + 6048U + 3024U);

    backend->shutdown();
}

TEST(VkResidencyTest, AnInstanceBufferEditedEveryFrameLeavesOneUpload)
{
    // T74 B2's qualifier, and the case that needed it. An INSTANCE stream has no binding to hold it - its reader is a
    // command that lives one frame - so the buffer's own end is what ends it (see `StreamEntry::sourceIsStale`). That rule
    // needs the revision half or a regenerating host leaks: a command always reads the revision the buffer has NOW, so an
    // older copy of a buffer nobody binds can never be asked for again. The witness: five edits, five frames, ONE
    // instance upload - not one per revision.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    // The engine's own unlit program declares the instance matrix (locations 12-15) under its instanced variant, so a
    // command that carries `instance_transforms` compiles the shape this case measures.
    const sptr<ShaderProgram> program = vn::graphics::unlitForwardProgram();
    ASSERT_NE(program, nullptr);
    const sptr<vn::graphics::Material> material = makeMaterial(Colorf(1.0F, 0.0F, 0.0F, 1.0F));
    const sptr<RenderTarget>           target   = makeTarget();

    // A TRIANGLE WITH POSITIONS AND NORMALS: the forward vertex stage reads both, so both are streamed.
    auto geometry = vn::make_shared<Geometry>();
    geometry->setPositions(vn::make_shared<vn::Buffer<float>>(std::vector<float>{
      -0.5F,
      -0.5F,
      0.5F,
      0.5F,
      -0.5F,
      0.5F,
      0.0F,
      0.5F,
      0.5F,
    }));
    geometry->setNormals(vn::make_shared<vn::Buffer<float>>(std::vector<float>(9U, 0.0F)));
    Primitive primitive;
    primitive.topology = Topology::Triangles;
    primitive.indices =
        Primitive::IndexSpan::whole(vn::make_shared<vn::Buffer<std::uint32_t>>(std::vector<std::uint32_t>{ 0U, 1U, 2U }));
    geometry->clearPrimitives();
    geometry->addPrimitive(primitive);
    geometry->bumpRevision();

    // ONE INSTANCE MATRIX, and the command that reads it. `first_instance` / `instance_count` are draw arguments, so the
    // upload serves every draw that names the buffer.
    auto       instances      = vn::make_shared<vn::Buffer<float>>(std::vector<float>{
      1.0F,
      0.0F,
      0.0F,
      0.0F,
      0.0F,
      1.0F,
      0.0F,
      0.0F,
      0.0F,
      0.0F,
      1.0F,
      0.0F,
      0.0F,
      0.0F,
      0.0F,
      1.0F,
    });
    const auto instancedFrame = [&]() {
        DrawItem command(geometry, material, vn::math::Mat4d{});
        command.program              = program;
        command.program_description  = program->description();
        command.material             = material;
        command.material_description = material->description();
        command.instance_transforms  = vn::BufferSlice<float>::whole(instances);
        command.first_instance       = 0U;
        command.instance_count       = 1U;

        auto commands = std::make_shared<std::vector<DrawItem>>();
        commands->push_back(std::move(command));

        DrawPacket draw;
        draw.kind        = DrawKind::Scene;
        draw.view.camera = identityCamera();
        draw.commands    = commands;
        return drawingFrame(target.get(), std::move(draw));
    };

    ASSERT_EQ(backend->executeFrame(instancedFrame()), PresentOutcome::Skipped);
    ASSERT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U);
    const std::optional<ResidencyRow> opened = rowOf(backend->frameReport(), ResidencyKind::Geometry);
    ASSERT_TRUE(opened.has_value());
    ASSERT_EQ(opened->live, 4U) << "positions, normals, indices and the instance stream";
    const std::uint64_t instance_bytes = opened->bytes.value_or(0U) - (36U + 36U + 12U);
    ASSERT_EQ(instance_bytes, 64U) << "the instance matrix is one 16-float upload";

    // FIVE EDITS, FIVE FRAMES: every frame announces a new revision of the SAME buffer, so every frame uploads it once.
    for (int edit_index = 0; edit_index < 5; ++edit_index) {
        {
            auto         edit   = instances->edit();
            float* const values = edit.data();
            values[12]          = 0.1F * static_cast<float>(edit_index); // the translation column moves: new bytes
        }
        ASSERT_EQ(backend->executeFrame(instancedFrame()), PresentOutcome::Skipped);
        const FrameReport edited = backend->frameReport();
        ASSERT_TRUE(edited.uploads.has_value());
        EXPECT_EQ(edited.uploads->stream_uploads, 1U) << "an edit of the instance buffer uploaded something else too";
        const std::optional<ResidencyRow> resident = rowOf(edited, ResidencyKind::Geometry);
        ASSERT_TRUE(resident.has_value());
        EXPECT_EQ(resident->live, 4U) << "the superseded instance revision stayed resident beside the new one";
        EXPECT_EQ(resident->bytes.value_or(0U), 36U + 36U + 12U + 64U);
    }

    backend->shutdown();
}

TEST(VkResidencyTest, AFrameWithManyDistinctStreamsUploadsEachOnceAndCountsThem)
{
    // The per-batch pending lookup is keyed by the bytes' identity (not a linear walk), and the live stream
    // totals are maintained incrementally (not recomputed by walking the table on every `contentNumbers()` call). A
    // frame with many distinct buffers exercises both paths, and releasing one geometry proves the live counters move
    // with the table.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    constexpr std::size_t kGeometryCount = 8U;
    std::vector<sptr<Geometry>> geometries;
    geometries.reserve(kGeometryCount);
    for (std::size_t index = 0U; index < kGeometryCount; ++index) {
        const sptr<const vn::Buffer<float>> positions = vn::make_shared<vn::Buffer<float>>(
            std::vector<float>{ -0.75F, -0.75F, 0.5F, 0.75F, -0.75F, 0.5F, 0.0F, 0.75F, 0.5F });
        const sptr<const vn::Buffer<std::uint32_t>> indices =
            vn::make_shared<vn::Buffer<std::uint32_t>>(std::vector<std::uint32_t>{ 0U, 1U, 2U });
        geometries.push_back(triangleOver(positions, indices));
    }

    const sptr<ShaderProgram>          program  = makeProgram();
    const sptr<vn::graphics::Material> material = makeMaterial(Colorf(1.0F, 0.0F, 0.0F, 1.0F));
    const sptr<RenderTarget>           target   = makeTarget();

    ASSERT_EQ(backend->executeFrame(drawingFrame(target.get(), geometryPacket(geometries, program, material))), PresentOutcome::Skipped);
    const FrameReport built = backend->frameReport();
    ASSERT_TRUE(built.uploads.has_value());
    EXPECT_EQ(built.uploads->stream_uploads, kGeometryCount * 2U) << "each distinct buffer must upload once";
    EXPECT_EQ(built.uploads->stream_bytes, kGeometryCount * (36U + 12U));
    const std::optional<ResidencyRow> resident = rowOf(built, ResidencyKind::Geometry);
    ASSERT_TRUE(resident.has_value());
    EXPECT_EQ(resident->live, kGeometryCount * 2U);
    EXPECT_EQ(resident->bytes.value_or(0U), kGeometryCount * (36U + 12U));

    // RELEASING ONE GEOMETRY DROPS ITS TWO UPLOADS: the incremental live totals must follow the table exactly.
    ASSERT_TRUE(backend->releaseContent(geometries.back().get()));
    const std::optional<ResidencyRow> after_release = rowOf(backend->frameReport(), ResidencyKind::Geometry);
    ASSERT_TRUE(after_release.has_value());
    EXPECT_EQ(after_release->live, (kGeometryCount - 1U) * 2U);
    EXPECT_EQ(after_release->bytes.value_or(0U), (kGeometryCount - 1U) * (36U + 12U));

    backend->shutdown();
}

TEST(VkResidencyTest, SweepingDeletedGeometriesWithdrawsEveryStreamAndBinding)
{
    // A frame-end sweep with several stale streams clears every affected geometry binding in one pass and
    // then erases/parks each entry, instead of rescanning every geometry per stream. The visible contract is unchanged:
    // deleting every geometry drops every stream and leaves the geometry residency row at zero.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    constexpr std::size_t    kGeometryCount = 6U;
    const sptr<RenderTarget> target         = makeTarget();
    {
        std::vector<sptr<Geometry>> geometries;
        geometries.reserve(kGeometryCount);
        for (std::size_t index = 0U; index < kGeometryCount; ++index) {
            const sptr<const vn::Buffer<float>> positions = vn::make_shared<vn::Buffer<float>>(
                std::vector<float>{ -0.75F, -0.75F, 0.5F, 0.75F, -0.75F, 0.5F, 0.0F, 0.75F, 0.5F });
            const sptr<const vn::Buffer<std::uint32_t>> indices =
                vn::make_shared<vn::Buffer<std::uint32_t>>(std::vector<std::uint32_t>{ 0U, 1U, 2U });
            geometries.push_back(triangleOver(positions, indices));
        }
        const sptr<ShaderProgram>          program  = makeProgram();
        const sptr<vn::graphics::Material> material = makeMaterial(Colorf(1.0F, 0.0F, 0.0F, 1.0F));
        ASSERT_EQ(backend->executeFrame(drawingFrame(target.get(), geometryPacket(geometries, program, material)), nullptr),
                  PresentOutcome::Skipped);
        const std::optional<ResidencyRow> resident = rowOf(backend->frameReport(), ResidencyKind::Geometry);
        ASSERT_TRUE(resident.has_value());
        ASSERT_EQ(resident->live, kGeometryCount * 2U);
    }

    // The last geometry reference is gone: the next frame's end sweep withdraws every geometry entry and every stream
    // it named, clearing bindings in one pass and parking all buffers.
    const std::vector<sptr<Geometry>> none;
    const sptr<ShaderProgram>          program  = makeProgram();
    const sptr<vn::graphics::Material> material = makeMaterial(Colorf(1.0F, 0.0F, 0.0F, 1.0F));
    ASSERT_EQ(backend->executeFrame(drawingFrame(target.get(), geometryPacket(none, program, material)), nullptr), PresentOutcome::Skipped);
    const std::optional<ResidencyRow> after = rowOf(backend->frameReport(), ResidencyKind::Geometry);
    ASSERT_TRUE(after.has_value());
    EXPECT_EQ(after->live, 0U);
    EXPECT_EQ(after->bytes.value_or(1U), 0U);
    EXPECT_EQ(after->retired.value_or(0U), kGeometryCount * 2U);

    backend->shutdown();
}

TEST(VkResidencyTest, AFailedRepublishDoesNotLeaveTheGeometryKeyResident)
{
    // A geometry whose resident row had a hole (a released stream) is re-resolved through `republish`.
    // When that republish fails, `failGeometry` replaces the row with a remembered failed entry - but the residency
    // key used to stay `Resident`, so no later frame could re-admit the key and observe the remembered refusal.
    GeometryDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    vn::backend_vk::ContentLock content_lock;
    vn::backend_vk::ContentGeometry geometry;
    const vn::backend_vk::ContentLock::Lock held = content_lock.lock();
    ASSERT_TRUE(geometry.create(fixture.table, fixture.handles.device, fixture.allocator, vn::backend_vk::DeviceFacts{}, held));

    const sptr<const vn::Buffer<float>> positions = vn::make_shared<vn::Buffer<float>>(
        std::vector<float>{ -0.75F, -0.75F, 0.5F, 0.75F, -0.75F, 0.5F, 0.0F, 0.75F, 0.5F });
    auto shape = vn::make_shared<Geometry>();
    shape->setPositions(positions);
    Primitive primitive;
    primitive.topology = Topology::Triangles;
    shape->clearPrimitives();
    shape->addPrimitive(primitive);
    shape->bumpRevision();
    const sptr<const vn::graphics::GeometryDescription> description = shape->description();
    ASSERT_NE(description, nullptr);

    vn::String                      why;
    vn::backend_vk::FrameAdmissions first(1U);
    const VkCommandBuffer           commands = fixture.beginCommand();
    ASSERT_NE(commands, VK_NULL_HANDLE);
    ASSERT_NE(geometry.ensureGeometry(description, first, commands, 1U, why, held, nullptr), nullptr);
    ASSERT_EQ(fixture.table.vkEndCommandBuffer(commands), VK_SUCCESS);
    geometry.batchCompleted(1U, held);
    first.publishAll();
    first.clear();
    ASSERT_EQ(geometry.residency().stateOf(description->ref()), vn::backend_vk::ResidencyClaims::State::Resident);

    // A buffer release clears the binding to a hole while leaving the geometry row (and its residency key) resident.
    ASSERT_EQ(geometry.releaseStreams(positions.get(), held), 1U);
    ASSERT_EQ(geometry.residency().stateOf(description->ref()), vn::backend_vk::ResidencyClaims::State::Resident);

    // The SAME identity states a malformed channel (five components has no Vulkan vertex format): the Use path must
    // try to repair the hole, fail the fill before uploading, and forget the key instead of leaving it Resident.
    std::vector<vn::graphics::GeometryChannel> channels(description->channels().begin(), description->channels().end());
    ASSERT_FALSE(channels.empty());
    channels.front().channel.components = 5U;
    std::vector<Primitive> primitives(description->primitives().begin(), description->primitives().end());
    const sptr<const vn::graphics::GeometryDescription> malformed =
        vn::make_shared<vn::graphics::GeometryDescription>(description->ref(), std::move(channels), std::move(primitives));

    vn::backend_vk::FrameAdmissions second(2U);
    const VkCommandBuffer           repair_commands = fixture.beginCommand();
    ASSERT_NE(repair_commands, VK_NULL_HANDLE);
    vn::String refusal;
    EXPECT_EQ(geometry.ensureGeometry(malformed, second, repair_commands, 2U, refusal, held, nullptr), nullptr);
    EXPECT_FALSE(refusal.empty()) << "a failed republish did not say why";
    ASSERT_EQ(fixture.table.vkEndCommandBuffer(repair_commands), VK_SUCCESS);
    EXPECT_EQ(geometry.residency().stateOf(description->ref()), vn::backend_vk::ResidencyClaims::State::Absent)
        << "a failed republish left the failed geometry key Resident";
    EXPECT_EQ(geometry.progress(held).stream_builds, 1U) << "the malformed channel uploaded before it was refused";

    // THE NEXT FRAME FINDS THE REMEMBERED REFUSAL AND UPLOADS NOTHING; the key is still not resident.
    vn::backend_vk::FrameAdmissions third(3U);
    const VkCommandBuffer           next_commands = fixture.beginCommand();
    ASSERT_NE(next_commands, VK_NULL_HANDLE);
    vn::String remembered_why;
    EXPECT_EQ(geometry.ensureGeometry(malformed, third, next_commands, 3U, remembered_why, held, nullptr), nullptr);
    EXPECT_EQ(remembered_why, refusal) << "the remembered geometry refusal lost its sentence";
    const std::uint64_t claims_after_first = geometry.residency().numbers().claims;
    vn::String         repeated_why;
    EXPECT_EQ(geometry.ensureGeometry(malformed, third, next_commands, 3U, repeated_why, held, nullptr), nullptr);
    EXPECT_EQ(repeated_why, refusal) << "a second command in one head lost the remembered sentence";
    EXPECT_EQ(geometry.residency().numbers().claims, claims_after_first)
        << "a second command in one head asked the residency table again";
    ASSERT_EQ(fixture.table.vkEndCommandBuffer(next_commands), VK_SUCCESS);
    EXPECT_EQ(geometry.residency().stateOf(description->ref()), vn::backend_vk::ResidencyClaims::State::Absent);
    EXPECT_EQ(geometry.progress(held).stream_builds, 1U) << "the remembered refusal uploaded the stream again";
}

TEST(VkResidencyTest, AGeometryBatchAdmitsEveryIdentityAndRemembersARefusedOne)
{
    GeometryDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    vn::backend_vk::ContentLock             content_lock;
    vn::backend_vk::ContentGeometry         geometry;
    const vn::backend_vk::ContentLock::Lock held = content_lock.lock();
    ASSERT_TRUE(geometry.create(fixture.table, fixture.handles.device, fixture.allocator, vn::backend_vk::DeviceFacts{}, held));

    const auto make_shape = [](const std::uint64_t id) {
        auto shape = vn::make_shared<Geometry>();
        // Distinct buffers per shape: two unshared uploads each, four total for the two valid geometries.
        shape->setPositions(vn::make_shared<vn::Buffer<float>>(
          std::vector<float>{ -0.75F, -0.75F, 0.5F, 0.75F, -0.75F, 0.5F, 0.0F, 0.75F, 0.5F }));
        Primitive primitive;
        primitive.topology = Topology::Triangles;
        primitive.indices  = Primitive::IndexSpan::whole(vn::make_shared<vn::Buffer<std::uint32_t>>(std::vector<std::uint32_t>{ 0U, 1U, 2U }));
        shape->clearPrimitives();
        shape->addPrimitive(primitive);
        shape->bumpRevision();
        (void)id;
        return shape;
    };
    const sptr<Geometry> first_shape  = make_shape(1U);
    const sptr<Geometry> second_shape = make_shape(2U);
    const sptr<Geometry> broken_shape = make_shape(3U);

    const sptr<const vn::graphics::GeometryDescription> first  = first_shape->description();
    const sptr<const vn::graphics::GeometryDescription> second = second_shape->description();
    const sptr<const vn::graphics::GeometryDescription> broken_base = broken_shape->description();
    std::vector<vn::graphics::GeometryChannel> channels(broken_base->channels().begin(), broken_base->channels().end());
    ASSERT_FALSE(channels.empty());
    channels.front().channel.components = 5U; // no Vulkan vertex format
    std::vector<Primitive> primitives(broken_base->primitives().begin(), broken_base->primitives().end());
    const sptr<const vn::graphics::GeometryDescription> broken =
      vn::make_shared<vn::graphics::GeometryDescription>(broken_base->ref(), std::move(channels), std::move(primitives));

    vn::backend_vk::FrameAdmissions admissions(7U);
    const VkCommandBuffer           commands = fixture.beginCommand();
    ASSERT_NE(commands, VK_NULL_HANDLE);
    const std::vector<sptr<const vn::graphics::GeometryDescription>> batch{ first, second, broken };
    geometry.ensureGeometryBatch(batch, admissions, commands, 7U, held, nullptr);

    ASSERT_NE(admissions.entryOf(first->ref()), nullptr);
    ASSERT_NE(admissions.entryOf(second->ref()), nullptr);
    EXPECT_EQ(admissions.entryOf(broken->ref()), nullptr);
    ASSERT_NE(admissions.failureOf(broken->ref()), nullptr);
    EXPECT_FALSE(admissions.failureOf(broken->ref())->empty());
    EXPECT_EQ(geometry.residency().stateOf(first->ref()), vn::backend_vk::ResidencyClaims::State::Uploading);
    EXPECT_EQ(geometry.residency().stateOf(second->ref()), vn::backend_vk::ResidencyClaims::State::Uploading);
    EXPECT_EQ(geometry.residency().stateOf(broken->ref()), vn::backend_vk::ResidencyClaims::State::Absent);

    ASSERT_EQ(fixture.table.vkEndCommandBuffer(commands), VK_SUCCESS);
    geometry.batchCompleted(7U, held);
    admissions.publishAll();
    EXPECT_EQ(geometry.residency().stateOf(first->ref()), vn::backend_vk::ResidencyClaims::State::Resident);
    EXPECT_EQ(geometry.residency().stateOf(second->ref()), vn::backend_vk::ResidencyClaims::State::Resident);
    EXPECT_EQ(geometry.residency().stateOf(broken->ref()), vn::backend_vk::ResidencyClaims::State::Absent);
    EXPECT_EQ(geometry.progress(held).stream_builds, 4U) << "two geometries x (positions + indices), no duplicate uploads";
}

TEST(VkResidencyTest, ReleasingABufferCancelsItsPendingStreamCopy)
{
    // An announced buffer release names every upload of it, including the one a frame recorded but has
    // not proven yet. The pending copy used to stay in its batch, so `batchCompleted` published bytes the host had
    // already released; the next frame then found them resident instead of uploading again.
    GeometryDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    vn::backend_vk::ContentLock content_lock;
    vn::backend_vk::ContentGeometry geometry;
    const vn::backend_vk::ContentLock::Lock held = content_lock.lock();
    ASSERT_TRUE(geometry.create(fixture.table, fixture.handles.device, fixture.allocator, vn::backend_vk::DeviceFacts{}, held));

    const sptr<const vn::Buffer<float>> positions = vn::make_shared<vn::Buffer<float>>(
        std::vector<float>{ -0.75F, -0.75F, 0.5F, 0.75F, -0.75F, 0.5F, 0.0F, 0.75F, 0.5F });
    auto shape = vn::make_shared<Geometry>();
    shape->setPositions(positions);
    Primitive primitive;
    primitive.topology = Topology::Triangles;
    shape->clearPrimitives();
    shape->addPrimitive(primitive);
    shape->bumpRevision();
    const sptr<const vn::graphics::GeometryDescription> description = shape->description();
    ASSERT_NE(description, nullptr);

    vn::String                             why;
    vn::backend_vk::FrameAdmissions        first(1U);
    const VkCommandBuffer                  commands = fixture.beginCommand();
    ASSERT_NE(commands, VK_NULL_HANDLE);
    EXPECT_NE(geometry.ensureGeometry(description, first, commands, 1U, why, held, nullptr), nullptr);
    ASSERT_EQ(fixture.table.vkEndCommandBuffer(commands), VK_SUCCESS);

    const vn::backend_vk::ContentGeometry::Progress recorded = geometry.progress(held);
    EXPECT_EQ(recorded.stream_builds, 1U);
    EXPECT_EQ(recorded.stream_bytes, 36U);
    EXPECT_EQ(recorded.streams_live, 0U) << "the copy is pending until its batch completes";

    EXPECT_EQ(geometry.releaseStreams(positions.get(), held), 1U) << "the release must cancel the pending copy";
    const vn::backend_vk::ContentGeometry::Progress released = geometry.progress(held);
    EXPECT_EQ(released.streams_live, 0U);
    EXPECT_EQ(released.stream_releases, 1U);

    // THE PENDING COPY WAS REMOVED, SO COMPLETING THE BATCH PUBLISHES NOTHING.
    geometry.batchCompleted(1U, held);
    EXPECT_EQ(geometry.progress(held).streams_live, 0U) << "a completed batch published bytes the host released";
    first.publishAll();
    first.clear();

    // THE NEXT FRAME UPLOADS THE RELEASED BYTES AGAIN.
    vn::backend_vk::FrameAdmissions second(2U);
    const VkCommandBuffer           commands_again = fixture.beginCommand();
    ASSERT_NE(commands_again, VK_NULL_HANDLE);
    ASSERT_NE(geometry.ensureGeometry(description, second, commands_again, 2U, why, held, nullptr), nullptr);
    ASSERT_EQ(fixture.table.vkEndCommandBuffer(commands_again), VK_SUCCESS);
    EXPECT_EQ(geometry.progress(held).stream_builds, 2U);
    geometry.batchCompleted(2U, held);
    EXPECT_EQ(geometry.progress(held).streams_live, 1U);
    EXPECT_EQ(geometry.progress(held).stream_bytes_live, 36U);
}

TEST(VkResidencyTest, AStreamBatchBookIsReusedAcrossFramesAndDroppedByCloseBatch)
{
    // The stream cache's batch book belongs to the frame driver too: a completed frame clears its pending copies and
    // staging but keeps the book for the driver's next frame, and closeBatch is what removes it. `batch_books` is the
    // witness; erasing the book at batchCompleted forced a fresh map for every driver frame.
    GeometryDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    vn::backend_vk::ContentLock             content_lock;
    vn::backend_vk::ContentGeometry         geometry;
    const vn::backend_vk::ContentLock::Lock held = content_lock.lock();
    ASSERT_TRUE(geometry.create(fixture.table, fixture.handles.device, fixture.allocator, vn::backend_vk::DeviceFacts{}, held));

    const auto make_shape = [] {
        auto shape = vn::make_shared<Geometry>();
        shape->setPositions(vn::make_shared<vn::Buffer<float>>(std::vector<float>{ -0.75F, -0.75F, 0.5F, 0.75F, -0.75F, 0.5F, 0.0F, 0.75F, 0.5F }));
        shape->bumpRevision();
        return shape;
    };
    const sptr<Geometry> shapes[3]{ make_shape(), make_shape(), make_shape() };

    const auto frame = [&](const sptr<Geometry>& shape, const vn::backend_vk::ContentBatchId batch, const std::uint64_t session) {
        vn::backend_vk::FrameAdmissions admissions(session);
        const VkCommandBuffer           commands = fixture.beginCommand();
        ASSERT_NE(commands, VK_NULL_HANDLE);
        String why;
        ASSERT_NE(geometry.ensureGeometry(shape->description(), admissions, commands, batch, why, held, nullptr), nullptr) << why.as_std_str();
        ASSERT_EQ(fixture.table.vkEndCommandBuffer(commands), VK_SUCCESS);
        geometry.batchCompleted(batch, held);
        admissions.publishAll();
        admissions.clear();
    };

    frame(shapes[0], 1U, 1U);
    EXPECT_EQ(geometry.progress(held).batch_books, 1U);
    frame(shapes[1], 1U, 2U);
    EXPECT_EQ(geometry.progress(held).batch_books, 1U) << "the next frame built a second book for one driver";

    geometry.closeBatch(1U, held);
    frame(shapes[2], 2U, 3U);
    EXPECT_EQ(geometry.progress(held).batch_books, 2U) << "closeBatch did not drop the driver's stream book";
    EXPECT_EQ(geometry.progress(held).streams_live, 3U);
}
