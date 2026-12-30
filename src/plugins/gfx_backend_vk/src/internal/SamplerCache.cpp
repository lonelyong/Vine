#include <vine/backend_vk/internal/SamplerCache.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include <volk.h>

#include <vine/backend_vk/internal/DeviceFacts.hpp>

VN_BACKEND_VK_NS_BEGIN

namespace
{

/** @brief The Vulkan filter for an SDK filter. */
VkFilter filterOf(vn::graphics::Sampler::Filter filter) noexcept
{
    return filter == vn::graphics::Sampler::Filter::Nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
}

/** @brief The Vulkan mip mode for an SDK mip mode. */
VkSamplerMipmapMode mipmapModeOf(vn::graphics::Sampler::MipmapMode mode) noexcept
{
    return mode == vn::graphics::Sampler::MipmapMode::Nearest ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
}

/** @brief The Vulkan address mode for an SDK address mode. */
VkSamplerAddressMode addressModeOf(vn::graphics::Sampler::AddressMode mode) noexcept
{
    using AddressMode = vn::graphics::Sampler::AddressMode;
    switch (mode) {
    case AddressMode::Repeat: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    case AddressMode::MirroredRepeat: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case AddressMode::ClampToEdge: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    case AddressMode::ClampToBorder: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    case AddressMode::MirrorClampToEdge: return VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE;
    }
    return VK_SAMPLER_ADDRESS_MODE_REPEAT;
}

/** @brief The Vulkan border colour for an SDK border colour. */
VkBorderColor borderColorOf(vn::graphics::Sampler::BorderColor color) noexcept
{
    using BorderColor = vn::graphics::Sampler::BorderColor;
    switch (color) {
    case BorderColor::TransparentBlack: return VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    case BorderColor::OpaqueBlack: return VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
    case BorderColor::OpaqueWhite: return VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
    }
    return VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
}

} // namespace

std::size_t SamplerCache::Hash::operator()(const vn::graphics::Sampler& sampler) const noexcept
{
    std::size_t hash = 0;
    const auto  mix  = [&hash](const std::uint64_t value) noexcept {
        hash ^= static_cast<std::size_t>(value) + 0x9e3779b97f4a7c15ULL + (hash << 6U) + (hash >> 2U);
    };
    const auto bits = [](const float value) noexcept {
        const float   normalized = value == 0.0F ? 0.0F : value;
        std::uint32_t out        = 0U;
        std::memcpy(&out, &normalized, sizeof(out));
        return out;
    };
    mix(static_cast<std::uint64_t>(sampler.min_filter));
    mix(static_cast<std::uint64_t>(sampler.mag_filter));
    mix(static_cast<std::uint64_t>(sampler.mipmap_mode));
    mix(static_cast<std::uint64_t>(sampler.address_u));
    mix(static_cast<std::uint64_t>(sampler.address_v));
    mix(static_cast<std::uint64_t>(sampler.address_w));
    mix(static_cast<std::uint64_t>(sampler.border_color));
    mix(bits(sampler.anisotropy));
    mix(bits(sampler.lod_bias));
    mix(bits(sampler.min_lod));
    mix(bits(sampler.max_lod));
    return hash;
}

SamplerCache::~SamplerCache()
{
    destroy();
}

bool SamplerCache::create(const VolkDeviceTable& table, const VkDevice device, const DeviceFacts& facts, ResourceTokens& tokens)
{
    destroy();
    if (device == VK_NULL_HANDLE) {
        return false;
    }
    table_  = &table;
    device_ = device;
    facts_  = facts;
    tokens_ = &tokens;
    // The default sampler reads every absent slot; it is also the state a refused sampler leaves the slot on.
    stand_in_sampler_ = samplerFor(vn::graphics::Sampler{}, nullptr);
    if (stand_in_sampler_ == VK_NULL_HANDLE) {
        destroy();
        return false;
    }
    return true;
}

void SamplerCache::destroy() noexcept
{
    if (device_ != VK_NULL_HANDLE && table_ != nullptr) {
        for (auto& [sampler, handle] : samplers_) {
            (void)sampler;
            if (handle != VK_NULL_HANDLE) {
                table_->vkDestroySampler(device_, handle, nullptr);
            }
        }
    }
    samplers_.clear();
    tokens_by_handle_.clear();
    // The stand-in sampler is one of `samplers_` (created through samplerFor), so it was destroyed with them.
    stand_in_sampler_     = VK_NULL_HANDLE;
    table_                = nullptr;
    device_               = VK_NULL_HANDLE;
    facts_                = DeviceFacts{};
    tokens_               = nullptr;
    max_sampler_count_override_.reset();
    mirror_clamp_to_edge_override_.reset();
    lookups_              = 0U;
}

void SamplerCache::overrideMaxSamplerCountForTest(const std::optional<std::uint32_t> max_samplers) noexcept
{
    max_sampler_count_override_ = max_samplers;
}

void SamplerCache::overrideSamplerMirrorClampToEdgeForTest(const std::optional<bool> enabled) noexcept
{
    mirror_clamp_to_edge_override_ = enabled;
}

VkSampler SamplerCache::samplerFor(const vn::graphics::Sampler& sampler, vn::String* why, ResourceToken* token)
{
    ++lookups_;
    if (device_ == VK_NULL_HANDLE || table_ == nullptr) {
        return VK_NULL_HANDLE;
    }
    if (const auto cached = samplers_.find(sampler); cached != samplers_.end()) {
        if (token != nullptr) {
            if (const auto found = tokens_by_handle_.find(cached->second); found != tokens_by_handle_.end()) {
                *token = found->second;
            }
        }
        return cached->second;
    }

    // A STATE THE DRIVER CANNOT BE HANDED IS REFUSED BY NAME, never mapped to the nearest legal one (see `Sampler`):
    // a non-finite field makes `vkCreateSampler` a spec-invalid call (and a NaN would also never equal itself, so the
    // cache would grow one sampler per frame), and an inverted LOD range satisfies no level at all - answering it with
    // a different range would silently change what the host authored. The caller keeps its default sampler.
    if (!std::isfinite(sampler.lod_bias) || !std::isfinite(sampler.min_lod) || !std::isfinite(sampler.max_lod) || !std::isfinite(sampler.anisotropy)) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: a sampler states a non-finite lod_bias / min_lod / max_lod / anisotropy value; "
                              u8"the slot reads with the default sampler");
        }
        return VK_NULL_HANDLE;
    }
    if (sampler.min_lod > sampler.max_lod) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: a sampler asks for its LOD range to start after it ends (min_lod > max_lod, "
                              u8"VUID-VkSamplerCreateInfo-maxLod-01973); the slot reads with the default sampler");
        }
        return VK_NULL_HANDLE;
    }
    const bool mirror_clamp = sampler.address_u == vn::graphics::Sampler::AddressMode::MirrorClampToEdge ||
                              sampler.address_v == vn::graphics::Sampler::AddressMode::MirrorClampToEdge ||
                              sampler.address_w == vn::graphics::Sampler::AddressMode::MirrorClampToEdge;
    const bool mirror_enabled = mirror_clamp_to_edge_override_.value_or(facts_.sampler_mirror_clamp_to_edge);
    if (mirror_clamp && !mirror_enabled) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: a sampler asks for address mode MirrorClampToEdge, which this device does not "
                              u8"offer (the samplerMirrorClampToEdge feature is not enabled); the slot reads with the "
                              u8"default sampler");
        }
        return VK_NULL_HANDLE;
    }
    // THE DEVICE'S SAMPLER COUNT IS A CORRECTNESS BOUND, not a cost: the spec's note on `maxSamplerAllocationCount`
    // says exceeding it is undefined behaviour, so the state that would be the (N+1)th is refused rather than created.
    // Samplers are never evicted: a cached descriptor set (and an in-flight frame) may still name one, and proving
    // otherwise would need a lifetime protocol with no consumer today (see `vk-backend.md` 2.27).
    const std::uint32_t max_sampler_count = max_sampler_count_override_.value_or(facts_.max_sampler_count);
    if (max_sampler_count != 0U && samplers_.size() >= static_cast<std::size_t>(max_sampler_count)) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: this device holds at most ") + vn::String::number(static_cast<unsigned long long>(max_sampler_count)) +
                   u8" sampler states and every one is in use; the slot reads with the default sampler "
                   u8"(see Capabilities::limits.max_sampler_count)";
        }
        return VK_NULL_HANDLE;
    }

    VkSamplerCreateInfo info{};
    info.sType                   = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    info.magFilter               = filterOf(sampler.mag_filter);
    // THE MIPMAP AXIS IS `mipmapMode`'S, NOT THE MIN FILTER'S (Vulkan's composition, unlike OpenGL's single enum):
    // `minFilter` filters WITHIN a level and `mipmapMode` BETWEEN two (the spec's OpenGL-mapping note pairs
    // `VK_FILTER_LINEAR` + `MIPMAP_MODE_NEAREST` with `GL_LINEAR_MIPMAP_NEAREST`), while `minLod` / `maxLod` /
    // `mipLodBias` below choose the level - Vulkan always mip-selects when the view has levels. So the base
    // spelling here is the whole mapping, and a `VK_FILTER_*_MIPMAP_*` value would state the mip half twice.
    // A host pins the base level with `maxLod = 0` (the spec defines that as always-magnification, so the MAG
    // filter is what such a sampler applies). Witness: `VkContentDrawTest.ASamplerReadsTheMipLevelItsLodClampNames`.
    info.minFilter               = filterOf(sampler.min_filter);
    info.mipmapMode              = mipmapModeOf(sampler.mipmap_mode);
    info.addressModeU            = addressModeOf(sampler.address_u);
    info.addressModeV            = addressModeOf(sampler.address_v);
    info.addressModeW            = addressModeOf(sampler.address_w);
    info.borderColor             = borderColorOf(sampler.border_color);
    // THE REQUESTS ARE CLAMPED, NEVER SILENTLY IGNORED: a factor above the device's maximum, or a bias whose
    // magnitude is past `maxSamplerLodBias`, is an invalid sampler (`VUID-VkSamplerCreateInfo-maxAnisotropy-01728`,
    // `VUID-VkSamplerCreateInfo-mipLodBias-01069`), so the answer is the device's best - and 1 (feature off) keeps
    // `anisotropyEnable` false, which is what the spec requires beside a maximum of 1.
    const float max_anisotropy       = facts_.max_anisotropy;
    const float max_sampler_lod_bias = facts_.max_sampler_lod_bias;
    const float anisotropy           = std::clamp(sampler.anisotropy, 1.0F, max_anisotropy);
    const float lod_bias             = std::clamp(sampler.lod_bias, -max_sampler_lod_bias, max_sampler_lod_bias);
    info.anisotropyEnable        = anisotropy > 1.0F ? VK_TRUE : VK_FALSE;
    info.maxAnisotropy           = anisotropy;
    info.compareEnable           = VK_FALSE;
    info.compareOp               = VK_COMPARE_OP_NEVER;
    info.minLod                  = sampler.min_lod;
    info.maxLod                  = sampler.max_lod;
    info.mipLodBias              = lod_bias;
    info.unnormalizedCoordinates = VK_FALSE;

    VkSampler handle = VK_NULL_HANDLE;
    if (table_->vkCreateSampler(device_, &info, nullptr, &handle) != VK_SUCCESS) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: vkCreateSampler refused the sampler state (see the loader's report)");
        }
        return VK_NULL_HANDLE;
    }
    // THE TWO TABLES INSTALL TOGETHER: a failed map insertion must not leak the Vulkan sampler or leave the reverse
    // token index describing a row that is not there.
    try {
        const ResourceToken minted = tokens_ != nullptr ? tokens_->mint() : ResourceToken{};
        const auto inserted = samplers_.emplace(sampler, handle);
        try {
            tokens_by_handle_.emplace(handle, minted);
        }
        catch (...) {
            samplers_.erase(inserted.first);
            throw;
        }
        if (token != nullptr) {
            *token = minted;
        }
    }
    catch (...) {
        if (device_ != VK_NULL_HANDLE && table_ != nullptr) {
            table_->vkDestroySampler(device_, handle, nullptr);
        }
        throw;
    }
    return handle;
}

VkSampler SamplerCache::standIn() const noexcept
{
    return stand_in_sampler_;
}

ResourceToken SamplerCache::tokenOf(const VkSampler sampler) const noexcept
{
    const auto found = tokens_by_handle_.find(sampler);
    return found != tokens_by_handle_.end() ? found->second : ResourceToken{};
}

std::uint64_t SamplerCache::lookups() const noexcept
{
    return lookups_;
}

VN_BACKEND_VK_NS_END
