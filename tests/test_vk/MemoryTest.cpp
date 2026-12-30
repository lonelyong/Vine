/**
 * @brief The vk backend's DEVICE MEMORY POOL: one block per memory type, slices per resource (see MemoryAllocator).
 *
 * WHY THIS FILE EXISTS. `vkAllocateMemory` is a limited resource - the spec's floor for `maxMemoryAllocationCount` is
 * 4096 - and its failure reads like "the GPU is full" while the GPU may be nearly empty. Before this change every
 * resource (attachment, texture, vertex/index stream, the uniform ring, staging, a readback) created its own
 * `VkDeviceMemory`, so the count scaled with the SCENE. The fix is the concept "device memory is a device-level pool"
 * and a change of that shape is only worth anything if it is pinned: a later edit that goes back to a resource per
 * allocation must fail here, not merely look different in a profile.
 *
 * THE WITNESSES ARE THE BACKEND'S OWN (`Device::memoryStats`), the same arrangement `contentCacheCounters` uses for the
 * recorder's cost model: the test asks the pool what it did instead of counting driver calls from outside.
 *
 * The device cases skip on a machine with no Vulkan device, like every device case in this repository.
 */

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <future>
#include <memory>
#include <string_view>
#include <thread>
#include <vector>

#include <vine/Buffer.hpp>
#include <vine/Colorf.hpp>
#include <vine/String.hpp>
#include <vine/graphics/CameraSnapshot.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/FrameReport.hpp>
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
#include <vine/backend_vk/internal/DeviceCore.hpp>
#include <vine/backend_vk/internal/HostBuffer.hpp>
#include <vine/backend_vk/internal/ImageResource.hpp>
#include <vine/backend_vk/internal/ReadbackStaging.hpp>

#include "PlanTestSupport.hpp"

using vn::Colorf;
using vn::sptr;
using vn::String;
using vn::graphics::AttachmentPolicy;
using vn::graphics::CameraSnapshot;
using vn::graphics::ColorReadback;
using vn::graphics::DeviceDesc;
using vn::graphics::DevicePresentation;
using vn::graphics::DrawItem;
using vn::graphics::FrameDescription;
using vn::graphics::RenderBackendRegistry;
using vn::graphics::RenderTarget;

namespace
{

constexpr int kTargetSize = 64;

[[nodiscard]] sptr<RenderTarget> makeTarget(const char8_t* name)
{
    auto target = vn::make_shared<RenderTarget>();
    target->setName(String(name));
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->attachDepth(RenderTarget::DepthFormat::D24);
    target->setSize(kTargetSize, kTargetSize);
    return target;
}

/**
 * @brief One frame with one pass clearing @p target and drawing nothing (a clear is a frame a target must exist for).
 */
FrameDescription clearingFrame(RenderTarget* target)
{
    FrameDescription frame;
    FrameDescription::Pass entry;
    entry.pass = vn::test::framePassForTest();

    vn::graphics::PassDraw pass;
    pass.target       = target;
    pass.attachment_policy        = AttachmentPolicy{};
    pass.attachment_policy->color = Colorf(0.0F, 0.0F, 0.0F, 1.0F);
    entry.draw        = std::move(pass);
    frame.passes.push_back(std::move(entry));
    return frame;
}

/**
 * @brief One frame with one pass clearing @p target and drawing one textured triangle.
 */
FrameDescription drawingFrame(RenderTarget* target, std::shared_ptr<const std::vector<DrawItem>> commands)
{
    FrameDescription frame;
    FrameDescription::Pass entry;
    entry.pass = vn::test::framePassForTest();

    vn::graphics::PassDraw pass;
    pass.target       = target;
    pass.attachment_policy        = AttachmentPolicy{};
    pass.attachment_policy->color = Colorf(0.0F, 0.0F, 0.0F, 1.0F);

    vn::graphics::DrawPacket draw;
    draw.kind     = vn::graphics::DrawKind::Scene;
    draw.view.camera   = CameraSnapshot{};
    draw.commands = std::move(commands);
    pass.packets.push_back(std::move(draw));

    entry.draw = std::move(pass);
    frame.passes.push_back(std::move(entry));
    return frame;
}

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

[[nodiscard]] sptr<vn::graphics::Geometry> makeTriangle()
{
    std::vector<float> positions{
        -0.75F, -0.75F, 0.5F,
        0.75F,  -0.75F, 0.5F,
        0.0F,   0.75F,  0.5F,
    };
    std::vector<std::uint32_t> indices{ 0U, 1U, 2U };

    auto geometry = vn::make_shared<vn::graphics::Geometry>();
    geometry->setPositions(vn::make_shared<vn::Buffer<float>>(std::move(positions)));
    vn::graphics::Primitive primitive;
    primitive.topology = vn::graphics::Topology::Triangles;
    primitive.indices  = vn::graphics::Primitive::IndexSpan::whole(
        vn::make_shared<vn::Buffer<std::uint32_t>>(std::move(indices)));
    geometry->clearPrimitives();
    geometry->addPrimitive(primitive);
    geometry->bumpRevision();
    return geometry;
}

[[nodiscard]] sptr<vn::graphics::ShaderProgram> makeProgram()
{
    auto program = vn::make_shared<vn::graphics::ShaderProgram>();
    program->setName(u8"vk_memory_program");
    program->addStage(vn::graphics::ShaderStage{ vn::graphics::ShaderStageType::Vertex, String(kVertexStage), String(u8"main") });
    program->addStage(vn::graphics::ShaderStage{ vn::graphics::ShaderStageType::Fragment, String(kFragmentStage), String(u8"main") });
    return program;
}

/**
 * @brief A target too large for the blocks the pool already has open: serving it needs a NEW block.
 *
 * WHY THE SIZE MATTERS. `vkAllocateMemory` runs when the pool creates a BLOCK, not when it carves a slice - so a
 * failure case has to ask for something the open blocks cannot hold. 4096x4096 RGBA8 is 64 MiB, which is the pool's
 * largest first-fill block, and the frame's uniform ring has already taken part of it: the request cannot fit, so the
 * next allocation is a block creation, which is the only moment the injected failure can be produced. (On an
 * integrated device both usages resolve to ONE memory type, so size is the only lever there is.)
 */
[[nodiscard]] sptr<RenderTarget> makeTargetNeedingANewBlock(const char8_t* name)
{
    auto target = vn::make_shared<RenderTarget>();
    target->setName(String(name));
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->setSize(4096, 4096);
    return target;
}

} // namespace

TEST(VkMemoryPoolTest, ManyTargetsShareThePoolBlocks)
{
    // TWELVE ATTACHMENTS (six targets, a colour and a depth each) ARE TWELVE SLICES, NOT TWELVE ALLOCATIONS: the pool
    // creates a block when it has none, and every later slice is carved out of what already exists. This is the
    // regression this pins - one `vkAllocateMemory` per image is what makes `maxMemoryAllocationCount`
    // reachable from a scene that is allowed to grow.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr) << "the registry hands out the vk backend this case is about";

    const vn::backend_vk::MemoryStats before = device->memoryStats();

    std::vector<sptr<RenderTarget>> targets;
    for (int index = 0; index < 6; ++index) {
        targets.push_back(makeTarget(u8"vk_memory_target"));
        (void)backend->executeFrame(clearingFrame(targets.back().get()), nullptr);
    }

    const vn::backend_vk::MemoryStats stats = device->memoryStats();
    EXPECT_GE(stats.allocations - before.allocations, 12U) << "six colour + six depth attachments take twelve slices";
    EXPECT_LE(stats.blocks_live, 2U) << "a scene of six targets created a block per target";
    EXPECT_LT(stats.blocks, stats.allocations) << "blocks did not outnumber slices: the pool is not suballocating";
    EXPECT_GT(stats.used_bytes, 0U);

    // AND NOTHING IS LEFT BEHIND: shutdown releases every slice and every block, which is the other half of "the pool
    // owns the memory" - a leak here would be a block the driver keeps for the process' lifetime.
    backend->shutdown();
    const vn::backend_vk::MemoryStats closed = device->memoryStats();
    EXPECT_EQ(closed.used_bytes, 0U) << "shutdown left slices live";
    EXPECT_EQ(closed.blocks_live, 0U) << "shutdown left blocks allocated";
    EXPECT_EQ(closed.reserved_bytes, 0U);
}

TEST(VkMemoryPoolTest, ThePoolsByteFiguresReachTheHostsFrameReport)
{
    // THE NUMBER A HOST CAN SHOW. `memoryStats()` is the witness a test reads; the host-facing route is
    // `FrameReport::memory`, gated by `Features::Feature::MemoryUsage` so a host branches before it plans a frame. The
    // five figures must be the accessor's own numbers - one fact, two readers - and they satisfy the relations a HUD
    // or a budget gate rests on (see DeviceMemory).
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr) << "the registry hands out the vk backend this case is about";

    EXPECT_TRUE(backend->capabilities().features.supports(vn::graphics::Features::Feature::MemoryUsage));

    // ENGAGED FROM THE FIRST MOMENT: `initialize()` itself allocates (the uniform ring and the default program's
    // pipeline), so the account is a measurement rather than a silence even before a frame runs - and it is the same
    // fact the accessor answers, read through the host-facing route.
    const vn::graphics::FrameReport empty = backend->frameReport();
    ASSERT_TRUE(empty.memory.has_value()) << "this device measures the pool it allocated";
    const vn::backend_vk::MemoryStats initial = device->memoryStats();
    EXPECT_EQ(empty.memory->used_bytes, initial.used_bytes);
    EXPECT_EQ(empty.memory->reserved_bytes, initial.reserved_bytes);
    EXPECT_GT(empty.memory->reserved_bytes, 0U) << "initialize() asked the driver for no block at all?";

    const sptr<RenderTarget> target = makeTarget(u8"vk_memory_report");
    (void)backend->executeFrame(clearingFrame(target.get()), nullptr);

    const vn::graphics::FrameReport report = backend->frameReport();
    ASSERT_TRUE(report.memory.has_value());
    const vn::backend_vk::MemoryStats pool = device->memoryStats();
    EXPECT_EQ(report.memory->used_bytes, pool.used_bytes) << "the report and the accessor disagree about one fact";
    EXPECT_EQ(report.memory->reserved_bytes, pool.reserved_bytes);
    EXPECT_EQ(report.memory->peak_used_bytes, pool.peak_used_bytes);
    EXPECT_EQ(report.memory->free_bytes, pool.free_bytes);
    EXPECT_EQ(report.memory->largest_free_run, pool.largest_free_run);
    EXPECT_GT(report.memory->used_bytes, 0U) << "a built target and the uniform ring hold no bytes?";
    EXPECT_GE(report.memory->reserved_bytes, report.memory->used_bytes);
    EXPECT_GE(report.memory->peak_used_bytes, report.memory->used_bytes);
    EXPECT_GE(report.memory->free_bytes, report.memory->largest_free_run);

    backend->shutdown();
    EXPECT_FALSE(backend->frameReport().memory.has_value()) << "a shut-down device answered a figure it no longer has";
}

TEST(VkMemoryPoolTest, ASteadyFrameAllocatesNothing)
{
    // THE COST MODEL'S MEMORY HALF: a frame drawn again with the same scene asks the pool for nothing - the ring, the
    // streams, the sets and the attachments are all resident - and the staging buffers the first frame used are back
    // in the pool by the time it answers. An allocation delta across a second frame is the regression "a draw uploads
    // its content again", which the texture/stream caches exist to prevent.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    const sptr<RenderTarget>  target   = makeTarget(u8"vk_memory_steady");
    const sptr<vn::graphics::ShaderProgram> program = makeProgram();
    const sptr<vn::graphics::Geometry>      geometry = makeTriangle();
    const sptr<vn::graphics::Material>      material = vn::make_shared<vn::graphics::Material>();
    material->setBaseColor(Colorf(1.0F, 0.0F, 0.0F, 1.0F));

    DrawItem command(geometry, nullptr, vn::math::Mat4d{});
    command.program              = program;
    command.program_description  = program->description();
    command.material             = material;
    command.material_description = material->description();
    const auto commands = std::make_shared<const std::vector<DrawItem>>(std::vector<DrawItem>{ std::move(command) });
    const FrameDescription frame = drawingFrame(target.get(), commands);

    (void)backend->executeFrame(frame, nullptr);
    const vn::backend_vk::MemoryStats first = device->memoryStats();

    (void)backend->executeFrame(frame, nullptr);
    const vn::backend_vk::MemoryStats steady = device->memoryStats();

    EXPECT_EQ(steady.allocations, first.allocations) << "a steady frame asked the pool for memory";
    EXPECT_EQ(steady.used_bytes, first.used_bytes) << "a steady frame left the pool holding different bytes";
    EXPECT_EQ(steady.blocks_live, first.blocks_live) << "a steady frame grew the pool";

    backend->shutdown();
}

TEST(VkMemoryPoolTest, AReadbackGivesItsStagingBytesBack)
{
    // A READBACK IS A SLICE THAT LIVES FOR ONE COPY: the staging buffer is created, mapped, read and released by the
    // time `readColorImage` answers. Five reads must therefore leave the pool exactly where the first one found it -
    // the bytes and the block count say so.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    const sptr<RenderTarget> target = makeTarget(u8"vk_memory_readback");
    (void)backend->executeFrame(clearingFrame(target.get()), nullptr);

    const ColorReadback first_read = backend->readColorImage(target, 0);
    ASSERT_TRUE(first_read.ok());
    const vn::backend_vk::MemoryStats first = device->memoryStats();
    EXPECT_GT(first.releases, 0U) << "a readback's staging slice was never released";

    for (int read = 0; read < 4; ++read) {
        ASSERT_TRUE(backend->readColorImage(target, 0).ok());
        const vn::backend_vk::MemoryStats stats = device->memoryStats();
        EXPECT_EQ(stats.used_bytes, first.used_bytes) << "a readback left bytes in the pool";
        EXPECT_EQ(stats.blocks_live, first.blocks_live) << "a readback grew the pool";
        EXPECT_EQ(stats.reserved_bytes, first.reserved_bytes) << "a readback reserved more memory";
    }

    backend->shutdown();
}

namespace
{

/**
 * @brief A device to open an allocator against: the case skips (never fails) on a machine with no Vulkan device.
 */
struct AllocationDevice {
    vn::sptr<vn::graphics::RenderBackend> backend;
    vn::backend_vk::MemoryAllocator               allocator;
    bool                                          ready{ false };

    AllocationDevice()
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
        vkGetPhysicalDeviceMemoryProperties(handles.physical, &memory);
        // THE DEVICE'S OWN CEILINGS, read the way `Device::initialize` reads them (see MemoryAllocator::open): one
        // properties query carries both structures.
        VkPhysicalDeviceMaintenance3Properties allocation_limits{};
        allocation_limits.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES;
        VkPhysicalDeviceMaintenance4Properties buffer_limits{};
        buffer_limits.sType     = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_4_PROPERTIES;
        allocation_limits.pNext = &buffer_limits;
        VkPhysicalDeviceProperties2 allocation_properties{};
        allocation_properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        allocation_properties.pNext = &allocation_limits;
        vkGetPhysicalDeviceProperties2(handles.physical, &allocation_properties);
        max_allocation = allocation_limits.maxMemoryAllocationSize;
        max_buffer     = buffer_limits.maxBufferSize;
        ready          = allocator.open(table, handles.device, memory, max_allocation, max_buffer, kGranularity,
                                        vn::backend_vk::MemoryBlockSizes{ kBlockBytes, kBlockBytes });
    }

    ~AllocationDevice()
    {
        allocator.close();
        if (backend != nullptr) {
            backend->shutdown();
        }
    }

    /**
     * @brief A requirement set every memory type of this device can serve (the caller states only size and alignment).
     */
    static VkMemoryRequirements requirement(const VkDeviceSize size, const VkDeviceSize alignment) noexcept
    {
        VkMemoryRequirements requirements{};
        requirements.size           = size;
        requirements.alignment      = alignment;
        requirements.memoryTypeBits = ~0U;
        return requirements;
    }

    static constexpr VkDeviceSize kGranularity = 64U * 1024U;
    static constexpr VkDeviceSize kBlockBytes  = 1U * 1024U * 1024U;

    VolkDeviceTable                  table{};
    VkPhysicalDeviceMemoryProperties memory{};
    VkDeviceSize                     max_allocation{ 0 };
    VkDeviceSize                     max_buffer{ 0 };
    vn::backend_vk::Handles          handles{};
};

/// @brief The ceiling the buffer cases fabricate: small enough to reach with a real device, real memory and a real pool.
constexpr VkDeviceSize kFabricatedBufferCeiling = 1024U * 1024U;

/**
 * @brief An allocator opened on the fixture's device against a FABRICATED memory shape.
 *
 * THE DEVICE IS REAL, THE FACTS ARE NOT: a healthy machine states a heap and a single-allocation ceiling far above
 * anything a case would request, so the two ceilings the pool enforces cannot be reached through the real shape. The
 * pool reads only the properties it was opened with, and every block creation goes through the recording creator -
 * a case therefore never hands the real driver an allocation.
 */
struct FabricatedPool
{
    FabricatedPool(const AllocationDevice& device,
                   const VkDeviceSize      heap_bytes,
                   const VkDeviceSize      max_allocation,
                   const VkDeviceSize      max_buffer = 0U)
    {
        memory.memoryTypeCount      = 1U;
        memory.memoryTypes[0]       = VkMemoryType{ VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0U };
        memory.memoryHeapCount      = 1U;
        memory.memoryHeaps[0].size  = heap_bytes;
        memory.memoryHeaps[0].flags = VK_MEMORY_HEAP_DEVICE_LOCAL_BIT;
        ready = allocator.open(device.table, device.handles.device, memory, max_allocation, max_buffer,
                               AllocationDevice::kGranularity,
                               vn::backend_vk::MemoryBlockSizes{ AllocationDevice::kBlockBytes, AllocationDevice::kBlockBytes });
        allocator.setBlockCreator([this](VkDevice, const VkMemoryAllocateInfo& info, VkDeviceMemory*) {
            attempts.push_back(info);
            return VK_ERROR_OUT_OF_DEVICE_MEMORY;
        });
    }

    vn::backend_vk::MemoryAllocator   allocator;
    VkPhysicalDeviceMemoryProperties  memory{};
    std::vector<VkMemoryAllocateInfo> attempts;
    bool                              ready{ false };
};

} // namespace

TEST(VkMemoryAllocatorTest, FreeNeighboursMergeSoThePoolIsReused)
{
    // COALESCING IS WHAT KEEPS A LONG-LIVED SCENE'S BLOCKS USABLE: four quarter-blocks are released two at a time, and
    // the half-block that follows fits exactly the range they gave back. Without the merge the two free quarters stay
    // separate, the request does not fit, and the pool creates a SECOND block - which is what this case measures.
    AllocationDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the allocator can be opened on";
    }

    constexpr VkDeviceSize kQuarter = AllocationDevice::kBlockBytes / 4U;
    std::array<vn::backend_vk::MemorySlice, 4> quarters{};
    for (vn::backend_vk::MemorySlice& slice : quarters) {
        slice = fixture.allocator.allocate(AllocationDevice::requirement(kQuarter, 256U),
                                           vn::backend_vk::MemoryPurpose::DeviceLocal,
                                           vn::backend_vk::MemoryTiling::Linear);
        ASSERT_TRUE(slice.valid()) << "a quarter of the block did not fit an empty block";
    }
    EXPECT_EQ(fixture.allocator.stats().blocks, 1U) << "four quarters of a block needed more than one block";

    fixture.allocator.release(quarters[0]);
    fixture.allocator.release(quarters[1]);
    EXPECT_FALSE(quarters[0].valid()) << "release did not clear the slice it took";

    vn::backend_vk::MemorySlice half = fixture.allocator.allocate(AllocationDevice::requirement(kQuarter * 2U, 256U),
                                                                 vn::backend_vk::MemoryPurpose::DeviceLocal,
                                                                 vn::backend_vk::MemoryTiling::Linear);
    ASSERT_TRUE(half.valid()) << "the two released quarters did not merge back into one range";
    EXPECT_EQ(fixture.allocator.stats().blocks, 1U) << "a merged range still needed a new block";
    EXPECT_EQ(half.offset, 0U) << "the merged range was not the one the first two quarters gave back";

    // Everything the case took goes back: the pool's used bytes are its own statement that nothing leaked.
    fixture.allocator.release(half);
    fixture.allocator.release(quarters[2]);
    fixture.allocator.release(quarters[3]);
    EXPECT_EQ(fixture.allocator.stats().used_bytes, 0U) << "released slices still count as used";
}

TEST(VkMemoryAllocatorTest, ThePoolKeepsTheDeviceFactsItWasOpenedWith)
{
    // OWNERSHIP: the pool copies the facts it answers from, so a temporary `DeviceFacts` at open must still serve a
    // later allocation's heap/ceiling checks (ASan catches a retained raw pointer).
    AllocationDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the allocator can be opened on";
    }

    vn::backend_vk::MemoryAllocator pool;
    {
        vn::backend_vk::DeviceFacts facts;
        facts.memory                      = fixture.memory;
        facts.max_memory_allocation_size  = fixture.max_allocation;
        facts.max_buffer_size             = fixture.max_buffer;
        facts.buffer_image_granularity    = AllocationDevice::kGranularity;
        ASSERT_TRUE(pool.open(fixture.table,
                              fixture.handles.device,
                              facts,
                              vn::backend_vk::MemoryBlockSizes{ AllocationDevice::kBlockBytes, AllocationDevice::kBlockBytes }));
    }

    vn::backend_vk::MemorySlice slice = pool.allocate(AllocationDevice::requirement(4096U, 256U),
                                                      vn::backend_vk::MemoryPurpose::DeviceLocal,
                                                      vn::backend_vk::MemoryTiling::Linear);
    ASSERT_TRUE(slice.valid()) << "the pool read facts that ended with the open call";
    pool.release(slice);
    pool.close();
}

TEST(VkMemoryAllocatorTest, ExactFitAndLeadingSplitsKeepOneBlockAndReleaseCleanly)
{
    // `takeAt` used to build a temporary `std::vector<Range>` on every allocation. It now overwrites the
    // free range in place and inserts at most two remainders through a small stack array. This case exercises the
    // exact-fit path (the second half fills the trailing free range exactly) and the split/remerge invariant.
    AllocationDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the allocator can be opened on";
    }

    constexpr VkDeviceSize kHalf = AllocationDevice::kBlockBytes / 2U;
    vn::backend_vk::MemorySlice first = fixture.allocator.allocate(AllocationDevice::requirement(kHalf, 256U),
                                                                  vn::backend_vk::MemoryPurpose::DeviceLocal,
                                                                  vn::backend_vk::MemoryTiling::Linear);
    vn::backend_vk::MemorySlice second = fixture.allocator.allocate(AllocationDevice::requirement(kHalf, 256U),
                                                                   vn::backend_vk::MemoryPurpose::DeviceLocal,
                                                                   vn::backend_vk::MemoryTiling::Linear);
    ASSERT_TRUE(first.valid());
    ASSERT_TRUE(second.valid());
    const vn::backend_vk::MemoryStats full = fixture.allocator.stats();
    EXPECT_EQ(full.blocks, 1U);
    EXPECT_EQ(full.used_bytes, AllocationDevice::kBlockBytes);
    EXPECT_EQ(full.free_bytes, 0U) << "an exact-fit allocation left a free range behind";

    fixture.allocator.release(first);
    fixture.allocator.release(second);
    const vn::backend_vk::MemoryStats empty = fixture.allocator.stats();
    EXPECT_EQ(empty.used_bytes, 0U);
    EXPECT_EQ(empty.free_bytes, AllocationDevice::kBlockBytes);
    EXPECT_EQ(empty.largest_free_run, AllocationDevice::kBlockBytes) << "the two halves did not merge back";
    EXPECT_EQ(empty.blocks_live, 1U) << "the last block of a type stays warm";
}

TEST(VkMemoryAllocatorTest, PlacingManySlicesWalksFreeRunsNotLiveSlices)
{
    // A LARGE MODEL UPLOADS THOUSANDS OF CHUNK BUFFERS IN ONE FRAME (see backlog T125): placing the N-th slice must
    // inspect FREE runs (one tail run here), not scan every live slice allocated before it. `range_probes` is the
    // deterministic witness; the offsets stay sequential and deterministic, and one block serves the whole batch.
    AllocationDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the allocator can be opened on";
    }
    constexpr std::size_t  kCount = 512U;
    constexpr VkDeviceSize kSlice = 1024U;
    std::vector<vn::backend_vk::MemorySlice> slices;
    slices.reserve(kCount);
    const std::uint64_t probes_before = fixture.allocator.stats().range_probes;
    for (std::size_t index = 0U; index < kCount; ++index) {
        vn::backend_vk::MemorySlice slice = fixture.allocator.allocate(AllocationDevice::requirement(kSlice, 256U),
                                                                       vn::backend_vk::MemoryPurpose::DeviceLocal,
                                                                       vn::backend_vk::MemoryTiling::Linear);
        ASSERT_TRUE(slice.valid());
        EXPECT_EQ(slice.offset, static_cast<VkDeviceSize>(index) * kSlice) << "placement stopped being deterministic";
        slices.push_back(slice);
    }
    const vn::backend_vk::MemoryStats placed = fixture.allocator.stats();
    EXPECT_EQ(placed.blocks_live, 1U) << "a batch of small slices needed more than one block";
    EXPECT_EQ(placed.used_bytes, kCount * kSlice);
    EXPECT_LE(placed.range_probes - probes_before, kCount * 2U)
        << "placement scanned live slices instead of free runs (probes " << placed.range_probes - probes_before << ")";
    for (vn::backend_vk::MemorySlice& slice : slices) {
        fixture.allocator.release(slice);
    }
    const vn::backend_vk::MemoryStats empty = fixture.allocator.stats();
    EXPECT_EQ(empty.used_bytes, 0U);
    EXPECT_EQ(empty.free_bytes, AllocationDevice::kBlockBytes);
    EXPECT_EQ(empty.largest_free_run, AllocationDevice::kBlockBytes) << "released slices did not merge back into the block";
}

TEST(VkMemoryAllocatorTest, AStaleCopyOfAReleasedSliceCannotFreeTheNextAllocation)
{
    // `release` matched a live range only by (block, offset, size), so a copied slice of a released
    // allocation could free a later allocation that reused the exact same warm-block range. Each live range now carries
    // a generation token and the slice copy must present the same token.
    AllocationDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the allocator can be opened on";
    }

    vn::backend_vk::MemorySlice first = fixture.allocator.allocate(AllocationDevice::requirement(4096U, 256U),
                                                                  vn::backend_vk::MemoryPurpose::DeviceLocal,
                                                                  vn::backend_vk::MemoryTiling::Linear);
    ASSERT_TRUE(first.valid());
    vn::backend_vk::MemorySlice stale = first;
    fixture.allocator.release(first);

    vn::backend_vk::MemorySlice second = fixture.allocator.allocate(AllocationDevice::requirement(4096U, 256U),
                                                                   vn::backend_vk::MemoryPurpose::DeviceLocal,
                                                                   vn::backend_vk::MemoryTiling::Linear);
    ASSERT_TRUE(second.valid());
    EXPECT_EQ(second.offset, stale.offset) << "the warm block was expected to reuse the same range";

    fixture.allocator.release(stale);
    const vn::backend_vk::MemoryStats stats = fixture.allocator.stats();
    EXPECT_EQ(stats.used_bytes, 4096U) << "the stale copy freed the live allocation that reused its range";
    EXPECT_TRUE(second.valid());

    fixture.allocator.release(second);
    EXPECT_EQ(fixture.allocator.stats().used_bytes, 0U);
}

TEST(VkMemoryAllocatorTest, BlocksAreFoundByIdAfterGrowthAndRelease)
{
    // `blockOf` used to walk every block for each map/release/hostVisible. Slices carry the block id, so
    // the pool now indexes blocks by id. Three whole-block slices force three blocks, then release two of them
    // (destroying those blocks and their index rows) and reuse the warm last block for a fourth allocation.
    AllocationDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the allocator can be opened on";
    }

    constexpr VkDeviceSize kBlock = AllocationDevice::kBlockBytes;
    vn::backend_vk::MemorySlice a = fixture.allocator.allocate(AllocationDevice::requirement(kBlock, 256U),
                                                                    vn::backend_vk::MemoryPurpose::DeviceLocal,
                                                                    vn::backend_vk::MemoryTiling::Linear);
    vn::backend_vk::MemorySlice b = fixture.allocator.allocate(AllocationDevice::requirement(kBlock, 256U),
                                                                    vn::backend_vk::MemoryPurpose::DeviceLocal,
                                                                    vn::backend_vk::MemoryTiling::Linear);
    vn::backend_vk::MemorySlice c = fixture.allocator.allocate(AllocationDevice::requirement(kBlock, 256U),
                                                                    vn::backend_vk::MemoryPurpose::DeviceLocal,
                                                                    vn::backend_vk::MemoryTiling::Linear);
    ASSERT_TRUE(a.valid());
    ASSERT_TRUE(b.valid());
    ASSERT_TRUE(c.valid());
    const vn::backend_vk::MemoryStats three = fixture.allocator.stats();
    EXPECT_EQ(three.blocks_live, 3U);
    EXPECT_EQ(three.used_bytes, 3U * kBlock);

    // The lookup by id agrees across every slice: they share one memory type, so their host-visibility answer is one
    // type property read through three distinct block ids.
    const bool host_visible = fixture.allocator.hostVisible(a);
    EXPECT_EQ(fixture.allocator.hostVisible(b), host_visible);
    EXPECT_EQ(fixture.allocator.hostVisible(c), host_visible);

    fixture.allocator.release(a);
    fixture.allocator.release(b);
    const vn::backend_vk::MemoryStats two_released = fixture.allocator.stats();
    EXPECT_EQ(two_released.blocks_live, 1U) << "two wholly free non-last blocks were not destroyed";
    EXPECT_EQ(two_released.used_bytes, kBlock);

    fixture.allocator.release(c);
    EXPECT_FALSE(c.valid());
    const vn::backend_vk::MemoryStats all_released = fixture.allocator.stats();
    EXPECT_EQ(all_released.used_bytes, 0U);
    EXPECT_EQ(all_released.blocks_live, 1U) << "the last block stays warm";
    EXPECT_EQ(all_released.free_bytes, kBlock);

    // The warm block is still findable by id and serves the next whole-block allocation without creating another.
    vn::backend_vk::MemorySlice d = fixture.allocator.allocate(AllocationDevice::requirement(kBlock, 256U),
                                                               vn::backend_vk::MemoryPurpose::DeviceLocal,
                                                               vn::backend_vk::MemoryTiling::Linear);
    ASSERT_TRUE(d.valid());
    const vn::backend_vk::MemoryStats reused = fixture.allocator.stats();
    EXPECT_EQ(reused.blocks_live, 1U);
    EXPECT_EQ(reused.blocks, three.blocks) << "the warm block was not reused";
    EXPECT_EQ(reused.used_bytes, kBlock);
    EXPECT_EQ(fixture.allocator.hostVisible(d), host_visible);
    fixture.allocator.release(d);
}

TEST(VkMemoryAllocatorTest, AStreamLandsInTheLargestDeviceLocalHeapAndIsWritableOnlyWhereThatHeapIsHostVisible)
{
    // T67: a content stream lives in the device's LARGEST device-local heap - a small BAR-exposed host-visible window
    // beside a big VRAM heap (an RTX 3050 exposes a 224 MiB one) must not have a model's streams allocated in it - and
    // it is host-writable exactly when that heap has a HOST_VISIBLE | HOST_COHERENT device-local type (integrated /
    // unified memory). The case asks the device which of the two it has and reads the pool's answer; `map()` is the
    // direct-write path's test and admits only coherently host-visible memory, because the pool never flushes.
    AllocationDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the allocator can be opened on";
    }
    constexpr VkMemoryPropertyFlags kLocal    = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    constexpr VkMemoryPropertyFlags kCoherent = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    const auto heap_size = [&fixture](const std::uint32_t type) -> VkDeviceSize {
        const std::uint32_t heap = fixture.memory.memoryTypes[type].heapIndex;
        return heap < fixture.memory.memoryHeapCount ? fixture.memory.memoryHeaps[heap].size : 0U;
    };
    VkDeviceSize largest_local = 0U;
    for (std::uint32_t type = 0U; type < fixture.memory.memoryTypeCount; ++type) {
        if ((fixture.memory.memoryTypes[type].propertyFlags & kLocal) == kLocal) {
            largest_local = std::max(largest_local, heap_size(type));
        }
    }
    if (largest_local == 0U) {
        GTEST_SKIP() << "this device has no device-local memory type, so a stream cannot be device-local";
    }
    bool host_writable = false;
    for (std::uint32_t type = 0U; type < fixture.memory.memoryTypeCount; ++type) {
        const VkMemoryPropertyFlags flags = fixture.memory.memoryTypes[type].propertyFlags;
        host_writable = host_writable || ((flags & kLocal) == kLocal && (flags & kCoherent) == kCoherent && heap_size(type) == largest_local);
    }
    vn::backend_vk::MemorySlice stream = fixture.allocator.allocate(AllocationDevice::requirement(4096U, 256U),
                                                                    vn::backend_vk::MemoryPurpose::Stream,
                                                                    vn::backend_vk::MemoryTiling::Linear);
    ASSERT_TRUE(stream.valid()) << "a stream allocation did not resolve to device-local memory";
    EXPECT_EQ(fixture.allocator.hostVisible(stream), host_writable)
        << "a stream is host-writable exactly when its device-local heap offers a coherent host-visible type (T67)";
    EXPECT_EQ(fixture.allocator.map(stream) != nullptr, host_writable)
        << "map() admitted a slice whose memory type cannot be written coherently through a persistent mapping";
    fixture.allocator.release(stream);
}

TEST(VkMemoryAllocatorTest, LinearAndOptimalDoNotShareAGranularityPage)
{
    // THE DEVICE'S OWN RULE (`bufferImageGranularity`): a buffer and an optimally tiled image may not share one
    // granularity-sized page of the same `VkDeviceMemory`. The first allocation is deliberately SMALLER than one page,
    // so without the rule the second would start right after it (1 KiB) instead of at the next page boundary - and
    // every real driver answers that placement with a validation error at bind time.
    AllocationDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the allocator can be opened on";
    }

    vn::backend_vk::MemorySlice linear = fixture.allocator.allocate(AllocationDevice::requirement(1000U, 256U),
                                                                          vn::backend_vk::MemoryPurpose::DeviceLocal,
                                                                          vn::backend_vk::MemoryTiling::Linear);
    ASSERT_TRUE(linear.valid());
    EXPECT_EQ(linear.offset, 0U) << "the first allocation did not start at the block's beginning";

    vn::backend_vk::MemorySlice optimal = fixture.allocator.allocate(AllocationDevice::requirement(1000U, 256U),
                                                                           vn::backend_vk::MemoryPurpose::DeviceLocal,
                                                                           vn::backend_vk::MemoryTiling::Optimal);
    ASSERT_TRUE(optimal.valid());
    EXPECT_GE(optimal.offset, AllocationDevice::kGranularity)
        << "an optimally tiled image was placed in the page a buffer occupies";

    // ... AND A BUFFER AFTER IT MAY REUSE THE GAP the rule left BELOW the image: the rule constrains pages, not
    // ordering, so what must hold is that no page holds one of each kind - not that the buffer sits after the image.
    vn::backend_vk::MemorySlice buffer = fixture.allocator.allocate(AllocationDevice::requirement(1000U, 256U),
                                                                    vn::backend_vk::MemoryPurpose::DeviceLocal,
                                                                    vn::backend_vk::MemoryTiling::Linear);
    ASSERT_TRUE(buffer.valid());
    const VkDeviceSize granularity = AllocationDevice::kGranularity;
    const auto         round_up    = [granularity](const VkDeviceSize value) { return ((value + granularity - 1U) / granularity) * granularity; };
    const bool before_the_image = round_up(buffer.offset + 1000U) <= optimal.offset;
    const bool after_the_image  = buffer.offset >= round_up(optimal.offset + 1000U);
    EXPECT_TRUE(before_the_image || after_the_image) << "a buffer shared a granularity page with an optimally tiled image";

    fixture.allocator.release(linear);
    fixture.allocator.release(optimal);
    fixture.allocator.release(buffer);
    EXPECT_EQ(fixture.allocator.stats().used_bytes, 0U);
}

TEST(VkMemoryAllocatorTest, ARefusedBlockSaysWhichKindOfFailureItIs)
{
    // THE DEFECT THIS PINS: `vkAllocateMemory`'s answer used to be collapsed into one "allocation failed", so
    // a LOST DEVICE was reported as an exhausted heap and the session kept running on a dead device. The four classes
    // below are four different repairs - rebuild the session, release content, escalate, fix the wiring - so they are
    // four answers, and the driver's own result travels with the report instead of being discarded.
    AllocationDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the allocator can be opened on";
    }

    std::vector<vn::backend_vk::MemoryRefusalReport> reports;
    fixture.allocator.setFailureSink([&reports](const vn::backend_vk::MemoryRefusalReport& report) { reports.push_back(report); });

    const auto refuse_with = [&fixture](const VkResult result) {
        fixture.allocator.setBlockCreator([result](VkDevice, const VkMemoryAllocateInfo&, VkDeviceMemory*) { return result; });
    };
    const auto ask = [&fixture](vn::backend_vk::MemoryRefusal& refusal) {
        return fixture.allocator.allocate(AllocationDevice::requirement(4096U, 256U),
                                          vn::backend_vk::MemoryPurpose::DeviceLocal,
                                          vn::backend_vk::MemoryTiling::Linear,
                                          &refusal);
    };

    vn::backend_vk::MemoryRefusal refusal = vn::backend_vk::MemoryRefusal::Ok;

    refuse_with(VK_ERROR_DEVICE_LOST);
    EXPECT_FALSE(ask(refusal).valid());
    EXPECT_EQ(refusal, vn::backend_vk::MemoryRefusal::DeviceLost) << "a lost device is not an exhausted heap";
    ASSERT_FALSE(reports.empty());
    EXPECT_EQ(reports.back().driver_result, VK_ERROR_DEVICE_LOST) << "the driver's own answer was not carried";
    EXPECT_EQ(reports.back().requested_bytes, 4096U) << "the report did not say what was asked for";

    refuse_with(VK_ERROR_OUT_OF_DEVICE_MEMORY);
    EXPECT_FALSE(ask(refusal).valid());
    EXPECT_EQ(refusal, vn::backend_vk::MemoryRefusal::OutOfMemory);
    EXPECT_EQ(reports.back().driver_result, VK_ERROR_OUT_OF_DEVICE_MEMORY);

    refuse_with(VK_ERROR_TOO_MANY_OBJECTS);
    EXPECT_FALSE(ask(refusal).valid());
    EXPECT_EQ(refusal, vn::backend_vk::MemoryRefusal::DriverRefused)
        << "a device limit is not memory pressure: nothing a host releases would help";

    // A WORKING CREATOR IS REPORTED TOO, AND THAT IS THE POINT: the `Ok` report is how the reporting layer learns that
    // the condition ended, so its episodes re-arm (the repository's ReportOnce rule).
    fixture.allocator.setBlockCreator({});
    vn::backend_vk::MemorySlice slice = ask(refusal);
    ASSERT_TRUE(slice.valid()) << "the pool did not recover after the injection was cleared";
    EXPECT_EQ(refusal, vn::backend_vk::MemoryRefusal::Ok);
    EXPECT_EQ(reports.back().refusal, vn::backend_vk::MemoryRefusal::Ok) << "a success was not reported to the sink";
    fixture.allocator.release(slice);
}

TEST(VkMemoryAllocatorTest, ARefusalSaysHowMuchRoomThePoolStillHas)
{
    // THE ANSWER AN "OUT OF MEMORY" REPORT NEEDS: a heap that refuses a NEW block while the pool holds free
    // bytes has room too SHREDDED to use, and "256 KiB free, largest run 128 KiB" tells a host that releasing one big
    // resource helps while releasing small ones may not. Without those numbers the report says only "out of memory",
    // which is the answer a host cannot act on.
    AllocationDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the allocator can be opened on";
    }

    std::vector<vn::backend_vk::MemoryRefusalReport> reports;
    fixture.allocator.setFailureSink([&reports](const vn::backend_vk::MemoryRefusalReport& report) { reports.push_back(report); });

    // FRAGMENT THE FIRST BLOCK: eight slices fill it exactly, and the two given back have LIVE neighbours - so the two
    // free runs cannot merge, and there is no tail for a request to fall into (which would make this case prove
    // nothing).
    constexpr VkDeviceSize kSlice = 128U * 1024U;
    std::array<vn::backend_vk::MemorySlice, 8> slices{};
    for (vn::backend_vk::MemorySlice& slice : slices) {
        slice = fixture.allocator.allocate(AllocationDevice::requirement(kSlice, 256U),
                                           vn::backend_vk::MemoryPurpose::DeviceLocal,
                                           vn::backend_vk::MemoryTiling::Linear);
        ASSERT_TRUE(slice.valid()) << "the fixture's block did not hold eight slices";
    }
    fixture.allocator.release(slices[1]);
    fixture.allocator.release(slices[3]);

    const vn::backend_vk::MemoryStats fragmented = fixture.allocator.stats();
    EXPECT_GE(fragmented.free_bytes, 2U * kSlice) << "two slices were given back and the pool does not count them";
    EXPECT_LT(fragmented.largest_free_run, 2U * kSlice) << "the free runs merged: the case did not fragment anything";

    // A BLOCK THAT CANNOT BE CREATED, for a request no single free run holds: the refusal must carry the room.
    fixture.allocator.setBlockCreator([](VkDevice, const VkMemoryAllocateInfo&, VkDeviceMemory*) {
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    });
    vn::backend_vk::MemoryRefusal refusal = vn::backend_vk::MemoryRefusal::Ok;
    const vn::backend_vk::MemorySlice refused =
        fixture.allocator.allocate(AllocationDevice::requirement(200U * 1024U, 256U),
                                   vn::backend_vk::MemoryPurpose::DeviceLocal,
                                   vn::backend_vk::MemoryTiling::Linear,
                                   &refusal);
    EXPECT_FALSE(refused.valid());
    EXPECT_EQ(refusal, vn::backend_vk::MemoryRefusal::OutOfMemory);
    ASSERT_FALSE(reports.empty());
    EXPECT_GE(reports.back().stats.free_bytes, 2U * kSlice) << "the refusal did not say how much room the pool has";
    EXPECT_LT(reports.back().stats.largest_free_run, 200U * 1024U)
        << "the refusal did not say that no single run holds the request";

    fixture.allocator.setBlockCreator({});
    for (const std::size_t index : { 0U, 2U, 4U, 5U, 6U, 7U }) {
        fixture.allocator.release(slices[index]);
    }
    EXPECT_EQ(fixture.allocator.stats().used_bytes, 0U);
}

TEST(VkMemoryAllocatorTest, AResourceLargerThanItsHeapIsRefusedWithoutAskingTheDriver)
{
    // VUID-vkAllocateMemory-pAllocateInfo-01713: `allocationSize` must be at most the memory type's heap. Without this
    // check the pool hands the driver exactly that invalid call - and when a driver answers it, the host hears "out of
    // memory" (release something) for a resource that can never exist at its stated size.
    AllocationDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the allocator can be opened on";
    }

    constexpr VkDeviceSize kHeap = 1U * 1024U * 1024U;
    FabricatedPool pool(fixture, kHeap, 0U); // one 1 MiB heap; no separate ceiling stated
    ASSERT_TRUE(pool.ready) << "the allocator did not open against the fabricated shape";

    std::vector<vn::backend_vk::MemoryRefusalReport> reports;
    pool.allocator.setFailureSink([&reports](const vn::backend_vk::MemoryRefusalReport& report) { reports.push_back(report); });

    vn::backend_vk::MemoryRefusal refusal = vn::backend_vk::MemoryRefusal::Ok;
    const vn::backend_vk::MemorySlice slice =
        pool.allocator.allocate(AllocationDevice::requirement(kHeap * 2U, 256U),
                                vn::backend_vk::MemoryPurpose::DeviceLocal,
                                vn::backend_vk::MemoryTiling::Linear,
                                &refusal);

    EXPECT_FALSE(slice.valid());
    EXPECT_EQ(refusal, vn::backend_vk::MemoryRefusal::BeyondAllocationLimit)
        << "a request above the heap is not memory pressure: it can never fit, whatever is released";
    EXPECT_TRUE(pool.attempts.empty()) << "the driver was asked for an allocation larger than the heap";
    ASSERT_FALSE(reports.empty());
    EXPECT_EQ(reports.back().requested_bytes, kHeap * 2U) << "the report did not say what was asked for";
    EXPECT_EQ(reports.back().limit_bytes, kHeap) << "the refusal did not carry the ceiling it broke";
    EXPECT_EQ(pool.allocator.stats().blocks, 0U) << "a refused request was counted as a block";
}

TEST(VkMemoryAllocatorTest, AResourceLargerThanTheDevicesAllocationCeilingIsRefusedEvenWithHeapRoom)
{
    // `VkPhysicalDeviceMaintenance3Properties::maxMemoryAllocationSize` is a ceiling on ONE allocation "even if there
    // is more space available in the heap" (the spec says so in those words), and its required minimum is only 1 GiB -
    // so this is a real cap on ordinary hardware, not a formality. Above it a driver answers
    // VK_ERROR_OUT_OF_DEVICE_MEMORY, which reads as exhaustion; the pool knows better and says so before asking.
    AllocationDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the allocator can be opened on";
    }

    constexpr VkDeviceSize kHeap    = 64U * 1024U * 1024U;
    constexpr VkDeviceSize kCeiling = 8U * 1024U * 1024U;
    FabricatedPool pool(fixture, kHeap, kCeiling);
    ASSERT_TRUE(pool.ready);

    std::vector<vn::backend_vk::MemoryRefusalReport> reports;
    pool.allocator.setFailureSink([&reports](const vn::backend_vk::MemoryRefusalReport& report) { reports.push_back(report); });

    vn::backend_vk::MemoryRefusal refusal = vn::backend_vk::MemoryRefusal::Ok;
    const vn::backend_vk::MemorySlice slice =
        pool.allocator.allocate(AllocationDevice::requirement(kCeiling + 1U, 256U),
                                vn::backend_vk::MemoryPurpose::DeviceLocal,
                                vn::backend_vk::MemoryTiling::Linear,
                                &refusal);

    EXPECT_FALSE(slice.valid());
    EXPECT_EQ(refusal, vn::backend_vk::MemoryRefusal::BeyondAllocationLimit);
    EXPECT_TRUE(pool.attempts.empty()) << "the driver was asked for an allocation above the device's stated ceiling";
    ASSERT_FALSE(reports.empty());
    EXPECT_EQ(reports.back().limit_bytes, kCeiling)
        << "the ceiling reported is not the smaller of the heap and maxMemoryAllocationSize";
}

TEST(VkMemoryAllocatorTest, ARequestAtTheCeilingIsNotRefusedByIt)
{
    // THE BOUNDARY IS "at most", not "less than": the spec refuses only an `allocationSize` ABOVE the ceiling, and a
    // pool that refused equality would make the device's largest useful resource unallocatable. The creator's own
    // VK_ERROR_OUT_OF_DEVICE_MEMORY proves the request reached the driver - nothing was pre-refused.
    AllocationDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the allocator can be opened on";
    }

    constexpr VkDeviceSize kHeap = 1U * 1024U * 1024U;
    FabricatedPool pool(fixture, kHeap, 0U);
    ASSERT_TRUE(pool.ready);

    vn::backend_vk::MemoryRefusal refusal = vn::backend_vk::MemoryRefusal::Ok;
    const vn::backend_vk::MemorySlice slice =
        pool.allocator.allocate(AllocationDevice::requirement(kHeap, 256U),
                                vn::backend_vk::MemoryPurpose::DeviceLocal,
                                vn::backend_vk::MemoryTiling::Linear,
                                &refusal);

    EXPECT_FALSE(slice.valid());
    EXPECT_EQ(refusal, vn::backend_vk::MemoryRefusal::OutOfMemory)
        << "an allocation exactly at the ceiling was refused by the ceiling instead of reaching the driver";
    ASSERT_EQ(pool.attempts.size(), 1U);
    EXPECT_EQ(pool.attempts.front().allocationSize, kHeap) << "the block sent a size the device may refuse";
}

TEST(VkMemoryAllocatorTest, ABlockRoundedUpTo64KiBStaysInsideTheCeiling)
{
    // A REQUEST JUST BELOW THE CEILING ROUNDS UP to the pool's 64 KiB block alignment, and a block past the heap is the
    // same spec violation the request check prevents (VUID-vkAllocateMemory-pAllocateInfo-01713). The block is clamped
    // to the ceiling instead of the request being refused - it is still larger than what the resource needs.
    AllocationDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the allocator can be opened on";
    }

    constexpr VkDeviceSize kHeap = 1U * 1024U * 1024U + 32U * 1024U; // not a multiple of the 64 KiB block alignment
    FabricatedPool pool(fixture, kHeap, 0U);
    ASSERT_TRUE(pool.ready);

    vn::backend_vk::MemoryRefusal refusal = vn::backend_vk::MemoryRefusal::Ok;
    const vn::backend_vk::MemorySlice slice =
        pool.allocator.allocate(AllocationDevice::requirement(kHeap - 31U * 1024U, 256U),
                                vn::backend_vk::MemoryPurpose::DeviceLocal,
                                vn::backend_vk::MemoryTiling::Linear,
                                &refusal);

    EXPECT_FALSE(slice.valid());
    EXPECT_EQ(refusal, vn::backend_vk::MemoryRefusal::OutOfMemory)
        << "a request below the ceiling was refused instead of clamped";
    ASSERT_EQ(pool.attempts.size(), 1U) << "the request never reached a block";
    EXPECT_LE(pool.attempts.front().allocationSize, kHeap)
        << "a 64 KiB rounding pushed the block past the heap's size";
    EXPECT_GE(pool.attempts.front().allocationSize, kHeap - 31U * 1024U)
        << "the clamped block is smaller than the resource it holds";
}

TEST(VkMemoryAllocatorTest, AnUnstatedCeilingRefusesNothing)
{
    // 0 IS "NOT STATED", the same reading `heapBytesOf` uses: a memory shape that leaves the heap or the maximum at 0
    // must not turn the pool into "nothing fits" - the checks it feeds are skipped and the driver decides.
    AllocationDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the allocator can be opened on";
    }

    FabricatedPool pool(fixture, 0U, 0U);
    ASSERT_TRUE(pool.ready);

    vn::backend_vk::MemoryRefusal refusal = vn::backend_vk::MemoryRefusal::Ok;
    const vn::backend_vk::MemorySlice slice =
        pool.allocator.allocate(AllocationDevice::requirement(4096U, 256U),
                                vn::backend_vk::MemoryPurpose::DeviceLocal,
                                vn::backend_vk::MemoryTiling::Linear,
                                &refusal);

    EXPECT_FALSE(slice.valid());
    EXPECT_EQ(refusal, vn::backend_vk::MemoryRefusal::OutOfMemory)
        << "an unstated heap or ceiling was read as a ceiling of zero";
    EXPECT_EQ(pool.attempts.size(), 1U) << "the request never reached the driver's decide step";
}

TEST(VkMemoryAllocatorTest, ABufferAboveTheDeviceBufferCeilingNeverReachesVkCreateBuffer)
{
    // THE CREATION CEILING IS ITS OWN RULE (VUID-VkBufferCreateInfo-size-06409, post-1.3): a buffer above it cannot
    // exist, so the refusal happens BEFORE `vkCreateBuffer` - a driver handed that size would receive an invalid call
    // whose only answer reads as a driver bug - and nothing is allocated. The device is real; the ceiling is a
    // fabricated 1 MiB so the refusal is reachable on every machine.
    AllocationDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    vn::backend_vk::MemoryAllocator allocator;
    ASSERT_TRUE(allocator.open(fixture.table, fixture.handles.device, fixture.memory, fixture.max_allocation,
                               kFabricatedBufferCeiling, AllocationDevice::kGranularity,
                               vn::backend_vk::MemoryBlockSizes{ AllocationDevice::kBlockBytes, AllocationDevice::kBlockBytes }));

    VkBuffer                     buffer  = VK_NULL_HANDLE;
    vn::backend_vk::MemorySlice  memory{};
    vn::backend_vk::MemoryRefusal refusal = vn::backend_vk::MemoryRefusal::Ok;
    EXPECT_FALSE(vn::backend_vk::detail::createHostBuffer(fixture.table, fixture.handles.device, allocator,
                                                          kFabricatedBufferCeiling + 1U, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                                          buffer, memory, &refusal));
    EXPECT_EQ(buffer, VK_NULL_HANDLE) << "a refused size still reached vkCreateBuffer";
    EXPECT_FALSE(memory.valid());
    EXPECT_EQ(refusal, vn::backend_vk::MemoryRefusal::BeyondBufferLimit);
    EXPECT_EQ(allocator.stats().allocations, 0U) << "a refused creation took memory";

    // AND THE CEILING ITSELF IS NOT REFUSED: the answer is "above maxBufferSize", not "no buffer fits".
    EXPECT_TRUE(vn::backend_vk::detail::createHostBuffer(fixture.table, fixture.handles.device, allocator,
                                                         kFabricatedBufferCeiling, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                                         buffer, memory, &refusal));
    ASSERT_NE(buffer, VK_NULL_HANDLE);
    EXPECT_TRUE(memory.valid());
    EXPECT_EQ(refusal, vn::backend_vk::MemoryRefusal::Ok);
    fixture.table.vkDestroyBuffer(fixture.handles.device, buffer, nullptr);
    allocator.release(memory);
    allocator.close();
}

TEST(VkMemoryAllocatorTest, AZeroByteBufferIsRefusedAsACallerDefect)
{
    // VUID-VkBufferCreateInfo-size-00912: size 0 is an invalid create. The rule lives in the one factory now, so every
    // caller inherits it - the readback path, which had no guard of its own, included.
    AllocationDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    vn::backend_vk::MemoryAllocator allocator;
    ASSERT_TRUE(allocator.open(fixture.table, fixture.handles.device, fixture.memory, fixture.max_allocation,
                               fixture.max_buffer, AllocationDevice::kGranularity,
                               vn::backend_vk::MemoryBlockSizes{ AllocationDevice::kBlockBytes, AllocationDevice::kBlockBytes }));
    std::vector<vn::backend_vk::MemoryRefusalReport> reported;
    allocator.setFailureSink([&reported](const vn::backend_vk::MemoryRefusalReport& report) { reported.push_back(report); });

    VkBuffer                     buffer  = VK_NULL_HANDLE;
    vn::backend_vk::MemorySlice  memory{};
    vn::backend_vk::MemoryRefusal refusal = vn::backend_vk::MemoryRefusal::Ok;
    EXPECT_FALSE(vn::backend_vk::detail::createHostBuffer(fixture.table, fixture.handles.device, allocator, 0U,
                                                          VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, buffer, memory, &refusal));
    EXPECT_EQ(buffer, VK_NULL_HANDLE);
    EXPECT_FALSE(memory.valid());
    EXPECT_EQ(refusal, vn::backend_vk::MemoryRefusal::InvalidRequest);
    EXPECT_EQ(allocator.stats().allocations, 0U) << "a zero-byte refusal took memory";
    ASSERT_EQ(reported.size(), 1U) << "the zero-size refusal was not reported";
    EXPECT_EQ(reported.front().refusal, vn::backend_vk::MemoryRefusal::InvalidRequest);
    allocator.close();
}

TEST(VkMemoryAllocatorTest, AnUnstatedBufferCeilingRefusesNothing)
{
    // 0 MEANS "THE ANSWER WAS NOT READ", the same reading the block ceilings use - not a ceiling of zero, which would
    // refuse every buffer this backend makes. A closed pool states nothing, so no device is needed to ask.
    vn::backend_vk::MemoryAllocator allocator;
    vn::backend_vk::MemoryRefusal refusal = vn::backend_vk::MemoryRefusal::OutOfMemory;
    EXPECT_TRUE(allocator.acceptsBufferSize(4ULL * 1024ULL * 1024ULL * 1024ULL, vn::backend_vk::MemoryPurpose::HostVisible, &refusal));
    EXPECT_EQ(refusal, vn::backend_vk::MemoryRefusal::Ok) << "an unstated buffer ceiling was read as a ceiling of zero";
}

TEST(VkImageResourceTest, ImageFactoryBindsASliceAndCleansUpARefusedAllocation)
{
    // THE ONE IMAGE FACTORY (`ImageResource.hpp`): the success path binds a device-local slice and a view; a pool
    // refusal destroys the image it just created and leaves neither handle nor slice behind, so a caller cannot keep
    // a half-built image. The device is real; the allocation failure is injected through the pool's block creator.
    AllocationDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    vn::backend_vk::detail::ImageSpec spec{};
    spec.width  = 4U;
    spec.height = 4U;
    spec.format = VK_FORMAT_R8G8B8A8_UNORM;
    spec.usage  = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

    VkImage                      image = VK_NULL_HANDLE;
    vn::backend_vk::MemorySlice memory{};
    ASSERT_EQ(vn::backend_vk::detail::createImage(fixture.table, fixture.handles.device, fixture.allocator, spec, image, memory),
              vn::backend_vk::detail::ImageCreateError::None);
    ASSERT_NE(image, VK_NULL_HANDLE);
    ASSERT_TRUE(memory.valid());

    VkImageView                           view = VK_NULL_HANDLE;
    vn::backend_vk::detail::ImageViewSpec view_spec{};
    view_spec.image  = image;
    view_spec.format = spec.format;
    ASSERT_TRUE(vn::backend_vk::detail::createImageView(fixture.table, fixture.handles.device, view_spec, view));
    ASSERT_NE(view, VK_NULL_HANDLE);
    vn::backend_vk::detail::destroyImageView(fixture.table, fixture.handles.device, view);
    EXPECT_EQ(view, VK_NULL_HANDLE);
    vn::backend_vk::detail::destroyImage(fixture.table, fixture.handles.device, fixture.allocator, image, memory);
    EXPECT_EQ(image, VK_NULL_HANDLE);
    EXPECT_FALSE(memory.valid());

    vn::backend_vk::MemoryAllocator refusing;
    ASSERT_TRUE(refusing.open(fixture.table, fixture.handles.device, fixture.memory, fixture.max_allocation, fixture.max_buffer,
                              AllocationDevice::kGranularity,
                              vn::backend_vk::MemoryBlockSizes{ AllocationDevice::kBlockBytes, AllocationDevice::kBlockBytes }));
    std::size_t block_requests = 0;
    refusing.setBlockCreator([&block_requests](VkDevice, const VkMemoryAllocateInfo&, VkDeviceMemory*) {
        ++block_requests;
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    });
    image = VK_NULL_HANDLE;
    memory = {};
    EXPECT_EQ(vn::backend_vk::detail::createImage(fixture.table, fixture.handles.device, refusing, spec, image, memory),
              vn::backend_vk::detail::ImageCreateError::MemoryRefused);
    EXPECT_EQ(image, VK_NULL_HANDLE) << "a memory refusal left the created image behind";
    EXPECT_FALSE(memory.valid());
    EXPECT_EQ(block_requests, 1U) << "the refused image did not reach the pool exactly once";
    EXPECT_EQ(refusing.stats().allocations, 0U) << "a refused image left a pool allocation behind";
    refusing.close();
}

TEST(VkMemoryAllocatorTest, TheBufferCeilingRefusalReachesTheSinkWithItsNumbers)
{
    // A CALLER'S OWN SENTENCE CANNOT TELL "SHRINK IT" FROM "THE DEVICE IS FULL" (see MemoryAllocator::acceptsBufferSize):
    // the refusal goes through the pool's ONE report channel, and it carries the ceiling the request broke so the
    // device's diagnostic can name the number.
    AllocationDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    vn::backend_vk::MemoryAllocator allocator;
    ASSERT_TRUE(allocator.open(fixture.table, fixture.handles.device, fixture.memory, fixture.max_allocation,
                               kFabricatedBufferCeiling, AllocationDevice::kGranularity,
                               vn::backend_vk::MemoryBlockSizes{ AllocationDevice::kBlockBytes, AllocationDevice::kBlockBytes }));
    std::vector<vn::backend_vk::MemoryRefusalReport> reported;
    allocator.setFailureSink([&reported](const vn::backend_vk::MemoryRefusalReport& report) { reported.push_back(report); });

    EXPECT_FALSE(allocator.acceptsBufferSize(kFabricatedBufferCeiling + 4096U, vn::backend_vk::MemoryPurpose::HostVisible));
    ASSERT_EQ(reported.size(), 1U);
    EXPECT_EQ(reported.front().refusal, vn::backend_vk::MemoryRefusal::BeyondBufferLimit);
    EXPECT_EQ(reported.front().requested_bytes, kFabricatedBufferCeiling + 4096U);
    EXPECT_EQ(reported.front().limit_bytes, kFabricatedBufferCeiling);
    allocator.close();
}

TEST(VkMemoryFailureTest, AReadbackAboveTheBufferCeilingIsUnsupportedNotFailed)
{
    // THE READBACK'S OWN VOCABULARY (see StagingRefusal): a picture that cannot fit one buffer is something THIS DEVICE
    // cannot do, not a call that failed - a retry cannot change it, and the device maps Unsupported onto
    // ReadbackStatus::Unsupported. The refusal comes from the one factory, before `vkCreateBuffer`.
    AllocationDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    vn::backend_vk::MemoryAllocator allocator;
    ASSERT_TRUE(allocator.open(fixture.table, fixture.handles.device, fixture.memory, fixture.max_allocation,
                               4096U, AllocationDevice::kGranularity,
                               vn::backend_vk::MemoryBlockSizes{ AllocationDevice::kBlockBytes, AllocationDevice::kBlockBytes }));

    vn::backend_vk::ReadbackStaging staging;
    EXPECT_EQ(staging.open(fixture.table, fixture.handles.device, allocator, fixture.handles.graphics_family, 8192U),
              vn::backend_vk::StagingRefusal::Unsupported);
    allocator.close();
}

TEST(VkMemoryAllocatorTest, ReopeningAReadbackStagingReleasesThePreviousPoolAndBuffer)
{
    // `open` starts a fresh copy: called on a staging object that already holds a previous copy's command pool,
    // buffer and memory slice, it releases those first instead of overwriting their handles and leaking them.
    AllocationDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the allocator can be opened on";
    }
    vn::backend_vk::MemoryAllocator allocator;
    ASSERT_TRUE(allocator.open(fixture.table, fixture.handles.device, fixture.memory, fixture.max_allocation,
                               fixture.max_buffer, AllocationDevice::kGranularity,
                               vn::backend_vk::MemoryBlockSizes{ AllocationDevice::kBlockBytes, AllocationDevice::kBlockBytes }));
    {
        vn::backend_vk::ReadbackStaging staging;
        ASSERT_EQ(staging.open(fixture.table, fixture.handles.device, allocator, fixture.handles.graphics_family, 256U),
                  vn::backend_vk::StagingRefusal::Ok);
        const vn::backend_vk::MemoryStats first = allocator.stats();
        ASSERT_GT(first.used_bytes, 0U);

        ASSERT_EQ(staging.open(fixture.table, fixture.handles.device, allocator, fixture.handles.graphics_family, 256U),
                  vn::backend_vk::StagingRefusal::Ok);
        const vn::backend_vk::MemoryStats second = allocator.stats();
        EXPECT_EQ(second.used_bytes, first.used_bytes) << "reopening the staging leaked the first copy's memory slice";
        EXPECT_EQ(second.allocations, first.allocations + 1U);
        EXPECT_EQ(second.releases, first.releases + 1U);
    }
    allocator.close();
}

TEST(VkMemoryAllocatorTest, EveryRefusalHasItsOwnClauseAndOkHasNone)
{
    // THE SENTENCE'S VOCABULARY IS PINNED AS A VALUE (see memoryRefusalClause): the device's switch spells each
    // refusal's code and category, but the clause it leads with is this function - so a cause added without words, or
    // two causes sharing one clause, is red here instead of shipping a sentence that names the wrong problem.
    using vn::backend_vk::MemoryRefusal;
    constexpr MemoryRefusal kCauses[] = {
        MemoryRefusal::NoType,      MemoryRefusal::DeviceLost,           MemoryRefusal::OutOfMemory,
        MemoryRefusal::BeyondAllocationLimit, MemoryRefusal::BeyondBufferLimit, MemoryRefusal::DriverRefused,
        MemoryRefusal::InvalidRequest, MemoryRefusal::NotOpen, MemoryRefusal::Internal,
    };

    EXPECT_EQ(vn::backend_vk::memoryRefusalClause(MemoryRefusal::Ok), nullptr)
        << "a success has no refusal clause";
    for (const MemoryRefusal cause : kCauses) {
        const char8_t* const clause = vn::backend_vk::memoryRefusalClause(cause);
        ASSERT_NE(clause, nullptr) << "a refusal cause has no clause (value " << static_cast<int>(cause) << ")";
        EXPECT_GT(std::u8string_view(clause).size(), 0U);
    }
    for (std::size_t left = 0; left < std::size(kCauses); ++left) {
        for (std::size_t right = left + 1U; right < std::size(kCauses); ++right) {
            EXPECT_NE(std::u8string_view(vn::backend_vk::memoryRefusalClause(kCauses[left])),
                      std::u8string_view(vn::backend_vk::memoryRefusalClause(kCauses[right])))
                << "two refusal causes share one clause";
        }
    }
}

TEST(VkMemoryAllocatorTest, EveryMemoryPurposeHasItsOwnClauseAndStreamNamesDeviceLocalMemory)
{
    // THE SENTENCE'S MEMORY WORDS ARE A VALUE TOO (see memoryPurposeClause): a stream is DEVICE-LOCAL memory, so a
    // refusal must not call it host-visible; the walk pins one distinct phrase per purpose and the DeviceCore report
    // below pins that the sentence actually reads the purpose's phrase.
    using vn::backend_vk::MemoryPurpose;
    constexpr MemoryPurpose kPurposes[] = { MemoryPurpose::DeviceLocal, MemoryPurpose::HostVisible, MemoryPurpose::Stream };
    for (const MemoryPurpose purpose : kPurposes) {
        const char8_t* const clause = vn::backend_vk::memoryPurposeClause(purpose);
        ASSERT_NE(clause, nullptr);
        EXPECT_GT(std::u8string_view(clause).size(), 0U);
    }
    for (std::size_t left = 0; left < std::size(kPurposes); ++left) {
        for (std::size_t right = left + 1U; right < std::size(kPurposes); ++right) {
            EXPECT_NE(std::u8string_view(vn::backend_vk::memoryPurposeClause(kPurposes[left])),
                      std::u8string_view(vn::backend_vk::memoryPurposeClause(kPurposes[right])))
                << "two purposes share one memory clause";
        }
    }

    vn::backend_vk::DeviceCore core;
    std::vector<vn::graphics::RenderDiagnostic> reported;
    core.setReportSink([&reported](const vn::graphics::RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });
    vn::backend_vk::MemoryRefusalReport report;
    report.refusal         = vn::backend_vk::MemoryRefusal::OutOfMemory;
    report.driver_result   = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    report.purpose         = MemoryPurpose::Stream;
    report.requested_bytes = 4096U;
    report.type_index      = 0U;
    core.noteMemoryRefusal(report);
    ASSERT_EQ(reported.size(), 1U);
    const std::u8string_view text = reported.front().message.std_u8str_view();
    EXPECT_NE(text.find(u8"device-local stream memory"), std::u8string_view::npos);
    EXPECT_EQ(text.find(u8"host-visible"), std::u8string_view::npos) << "a stream was reported as host-visible memory";
}

TEST(VkMemoryAllocatorTest, AllocationBeforeOpenIsAWiringDefectNotOutOfMemory)
{
    // A CLOSED POOL IS A BUG IN THIS BACKEND, NOT A FULL DEVICE. Saying "out of memory" here sends a host looking for
    // content to release when what it has is a session that was never opened - which is why the refusal is its own
    // class and needs no Vulkan device to be checked.
    vn::backend_vk::MemoryAllocator allocator;

    VkMemoryRequirements requirements{};
    requirements.size           = 4096U;
    requirements.alignment      = 256U;
    requirements.memoryTypeBits = ~0U;

    vn::backend_vk::MemoryRefusal refusal = vn::backend_vk::MemoryRefusal::Ok;
    const vn::backend_vk::MemorySlice slice = allocator.allocate(requirements,
                                                                 vn::backend_vk::MemoryPurpose::DeviceLocal,
                                                                 vn::backend_vk::MemoryTiling::Linear,
                                                                 &refusal);
    EXPECT_FALSE(slice.valid());
    EXPECT_EQ(refusal, vn::backend_vk::MemoryRefusal::NotOpen);
}

TEST(VkMemoryFailureTest, AnExhaustedHeapIsOneReportWithItsNumbersAndTheSessionSurvives)
{
    // THE HALF OF A1 A HOST ACTS ON: an exhausted heap must NOT look like a lost device (the session survives), and the
    // sentence must carry what a host needs to decide - what was asked, which memory type, the driver's own result, and
    // what the pool holds. "Device memory could not be allocated" is the report this case exists to make impossible.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    std::vector<vn::graphics::RenderDiagnostic> reported;
    backend->setDiagnosticSink([&reported](const vn::graphics::RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });

    int refusals = 0;
    device->setMemoryBlockCreator([&refusals](VkDevice, const VkMemoryAllocateInfo&, VkDeviceMemory*) {
        ++refusals;
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    });

    const sptr<RenderTarget> target = makeTargetNeedingANewBlock(u8"vk_memory_exhausted");
    const vn::backend_vk::MemoryStats before = device->memoryStats();
    (void)backend->executeFrame(clearingFrame(target.get()), nullptr);

    EXPECT_GT(refusals, 0) << "the injection was never reached: the case proved nothing";
    EXPECT_TRUE(backend->initialized()) << "an exhausted heap is not a lost device: the session must survive";
    EXPECT_EQ(device->memoryStats().blocks_live, before.blocks_live) << "a refused block was counted as a live one";
    EXPECT_EQ(device->memoryStats().blocks, before.blocks) << "the refused block was counted at all";

    bool saw_reason = false;
    for (const vn::graphics::RenderDiagnostic& diagnostic : reported) {
        if (diagnostic.category != vn::graphics::DiagnosticCategory::ResourcePressure) {
            continue;
        }
        saw_reason = true;
        const std::u8string_view text = diagnostic.message.std_u8str_view();
        EXPECT_TRUE(diagnostic.code.std_u8str_view() == u8"vk.memory.out_of_memory")
            << "the report did not name its cause by code (a host matches on this, not on the sentence)";
        EXPECT_NE(text.find(u8" MiB"), std::u8string_view::npos) << "the sentence did not name the request";
        EXPECT_NE(text.find(u8"VK_ERROR_OUT_OF_DEVICE_MEMORY"), std::u8string_view::npos)
            << "the sentence did not name the driver's own answer";
        EXPECT_NE(text.find(u8"reserved"), std::u8string_view::npos) << "the sentence did not say what the pool holds";
    }
    EXPECT_TRUE(saw_reason) << "the allocation failure was not reported as memory pressure";

    // AND THE POOL RECOVERS: with the injection gone the next frame builds the target, which is the difference between
    // "this frame lost a resource" and "the session is over".
    device->setMemoryBlockCreator({});
    (void)backend->executeFrame(clearingFrame(target.get()), nullptr);
    EXPECT_GT(device->memoryStats().blocks, before.blocks) << "the pool did not recover after the injection was cleared";

    // A SECOND EPISODE SPEAKS AGAIN: the successful allocation re-armed the episode, so the same failure later is a new
    // fact rather than a silent one (the ReportOnce rule - an episode ends where its condition ends).
    reported.clear();
    device->setMemoryBlockCreator([](VkDevice, const VkMemoryAllocateInfo&, VkDeviceMemory*) {
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    });
    const sptr<RenderTarget> second = makeTargetNeedingANewBlock(u8"vk_memory_exhausted_again");
    (void)backend->executeFrame(clearingFrame(second.get()), nullptr);
    bool saw_second = false;
    for (const vn::graphics::RenderDiagnostic& diagnostic : reported) {
        saw_second = saw_second || diagnostic.category == vn::graphics::DiagnosticCategory::ResourcePressure;
    }
    EXPECT_TRUE(saw_second) << "the episode was not re-armed by the successful allocation";

    backend->shutdown();
}


TEST(VkMemoryFailureTest, ARepeatedTargetBuildFailureReportsOncePerEpisode)
{
    // A PERSISTENT BUILD FAILURE IS ONE EPISODE: the target-table refusals go through `ReportOnce` like every other
    // target refusal, so a frame that retries a target whose attachments cannot be built does not report the same
    // `vk.target.build_failed` on every ensure.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    std::vector<vn::graphics::RenderDiagnostic> reported;
    backend->setDiagnosticSink([&reported](const vn::graphics::RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });

    int refusals = 0;
    const auto refuse = [&refusals](VkDevice, const VkMemoryAllocateInfo&, VkDeviceMemory*) {
        ++refusals;
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    };
    device->setMemoryBlockCreator(refuse);

    const sptr<RenderTarget> target = makeTargetNeedingANewBlock(u8"vk_repeated_build_failure");
    (void)backend->executeFrame(clearingFrame(target.get()), nullptr);
    (void)backend->executeFrame(clearingFrame(target.get()), nullptr);
    EXPECT_GE(refusals, 2) << "the second ensure never retried the build, so the case proved nothing";

    const auto build_failures = [&reported] {
        int count = 0;
        for (const vn::graphics::RenderDiagnostic& diagnostic : reported) {
            if (diagnostic.code.std_u8str_view() == u8"vk.target.build_failed") {
                ++count;
            }
        }
        return count;
    };
    EXPECT_EQ(build_failures(), 1) << "a persistent target build failure was reported once per ensure instead of once per episode";

    // A SUCCESS ENDS THE EPISODE: after the pool serves a build again, the next failure reports once more.
    device->setMemoryBlockCreator({});
    ASSERT_EQ(backend->executeFrame(clearingFrame(target.get()), nullptr), vn::graphics::PresentOutcome::Skipped);
    reported.clear();
    device->setMemoryBlockCreator(refuse);
    const sptr<RenderTarget> second = makeTargetNeedingANewBlock(u8"vk_repeated_build_failure_again");
    (void)backend->executeFrame(clearingFrame(second.get()), nullptr);
    EXPECT_EQ(build_failures(), 1) << "a successful build did not re-arm the build-failure episode";
    device->setMemoryBlockCreator({});
    backend->shutdown();
}

TEST(VkMemoryFailureTest, ATargetRefusalCarriesItsCodeItsSubjectAndTheLimit)
{
    // A HOST ACTS ON THE VALUE, NOT ON THE SENTENCE: the CODE says which refusal it is, the SUBJECT says
    // which target, and the LIMIT says what to ask for instead. A target asking for a sample count that is not one the
    // device offers is the deterministic case - every device refuses 3, whatever its limit is.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    std::vector<vn::graphics::RenderDiagnostic> reported;
    backend->setDiagnosticSink([&reported](const vn::graphics::RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });

    const sptr<RenderTarget> target = makeTarget(u8"vk_coded_target");
    target->setSamples(3U);
    (void)backend->executeFrame(clearingFrame(target.get()), nullptr);

    bool saw_refusal = false;
    for (const vn::graphics::RenderDiagnostic& diagnostic : reported) {
        if (diagnostic.code.std_u8str_view() != u8"vk.target.samples_not_a_count") {
            continue;
        }
        saw_refusal = true;
        EXPECT_TRUE(diagnostic.subject.std_u8str_view() == u8"vk_coded_target")
            << "the report did not name the target it is about";
        ASSERT_TRUE(diagnostic.limit.has_value()) << "a limit refusal without the pair a host acts on";
        EXPECT_EQ(diagnostic.limit->requested, 3U);
        // `supported` is the LARGEST count the device offers (the counts are powers of two), which is what the
        // sentence says - so the pair reads "you asked for 3; this device offers powers of two up to 8".
        EXPECT_GE(diagnostic.limit->supported, 1U) << "the pair must name what the device does offer";
        EXPECT_EQ(diagnostic.limit->supported & (diagnostic.limit->supported - 1U), 0U)
            << "the offered count is a power of two";
    }
    EXPECT_TRUE(saw_refusal) << "the sample-count refusal did not arrive with its stable code";

    backend->shutdown();
}

TEST(VkMemoryFailureTest, ALostDeviceDuringAnAllocationEndsTheSession)
{
    // THE OTHER HALF OF A1: the same call answering VK_ERROR_DEVICE_LOST is the session's end, and it must take the
    // SAME path a lost submit does - `initialized()` stops answering true, later frames are skipped without touching
    // the device, and the loss is said ONCE (the session is the episode, not each allocation that sees it).
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    int refusals = 0;
    device->setMemoryBlockCreator([&refusals](VkDevice, const VkMemoryAllocateInfo&, VkDeviceMemory*) {
        ++refusals;
        return VK_ERROR_DEVICE_LOST;
    });

    const sptr<RenderTarget> target = makeTargetNeedingANewBlock(u8"vk_memory_lost");
    (void)backend->executeFrame(clearingFrame(target.get()), nullptr);

    EXPECT_GT(refusals, 0) << "the injection was never reached: the case proved nothing";
    EXPECT_FALSE(backend->initialized()) << "a lost device must end the session wherever it is seen";
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::SubmissionFailed), 1U)
        << "the loss was reported once per allocation instead of once per session";

    // THE SESSION IS OVER, SO A LATER FRAME MUST NOT TOUCH THE DEVICE - and shutdown still returns it to a fresh state.
    (void)backend->executeFrame(clearingFrame(target.get()), nullptr);
    backend->shutdown();
    EXPECT_EQ(device->memoryStats().blocks_live, 0U) << "shutdown after a loss left blocks behind";
}

TEST(VkMemoryAllocatorTest, TheFactoryCarriesAnAllocationsRefusalAndAReadbackReadsItAsUnsupported)
{
    // THE BUFFER FACTORY HAS TWO POOL STEPS (see HostBuffer::createBuffer): the creation ceiling / zero-size rule,
    // and the allocation of the slice that follows. A refusal from the SECOND step is still the pool's answer and
    // must leave the factory through `refusal` - otherwise a permanent ceiling reads as a transient driver failure,
    // and the one reader that maps that refusal (`ReadbackStaging`) calls a picture this device can never copy
    // "Failed" instead of "Unsupported".
    AllocationDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the allocator can be opened on";
    }

    constexpr VkDeviceSize kAllocationCeiling = 1024U;
    vn::backend_vk::MemoryAllocator allocator;
    ASSERT_TRUE(allocator.open(fixture.table, fixture.handles.device, fixture.memory, kAllocationCeiling, fixture.max_buffer,
                               AllocationDevice::kGranularity,
                               vn::backend_vk::MemoryBlockSizes{ AllocationDevice::kBlockBytes, AllocationDevice::kBlockBytes }));

    {
        VkBuffer                     buffer  = VK_NULL_HANDLE;
        vn::backend_vk::MemorySlice  memory{};
        vn::backend_vk::MemoryRefusal refusal = vn::backend_vk::MemoryRefusal::Ok;
        EXPECT_FALSE(vn::backend_vk::detail::createHostBuffer(fixture.table, fixture.handles.device, allocator, kAllocationCeiling * 4U,
                                                              VK_BUFFER_USAGE_TRANSFER_DST_BIT, buffer, memory, &refusal));
        EXPECT_EQ(buffer, VK_NULL_HANDLE);
        EXPECT_FALSE(memory.valid());
        EXPECT_EQ(refusal, vn::backend_vk::MemoryRefusal::BeyondAllocationLimit)
            << "the pool refused the allocation after creation, and the factory left refusal at Ok";

        vn::backend_vk::ReadbackStaging staging;
        EXPECT_EQ(staging.open(fixture.table, fixture.handles.device, allocator, fixture.handles.graphics_family,
                               kAllocationCeiling * 4U),
                  vn::backend_vk::StagingRefusal::Unsupported)
            << "a picture above the pool's allocation ceiling read as a transient failure";
    }
    allocator.close();
}

TEST(VkMemoryAllocatorTest, AFailureSinkMayCallBackIntoThePoolWithoutDeadlocking)
{
    // THE OBSERVER RUNS OUTSIDE THE POOL'S LOCK (see setFailureSink): a host diagnostic route may ask the device a
    // question from inside the report (stats / release / a verb), and the pool answering it while its own mutex is
    // held would deadlock the callback against the allocation that produced it. The deadline makes a regression FAIL
    // instead of hanging the suite; the pool is leaked only on that timeout.
    AllocationDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the allocator can be opened on";
    }

    struct Observation {
        std::atomic<bool>          ran{ false };
        std::atomic<std::size_t>   calls{ 0 };
        std::atomic<std::uint64_t> live_allocations{ 1 };
        std::atomic<int>           refusal{ -1 };
    };

    constexpr VkDeviceSize kAllocationCeiling = 1024U;
    auto allocator = std::make_shared<vn::backend_vk::MemoryAllocator>();
    ASSERT_TRUE(allocator->open(fixture.table, fixture.handles.device, fixture.memory, kAllocationCeiling, fixture.max_buffer,
                                AllocationDevice::kGranularity,
                                vn::backend_vk::MemoryBlockSizes{ AllocationDevice::kBlockBytes, AllocationDevice::kBlockBytes }));
    auto observation = std::make_shared<Observation>();
    allocator->setFailureSink([allocator, observation](const vn::backend_vk::MemoryRefusalReport& report) {
        observation->ran.store(true, std::memory_order_release);
        observation->calls.fetch_add(1U, std::memory_order_relaxed);
        observation->refusal.store(static_cast<int>(report.refusal), std::memory_order_relaxed);
        // THE RE-ENTRY: the sink asks the pool it is being told about (stats() takes the pool's own lock).
        observation->live_allocations.store(allocator->stats().allocations, std::memory_order_release);
    });

    auto                  finished = std::make_shared<std::promise<void>>();
    const std::future<void> future = finished->get_future();
    std::thread             worker([allocator, observation, finished, kAllocationCeiling] {
        vn::backend_vk::MemoryRefusal refusal = vn::backend_vk::MemoryRefusal::Ok;
        const vn::backend_vk::MemorySlice slice =
            allocator->allocate(AllocationDevice::requirement(kAllocationCeiling + 1U, 256U), vn::backend_vk::MemoryPurpose::DeviceLocal,
                                vn::backend_vk::MemoryTiling::Linear, &refusal);
        (void)slice;
        finished->set_value();
    });

    const std::future_status status = future.wait_for(std::chrono::seconds(2));
    if (status != std::future_status::ready) {
        worker.detach(); // the pool's lock is held forever by the old shape; do not hang the suite on it
        FAIL() << "the failure sink deadlocked when it asked the pool for its own stats";
        return;
    }
    worker.join();
    EXPECT_TRUE(observation->ran.load());
    EXPECT_EQ(observation->calls.load(), 1U);
    EXPECT_EQ(observation->refusal.load(), static_cast<int>(vn::backend_vk::MemoryRefusal::BeyondAllocationLimit));
    EXPECT_EQ(observation->live_allocations.load(), 0U) << "the pool reported live slices after the refused allocation";

    allocator->setFailureSink({}); // breaks the test's shared_ptr cycle before the allocator goes
    allocator->close();
}
