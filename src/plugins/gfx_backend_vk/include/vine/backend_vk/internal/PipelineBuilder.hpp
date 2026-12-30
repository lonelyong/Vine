#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstdint>
#include <span>

#include <volk.h>

#include <vine/backend_vk/internal/DrawState.hpp>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief ONE graphics pipeline creation against the device: the key, the compiled stages, the vertex input and the layout.
 *
 * @details
 * - THIS IS THE REQUEST, NOT THE CACHE (`G1` / `G12`): `PipelineBuilder` turns a key and its compiled inputs into a
 *   `VkGraphicsPipelineCreateInfo`; whether the result is cached, refused or replaced is `ContentPrograms`' book.
 * - THE KEY IS THE WHOLE IDENTITY: every fixed-state field the pipeline bakes comes from `PipelineKey`, and the
 *   dynamic state items are declared here once (`VK_EXT_extended_dynamic_state3` plus the core 1.3 list) so the recorder
 *   and the pipeline cannot disagree about what is declared vs set.
 * - THE VERTEX INPUT IS DERIVED FROM THE KEY ALONE: the complete `VertexLayoutKey` carries binding indices,
 *   strides, input rates, attribute locations/formats and byte offsets, so there is no out-of-key `instanced` flag
 *   or caller-built binding array that could disagree with the key.
 */
struct GraphicsPipelineBuild {
    const PipelineKey&                                key;
    const VolkDeviceTable*                           table{ nullptr };           ///< Device entry points (borrowed).
    VkDevice                                          device{ VK_NULL_HANDLE };   ///< Logical device.
    VkPipelineCache                                   pipeline_cache{ VK_NULL_HANDLE };
    bool                                              creation_feedback{ false };///< Whether the driver answers creation feedback.
    VkShaderModule                                    vertex_module{ VK_NULL_HANDLE };
    const char*                                       vertex_entry{ nullptr };   ///< Vertex entry point (non-null).
    VkShaderModule                                    fragment_module{ VK_NULL_HANDLE };
    const char*                                       fragment_entry{ nullptr }; ///< Fragment entry point (non-null).
    VkPipelineLayout                                  layout{ VK_NULL_HANDLE };   ///< Pipeline layout the programs agree with.
};

/**
 * @brief What one `buildGraphicsPipeline` call answered.
 */
struct GraphicsPipelineBuildResult {
    VkPipeline pipeline{ VK_NULL_HANDLE }; ///< The created pipeline, or null when the driver refused it.
    bool       cache_hit{ false };         ///< Whether the driver reported serving this creation from its pipeline cache.
};

/**
 * @brief Creates one dynamic-rendering graphics pipeline from a fully stated build.
 *
 * @details
 * - NO RENDER PASS, NO FRAMEBUFFER: `VkPipelineRenderingCreateInfo` states the colour and depth formats from the key's
 *   compatibility, so the pipeline can only agree with the attachment set the frame actually opens.
 * - BOTH STAGES ARE REQUIRED: the cache layer refuses a missing module before calling here (`StageMissing`), so this
 *   function states non-null modules as a precondition and passes them straight to `vkCreateGraphicsPipelines`.
 * - THE DYNAMIC STATE LIST IS DECLARED HERE ONCE: viewport, scissor, line width, depth bias, cull, front face, the
 *   depth test/write/compare items (core in Vulkan 1.3) and polygon mode plus blend enable/equation
 *   (`VK_EXT_extended_dynamic_state3`); the recorder writes the same list through `ContentDraw::recordCallState`.
 * - CREATION FEEDBACK IS CHAINED WHEN ENABLED: the device answers per creation whether it served the pipeline from the
 *   `VkPipelineCache`, which is the only observable "cache hit" witness the backend has.
 *
 * @param build The complete pipeline request (borrowed; its spans need only live for the call).
 * @return The created pipeline and the feedback hit bit; `pipeline` is null when the driver refused it.
 * @warning A host allocation failure while building the vertex-input state propagates before the driver call (no
 *          pipeline exists to leak); the caller's pipeline-cache book is untouched and retries on a later frame.
 */
[[nodiscard]] VN_BACKEND_VK_API GraphicsPipelineBuildResult buildGraphicsPipeline(const GraphicsPipelineBuild& build);

VN_BACKEND_VK_NS_END
