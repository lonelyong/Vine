#include <vine/backend_vk/internal/DescriptorSetCache.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

#include <volk.h>

#include <vine/backend_vk/internal/BarrierPlan.hpp>

#include <vine/graphics/DrawAbi.hpp>
#include <vine/graphics/LightAbi.hpp>
#include <vine/graphics/MaterialAbi.hpp>
#include <vine/graphics/ShaderAbi.hpp>

VN_BACKEND_VK_NS_BEGIN

struct DescriptorSetCache::Impl {
    const VolkDeviceTable* table{ nullptr };
    VkDevice               device{ VK_NULL_HANDLE };
    VkDescriptorSetLayout  content_layout{ VK_NULL_HANDLE };
    VkDescriptorSetLayout  draw_layout{ VK_NULL_HANDLE };
    VkDescriptorSetLayout  fullscreen_layout{ VK_NULL_HANDLE };
    VkDescriptorSetLayout  batch_layout{ VK_NULL_HANDLE };
    /// The pool the set cache allocates from: freed PER ENTRY, because a cached set outlives the frame that built it.
    VkDescriptorPool descriptor_pool{ VK_NULL_HANDLE };

    /** @brief The larger of the two ABIs' sampler spans: the cache key holds either set's bindings (see keyOf). */
    static constexpr std::size_t kSetSlots = std::max<std::size_t>(detail::kTextureSlots, detail::kFullscreenSamplerBindings);

    /**
     * @brief A cached descriptor set: what it BINDS, and when it was last used.
     *
     * @details
     * - A SET IS A BINDING OF RESOURCES, NOT OF A DRAW: with the constants bound through dynamic offsets, a content
     *   set depends only on the five texture VIEWS, the five texture SAMPLERS they are read with, and the shadow map's
     *   view and sampler; a full-screen set on the source's views and the same shadow pair. Both are stable across draws AND
     *   frames, which is what makes them cacheable at all (they used to be allocated per draw, per frame).
     * - THE SAMPLERS ARE PART OF THE KEY because they are part of the VALUE. A `VkDescriptorImageInfo` names a view AND
     *   a sampler (`vkUpdateDescriptorSets` writes a combined image sampler), and two materials may read ONE texture
     *   through two authored samplers (`Material::setTexture(slot, texture, sampler)`): a key that stopped at the view
     *   served the first material's sampler to the second, which is silent wrongness rather than a cache miss (`G4`:
     *   a key must name everything the cached value depends on).
     * - `fullscreen` is part of the key because the two layouts are different objects even when they name the same views.
     */
    struct SetKey {
        bool                                     fullscreen{ false };
        std::array<VkImageView, kSetSlots>       views{};
        std::array<VkSampler, kSetSlots>         samplers{};
        std::array<VkImageLayout, kSetSlots>     layouts{};
        VkImageView                              shadow{ VK_NULL_HANDLE };
        VkSampler                                shadow_sampler{ VK_NULL_HANDLE };
        VkBuffer                                 ring_buffer{ VK_NULL_HANDLE };
        std::array<ResourceToken, kSetSlots>     view_tokens{};
        std::array<ResourceToken, kSetSlots>     sampler_tokens{};
        ResourceToken                            shadow_view_token{};
        ResourceToken                            shadow_sampler_token{};
        ResourceToken                            ring_token{};

        bool operator==(const SetKey& other) const noexcept
        {
            return fullscreen == other.fullscreen && views == other.views && samplers == other.samplers &&
                   layouts == other.layouts && shadow == other.shadow && shadow_sampler == other.shadow_sampler &&
                   ring_buffer == other.ring_buffer && view_tokens == other.view_tokens &&
                   sampler_tokens == other.sampler_tokens && shadow_view_token == other.shadow_view_token &&
                   shadow_sampler_token == other.shadow_sampler_token && ring_token == other.ring_token;
        }
    };

    /// @brief Hashes a SetKey over exactly the fields its equality reads: the per-draw lookup is a hash
    ///        probe, not a tree walk comparing up to thirteen handles.
    struct SetKeyHash {
        std::size_t operator()(const SetKey& key) const noexcept
        {
            std::size_t hash = 0;
            const auto  mix  = [&hash](const std::uint64_t value) noexcept {
                hash ^= static_cast<std::size_t>(value) + 0x9e3779b97f4a7c15ULL + (hash << 6U) + (hash >> 2U);
            };
            mix(key.fullscreen ? 1U : 0U);
            for (const VkImageView view : key.views) {
                mix(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(view)));
            }
            for (const VkSampler sampler : key.samplers) {
                mix(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(sampler)));
            }
            for (const VkImageLayout layout : key.layouts) {
                mix(static_cast<std::uint64_t>(layout));
            }
            mix(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(key.shadow)));
            mix(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(key.shadow_sampler)));
            mix(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(key.ring_buffer)));
            for (const ResourceToken token : key.view_tokens) {
                mix(token.value);
            }
            for (const ResourceToken token : key.sampler_tokens) {
                mix(token.value);
            }
            mix(key.shadow_view_token.value);
            mix(key.shadow_sampler_token.value);
            mix(key.ring_token.value);
            return hash;
        }
    };

    struct SetEntry {
        VkDescriptorSet set{ VK_NULL_HANDLE };
        std::uint64_t   last_frame{ 0 };
    };

    std::unordered_map<SetKey, SetEntry, SetKeyHash> sets;
    /// Cached-set capacity (see create): one owner for the pool sizing and the eviction trigger.
    std::uint32_t max_cached_sets{ detail::kMaxCachedSets };
    /// The per-draw set: its only binding is the ring's draw block, so ONE handle serves every draw of a generation.
    VkDescriptorSet draw_set{ VK_NULL_HANDLE };
    VkBuffer        draw_ring_buffer{ VK_NULL_HANDLE };
    ResourceToken   draw_ring_token{};
    /// The batch draw-record set: one storage-buffer binding per frame batch data buffer generation/range.
    VkDescriptorSet batch_set{ VK_NULL_HANDLE };
    VkBuffer        batch_buffer{ VK_NULL_HANDLE };
    VkDeviceSize    batch_range{ 0 };
    ResourceToken   batch_token{};
    /// Frames this cache has begun - the stamp a cached set is evicted by.
    std::uint64_t frame_index{ 0 };
    std::uint64_t set_builds_{ 0 };

    /**
     * @brief Allocates one descriptor set from @p layout.
     *
     * @param layout The set layout the set must agree with.
     * @return The set, or `VK_NULL_HANDLE` when the pool is exhausted.
     */
    VkDescriptorSet allocateSet(VkDescriptorSetLayout layout) const
    {
        VkDescriptorSetAllocateInfo allocate{};
        allocate.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        allocate.descriptorPool     = descriptor_pool;
        allocate.descriptorSetCount = 1U;
        allocate.pSetLayouts        = &layout;

        VkDescriptorSet set = VK_NULL_HANDLE;
        if (table->vkAllocateDescriptorSets(device, &allocate, &set) != VK_SUCCESS) {
            return VK_NULL_HANDLE;
        }
        return set;
    }

    /**
     * @brief Writes the engine's shadow pair into @p set: the map at binding 7 and its block at binding 8.
     *
     * @details
     * - ONE SPELLING FOR BOTH SETS: a content set and a full-screen set state the same two bindings (the engine's
     *   programs declare them unconditionally), and spelling the pair twice is how the full-screen half once kept a
     *   white stand-in while the content half had the map (see .ai/bugs/vk-screen-pass-shaded-without-the-map.md).
     * - The CALLER decides which map: the pass' resolved one, or the white stand-in for "no shadow reaches this
     *   pass" (see buildShadowBlock).
     *
     * @param set   The set to write into (allocated from a layout that declares both bindings).
     * @param map   The map's image info: its sampler, view and the SHADER_READ_ONLY layout.
     * @param block The `VineShadowBlock`'s buffer range.
     */
    void writeShadowPair(VkDescriptorSet set, const VkDescriptorImageInfo& map, const VkDescriptorBufferInfo& block) const
    {
        VkWriteDescriptorSet writes[2]{};
        writes[0].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet          = set;
        writes[0].dstBinding      = detail::kShadowMapBinding;
        writes[0].descriptorCount = 1U;
        writes[0].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[0].pImageInfo      = &map;
        writes[1].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet          = set;
        writes[1].dstBinding      = detail::kShadowBlockBinding;
        writes[1].descriptorCount = 1U;
        writes[1].descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        writes[1].pBufferInfo     = &block;
        table->vkUpdateDescriptorSets(device, 2U, writes, 0U, nullptr);
    }

    /**
     * @brief Builds a content set: material at 0, the five slots at 1-5, lights at 6, the shadow pair at 7/8.
     *
     * @details
     * - EVERY UNIFORM BINDING IS `..._DYNAMIC` AND NAMES THE RING AT OFFSET 0: the draw's slice arrives as a dynamic
     *   offset at bind time (see record), which is what lets ONE set serve every draw that names the same resources.
     * - THE SHADOW ABI (see kShadowMapBinding): the engine's forward programs declare both, so every content set binds
     *   them - the map the pass samples, or the white stand-in when it samples none (see buildShadowBlock).
     *
     * @param slots          One image info per texture slot, in `TextureSlot` order.
     * @param shadow_view    The map this pass resolved, or the white stand-in.
     * @param shadow_sampler The map's sampler (the shadow pair's, not the material slots').
     * @param ring_buffer    The uniform ring buffer the set's dynamic bindings name.
     * @return The set, or `VK_NULL_HANDLE`.
     */
    VkDescriptorSet buildContentSet(const std::array<VkDescriptorImageInfo, detail::kTextureSlots>& slots,
                                                  const VkImageView                                        shadow_view,
                                                  const VkSampler                                          shadow_sampler,
                                                  const VkBuffer                                           ring_buffer) const
    {
        const VkDescriptorSet set = allocateSet(content_layout);
        if (set == VK_NULL_HANDLE) {
            return set;
        }

        VkDescriptorBufferInfo material_info{};
        material_info.buffer = ring_buffer;
        material_info.offset = 0U;
        material_info.range  = sizeof(vn::graphics::VineMaterialBlock);

        VkDescriptorBufferInfo lights_info{};
        lights_info.buffer = ring_buffer;
        lights_info.offset = 0U;
        lights_info.range  = sizeof(vn::graphics::VineLightsBlock);

        VkDescriptorImageInfo shadow_map{};
        shadow_map.sampler     = shadow_sampler;
        shadow_map.imageView   = shadow_view;
        // THE SHADOW PAIR STATES THE TABLE'S SAMPLED ROW (see BarrierPlan): the pass moved the picture there through the
        // same row, so the descriptor and the barrier cannot disagree.
        shadow_map.imageLayout = stateOf(ImageLayout::ShaderReadOnly).layout;

        VkDescriptorBufferInfo shadow_info{};
        shadow_info.buffer = ring_buffer;
        shadow_info.offset = 0U;
        shadow_info.range  = sizeof(vn::graphics::VineShadowBlock);

        VkWriteDescriptorSet writes[3]{};
        writes[0].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet          = set;
        writes[0].dstBinding      = detail::kMaterialBinding;
        writes[0].descriptorCount = 1U;
        writes[0].descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        writes[0].pBufferInfo     = &material_info;
        writes[1].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet          = set;
        writes[1].dstBinding      = detail::kTextureBindingBase;
        writes[1].descriptorCount = detail::kTextureSlots;
        writes[1].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[1].pImageInfo      = slots.data();
        writes[2].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[2].dstSet          = set;
        writes[2].dstBinding      = detail::kLightsBinding;
        writes[2].descriptorCount = 1U;
        writes[2].descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        writes[2].pBufferInfo     = &lights_info;
        table->vkUpdateDescriptorSets(device, 3U, writes, 0U, nullptr);
        writeShadowPair(set, shadow_map, shadow_info);
        return set;
    }

    /**
     * @brief Builds the per-draw set: the ring's draw block at binding 0, as a DYNAMIC uniform.
     *
     * @param ring_buffer The uniform ring buffer the set's dynamic binding names.
     * @return The set, or `VK_NULL_HANDLE`.
     */
    VkDescriptorSet buildDrawSet(const VkBuffer ring_buffer) const
    {
        const VkDescriptorSet set = allocateSet(draw_layout);
        if (set == VK_NULL_HANDLE) {
            return set;
        }

        VkDescriptorBufferInfo draw_info{};
        draw_info.buffer = ring_buffer;
        draw_info.offset = 0U;
        draw_info.range  = sizeof(vn::graphics::VineDrawBlock);

        VkWriteDescriptorSet write{};
        write.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet          = set;
        write.dstBinding      = detail::kDrawBinding;
        write.descriptorCount = 1U;
        write.descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        write.pBufferInfo     = &draw_info;
        table->vkUpdateDescriptorSets(device, 1U, &write, 0U, nullptr);
        return set;
    }

    VkDescriptorSet buildBatchSet(const VkBuffer record_buffer, const VkDeviceSize range) const
    {
        if (batch_layout == VK_NULL_HANDLE || record_buffer == VK_NULL_HANDLE || range == 0U) {
            return VK_NULL_HANDLE;
        }
        const VkDescriptorSet set = allocateSet(batch_layout);
        if (set == VK_NULL_HANDLE) {
            return set;
        }
        VkDescriptorBufferInfo record_info{};
        record_info.buffer = record_buffer;
        record_info.offset = 0U;
        record_info.range  = range;
        VkWriteDescriptorSet write{};
        write.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet          = set;
        write.dstBinding      = detail::kDrawBinding;
        write.descriptorCount = 1U;
        write.descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
        write.pBufferInfo     = &record_info;
        table->vkUpdateDescriptorSets(device, 1U, &write, 0U, nullptr);
        return set;
    }

    /**
     * @brief Builds a full-screen set: the source's attachments at 0..4, the lights at 6, the shadow pair at 7/8.
     *
     * @details
     * - Same two rules as the content set: every uniform binding is DYNAMIC and names the ring at offset 0, and the
     *   set is cached by the IMAGES it names - so a pass that samples the same source and map reuses one set across
     *   draws and frames.
     *
     * @param slots          One image info per source binding (absent ones carry the stand-in), in binding order.
     * @param shadow_view    The map this pass resolved, or the white stand-in.
     * @param shadow_sampler The map's sampler.
     * @param ring_buffer    The uniform ring buffer the set's dynamic bindings name.
     * @return The set, or `VK_NULL_HANDLE`.
     */
    VkDescriptorSet buildFullscreenSet(const std::array<VkDescriptorImageInfo, detail::kFullscreenSamplerBindings>& slots,
                                                     const VkImageView                                                         shadow_view,
                                                     const VkSampler                                                           shadow_sampler,
                                                     const VkBuffer                                                            ring_buffer) const
    {
        const VkDescriptorSet set = allocateSet(fullscreen_layout);
        if (set == VK_NULL_HANDLE) {
            return set;
        }

        VkDescriptorBufferInfo lights_info{};
        lights_info.buffer = ring_buffer;
        lights_info.offset = 0U;
        lights_info.range  = sizeof(vn::graphics::VineLightsBlock);

        VkDescriptorImageInfo shadow_map{};
        shadow_map.sampler     = shadow_sampler;
        shadow_map.imageView   = shadow_view;
        // THE SAME SAMPLED ROW as the content set (see buildContentSet and BarrierPlan).
        shadow_map.imageLayout = stateOf(ImageLayout::ShaderReadOnly).layout;

        VkDescriptorBufferInfo shadow_info{};
        shadow_info.buffer = ring_buffer;
        shadow_info.offset = 0U;
        shadow_info.range  = sizeof(vn::graphics::VineShadowBlock);

        VkWriteDescriptorSet writes[2]{};
        writes[0].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet          = set;
        writes[0].dstBinding      = detail::kFullscreenSamplerBindingBase;
        writes[0].descriptorCount = detail::kFullscreenSamplerBindings;
        writes[0].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[0].pImageInfo      = slots.data();
        writes[1].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet          = set;
        writes[1].dstBinding      = detail::kLightsBinding;
        writes[1].descriptorCount = 1U;
        writes[1].descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        writes[1].pBufferInfo     = &lights_info;
        table->vkUpdateDescriptorSets(device, 2U, writes, 0U, nullptr);
        writeShadowPair(set, shadow_map, shadow_info);
        return set;
    }

    /** @brief Frees every cached set (the ring they name is going away, or the pool is being rebuilt). */
    void clearSets() noexcept
    {
        for (auto& [key, entry] : sets) {
            (void)key;
            freeSet(entry.set);
        }
        sets.clear();
        freeSet(draw_set);
        draw_ring_buffer = VK_NULL_HANDLE;
        draw_ring_token  = {};
        freeSet(batch_set);
        batch_buffer = VK_NULL_HANDLE;
        batch_token  = {};
        batch_range  = 0U;
    }

    /** @brief Frees sets nobody has used for kSetRetentionFrames (see beginFrame). */
    void sweepSets() noexcept
    {
        for (auto entry = sets.begin(); entry != sets.end();) {
            if (entry->second.last_frame + detail::kSetRetentionFrames < frame_index) {
                freeSet(entry->second.set);
                entry = sets.erase(entry);
            }
            else {
                ++entry;
            }
        }
    }

    /**
     * @brief Frees the least-recently-used cached set that was NOT used in the current frame.
     *
     * @details
     * - A SET NAMED BY AN EARLIER COMMAND OF THIS FRAME'S COMMAND BUFFER MUST STAY ALIVE until the frame is submitted:
     *   freeing and reallocating it for a later draw would change what the earlier recorded command binds. So only
     *   entries with `last_frame < frame_index` are candidates; a frame that used every cached set cannot evict and
     *   the caller reports the pool exhausted as before.
     *
     * @return true when one stale set was freed, false when every cached set was used this frame.
     */
    bool evictOneStaleSet() noexcept
    {
        auto victim = sets.end();
        for (auto entry = sets.begin(); entry != sets.end(); ++entry) {
            if (entry->second.last_frame >= frame_index) {
                continue;
            }
            if (victim == sets.end() || entry->second.last_frame < victim->second.last_frame) {
                victim = entry;
            }
        }
        if (victim == sets.end()) {
            return false;
        }
        freeSet(victim->second.set);
        sets.erase(victim);
        return true;
    }

    /** @brief Frees one set if it exists (a no-op before a pool does). */
    void freeSet(VkDescriptorSet& set) noexcept
    {
        if (set != VK_NULL_HANDLE && descriptor_pool != VK_NULL_HANDLE && table != nullptr) {
            (void)table->vkFreeDescriptorSets(device, descriptor_pool, 1U, &set);
        }
        set = VK_NULL_HANDLE;
    }

    /** @brief The key a set is cached under (see SetKey). */
    template <std::size_t N>
    static SetKey keyOf(const bool                                        fullscreen,
                        const std::array<SampledBinding, N>&              slots,
                        const VkImageView                                 shadow,
                        const ResourceToken                               shadow_view_token,
                        const VkSampler                                   shadow_sampler,
                        const ResourceToken                               shadow_sampler_token,
                        const VkBuffer                                    ring_buffer,
                        const ResourceToken                               ring_token) noexcept
    {
        static_assert(N <= kSetSlots, "a cached set cannot hold more sampler bindings than SetKey");
        SetKey key;
        key.fullscreen = fullscreen;
        for (std::size_t slot = 0; slot < N; ++slot) {
            key.views[slot]          = slots[slot].view;
            key.samplers[slot]       = slots[slot].sampler;
            key.layouts[slot]        = slots[slot].layout;
            key.view_tokens[slot]    = slots[slot].view_token;
            key.sampler_tokens[slot] = slots[slot].sampler_token;
        }
        key.shadow                = shadow;
        key.shadow_sampler        = shadow_sampler;
        key.ring_buffer           = ring_buffer;
        key.shadow_view_token     = shadow_view_token;
        key.shadow_sampler_token  = shadow_sampler_token;
        key.ring_token            = ring_token;
        return key;
    }

    template <std::size_t N>
    static std::array<VkDescriptorImageInfo, N> imageInfos(const std::array<SampledBinding, N>& slots) noexcept
    {
        std::array<VkDescriptorImageInfo, N> out{};
        for (std::size_t index = 0; index < N; ++index) {
            out[index].sampler     = slots[index].sampler;
            out[index].imageView   = slots[index].view;
            out[index].imageLayout = slots[index].layout;
        }
        return out;
    }

    /** @brief Answers the set cached under @p key, building it once (see SetKey). */
    template <typename Build>
    VkDescriptorSet cachedSet(const SetKey& key, Build&& build)
    {
        const auto found = sets.find(key);
        if (found != sets.end()) {
            found->second.last_frame = frame_index;
            return found->second.set;
        }
        // EVICTION ON PRESSURE (/ T69): the pool holds max_cached_sets cached sets plus the draw set, so a
        // miss at capacity frees the least-recently-used set not used in this frame before building the new one.
        if (sets.size() >= max_cached_sets && !evictOneStaleSet()) {
            return VK_NULL_HANDLE;
        }
        const VkDescriptorSet set = build();
        if (set == VK_NULL_HANDLE) {
            return set;
        }
        sets.emplace(key, SetEntry{ set, frame_index });
        ++set_builds_;
        return set;
    }
};

DescriptorSetCache::DescriptorSetCache()
  : impl(std::make_unique<Impl>())
{
}

DescriptorSetCache::~DescriptorSetCache()
{
    destroy();
}

bool DescriptorSetCache::create(const VolkDeviceTable& table,
                                const VkDevice         device,
                                const VkDescriptorSetLayout content_layout,
                                const VkDescriptorSetLayout draw_layout,
                                const VkDescriptorSetLayout fullscreen_layout,
                                const std::uint32_t         max_cached_sets,
                                const VkDescriptorSetLayout batch_layout)
{
    destroy();
    if (device == VK_NULL_HANDLE || content_layout == VK_NULL_HANDLE || draw_layout == VK_NULL_HANDLE ||
        fullscreen_layout == VK_NULL_HANDLE) {
        return false;
    }

    impl->table             = &table;
    impl->device            = device;
    impl->content_layout    = content_layout;
    impl->draw_layout       = draw_layout;
    impl->fullscreen_layout = fullscreen_layout;
    impl->batch_layout      = batch_layout;
    impl->max_cached_sets   = max_cached_sets != 0U ? max_cached_sets : detail::kMaxCachedSets;
    impl->sets.reserve(impl->max_cached_sets);

    // ONE POOL FOR THE SET CACHE (see Impl::sets): a set is a BINDING OF RESOURCES, so the pool holds one per
    // (texture set, shadow map) instead of one per draw - and it is freed PER ENTRY (FREE_DESCRIPTOR_SET) rather than
    // reset every frame, because a cached set has to outlive the frame that built it. The pool is sized from the same
    // capacity the eviction trigger reads.
    VkDescriptorPoolSize pool_sizes[3]{};
    pool_sizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    // material, lights and the shadow block per content set; the draw block per draw set; lights and the shadow block
    // per full-screen set - four is the worst case per cached set.
    pool_sizes[0].descriptorCount = impl->max_cached_sets * 4U;
    pool_sizes[1].type            = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    // the larger of the material and full-screen sampler spans + the shadow map, per cached set.
    pool_sizes[1].descriptorCount = impl->max_cached_sets * 2U * static_cast<std::uint32_t>(Impl::kSetSlots + 1U);
    pool_sizes[2].type            = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
    pool_sizes[2].descriptorCount = 1U;

    VkDescriptorPoolCreateInfo pool_info{};
    pool_info.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_info.flags         = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    // TWO MORE SETS THAN THE CACHE HOLDS: the ring's draw set and the batch record set, so a full cache plus both
    // must still fit or the last cached set would fail to allocate.
    pool_info.maxSets       = impl->max_cached_sets + 2U;
    pool_info.poolSizeCount = 3U;
    pool_info.pPoolSizes    = pool_sizes;
    if (impl->table->vkCreateDescriptorPool(impl->device, &pool_info, nullptr, &impl->descriptor_pool) != VK_SUCCESS) {
        destroy();
        return false;
    }
    return true;
}

void DescriptorSetCache::destroy() noexcept
{
    if (!impl) {
        return;
    }
    impl->clearSets();
    if (impl->descriptor_pool != VK_NULL_HANDLE && impl->device != VK_NULL_HANDLE && impl->table != nullptr) {
        impl->table->vkDestroyDescriptorPool(impl->device, impl->descriptor_pool, nullptr);
    }
    impl->descriptor_pool = VK_NULL_HANDLE;
    impl->table           = nullptr;
    impl->device          = VK_NULL_HANDLE;
    impl->content_layout    = VK_NULL_HANDLE;
    impl->draw_layout       = VK_NULL_HANDLE;
    impl->fullscreen_layout = VK_NULL_HANDLE;
    impl->batch_layout      = VK_NULL_HANDLE;
    impl->max_cached_sets   = detail::kMaxCachedSets;
    impl->frame_index       = 0;
    impl->set_builds_       = 0;
}

void DescriptorSetCache::clear() noexcept
{
    impl->clearSets();
}

void DescriptorSetCache::beginFrame() noexcept
{
    ++impl->frame_index;
    if (impl->frame_index % detail::kSetSweepIntervalFrames == 0U) {
        impl->sweepSets();
    }
}

VkDescriptorSet DescriptorSetCache::contentSetFor(const std::array<SampledBinding, detail::kTextureSlots>& slots,
                                                  const VkImageView                                     shadow_view,
                                                  const ResourceToken                                   shadow_view_token,
                                                  const VkSampler                                       shadow_sampler,
                                                  const ResourceToken                                   shadow_sampler_token,
                                                  const VkBuffer                                        ring_buffer,
                                                  const ResourceToken                                   ring_token)
{
    const auto infos = Impl::imageInfos(slots);
    return impl->cachedSet(Impl::keyOf(false, slots, shadow_view, shadow_view_token, shadow_sampler, shadow_sampler_token, ring_buffer, ring_token),
                           [&] { return impl->buildContentSet(infos, shadow_view, shadow_sampler, ring_buffer); });
}

VkDescriptorSet DescriptorSetCache::fullscreenSetFor(const std::array<SampledBinding, detail::kFullscreenSamplerBindings>& slots,
                                                     const VkImageView        shadow_view,
                                                     const ResourceToken      shadow_view_token,
                                                     const VkSampler          shadow_sampler,
                                                     const ResourceToken      shadow_sampler_token,
                                                     const VkBuffer           ring_buffer,
                                                     const ResourceToken      ring_token)
{
    const auto infos = Impl::imageInfos(slots);
    return impl->cachedSet(Impl::keyOf(true, slots, shadow_view, shadow_view_token, shadow_sampler, shadow_sampler_token, ring_buffer, ring_token),
                           [&] { return impl->buildFullscreenSet(infos, shadow_view, shadow_sampler, ring_buffer); });
}

VkDescriptorSet DescriptorSetCache::drawSetFor(const VkBuffer ring_buffer, const ResourceToken ring_token)
{
    if (impl->draw_set != VK_NULL_HANDLE &&
        (impl->draw_ring_buffer != ring_buffer || impl->draw_ring_token != ring_token)) {
        impl->freeSet(impl->draw_set);
        impl->draw_ring_buffer = VK_NULL_HANDLE;
        impl->draw_ring_token  = {};
    }
    if (impl->draw_set == VK_NULL_HANDLE) {
        impl->draw_set = impl->buildDrawSet(ring_buffer);
        if (impl->draw_set != VK_NULL_HANDLE) {
            impl->draw_ring_buffer = ring_buffer;
            impl->draw_ring_token  = ring_token;
            ++impl->set_builds_;
        }
    }
    return impl->draw_set;
}

void DescriptorSetCache::clearBatchSet() noexcept
{
    impl->freeSet(impl->batch_set);
    impl->batch_buffer = VK_NULL_HANDLE;
    impl->batch_token  = {};
    impl->batch_range  = 0U;
}

VkDescriptorSet DescriptorSetCache::batchSetFor(const VkBuffer record_buffer, const ResourceToken record_token, const VkDeviceSize range)
{
    if (impl->batch_set != VK_NULL_HANDLE &&
        (impl->batch_buffer != record_buffer || impl->batch_token != record_token || impl->batch_range != range)) {
        impl->freeSet(impl->batch_set);
        impl->batch_buffer = VK_NULL_HANDLE;
        impl->batch_token  = {};
        impl->batch_range  = 0U;
    }
    if (impl->batch_set == VK_NULL_HANDLE) {
        impl->batch_set = impl->buildBatchSet(record_buffer, range);
        if (impl->batch_set != VK_NULL_HANDLE) {
            impl->batch_buffer = record_buffer;
            impl->batch_token  = record_token;
            impl->batch_range  = range;
            ++impl->set_builds_;
        }
    }
    return impl->batch_set;
}

std::uint64_t DescriptorSetCache::setBuilds() const noexcept
{
    return impl->set_builds_;
}

std::uint64_t DescriptorSetCache::setsLive() const noexcept
{
    return static_cast<std::uint64_t>(impl->sets.size()) + (impl->draw_set != VK_NULL_HANDLE ? 1U : 0U) +
           (impl->batch_set != VK_NULL_HANDLE ? 1U : 0U);
}

VN_BACKEND_VK_NS_END
