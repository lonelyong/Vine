#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include <volk.h>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief One recorder state family that a dynamic Vulkan state belongs to.
 *
 * @details
 * - `Raster` groups the states that are emitted together from one resolved snapshot (polygon mode, cull, front face,
 *   depth test/write/compare); `Blend` covers the per-attachment blend commands; the rest are one state each.
 */
enum class DynamicStateField : std::uint8_t
{
    Viewport,
    Scissor,
    LineWidth,
    DepthBias,
    Raster,
    Blend,
    Count,
};

/// One declared dynamic state and the recorder field that shadows it.
struct DynamicStateEntry {
    DynamicStateField field;
    VkDynamicState    state;
};

/**
 * @brief THE ONE DYNAMIC-STATE CONTRACT: every pipeline declares these states and the recorder shadows their fields.
 *
 * @details
 * - The X-list below is the single source for both the pipeline's `VkDynamicState` array and the recorder's shadow
 *   coverage table. Adding a state is one row, so a pipeline cannot declare a state the recorder never sets, or a
 *   recorder state that the pipeline silently folds back into its create-info.
 * - Topology stays a pipeline-key identity, not dynamic state (a point cloud through a triangle-baked pipeline is
 *   undefined); every other per-draw state is delivered as a `vkCmdSet*` command.
 */
#define VN_DYNAMIC_STATE_CONTRACT(X)                   \
    X(DynamicStateField::Viewport, VK_DYNAMIC_STATE_VIEWPORT) \
    X(DynamicStateField::Scissor, VK_DYNAMIC_STATE_SCISSOR)   \
    X(DynamicStateField::LineWidth, VK_DYNAMIC_STATE_LINE_WIDTH) \
    X(DynamicStateField::DepthBias, VK_DYNAMIC_STATE_DEPTH_BIAS) \
    X(DynamicStateField::Raster, VK_DYNAMIC_STATE_CULL_MODE)     \
    X(DynamicStateField::Raster, VK_DYNAMIC_STATE_FRONT_FACE)    \
    X(DynamicStateField::Raster, VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE) \
    X(DynamicStateField::Raster, VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE) \
    X(DynamicStateField::Raster, VK_DYNAMIC_STATE_DEPTH_COMPARE_OP)   \
    X(DynamicStateField::Raster, VK_DYNAMIC_STATE_POLYGON_MODE_EXT)   \
    X(DynamicStateField::Blend, VK_DYNAMIC_STATE_COLOR_BLEND_ENABLE_EXT) \
    X(DynamicStateField::Blend, VK_DYNAMIC_STATE_COLOR_BLEND_EQUATION_EXT)

class VN_BACKEND_VK_API DynamicStateContract final {
  public:
    static constexpr std::size_t kFieldCount = static_cast<std::size_t>(DynamicStateField::Count);

    static constexpr std::array<DynamicStateEntry, 12U> kEntries{ {
#define VN_DYNAMIC_STATE_ENTRY(field, state) DynamicStateEntry{ field, state },
        VN_DYNAMIC_STATE_CONTRACT(VN_DYNAMIC_STATE_ENTRY)
#undef VN_DYNAMIC_STATE_ENTRY
    } };

    static constexpr std::array<VkDynamicState, 12U> kStates{ {
#define VN_DYNAMIC_STATE_ONLY(field, state) state,
        VN_DYNAMIC_STATE_CONTRACT(VN_DYNAMIC_STATE_ONLY)
#undef VN_DYNAMIC_STATE_ONLY
    } };

    /** @brief Gets every declared dynamic state, in pipeline declaration order. */
    static constexpr std::span<const VkDynamicState> states() noexcept
    {
        return kStates;
    }

    /** @brief Gets every declared state with its recorder field. */
    static constexpr std::span<const DynamicStateEntry> entries() noexcept
    {
        return kEntries;
    }

    /** @brief Gets how many declared states belong to @p field. */
    static constexpr std::size_t countFor(const DynamicStateField field) noexcept
    {
        std::size_t count = 0U;
        for (const DynamicStateEntry& entry : kEntries) {
            if (entry.field == field) {
                ++count;
            }
        }
        return count;
    }

    /** @brief Answers whether @p field owns at least one declared dynamic state. */
    static constexpr bool covers(const DynamicStateField field) noexcept
    {
        return countFor(field) != 0U;
    }
};

#undef VN_DYNAMIC_STATE_CONTRACT

VN_BACKEND_VK_NS_END
