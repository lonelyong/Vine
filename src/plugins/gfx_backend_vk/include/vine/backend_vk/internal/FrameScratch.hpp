#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

#include <volk.h>

#include <vine/backend_vk/internal/ContentAbi.hpp>
#include <vine/backend_vk/internal/DescriptorSetCache.hpp>
#include <vine/backend_vk/internal/MemoryAllocator.hpp>
#include <vine/backend_vk/internal/ResourceTokens.hpp>

VN_BACKEND_VK_NS_BEGIN

struct BarrierTally;

namespace detail {

/// @brief The ring's first capacity (256 KiB of constants): a small frame's slices fit without a rebuild, while a
///        frame that knows it needs more grows the ring to its own material, draw and packet counts at beginFrame.
inline constexpr VkDeviceSize kInitialRingBytes = 256U * 1024U;

} // namespace detail

/**
 * @brief The per-frame scratch ONE FRAME DRIVER owns: the uniform ring its draws write their constants into, and the
 *        descriptor-set cache (pool included) those draws bind.
 *
 * @details
 * - WHY THIS IS NOT THE DEVICE'S. A ring is a frame's scratch: `beginFrame()` hands out slices from the beginning
 *   again, and a frame that knows how many material, draw and packet slices it needs states them at `beginFrame` - the
 *   ring grows to them BEFORE the frame records anything, so a heavy frame is complete on its first frame. A frame
 *   that did not fit (its count was not stated or was short) records nothing more and grows the ring BEFORE the next
 *   frame (growing inside a frame would destroy a buffer the command buffer being recorded already names). Two drivers with one ring would
 *   interleave slices and each rewrite what the other's submitted frame may still read - so the ring and the set cache
 *   move with the frame, which is what makes a second `createFrameDriver()` "one more driver" rather than "one more way
 *   to corrupt the first".
 * - WHAT IT OWNS: the ring buffer and its slice cursor, and a `DescriptorSetCache` member (the descriptor pool, the
 *   cached content / full-screen sets keyed by their bindings, and the per-draw set). The set cache is a separate unit
 *   because its lifetime and eviction policy are independent of the ring's: a ring replacement clears the sets (they
 *   name its old buffer), while cached sets otherwise outlive frames and are swept or evicted on their own policy.
 * - WHAT IT BORROWS, AND FROM WHOM. The device's entry points, its memory pool and the three descriptor-set layouts
 *   belong to the device (`ContentPrograms::create` builds them, because a pipeline's layout is shared by every frame).
 *   They are BORROWED: the owner must destroy this scratch before it destroys the layouts and the device.
 * - THE RING IS A SLICE OF THE DEVICE'S MEMORY POOL. `slicePointer()` answers the mapped address, and the recorder
 *   writes the ABI's blocks there; this type states the layout's OFFSETS (the shadow block inside a packet slice)
 *   because they follow the device's `minUniformBufferOffsetAlignment`, not because it knows what the blocks mean.
 * - THREE SLICE SCOPES, ONE OWNER EACH (`G1` / `G10` / `G14`): a MATERIAL slice (`VineMaterialBlock`) is shared by
 *   every DrawItem of the frame that has the same material identity and texture-presence bits; a DRAW slice
 *   (`VineDrawBlock`) is written per DrawItem; and a PACKET slice (lights + shadow) is written ONCE per DrawPacket and
 *   shared by every command that packet records. A material's block is a material fact and a packet's lights/shadow
 *   are packet facts, so copying either into every draw's slice was work with no new meaning; a content packet
 *   reserves one packet slice plus one draw slice per command (material slices are allocated on first use), and a
 *   full-screen packet reserves only its packet slice.
 *
 * @warning One frame at a time per scratch, on the thread that drives it (the SDK's per-driver contract). Two drivers
 *          are concurrent because they own one each - not because this type is thread-safe.
 *
 * @see `.ai/design/graphics-sessions.md` §3.1.3 (F3), §9.3 step S3.
 */
class VN_BACKEND_VK_API FrameScratch final {
  public:
    /** @brief Builds an empty scratch; nothing exists until @ref create. */
    FrameScratch();

    /** @brief Releases every Vulkan object this scratch owns (see @ref destroy). */
    ~FrameScratch();

    FrameScratch(const FrameScratch&)            = delete;
    FrameScratch& operator=(const FrameScratch&) = delete;

  public:
    /**
     * @brief Creates the uniform ring and the descriptor-set cache over the device's borrowed state.
     *
     * @details
     * - THE LAYOUTS ARE THE DEVICE'S (`ContentPrograms::contentSetLayout()` and friends): a set is allocated against a
     *   layout, and the layout is what the pipelines state, so borrowing is the only shape that cannot drift.
     * - On failure nothing is left behind, so a device that cannot hold 256 KiB of constants refuses to come up
     *   rather than answer frames with nothing.
     *
     * @param table              The device's entry points (volk table).
     * @param device             The logical device.
     * @param allocator          The device's memory pool (the ring is a slice of it).
     * @param uniform_alignment  `minUniformBufferOffsetAlignment` (0 selects 256, the Vulkan minimum).
     * @param content_set_layout Set 0 of a content program (borrowed).
     * @param draw_set_layout    Set 1 of a content program (borrowed).
     * @param screen_set_layout  Set 0 of a full-screen program (borrowed).
     * @param max_cached_sets    Cached-set capacity (0 selects @ref detail::kMaxCachedSets); the pool is sized from
     *                           this one number and a miss at capacity evicts a set not used in the current frame.
     * @return true when the ring and the descriptor-set cache exist.
     */
    [[nodiscard]] bool create(const VolkDeviceTable& table,
                              VkDevice               device,
                              MemoryAllocator&       allocator,
                              ResourceTokens&        tokens,
                              std::uint32_t          uniform_alignment,
                              VkDescriptorSetLayout  content_set_layout,
                              VkDescriptorSetLayout  draw_set_layout,
                              VkDescriptorSetLayout  fullscreen_set_layout,
                              std::uint32_t          max_cached_sets = detail::kMaxCachedSets,
                              VkDescriptorSetLayout  batch_draw_set_layout = VK_NULL_HANDLE);

    /** @brief Destroys every object this scratch owns (idempotent; safe before @ref create). */
    void destroy() noexcept;

    /** @brief Answers whether the pool and the ring are up. */
    bool ready() const noexcept;

    /**
     * @brief The frame's slice counts, stated before recording so the ring grows once instead of mid-frame.
     *
     * @details
     * - NAMED FIELDS, NOT POSITIONAL COUNTS: the three scopes have the same type, and a positional call could swap
     *   draw and packet counts silently. The frame head counts each from resolved plans (`FrameDriver::recordFrame`).
     * - MATERIAL SLICES are the frame's resolved material entries (`FrameHead::Material`), DRAW SLICES one per
     *   content DrawItem, and PACKET SLICES one per DrawPacket that records (a full-screen packet reserves no draw or
     *   material slice).
     */
    struct SliceCounts {
        std::size_t material_slices{ 0 }; ///< Resolved material entries this frame will write (shared across draws).
        std::size_t draw_slices{ 0 };     ///< Draw blocks this frame will write (one per content DrawItem).
        std::size_t packet_slices{ 0 };   ///< Packet blocks this frame will write (one per DrawPacket).
    };

    /**
     * @brief Opens one frame's scratch: the slices start at the beginning, and the ring is sized for the frame.
     *
     * @details
     * - THE PREVIOUS FRAME IS DONE: this driver submits and waits inside its frame call, so when this runs nothing
     *   recorded against the ring is still reading it.
     * - A RING THAT RAN OUT LAST FRAME IS GROWN HERE, between frames, because growing destroys a buffer and doing
     *   that while recording would pull the buffer out from under the command buffer being built.
     * - @p counts ARE THE FRAME'S OWN COUNTS when its drawer already knows them: the ring is grown to them HERE,
     *   before anything records, so the frame never discovers the shortage draw by draw and skips the rest of its
     *   picture.
     *
     * @param counts Slice counts this frame expects to reserve (see @ref SliceCounts).
     */
    void beginFrame(const SliceCounts& counts);

    /** @brief Opens a frame that states no slice counts (the fallback grow-on-demand path). */
    void beginFrame();

    /** @brief Byte offset of the shadow block inside a packet slice (lights start at 0). */
    VkDeviceSize shadowOffset() const noexcept;
    /** @brief Bytes one material slice spans: one material block, rounded up to the uniform offset alignment. */
    VkDeviceSize materialSliceSize() const noexcept;
    /** @brief Bytes one draw slice spans: one draw block, rounded up to the uniform offset alignment. */
    VkDeviceSize drawSliceSize() const noexcept;
    /** @brief Bytes one packet slice spans: lights and shadow block, rounded up to the uniform offset alignment. */
    VkDeviceSize packetSliceSize() const noexcept;

    /**
     * @brief Hands out one MATERIAL slice of the frame's ring (the material block starts at offset 0).
     *
     * @details
     * - A FULL RING DOES NOT GROW IN PLACE: the demand is remembered and this answers false, so the caller skips that
     *   draw; @ref beginFrame grows to the demand before the next frame records anything.
     *
     * @param slice Receives the slice's byte offset.
     * @return true when the slice was handed out.
     */
    [[nodiscard]] bool reserveMaterialSlice(VkDeviceSize& slice) noexcept;

    /**
     * @brief Hands out the next DRAW slice of the frame's ring (the draw block starts at offset 0).
     *
     * @details
     * - The same grow-between-frames rule as @ref reserveMaterialSlice.
     *
     * @param slice Receives the slice's byte offset.
     * @return true when the slice was handed out.
     */
    [[nodiscard]] bool reserveDrawSlice(VkDeviceSize& slice) noexcept;

    /**
     * @brief Hands out the next PACKET slice of the frame's ring (lights + shadow block).
     *
     * @details
     * - The same grow-between-frames rule as @ref reserveMaterialSlice.
     *
     * @param slice Receives the slice's byte offset.
     * @return true when the slice was handed out.
     */
    [[nodiscard]] bool reservePacketSlice(VkDeviceSize& slice) noexcept;

    /**
     * @brief Gets the mapped address of @p slice, where the caller writes its blocks at the offsets this type states.
     *
     * @param slice The slice's byte offset (see @ref reserveDrawSlice / @ref reservePacketSlice).
     * @return The host-visible address (null when nothing was reserved).
     */
    std::byte* slicePointer(VkDeviceSize slice) const noexcept;

    /**
     * @brief Answers the content set cached under the resources @p slots and @p shadow_view name, building it once.
     *
     * @param slots          One image info per texture slot, in `TextureSlot` order.
     * @param shadow_view    The map this pass resolved, or the white stand-in.
     * @param shadow_sampler The map's sampler.
     * @return The set, or `VK_NULL_HANDLE` when the pool is exhausted.
     */
    [[nodiscard]] VkDescriptorSet contentSetFor(const std::array<SampledBinding, detail::kTextureSlots>& slots,
                                                VkImageView        shadow_view,
                                                ResourceToken      shadow_view_token,
                                                VkSampler          shadow_sampler,
                                                ResourceToken      shadow_sampler_token);

    /** @brief Answers the full-screen set for one call's source and map (see @ref contentSetFor). */
    [[nodiscard]] VkDescriptorSet fullscreenSetFor(const std::array<SampledBinding, detail::kFullscreenSamplerBindings>& slots,
                                                   VkImageView        shadow_view,
                                                   ResourceToken      shadow_view_token,
                                                   VkSampler          shadow_sampler,
                                                   ResourceToken      shadow_sampler_token);

    /** @brief The per-draw set: one handle per ring generation (its only binding is the ring's draw block). */
    [[nodiscard]] VkDescriptorSet drawSetFor();

    /**
     * @brief Byte layout of one frame's packed batch records and indirect commands in the frame batch data buffer.
     */
    struct BatchFrameLayout {
        VkDeviceSize records_offset{ 0 };          ///< Byte offset of the VineDrawBlock record array.
        VkDeviceSize indexed_commands_offset{ 0 }; ///< Byte offset of the VkDrawIndexedIndirectCommand array.
        VkDeviceSize draw_commands_offset{ 0 };    ///< Byte offset of the VkDrawIndirectCommand array.
        VkDeviceSize total_bytes{ 0 };             ///< Used bytes of the frame batch data buffer.
        std::byte*   writable{ nullptr };          ///< Host-writable base for this frame (null on failure).
    };

    /**
     * @brief Opens one frame's batch data: ensures the retained batch buffer holds the frame's demand.
     *
     * @details
     * - THE HOST WRITES THE BYTES WHERE THE DESCRIPTOR READS THEM when the device offers a host-coherent
     *   device-local type (`MemoryPurpose::Stream`): the buffer is mapped in place and no copy or barrier is recorded.
     *   On a device without one, the bytes go to a host staging buffer and @ref commitBatchData copies them into the
     *   device-local destination.
     *
     * @param records_region_bytes  Bytes of the record region: the used records for a single-chunk frame, or the whole
     *                              chunk-padded region when the frame spans several dynamic-offset chunks.
     * @param indexed_command_count Indexed indirect commands this frame packs.
     * @param draw_command_count    Non-indexed indirect commands this frame packs.
     * @param layout                Receives the byte layout and writable base on success.
     * @return true when the buffers can hold the demand.
     */
    [[nodiscard]] bool beginBatchData(VkDeviceSize      records_region_bytes,
                                      std::size_t       indexed_command_count,
                                      std::size_t       draw_command_count,
                                      BatchFrameLayout& layout);

    /**
     * @brief Moves this frame's packed batch bytes into the device buffer when they were written to staging.
     *
     * @details
     * - A DIRECTLY WRITTEN DEVICE BUFFER needs nothing here: the host already wrote the bytes the descriptor reads and
     *   the previous frame completed before `beginBatchData` was called. A staged buffer is copied and given the
     *   transfer-to-read barrier.
     *
     * @param commands The frame command buffer (outside any rendering instance).
     * @param tally    Receives the copy barrier, or null.
     */
    void commitBatchData(VkCommandBuffer commands, BarrierTally* tally = nullptr) noexcept;

    /** @brief Gets the frame batch data device buffer (null when no batch data was opened). */
    VkBuffer batchDataBuffer() const noexcept;
    /** @brief Gets the generation token of @ref batchDataBuffer. */
    ResourceToken batchDataToken() const noexcept;
    /**
     * @brief Gets the dynamic-offset storage-buffer descriptor set bound to this frame's batch record buffer.
     *
     * @param chunk_bytes Descriptor range of one record chunk (at most maxStorageBufferRange); a single-chunk frame
     *                    clamps the range to the buffer capacity so it does not allocate a full chunk.
     * @return The descriptor set, or null when the batch layout/pool is unavailable.
     */
    [[nodiscard]] VkDescriptorSet batchSetFor(VkDeviceSize chunk_bytes);
    /** @brief Gets how many batch data buffer generations were created (capacity growth witness). */
    std::uint64_t batchBufferBuilds() const noexcept;
    /** @brief Gets the bytes the most recent frame wrote into its batch data buffer. */
    VkDeviceSize batchDataBytes() const noexcept;
    /** @brief Answers whether the device batch buffer is host-writable in place (no staging copy or barrier). */
    bool batchDataDirect() const noexcept;

    /** @brief Rings this scratch created, cumulative (one in a steady session). */
    std::uint64_t ringBuilds() const noexcept;
    /** @brief Descriptor sets this scratch BUILT, cumulative - a cache miss, not a draw. */
    std::uint64_t setBuilds() const noexcept;
    /** @brief Descriptor sets cached NOW. */
    std::uint64_t setsLive() const noexcept;

  private:
    struct Impl;

    std::unique_ptr<Impl> impl;
};

VN_BACKEND_VK_NS_END
