#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

#include <volk.h>

#include <vine/backend_vk/internal/ContentAbi.hpp>
#include <vine/backend_vk/internal/ResourceTokens.hpp>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief One resolved sampled binding: the descriptor write value plus the generation tokens of its view and sampler.
 *
 * @details
 * - The same fixed-size value builds the cache key and the `VkDescriptorImageInfo` writes, so a lookup and a write
 *   cannot rely on different resource generations. A recycled Vulkan handle carries a new token and cannot hit a
 *   stale cached set.
 */
struct SampledBinding {
    VkImageView   view{ VK_NULL_HANDLE };
    VkSampler     sampler{ VK_NULL_HANDLE };
    VkImageLayout layout{ static_cast<VkImageLayout>(0) };
    ResourceToken view_token{};
    ResourceToken sampler_token{};
};


namespace detail {

/// @brief The DEFAULT number of cached descriptor sets a frame scratch holds before it evicts a stale one.
///
/// A set is a BINDING OF RESOURCES now, not a draw: the per-draw variation is a dynamic offset, so the cache holds
/// one set per (texture set, shadow map) and a scene with hundreds of materials still fits comfortably. The capacity
/// is a parameter of `FrameScratch::create` (defaulting here) so the pool sizing and the eviction trigger have one
/// owner, and a miss at capacity evicts the least-recently-used set that was not used in the current frame
/// (backlog T69) instead of failing the draw while stale entries sit in the cache.
inline constexpr std::uint32_t kMaxCachedSets = 1024U;

/// @brief Frames a cached set survives unused before it is freed.
inline constexpr std::uint64_t kSetRetentionFrames = 600U;

/// @brief How often unused sets are swept (a frame count; sweeping every frame would be pointless work).
inline constexpr std::uint64_t kSetSweepIntervalFrames = 120U;

} // namespace detail

/**
 * @brief One frame driver's descriptor-set cache: the pool, the cached sets keyed by the resources they bind, and the
 *        per-draw ring-bound set.
 *
 * @details
 * - WHAT IT OWNS: the descriptor pool (`FREE_DESCRIPTOR_SET`), the cached content and full-screen sets (keyed by the
 *   views, samplers and shadow pair they name), the per-draw set bound to the current ring generation, and the
 *   `set_builds` / `sets_live` witnesses. The ring, its buffer and its offsets belong to `FrameScratch`; this unit
 *   receives the current ring buffer only when it has to BUILD a set.
 * - WHY IT IS SEPARATE FROM `FrameScratch` (`G1` / `G5`): the ring is a frame's uniform-constant storage; the set cache
 *   is a longer-lived binding cache over the device's layouts. Both move with the driver, but their lifetimes and
 *   eviction rules are independent - a ring replacement clears the sets because they name its old buffer, while a
 *   cached set otherwise outlives frames and is swept or evicted on its own policy.
 * - THE KEY IS THE VALUE: a `VkDescriptorImageInfo` names a view, a sampler AND the image layout it is read in, so
 *   all three are in the key; the two layouts (`content` / `fullscreen`) are different objects even for the same views,
 *   so `fullscreen` is in the key too, and the ring buffer the dynamic uniform bindings name is part of it so a set
 *   can never be returned for a different ring generation. A cached set is never evicted while it was used in the
 *   current frame: an earlier command of this command buffer may still name it.
 * - THE POOL IS SIZED FROM ONE CAPACITY (`max_cached_sets`): the cache holds at most that many cached sets plus the
 *   per-draw set. A miss at capacity evicts the least-recently-used set not used in the current frame; a frame that
 *   used every cached set reports `VK_NULL_HANDLE` (the caller skips the draw).
 *
 * @warning Not thread-safe: one driver owns one cache, on the thread that drives its frame. `create` and `destroy` are
 *          teardown/startup only; `clear` runs between frames when the ring is replaced.
 */
class VN_BACKEND_VK_API DescriptorSetCache final {
  public:
    /** @brief Builds an empty cache; nothing exists until @ref create. */
    DescriptorSetCache();

    /** @brief Destroys every cached set and the pool (see @ref destroy). */
    ~DescriptorSetCache();

    DescriptorSetCache(const DescriptorSetCache&)            = delete;
    DescriptorSetCache& operator=(const DescriptorSetCache&) = delete;

  public:
    /**
     * @brief Creates the descriptor pool and remembers the borrowed layouts.
     *
     * @details
     * - The layouts belong to `ContentPrograms` and must outlive this cache (the device destroys the frame scratch
     *   before its caches). The pool is sized from @p max_cached_sets: `max_cached_sets` cached sets plus the per-draw
     *   set, with the worst-case descriptor counts per layout.
     * - On failure nothing is left behind, so the caller may report it as the driver's frame scratch failing to come
     *   up.
     *
     * @param table            The device's entry points (borrowed).
     * @param device           The logical device.
     * @param content_layout   Set 0 layout of a content program (borrowed).
     * @param draw_layout      Set 1 layout of a content program (borrowed).
     * @param fullscreen_layout Set 0 layout of a full-screen program (borrowed).
     * @param max_cached_sets  Cached-set capacity (0 selects @ref detail::kMaxCachedSets).
     * @return true when the pool exists.
     */
    [[nodiscard]] bool create(const VolkDeviceTable& table,
                              VkDevice               device,
                              VkDescriptorSetLayout  content_layout,
                              VkDescriptorSetLayout  draw_layout,
                              VkDescriptorSetLayout  fullscreen_layout,
                              std::uint32_t          max_cached_sets = detail::kMaxCachedSets,
                              VkDescriptorSetLayout  batch_layout = VK_NULL_HANDLE);

    /** @brief Frees every cached set and destroys the pool (idempotent; resets the witnesses and frame counter). */
    void destroy() noexcept;

    /** @brief Frees every cached set and the per-draw set, keeping the pool and layouts (a ring replacement). */
    void clear() noexcept;

    /**
     * @brief Advances the cache's frame stamp and runs the periodic sweep of unused sets.
     *
     * Called once per frame, before any set lookup; a set used in this frame carries this stamp and is never evicted
     * by another lookup of the same frame.
     */
    void beginFrame() noexcept;

    /**
     * @brief Gets the content set cached under @p slots, @p shadow_view and @p shadow_sampler, building it once.
     *
     * @param slots          One image info per texture slot, in `TextureSlot` order.
     * @param shadow_view    The map this pass resolved, or the white stand-in.
     * @param shadow_sampler The map's sampler.
     * @param ring_buffer    The uniform ring buffer the set's dynamic buffer bindings name.
     * @return The set, or `VK_NULL_HANDLE` when the pool cannot serve a new set this frame.
     */
    [[nodiscard]] VkDescriptorSet contentSetFor(const std::array<SampledBinding, detail::kTextureSlots>& slots,
                                                VkImageView        shadow_view,
                                                ResourceToken      shadow_view_token,
                                                VkSampler          shadow_sampler,
                                                ResourceToken      shadow_sampler_token,
                                                VkBuffer           ring_buffer,
                                                ResourceToken      ring_token);

    /**
     * @brief Gets the full-screen set cached under the same resources, building it once.
     *
     * @param slots          One image info per full-screen sampler binding.
     * @param shadow_view    The map this pass resolved, or the white stand-in.
     * @param shadow_sampler The map's sampler.
     * @param ring_buffer    The uniform ring buffer the set's dynamic buffer bindings name.
     * @return The set, or `VK_NULL_HANDLE` when the pool cannot serve a new set this frame.
     */
    [[nodiscard]] VkDescriptorSet fullscreenSetFor(const std::array<SampledBinding, detail::kFullscreenSamplerBindings>& slots,
                                                   VkImageView        shadow_view,
                                                   ResourceToken      shadow_view_token,
                                                   VkSampler          shadow_sampler,
                                                   ResourceToken      shadow_sampler_token,
                                                   VkBuffer           ring_buffer,
                                                   ResourceToken      ring_token);

    /**
     * @brief Gets the per-draw set bound to @p ring_buffer, building it once per ring generation.
     *
     * @param ring_buffer The uniform ring buffer the set's dynamic draw binding names.
     * @return The set, or `VK_NULL_HANDLE` when the pool cannot serve it.
     */
    [[nodiscard]] VkDescriptorSet drawSetFor(VkBuffer ring_buffer, ResourceToken ring_token);

    /**
     * @brief Gets the dynamic storage-buffer set bound to @p record_buffer (one dynamic binding at binding 0).
     *
     * @param record_buffer The frame batch data buffer.
     * @param record_token  Generation token of @p record_buffer.
     * @param range         Descriptor range of one dynamic-offset chunk (at most `maxStorageBufferRange`).
     * @return The set, or `VK_NULL_HANDLE` when the batch layout or pool is unavailable.
     */
    [[nodiscard]] VkDescriptorSet batchSetFor(VkBuffer record_buffer, ResourceToken record_token, VkDeviceSize range);

    /** @brief Frees the cached batch draw-record set (the batch data buffer it names is being replaced). */
    void clearBatchSet() noexcept;

    /** @brief Descriptor sets this cache BUILT, cumulative (a cache miss, not a draw). */
    std::uint64_t setBuilds() const noexcept;

    /** @brief Descriptor sets cached NOW (the cached sets plus the per-draw set). */
    std::uint64_t setsLive() const noexcept;

  private:
    struct Impl;

    std::unique_ptr<Impl> impl;
};

VN_BACKEND_VK_NS_END
