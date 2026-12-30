#include <vine/backend_vk/internal/DeviceFacts.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <numeric>

#include <vine/backend_vk/internal/SampleCounts.hpp>
#include <vine/backend_vk/internal/StateMapping.hpp>
#include <vine/backend_vk/internal/TargetObjects.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/ShaderAbi.hpp>

VN_BACKEND_VK_NS_BEGIN

namespace
{

constexpr std::array<VkFormat, 15U> kTrackedFormats{
    VK_FORMAT_R8_UNORM,
    VK_FORMAT_R8_SRGB,
    VK_FORMAT_R8G8_UNORM,
    VK_FORMAT_R8G8B8_UNORM,
    VK_FORMAT_R8G8B8_SRGB,
    VK_FORMAT_R8G8B8A8_UNORM,
    VK_FORMAT_R8G8B8A8_SRGB,
    VK_FORMAT_B8G8R8A8_UNORM,
    VK_FORMAT_B8G8R8A8_SRGB,
    VK_FORMAT_R16_SFLOAT,
    VK_FORMAT_R16G16_SFLOAT,
    VK_FORMAT_R16G16B16A16_SFLOAT,
    VK_FORMAT_R32_SFLOAT,
    VK_FORMAT_R32G32_SFLOAT,
    VK_FORMAT_R32G32B32A32_SFLOAT,
};

} // namespace

std::uint32_t DeviceFacts::optimalTilingFeatures(const VkFormat format) const noexcept
{
    const auto index = static_cast<std::uint32_t>(format);
    return index < optimal_format_features.size() ? optimal_format_features[index] : 0U;
}

void fillDeviceFormatFacts(const VkPhysicalDevice physical, DeviceFacts& facts) noexcept
{
    facts.optimal_format_features.fill(0U);
    facts.buildable_color_formats = 0U;
    if (physical == VK_NULL_HANDLE) {
        return;
    }
    for (const VkFormat format : kTrackedFormats) {
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(physical, format, &properties);
        const auto index = static_cast<std::uint32_t>(format);
        if (index < facts.optimal_format_features.size()) {
            facts.optimal_format_features[index] = properties.optimalTilingFeatures;
        }
    }
    // The colour-target formats are the tracked formats' target family; use the same physical query and the same
    // supportsColorTarget rule as TargetObjects (one answer, no second query site).
    using ColorFormat = vn::graphics::RenderTarget::ColorFormat;
    constexpr std::array<ColorFormat, 9U> kColorFormats{
        ColorFormat::RGBA8, ColorFormat::RGBA16F, ColorFormat::RGBA32F, ColorFormat::R8,
        ColorFormat::RG8,   ColorFormat::R16F,    ColorFormat::RG16F,   ColorFormat::R32F,
        ColorFormat::RG32F,
    };
    for (const ColorFormat format : kColorFormats) {
        if (supportsColorTarget(facts.optimalTilingFeatures(colorFormatOf(format)))) {
            facts.buildable_color_formats |= 1U << static_cast<std::uint32_t>(format);
        }
    }
}

BatchRecordBufferLayout batchRecordBufferLayout(const DeviceFacts& facts) noexcept
{
    constexpr VkDeviceSize kRecordBytes = sizeof(vn::graphics::VineDrawBlock);
    const VkDeviceSize     alignment    = facts.min_storage_buffer_offset_alignment != 0U ? facts.min_storage_buffer_offset_alignment : 1U;
    const VkDeviceSize     step         = std::lcm(alignment, kRecordBytes);
    if (facts.max_storage_buffer_range < kRecordBytes || step == 0U || step > facts.max_storage_buffer_range) {
        return {};
    }
    const VkDeviceSize chunk_bytes = (facts.max_storage_buffer_range / step) * step;
    return BatchRecordBufferLayout{ chunk_bytes, static_cast<std::uint32_t>(chunk_bytes / kRecordBytes) };
}

bool batchedDrawsSupported(const DeviceFacts& facts) noexcept
{
    return facts.multi_draw_indirect && facts.draw_indirect_first_instance &&
           batchRecordBufferLayout(facts).records_per_chunk != 0U;
}

vn::graphics::Capabilities capabilitiesFromFacts(const DeviceFacts& facts, const bool presenting) noexcept
{
    using vn::graphics::Capabilities;
    using vn::graphics::Features;
    Capabilities caps;
    caps.render_targets  = true;
    caps.presentation    = presenting;
    caps.features.bits   = 0U;
    if (facts.fill_mode_non_solid) {
        caps.features.bits |= Features::bit(Features::Feature::Wireframe);
    }
    if (facts.sampler_anisotropy && facts.max_anisotropy > 1.0F) {
        caps.features.bits |= Features::bit(Features::Feature::AnisotropicFiltering);
    }
    if (facts.timestamps_supported) {
        caps.features.bits |= Features::bit(Features::Feature::GpuTimings);
    }
    if (batchedDrawsSupported(facts)) {
        caps.features.bits |= Features::bit(Features::Feature::BatchedDraws);
    }
    caps.features.bits |= Features::bit(Features::Feature::MemoryUsage);

    caps.limits.max_samples           = largestSampleCount(facts.supported_sample_counts);
    caps.limits.max_anisotropy        = facts.max_anisotropy;
    caps.limits.max_sampler_lod_bias  = facts.max_sampler_lod_bias;
    caps.limits.max_line_width        = facts.max_line_width;
    caps.limits.max_color_attachments = facts.max_color_attachments;
    caps.limits.max_sampler_count     = facts.max_sampler_count;
    caps.limits.max_target_extent     = facts.max_target_extent;
    caps.limits.max_texture_extent    = facts.max_texture_extent;
    return caps;
}

VN_BACKEND_VK_NS_END
