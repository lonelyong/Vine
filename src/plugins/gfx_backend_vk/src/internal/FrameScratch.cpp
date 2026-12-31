#include <vine/backend_vk/internal/FrameScratch.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>

#include <volk.h>

#include <vine/backend_vk/internal/BarrierPlan.hpp>
#include <vine/backend_vk/internal/HostBuffer.hpp>

#include <vine/graphics/DrawAbi.hpp>
#include <vine/graphics/LightAbi.hpp>
#include <vine/graphics/MaterialAbi.hpp>
#include <vine/graphics/ShaderAbi.hpp>

VN_BACKEND_VK_NS_BEGIN

struct FrameScratch::Impl {
    const VolkDeviceTable* table{ nullptr };
    VkDevice               device{ VK_NULL_HANDLE };
    /// The device's memory pool (borrowed: the device owns it and outlives this scratch).
    MemoryAllocator*     allocator{ nullptr };
    ResourceTokens*      tokens{ nullptr };
    std::uint32_t        uniform_alignment{ detail::kDefaultUniformAlignment };
    /// The descriptor pool, cached sets and per-draw set; the ring buffer is handed to it only on set builds.
    DescriptorSetCache sets{};

    /**
     * @brief The frame's uniform constants: ONE host-visible buffer, slices handed out by byte offset.
     *
     * @details
     * - THE COST MODEL OF THIS PATH: a draw's constants are WRITTEN into a slice and bound with a DYNAMIC offset, so
     *   a steady frame creates no buffer and no memory. It used to create and destroy one of each per draw (28 of
     *   each in the demo's frame - `.ai/design/vk-backend.md` 2.4 records the measured before/after).
     * - THE RING IS REWRITTEN EVERY FRAME: the driver submits and waits inside executeFrame, so when beginFrame runs
     *   nothing the previous frame recorded is still reading it.
     * - A FRAME THAT DOES NOT FIT IS SKIPPED, NOT GROWN IN PLACE: growing would destroy a buffer the command buffer
     *   being recorded already names. `demand` remembers what the frame asked for and beginFrame grows to it before
     *   anything is recorded - the "grow between frames" rule (see C5).
     * - REPLACING IT DROPS THE SET CACHE: every cached set names the old buffer (see ensureRing).
     */
    struct UniformRing {
        VkBuffer      buffer{ VK_NULL_HANDLE };
        MemorySlice   memory{};
        std::byte*    mapped{ nullptr };
        VkDeviceSize  capacity{ 0 };
        VkDeviceSize  cursor{ 0 };
        VkDeviceSize  demand{ 0 };
        ResourceToken token{};
    };
    UniformRing ring;

    /**
     * @brief Frame batch draw data: a device-local storage/indirect buffer, retained across frames.
     *
     * @details
     * - ONE BUFFER WHEN THE DEVICE-LOCAL TYPE IS HOST-WRITABLE (`staging == VK_NULL_HANDLE`): `writable` is the
     *   mapping of the device buffer itself, so the frame writes the bytes its descriptor reads with no copy and no
     *   barrier. Otherwise the bytes go through a host staging buffer (`writable` maps staging) and
     *   @ref commitBatchData copies them into @ref device.
     */
    struct FrameBatchData {
        VkBuffer      staging{ VK_NULL_HANDLE };
        MemorySlice   staging_memory{};
        VkBuffer      device{ VK_NULL_HANDLE };
        MemorySlice   device_memory{};
        std::byte*    writable{ nullptr };
        ResourceToken token{};
        VkDeviceSize  capacity{ 0 };
        VkDeviceSize  total_bytes{ 0 };
    };
    FrameBatchData batch;
    std::uint64_t batch_builds_{ 0 };

    std::uint64_t ring_builds_{ 0 };

    /** @brief Byte offset of the shadow block inside a packet slice (lights start at 0). */
    VkDeviceSize shadowOffset() const noexcept
    {
        return detail::alignedUp(sizeof(vn::graphics::VineLightsBlock), uniform_alignment);
    }

    /** @brief Bytes one material slice spans: one material block, rounded up so the next slice stays aligned. */
    VkDeviceSize materialSliceSize() const noexcept
    {
        return detail::alignedUp(sizeof(vn::graphics::VineMaterialBlock), uniform_alignment);
    }

    /** @brief Bytes one draw slice spans: one draw block, rounded up so the next slice stays aligned. */
    VkDeviceSize drawSliceSize() const noexcept
    {
        return detail::alignedUp(sizeof(vn::graphics::VineDrawBlock), uniform_alignment);
    }

    /** @brief Bytes one packet slice spans: lights and shadow block, rounded up so the next slice stays aligned. */
    VkDeviceSize packetSliceSize() const noexcept
    {
        return detail::alignedUp(shadowOffset() + sizeof(vn::graphics::VineShadowBlock), uniform_alignment);
    }

    bool createHostBuffer(const VkDeviceSize size,
                                        const VkBufferUsageFlags usage,
                                        VkBuffer&                buffer,
                                        MemorySlice&             memory) const
    {
        return detail::createHostBuffer(*table, device, *allocator, size, usage, buffer, memory);
    }

    void destroyBuffer(VkBuffer& buffer, MemorySlice& memory) const noexcept
    {
        detail::destroyBuffer(*table, device, *allocator, buffer, memory);
    }

    /**
     * @brief Makes the ring hold @p needed bytes, REPLACING it when it cannot - between frames only.
     *
     * @details
     * - REPLACING DESTROYS A BUFFER, so it may not happen while a command buffer that names it is being recorded: the
     *   two callers are create() (before any frame) and beginFrame() (after the previous frame was answered and
     *   before this one is recorded).
     * - EVERY CACHED SET NAMES THE OLD BUFFER, so the set cache is dropped first.
     *
     * @param needed Bytes the ring must hold.
     * @return true when the ring can serve @p needed.
     */
    bool ensureRing(const VkDeviceSize needed)
    {
        if (ring.buffer != VK_NULL_HANDLE && needed <= ring.capacity) {
            return true;
        }
        if (table == nullptr || allocator == nullptr) {
            return false;
        }
        // GROW BY DOUBLING: a scene whose constants creep up then grows once per doubling, not once per frame.
        const VkDeviceSize capacity = detail::alignedUp(std::max({ needed, detail::kInitialRingBytes, ring.capacity * 2U }), uniform_alignment);
        VkBuffer           buffer   = VK_NULL_HANDLE;
        MemorySlice        memory{};
        if (!createHostBuffer(capacity, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, buffer, memory)) {
            return false;
        }
        // THE POOL OWNS THE MAPPING (see MemoryAllocator::map): coherent memory needs no flush, so the ring writes
        // straight into the block and keeps the address.
        void* const mapped = allocator->map(memory);
        if (mapped == nullptr) {
            destroyBuffer(buffer, memory);
            return false;
        }
        sets.clear();
        destroyRing();
        const ResourceToken token = tokens != nullptr ? tokens->mint() : ResourceToken{};
        ring = UniformRing{ buffer, memory, static_cast<std::byte*>(mapped), capacity, 0U, 0U, token };
        ++ring_builds_;
        return true;
    }

    /**
     * @brief Hands out the next slice of @p size bytes from the frame's ring.
     *
     * @details
     * - A FULL RING DOES NOT GROW IN PLACE (see ensureRing): the demand is remembered and this call answers false, so
     *   the caller skips that draw or packet. beginFrame grows to the demand before the next frame records anything.
     *
     * @param size  Bytes the slice spans (see materialSliceSize / drawSliceSize / packetSliceSize).
     * @param slice Receives the slice's byte offset.
     * @return true when the slice was handed out.
     */
    bool reserve(const VkDeviceSize size, VkDeviceSize& slice) noexcept
    {
        if (ring.buffer == VK_NULL_HANDLE) {
            ring.demand = std::max(ring.demand, ring.cursor + size);
            return false;
        }
        if (ring.cursor + size > ring.capacity) {
            // THE FRAME'S WHOLE UNMET DEMAND, NOT ONE REJECTED SLICE: a frame whose draws run past the ring
            // must still be allowed to report the rest of what it asked for, or the next beginFrame grows only to one
            // slice past the old capacity and the frame stays truncated for several doublings. The cursor keeps the
            // attempted extent for this frame and is reset by beginFrame.
            ring.cursor += size;
            ring.demand = std::max(ring.demand, ring.cursor);
            return false;
        }
        slice = ring.cursor;
        ring.cursor += size;
        return true;
    }

    /** @brief Destroys the ring's buffer and gives its slice back to the pool (idempotent). */
    void destroyRing() noexcept
    {
        // The mapping belongs to the pool's block (see MemoryAllocator::map): it is not unmapped here.
        destroyBuffer(ring.buffer, ring.memory);
        ring = UniformRing{};
    }

    void destroyBatchData() noexcept
    {
        if (device != VK_NULL_HANDLE && table != nullptr) {
            destroyBuffer(batch.staging, batch.staging_memory);
            destroyBuffer(batch.device, batch.device_memory);
        }
        batch = FrameBatchData{};
    }

    bool ensureBatchCapacity(const VkDeviceSize needed)
    {
        if (batch.device != VK_NULL_HANDLE && needed <= batch.capacity) {
            return true;
        }
        if (table == nullptr || allocator == nullptr) {
            return false;
        }
        const VkDeviceSize capacity = detail::alignedUp(std::max({ needed, VkDeviceSize{ 64U * 1024U }, batch.capacity * 2U }), 16U);
        VkBuffer           device_buffer{ VK_NULL_HANDLE };
        MemorySlice        device_memory{};
        if (!detail::createBuffer(*table,
                                  device,
                                  *allocator,
                                  capacity,
                                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                  MemoryPurpose::Stream,
                                  device_buffer,
                                  device_memory))
        {
            return false;
        }
        std::byte*  writable = static_cast<std::byte*>(allocator->map(device_memory));
        VkBuffer    staging_buffer{ VK_NULL_HANDLE };
        MemorySlice staging_memory{};
        if (writable == nullptr) {
            if (!createHostBuffer(capacity, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, staging_buffer, staging_memory)) {
                destroyBuffer(device_buffer, device_memory);
                return false;
            }
            writable = static_cast<std::byte*>(allocator->map(staging_memory));
            if (writable == nullptr) {
                destroyBuffer(staging_buffer, staging_memory);
                destroyBuffer(device_buffer, device_memory);
                return false;
            }
        }
        sets.clearBatchSet();
        destroyBatchData();
        const ResourceToken token = tokens != nullptr ? tokens->mint() : ResourceToken{};
        batch                     = FrameBatchData{ staging_buffer, staging_memory, device_buffer, device_memory, writable, token, capacity, 0U };
        ++batch_builds_;
        return true;
    }
};

FrameScratch::FrameScratch()
  : impl(std::make_unique<Impl>())
{
}

FrameScratch::~FrameScratch()
{
    destroy();
}

bool FrameScratch::create(const VolkDeviceTable&      table,
                          const VkDevice              device,
                          MemoryAllocator&            allocator,
                          ResourceTokens&             tokens,
                          const std::uint32_t         uniform_alignment,
                          const VkDescriptorSetLayout content_set_layout,
                          const VkDescriptorSetLayout draw_set_layout,
                          const VkDescriptorSetLayout fullscreen_set_layout,
                          const std::uint32_t         max_cached_sets,
                          const VkDescriptorSetLayout batch_draw_set_layout)
{
    destroy();
    if (device == VK_NULL_HANDLE || content_set_layout == VK_NULL_HANDLE || draw_set_layout == VK_NULL_HANDLE || fullscreen_set_layout == VK_NULL_HANDLE) {
        return false;
    }

    impl->table             = &table;
    impl->device            = device;
    impl->allocator         = &allocator;
    impl->tokens            = &tokens;
    impl->uniform_alignment = uniform_alignment != 0U ? uniform_alignment : detail::kDefaultUniformAlignment;

    if (!impl->sets.create(table, device, content_set_layout, draw_set_layout, fullscreen_set_layout, max_cached_sets, batch_draw_set_layout)) {
        destroy();
        return false;
    }
    // THE UNIFORM RING IS PART OF COMING UP: every draw writes its constants into it, so a driver that cannot hold
    // 256 KiB of constants cannot draw anything (see UniformRing).
    if (!impl->ensureRing(detail::kInitialRingBytes)) {
        destroy(); // the device reports why a driver that cannot hold its constants did not come up
        return false;
    }
    return true;
}

void FrameScratch::destroy() noexcept
{
    if (!impl) {
        return;
    }
    impl->sets.destroy();
    if (impl->device != VK_NULL_HANDLE && impl->table != nullptr) {
        impl->destroyRing();
    }
    impl->destroyBatchData();
    impl->table             = nullptr;
    impl->device            = VK_NULL_HANDLE;
    impl->allocator         = nullptr;
    impl->tokens            = nullptr;
    impl->uniform_alignment = detail::kDefaultUniformAlignment;
    impl->ring_builds_      = 0;
    impl->batch_builds_     = 0;
}

bool FrameScratch::ready() const noexcept
{
    return impl->device != VK_NULL_HANDLE && impl->table != nullptr;
}

void FrameScratch::beginFrame()
{
    beginFrame(SliceCounts{});
}

void FrameScratch::beginFrame(const SliceCounts& counts)
{
    if (!ready()) {
        return;
    }
    // A NEW FRAME'S SLICES START AT THE BEGINNING: the driver submits and waits inside executeFrame, so the previous
    // frame's reads are done (see UniformRing).
    impl->ring.cursor = 0;
    impl->batch.total_bytes = 0;
    // THE RING GROWS HERE, BETWEEN FRAMES: growing inside a frame would destroy a buffer the command buffer being
    // recorded already names (see ensureRing). Two asks meet in one capacity: the slices THIS frame says it will
    // reserve (the head resolves its plans first, so it knows its material, draw and packet counts before recording
    // starts and a heavy frame is complete on its first frame) and what the previous frame reported when it did not
    // fit. A growth that fails leaves the demand standing, so the next frame tries again and the draws that do not
    // fit keep saying so.
    const VkDeviceSize frame_bytes = impl->materialSliceSize() * static_cast<VkDeviceSize>(counts.material_slices) +
                                     impl->drawSliceSize() * static_cast<VkDeviceSize>(counts.draw_slices) +
                                     impl->packetSliceSize() * static_cast<VkDeviceSize>(counts.packet_slices);
    const VkDeviceSize needed = std::max(impl->ring.demand, frame_bytes);
    if (needed > impl->ring.capacity) {
        if (impl->ensureRing(needed)) {
            impl->ring.demand = 0;
        }
        // A GROWTH THAT FAILED KEEPS THE DEMAND: the next frame tries again, and the draws that do not fit keep
        // reporting through their own note (see reserve).
    }
    impl->sets.beginFrame();
}

VkDeviceSize FrameScratch::shadowOffset() const noexcept
{
    return impl->shadowOffset();
}

VkDeviceSize FrameScratch::materialSliceSize() const noexcept
{
    return impl->materialSliceSize();
}

VkDeviceSize FrameScratch::drawSliceSize() const noexcept
{
    return impl->drawSliceSize();
}

VkDeviceSize FrameScratch::packetSliceSize() const noexcept
{
    return impl->packetSliceSize();
}

bool FrameScratch::reserveMaterialSlice(VkDeviceSize& slice) noexcept
{
    return impl->reserve(impl->materialSliceSize(), slice);
}

bool FrameScratch::reserveDrawSlice(VkDeviceSize& slice) noexcept
{
    return impl->reserve(impl->drawSliceSize(), slice);
}

bool FrameScratch::reservePacketSlice(VkDeviceSize& slice) noexcept
{
    return impl->reserve(impl->packetSliceSize(), slice);
}

std::byte* FrameScratch::slicePointer(const VkDeviceSize slice) const noexcept
{
    return impl->ring.mapped != nullptr ? impl->ring.mapped + slice : nullptr;
}

VkDescriptorSet FrameScratch::contentSetFor(const std::array<SampledBinding, detail::kTextureSlots>& slots,
                                            const VkImageView        shadow_view,
                                            const ResourceToken      shadow_view_token,
                                            const VkSampler          shadow_sampler,
                                            const ResourceToken      shadow_sampler_token)
{
    return impl->sets.contentSetFor(slots, shadow_view, shadow_view_token, shadow_sampler, shadow_sampler_token, impl->ring.buffer, impl->ring.token);
}

VkDescriptorSet FrameScratch::fullscreenSetFor(const std::array<SampledBinding, detail::kFullscreenSamplerBindings>& slots,
                                               const VkImageView        shadow_view,
                                               const ResourceToken      shadow_view_token,
                                               const VkSampler          shadow_sampler,
                                               const ResourceToken      shadow_sampler_token)
{
    return impl->sets.fullscreenSetFor(slots, shadow_view, shadow_view_token, shadow_sampler, shadow_sampler_token, impl->ring.buffer, impl->ring.token);
}

VkDescriptorSet FrameScratch::drawSetFor()
{
    return impl->sets.drawSetFor(impl->ring.buffer, impl->ring.token);
}

bool FrameScratch::beginBatchData(const VkDeviceSize records_region_bytes,
                                  const std::size_t  indexed_command_count,
                                  const std::size_t  draw_command_count,
                                  BatchFrameLayout&  layout)
{
    layout = BatchFrameLayout{};
    impl->batch.total_bytes = 0;
    const VkDeviceSize indexed_bytes = static_cast<VkDeviceSize>(indexed_command_count) * sizeof(VkDrawIndexedIndirectCommand);
    const VkDeviceSize draw_bytes    = static_cast<VkDeviceSize>(draw_command_count) * sizeof(VkDrawIndirectCommand);
    layout.records_offset          = 0U;
    layout.indexed_commands_offset = detail::alignedUp(records_region_bytes, 16U);
    layout.draw_commands_offset    = detail::alignedUp(layout.indexed_commands_offset + indexed_bytes, 16U);
    layout.total_bytes             = detail::alignedUp(layout.draw_commands_offset + draw_bytes, 16U);
    if (layout.total_bytes == 0U) {
        return true;
    }
    if (!impl->ensureBatchCapacity(layout.total_bytes)) {
        layout = BatchFrameLayout{};
        return false;
    }
    impl->batch.total_bytes = layout.total_bytes;
    layout.writable         = impl->batch.writable;
    return true;
}

void FrameScratch::commitBatchData(const VkCommandBuffer commands, BarrierTally* const tally) noexcept
{
    if (!ready() || commands == VK_NULL_HANDLE || impl->batch.total_bytes == 0U || impl->batch.staging == VK_NULL_HANDLE) {
        return;
    }
    VkBufferCopy region{};
    region.srcOffset = 0U;
    region.dstOffset = 0U;
    region.size      = impl->batch.total_bytes;
    impl->table->vkCmdCopyBuffer(commands, impl->batch.staging, impl->batch.device, 1U, &region);
    const VkBufferMemoryBarrier2 barrier =
      bufferBarrierBetween(impl->batch.device, 0U, VK_WHOLE_SIZE, bufferWriteAfterTransfer(), bufferBatchRead());
    recordBufferBarrier(*impl->table, commands, barrier, tally);
}

VkBuffer FrameScratch::batchDataBuffer() const noexcept
{
    return impl->batch.device;
}

ResourceToken FrameScratch::batchDataToken() const noexcept
{
    return impl->batch.token;
}

VkDescriptorSet FrameScratch::batchSetFor(const VkDeviceSize chunk_bytes)
{
    // The buffer's capacity is its VkBuffer size: a single-chunk frame exposes the capacity range (clamped below the
    // device chunk limit), so it never needs a full chunk of padding for a few records. Multi-chunk frames allocate at
    // least chunk_count * chunk_bytes, so min(chunk_bytes, capacity) is the full chunk range they bind.
    const VkDeviceSize range = impl->batch.capacity < chunk_bytes ? impl->batch.capacity : chunk_bytes;
    return impl->sets.batchSetFor(impl->batch.device, impl->batch.token, range);
}

std::uint64_t FrameScratch::batchBufferBuilds() const noexcept
{
    return impl->batch_builds_;
}

VkDeviceSize FrameScratch::batchDataBytes() const noexcept
{
    return impl->batch.total_bytes;
}

bool FrameScratch::batchDataDirect() const noexcept
{
    return impl->batch.total_bytes != 0U && impl->batch.device != VK_NULL_HANDLE && impl->batch.staging == VK_NULL_HANDLE;
}

std::uint64_t FrameScratch::ringBuilds() const noexcept
{
    return impl->ring_builds_;
}

std::uint64_t FrameScratch::setBuilds() const noexcept
{
    return impl->sets.setBuilds();
}

std::uint64_t FrameScratch::setsLive() const noexcept
{
    return impl->sets.setsLive();
}

VN_BACKEND_VK_NS_END
