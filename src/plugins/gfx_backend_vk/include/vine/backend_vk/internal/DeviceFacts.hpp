#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <array>
#include <cstdint>

#include <volk.h>

#include <vine/backend_vk/internal/PipelineCacheFile.hpp>
#include <vine/graphics/Capabilities.hpp>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief One immutable session's device facts, assembled once from the loader, instance, physical device and the
 *        exact feature/extension set the logical device enables.
 *
 * @details
 * - ONE HOME FOR EVERY DEVICE FACT: extensions, enabled features, limits, memory ceilings, timestamp policy,
 *   uniform/stream alignments, format support masks and the pipeline-cache identity. `Capabilities` is derived from
 *   this value on demand; every enforcement site borrows the same value instead of keeping a second copy or receiving
 *   a post-create setter (`G1` / `G14`).
 * - It is published whole under `DeviceCore`'s publication guard only after the logical device exists, and is immutable
 *   for the session. Each unit that retains facts copies the immutable value it needs at `create`/`open`; no unit
 *   keeps a borrowed pointer past that call, so a temporary `DeviceFacts` never dangles and `DeviceCore::close` has no
 *   hidden clear order to maintain.
 */
struct VN_BACKEND_VK_API DeviceFacts {
    /// Enabled instance/device extensions relevant to this backend's policy.
    bool surface_extensions_enabled{ false }; ///< `VK_KHR_surface` plus the platform surface extension(s).
    bool swapchain_enabled{ false };          ///< `VK_KHR_swapchain` enabled on the logical device.
    bool debug_utils_enabled{ false };        ///< `VK_EXT_debug_utils` enabled on the instance.

    /// The feature set enabled on `vkCreateDevice` (what was requested, never more).
    bool fill_mode_non_solid{ false };
    bool large_points{ false };
    bool wide_lines{ false };
    bool sampler_anisotropy{ false };
    bool independent_blend{ false };
    bool sampler_mirror_clamp_to_edge{ false };
    bool creation_feedback{ false };
    bool depth_resolve_supported{ false };
    bool timestamps_supported{ false }; ///< The chosen queue family writes timestamps with a positive period.
    bool multi_draw_indirect{ false };   ///< VkPhysicalDeviceFeatures::multiDrawIndirect was offered and enabled.
    bool draw_indirect_first_instance{ false }; ///< Vulkan 1.1 drawIndirectFirstInstance was offered and enabled.

    /// Timestamp clock facts (see `queueWritesTimestamps`).
    std::uint32_t timestamp_valid_bits{ 0 };
    float         timestamp_period{ 0.0F };

    /// Limits (one home; `Capabilities::limits` is derived from these).
    std::uint32_t supported_sample_counts{ VK_SAMPLE_COUNT_1_BIT };
    std::uint32_t max_color_attachments{ 4U };
    std::uint32_t max_target_extent{ 4096U };
    std::uint32_t max_texture_extent{ 4096U };
    float         max_anisotropy{ 1.0F };
    float         max_sampler_lod_bias{ 2.0F };
    float         max_line_width{ 1.0F };
    std::uint32_t max_sampler_count{ 0U };
    std::uint32_t uniform_alignment{ 256U };
    /// `VkPhysicalDeviceLimits::maxDrawIndirectCount` (max records one `vkCmdDraw*Indirect` may issue).
    std::uint32_t max_draw_indirect_count{ 0xFFFFFFFFU };
    VkDeviceSize  max_storage_buffer_range{ 128U * 1024U * 1024U };
    /// `VkPhysicalDeviceLimits::minStorageBufferOffsetAlignment` (dynamic storage-buffer chunk alignment).
    VkDeviceSize  min_storage_buffer_offset_alignment{ 1U };

    /// Memory facts.
    VkPhysicalDeviceMemoryProperties memory{};
    VkDeviceSize                     max_memory_allocation_size{ 0 };
    VkDeviceSize                     max_buffer_size{ 0 };
    VkDeviceSize                     buffer_image_granularity{ 1U };
    VkDeviceSize                     optimal_buffer_copy_offset_alignment{ 1U };
    VkDeviceSize                     optimal_buffer_copy_row_pitch_alignment{ 1U };
    VkDeviceSize                     vertex_binding_offset_alignment{ 4U };
    VkDeviceSize                     index_binding_offset_alignment{ 4U };

    /// Format masks: buildable colour attachment formats (bit per `RenderTarget::ColorFormat`) and optimal-tiling
    /// feature bits for tracked `VkFormat` values (indexed by the enum value when below 256).
    std::uint32_t                      buildable_color_formats{ 0U };
    std::array<std::uint32_t, 256U>    optimal_format_features{};

    /// Pipeline cache identity.
    PipelineCacheKey cache_key{};

    /** @brief Gets the optimal-tiling format features recorded for @p format (0 when untracked). */
    std::uint32_t optimalTilingFeatures(VkFormat format) const noexcept;
};

/**
 * @brief One chunk of the frame's batch draw-record buffer: a storage range that fits the device limit and an aligned
 *        dynamic offset.
 */
struct BatchRecordBufferLayout {
    VkDeviceSize chunk_bytes{ 0 };      ///< Bytes per dynamic-offset chunk (multiple of 128 and the offset alignment).
    std::uint32_t records_per_chunk{ 0 }; ///< `VineDrawBlock` records in one chunk (0 when unsupported).

    /** @brief Answers whether @p slot starts a new dynamic-offset chunk. */
    bool opensChunk(const std::uint64_t slot) const noexcept
    {
        return records_per_chunk != 0U && slot % records_per_chunk == 0U;
    }

    /** @brief Gets the dynamic offset of @p slot's chunk inside the record buffer (0 when unsupported). */
    VkDeviceSize chunkOffsetForSlot(const std::uint64_t slot) const noexcept
    {
        return records_per_chunk != 0U ? static_cast<VkDeviceSize>(slot / records_per_chunk) * chunk_bytes : 0U;
    }

    /** @brief Gets @p slot's index inside its chunk (`firstInstance` / `VineDrawRecords` index; 0 when unsupported). */
    std::uint32_t localSlot(const std::uint64_t slot) const noexcept
    {
        return records_per_chunk != 0U ? static_cast<std::uint32_t>(slot % records_per_chunk) : 0U;
    }
};

/** @brief Answers whether @p facts offers everything the batch indirect path needs (features + record storage range). */
bool batchedDrawsSupported(const DeviceFacts& facts) noexcept;

/**
 * @brief Gets the chunk geometry for the frame batch record buffer.
 *
 * @details
 * - `VineDrawRecords` is read through one dynamic-offset storage-buffer descriptor whose range must not exceed
 *   `maxStorageBufferRange`; each `vkCmdBindDescriptorSets` offset must be a multiple of
 *   `minStorageBufferOffsetAlignment`. The chunk size is the largest multiple of both a 128-byte record and the
 *   alignment that fits the range, so any frame record count is split into chunks instead of failing the frame.
 *
 * @param facts Device facts (see batchedDrawsSupported).
 * @return The chunk layout; `records_per_chunk == 0` when the device cannot hold one record.
 */
BatchRecordBufferLayout batchRecordBufferLayout(const DeviceFacts& facts) noexcept;

/** @brief Fills the format masks in @p facts from one physical device (queries each tracked format once). */
void fillDeviceFormatFacts(VkPhysicalDevice physical, DeviceFacts& facts) noexcept;

/** @brief Derives the public capabilities report from @p facts plus runtime presentation state. */
vn::graphics::Capabilities capabilitiesFromFacts(const DeviceFacts& facts, bool presenting) noexcept;

VN_BACKEND_VK_NS_END
