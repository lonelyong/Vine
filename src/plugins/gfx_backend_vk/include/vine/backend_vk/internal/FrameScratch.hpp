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

VN_BACKEND_VK_NS_BEGIN

namespace detail {

/// @brief The ring's first capacity (256 KiB of constants): a small frame's slices fit without a rebuild, while a
///        frame that knows it needs more grows the ring to its own draw and packet counts at beginFrame.
inline constexpr VkDeviceSize kInitialRingBytes = 256U * 1024U;

} // namespace detail

/**
 * @brief The per-frame scratch ONE FRAME DRIVER owns: the uniform ring its draws write their constants into, and the
 *        descriptor-set cache (pool included) those draws bind.
 *
 * @details
 * - WHY THIS IS NOT THE DEVICE'S. A ring is a frame's scratch: `beginFrame()` hands out slices from the beginning
 *   again, and a frame that knows how many draw and packet slices it needs states them at `beginFrame` - the ring
 *   grows to them BEFORE the frame records anything, so a heavy frame is complete on its first frame. A frame that did not fit (its
 *   count was not stated or was short) records nothing more and grows the ring BEFORE the next frame (growing inside a
 *   frame would destroy a buffer the command buffer being recorded already names). Two drivers with one ring would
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
 *   writes the ABI's blocks there; this type states the layout's OFFSETS (material/draw and lights/shadow) because
 *   they follow the device's `minUniformBufferOffsetAlignment`, not because it knows what the blocks mean.
 * - TWO SLICE SCOPES, ONE OWNER EACH (`G1` / `G10`): a DRAW slice (material + draw block) is written per DrawItem,
 *   while a PACKET slice (lights + shadow block) is written ONCE per DrawPacket and shared by every command that
 *   packet records. A packet's light and shadow blocks are packet facts, so copying them into every draw's slice was
 *   work with no new meaning; a content packet reserves one packet slice plus one draw slice per command, and a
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
                              std::uint32_t          uniform_alignment,
                              VkDescriptorSetLayout  content_set_layout,
                              VkDescriptorSetLayout  draw_set_layout,
                              VkDescriptorSetLayout  fullscreen_set_layout,
                              std::uint32_t          max_cached_sets = detail::kMaxCachedSets);

    /** @brief Destroys every object this scratch owns (idempotent; safe before @ref create). */
    void destroy() noexcept;

    /** @brief Answers whether the pool and the ring are up. */
    bool ready() const noexcept;

    /**
     * @brief Opens one frame's scratch: the slices start at the beginning, and the ring is sized for the frame.
     *
     * @details
     * - THE PREVIOUS FRAME IS DONE: this driver submits and waits inside its frame call, so when this runs nothing
     *   recorded against the ring is still reading it.
     * - A RING THAT RAN OUT LAST FRAME IS GROWN HERE, between frames, because growing destroys a buffer and doing
     *   that while recording would pull the buffer out from under the command buffer being built.
     * - @p draw_slices / @p packet_slices ARE THE FRAME'S OWN COUNTS when its drawer already knows them - one draw
     *   slice per content DrawItem (`drawItemsOf` of a scene packet) and one packet slice per DrawPacket (a
     *   full-screen packet needs no draw slice): the ring is grown to them HERE, before anything records, so the
     *   frame never discovers the shortage draw by draw and skips the rest of its picture.
     *
     * @param draw_slices   Draw slices this frame will reserve (one per content DrawItem).
     * @param packet_slices Packet slices this frame will reserve (one per DrawPacket).
     */
    void beginFrame(std::size_t draw_slices = 0, std::size_t packet_slices = 0);

    /** @brief Byte offset of the draw block inside a draw slice (material starts at 0). */
    VkDeviceSize drawOffset() const noexcept;
    /** @brief Byte offset of the shadow block inside a packet slice (lights start at 0). */
    VkDeviceSize shadowOffset() const noexcept;
    /** @brief Bytes one draw slice spans: material and draw block, rounded up to the uniform offset alignment. */
    VkDeviceSize drawSliceSize() const noexcept;
    /** @brief Bytes one packet slice spans: lights and shadow block, rounded up to the uniform offset alignment. */
    VkDeviceSize packetSliceSize() const noexcept;

    /**
     * @brief Hands out the next DRAW slice of the frame's ring (material + draw block).
     *
     * @details
     * - A FULL RING DOES NOT GROW IN PLACE: the demand is remembered and this answers false, so the caller skips that
     *   draw; @ref beginFrame grows to the demand before the next frame records anything.
     *
     * @param slice Receives the slice's byte offset.
     * @return true when the slice was handed out.
     */
    [[nodiscard]] bool reserveDrawSlice(VkDeviceSize& slice) noexcept;

    /**
     * @brief Hands out the next PACKET slice of the frame's ring (lights + shadow block).
     *
     * @details
     * - The same grow-between-frames rule as @ref reserveDrawSlice.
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
    [[nodiscard]] VkDescriptorSet contentSetFor(const std::array<VkDescriptorImageInfo, detail::kTextureSlots>& slots,
                                                VkImageView                                               shadow_view,
                                                VkSampler                                                 shadow_sampler);

    /** @brief Answers the full-screen set for one call's source and map (see @ref contentSetFor). */
    [[nodiscard]] VkDescriptorSet fullscreenSetFor(const std::array<VkDescriptorImageInfo, detail::kFullscreenSamplerBindings>& slots,
                                                   VkImageView                                                   shadow_view,
                                                   VkSampler                                                     shadow_sampler);

    /** @brief The per-draw set: one handle per ring generation (its only binding is the ring's draw block). */
    [[nodiscard]] VkDescriptorSet drawSetFor();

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
