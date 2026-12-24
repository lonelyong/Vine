#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstddef>
#include <cstdint>
#include <unordered_map>

#include <volk.h>

#include <vine/String.hpp>
#include <vine/graphics/Sampler.hpp>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief The content path's device sampler cache: one `VkSampler` per distinct `Sampler` value, plus the default
 *        stand-in sampler.
 *
 * @details
 * - WHAT IT OWNS: the device samplers keyed by value (`Sampler::operator==`), the device's sampler limits the cache
 *   clamps or refuses against, the default sampler every absent slot reads with, and the `sampler_lookups` witness.
 *   The textures and stand-ins that bind these samplers stay with `ContentImages`; this unit knows none of them.
 * - WHY A HASH TABLE: the device's `maxSamplerAllocationCount` floor is 4000, and `samplerFor` runs for every textured
 *   slot and for the shadow sampler at every frame head, so a linear walk made the per-draw cost grow with the
 *   session's distinct sampler states (review 55).
 * - NO EVICTION: a cached descriptor set and an in-flight frame may still name a sampler, so a state is never evicted
 *   and the device's count is a correctness bound refused by name (see `vk-backend.md` §2.27).
 *
 * @warning Not thread-safe as an object: the content verbs are called under `ContentImages`' `ContentLock`, and
 *          @ref destroy runs only at teardown after the device has idled its queue.
 */
class VN_BACKEND_VK_API SamplerCache final
{
  private:
    /// Hash over every field `Sampler::operator==` reads, normalizing signed zero.
    struct Hash final {
        /**
         * @brief Hashes @p sampler over exactly the fields its equality reads.
         *
         * @param sampler The read state to hash.
         * @return A stable hash of the state.
         */
        std::size_t operator()(const vn::graphics::Sampler& sampler) const noexcept;
    };

  public:
    /** @brief Builds an empty sampler cache; nothing exists until @ref create. */
    SamplerCache() = default;

    /** @brief Destroys every cached sampler (see @ref destroy). */
    ~SamplerCache();

    SamplerCache(const SamplerCache&)            = delete;
    SamplerCache& operator=(const SamplerCache&) = delete;

  public:
    /**
     * @brief Starts the cache on @p device and creates the default stand-in sampler.
     *
     * @details
     * - The default sampler is created through @ref samplerFor and belongs to the cache's map, so a teardown destroys
     *   it with every other sampler.
     * - On failure nothing is left behind: the device and table are cleared and a later call starts cleanly.
     *
     * @param table  The device's entry points (borrowed; must outlive this cache).
     * @param device The logical device.
     * @return true when the default sampler exists; false when the device is null or the driver refused it.
     */
    [[nodiscard]] bool create(const VolkDeviceTable& table, VkDevice device);

    /** @brief Destroys every cached sampler and resets the limits and witnesses to their defaults (idempotent). */
    void destroy() noexcept;

    /**
     * @brief Sets the largest anisotropy factor the device honours (clamped up to 1).
     *
     * @param max_anisotropy The device's `maxSamplerAnisotropy`, or 1 when the feature is not enabled.
     */
    void setMaxAnisotropy(float max_anisotropy) noexcept;

    /**
     * @brief Sets the largest absolute LOD bias the device honours (clamped to non-negative).
     *
     * @param max_lod_bias The device's `maxSamplerLodBias`.
     */
    void setMaxSamplerLodBias(float max_lod_bias) noexcept;

    /**
     * @brief Sets how many distinct sampler states the device may hold (0 = unstated, which refuses nothing).
     *
     * @param max_samplers The device's `maxSamplerAllocationCount`.
     */
    void setMaxSamplerCount(std::uint32_t max_samplers) noexcept;

    /**
     * @brief States whether the device enabled `samplerMirrorClampToEdge`.
     *
     * @param enabled Whether the feature is enabled for this device.
     */
    void setSamplerMirrorClampToEdge(bool enabled) noexcept;

    /**
     * @brief Gets the cached `VkSampler` for @p sampler, creating it on a miss.
     *
     * @details
     * - A field that is non-finite, an inverted LOD range, an unsupported `MirrorClampToEdge` request, a state past the
     *   device's count and a refused `vkCreateSampler` all answer `VK_NULL_HANDLE` and leave the slot on its default
     *   sampler; @p why receives the reason when a caller supplied it.
     * - Requests the device can honour but not at the authored value (anisotropy, LOD bias) are CLAMPED to the device's
     *   answer, which is what `Capabilities::limits` reports.
     *
     * @param sampler The read state.
     * @param why     Receives the refusal reason, or null when the caller only needs the answer.
     * @return The cached sampler, or `VK_NULL_HANDLE` when the state was refused or no session is up.
     */
    VkSampler samplerFor(const vn::graphics::Sampler& sampler, vn::String* why = nullptr);

    /**
     * @brief Gets the default stand-in sampler created by @ref create.
     *
     * @return The sampler, or `VK_NULL_HANDLE` before @ref create or after @ref destroy.
     */
    VkSampler standIn() const noexcept;

    /**
     * @brief Gets how many @ref samplerFor calls the cache served over its lifetime.
     *
     * @return The lookup witness (reset by @ref destroy).
     */
    std::uint64_t lookups() const noexcept;

  private:
    const VolkDeviceTable* table_{ nullptr };
    VkDevice               device_{ VK_NULL_HANDLE };
    float                  max_anisotropy_{ 1.0F };
    float                  max_sampler_lod_bias_{ 2.0F };
    std::uint32_t          max_sampler_count_{ 0U };
    bool                   mirror_clamp_to_edge_{ false };
    std::unordered_map<vn::graphics::Sampler, VkSampler, Hash> samplers_{};
    VkSampler              stand_in_sampler_{ VK_NULL_HANDLE };
    std::uint64_t          lookups_{ 0U };
};

VN_BACKEND_VK_NS_END
