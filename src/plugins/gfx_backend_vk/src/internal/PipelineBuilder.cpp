#include <vine/backend_vk/internal/DynamicStateContract.hpp>
#include <vine/backend_vk/internal/PipelineBuilder.hpp>

#include <array>
#include <cstdint>
#include <vector>

#include <volk.h>

#include <vine/backend_vk/internal/ContentAbi.hpp>
#include <vine/backend_vk/internal/StateMapping.hpp>
#include <vine/backend_vk/internal/TargetObjects.hpp>

VN_BACKEND_VK_NS_BEGIN

GraphicsPipelineBuildResult buildGraphicsPipeline(const GraphicsPipelineBuild& build) noexcept
{
    const VolkDeviceTable& table = *build.table;
    const PipelineKey&     key   = build.key;

    // WHAT THE PIPELINE STATES. The resolved state selects the pipeline variant; values that are DYNAMIC state
    // (viewport, scissor, line width, depth-bias values) are set per draw and never recompile anything.
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage  = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = build.vertex_module;
    stages[0].pName  = build.vertex_entry;
    stages[1].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage  = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = build.fragment_module;
    stages[1].pName  = build.fragment_entry;

    // The complete vertex input comes from the key alone: bindings (index, stride, rate) and attributes (location,
    // component format, binding, offset). The grouped instance-matrix binding is one stride-64 instance-rate binding
    // with four column attributes at offsets 0/16/32/48.
    std::array<bool, 64U> used_bindings{};
    std::vector<VkVertexInputAttributeDescription> vertex_attributes;
    vertex_attributes.reserve(key.vertex_layout.attributes.size());
    for (std::size_t index = 0; index < key.vertex_layout.attributes.size(); ++index) {
        if (index >= 64U || (key.vertex_layout.active_attributes & (std::uint64_t{ 1U } << index)) == 0U) {
            continue;
        }
        const VertexLayoutSlot& slot = key.vertex_layout.attributes[index];
        VkVertexInputAttributeDescription description{};
        description.location = slot.location;
        description.binding  = slot.binding;
        description.format   = detail::vertexFormatOf(slot.components);
        description.offset   = slot.offset;
        vertex_attributes.push_back(description);
        if (slot.binding < used_bindings.size()) {
            used_bindings[slot.binding] = true;
        }
    }
    std::vector<VkVertexInputBindingDescription> vertex_bindings;
    vertex_bindings.reserve(key.vertex_layout.bindings.size());
    for (const VertexLayoutBinding& binding : key.vertex_layout.bindings) {
        if (binding.binding >= used_bindings.size() || !used_bindings[binding.binding]) {
            continue;
        }
        VkVertexInputBindingDescription description{};
        description.binding   = binding.binding;
        description.stride    = binding.stride;
        description.inputRate = binding.input_rate == VertexInputRate::Instance ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX;
        vertex_bindings.push_back(description);
    }

    VkPipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.sType                           = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertex_input.vertexBindingDescriptionCount   = static_cast<std::uint32_t>(vertex_bindings.size());
    vertex_input.pVertexBindingDescriptions      = vertex_bindings.empty() ? nullptr : vertex_bindings.data();
    vertex_input.vertexAttributeDescriptionCount = static_cast<std::uint32_t>(vertex_attributes.size());
    vertex_input.pVertexAttributeDescriptions    = vertex_attributes.empty() ? nullptr : vertex_attributes.data();

    VkPipelineInputAssemblyStateCreateInfo assembly{};
    assembly.sType    = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    assembly.topology = StateMapping::topology(key.topology);

    VkPipelineViewportStateCreateInfo viewport{};
    viewport.sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport.viewportCount = 1U;
    viewport.scissorCount  = 1U;

    // EVERY RASTER ITEM IS DYNAMIC (see the dynamic list below): the static fields carry a valid neutral value the
    // driver ignores. `depthBiasEnable` stays TRUE so `vkCmdSetDepthBias` is legal without re-enabling it per draw.
    VkPipelineRasterizationStateCreateInfo raster{};
    raster.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    raster.polygonMode             = VK_POLYGON_MODE_FILL;
    raster.cullMode                = VK_CULL_MODE_NONE;
    raster.frontFace               = StateMapping::kFrontFace;
    raster.depthBiasEnable         = VK_TRUE;
    raster.depthBiasConstantFactor = 0.0F;
    raster.depthBiasSlopeFactor    = 0.0F;
    raster.lineWidth               = 1.0F;

    VkPipelineMultisampleStateCreateInfo multisample{};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    // THE SAMPLE COUNT COMES FROM THE TARGET'S SHAPE, not from this file: a pipeline's rasterisation sample count
    // must equal the sample count every attachment in the rendering instance uses, and `compatibility.samples` is
    // the shape half of the key - so the same value the rendering instance states reaches the pipeline. The key
    // compares it, which is why a single-sample and a multisampled target never share one compiled pipeline.
    multisample.rasterizationSamples = StateMapping::sampleCount(key.compatibility.samples);

    // The depth items are dynamic too (see the dynamic list): the static state is neutral and ignored.
    VkPipelineDepthStencilStateCreateInfo depth{};
    depth.sType            = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depth.depthTestEnable  = VK_FALSE;
    depth.depthWriteEnable = VK_FALSE;
    depth.depthCompareOp   = VK_COMPARE_OP_ALWAYS;

    // THE ATTACHMENT COUNT IS THE COMPATIBILITY'S (see the note above): it is the blend state's array length (one
    // entry per attachment the pass declares) AND the rendering info's colour count, because a dynamic-rendering
    // pipeline is only valid for the set its format list describes. Blend enable and the factors remain DYNAMIC, so
    // every entry carries the same neutral value and the recorder issues the per-attachment commands.
    const std::vector<DeviceFormat>& color_formats = key.compatibility.device_color_formats;
    std::vector<VkPipelineColorBlendAttachmentState> blend_attachments(color_formats.size());
    for (VkPipelineColorBlendAttachmentState& attachment : blend_attachments) {
        attachment.blendEnable         = VK_FALSE;
        attachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
        attachment.colorBlendOp        = VK_BLEND_OP_ADD;
        attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        attachment.alphaBlendOp        = VK_BLEND_OP_ADD;
        attachment.colorWriteMask      = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    }

    VkPipelineColorBlendStateCreateInfo blend{};
    blend.sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blend.attachmentCount = static_cast<std::uint32_t>(blend_attachments.size());
    // A DEPTH-ONLY PASS has no attachment to blend into; the array is no more valid than an empty one (the fragment's
    // writes are discarded, which is what a shadow pass states by writing no colour).
    blend.pAttachments    = blend_attachments.empty() ? nullptr : blend_attachments.data();

    // THE TWELVE DYNAMIC ITEMS, and the reason the key has no state: the four the recorder has always set
    // (viewport, scissor, line width, depth bias) plus cull, the front face and the depth items (all CORE in Vulkan
    // 1.3) plus polygon mode and blend enable/equation (`VK_EXT_extended_dynamic_state3`, the one extension this
    // floor requires). FRONT FACE IS HERE BECAUSE A DRAW'S PLACEMENT CAN MIRROR IT (DrawItem::reversesWinding): one
    // dynamic item serves every handedness, where a pipeline key would double the cache for one bit.
    const std::span<const VkDynamicState> dynamic_states = DynamicStateContract::states();

    VkPipelineDynamicStateCreateInfo dynamic{};
    dynamic.sType             = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = static_cast<std::uint32_t>(dynamic_states.size());
    dynamic.pDynamicStates    = dynamic_states.data();

    VkGraphicsPipelineCreateInfo info{};
    info.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    info.stageCount          = 2U;
    info.pStages             = stages;
    info.pVertexInputState   = &vertex_input;
    info.pInputAssemblyState = &assembly;
    info.pViewportState      = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState   = &multisample;
    info.pDepthStencilState  = &depth;
    info.pColorBlendState    = &blend;
    info.pDynamicState       = &dynamic;
    info.layout              = build.layout;
    // DYNAMIC RENDERING: no render pass to be compatible with, and the attachment formats say what the pipeline was
    // built for (see the method note). `viewMask` stays 0 - no multiview.
    std::vector<VkFormat> color_attachment_formats;
    color_attachment_formats.reserve(color_formats.size());
    for (const DeviceFormat& format : color_formats) {
        color_attachment_formats.push_back(static_cast<VkFormat>(format.code));
    }
    const VkFormat                depth_format = static_cast<VkFormat>(key.compatibility.device_depth_format.code);
    VkPipelineRenderingCreateInfo rendering{};
    rendering.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    rendering.colorAttachmentCount    = static_cast<std::uint32_t>(color_attachment_formats.size());
    rendering.pColorAttachmentFormats = color_attachment_formats.empty() ? nullptr : color_attachment_formats.data();
    rendering.depthAttachmentFormat   = depth_format;
    // A COMBINED DEPTH/STENCIL FORMAT STATES BOTH: the pipeline's stencil format is the same handle, which is what a
    // rendering instance attaching that image uses for its depth AND stencil aspect.
    rendering.stencilAttachmentFormat =
        depth_format != VK_FORMAT_UNDEFINED && (depthAspectMask(depth_format) & VK_IMAGE_ASPECT_STENCIL_BIT) != 0U ? depth_format : VK_FORMAT_UNDEFINED;
    info.renderPass = VK_NULL_HANDLE;
    info.pNext      = &rendering;

    // THE CACHE'S ONLY WITNESS (see DeviceFacts::creation_feedback): with feedback enabled the driver answers, per creation,
    // whether it served this pipeline out of the cache. The structure is chained when the device offers it; a
    // device without it builds exactly the same pipelines and reports no hit at all.
    VkPipelineCreationFeedback           overall_feedback{};
    VkPipelineCreationFeedbackCreateInfo feedback_info{};
    if (build.creation_feedback) {
        feedback_info.sType                              = VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO;
        feedback_info.pPipelineCreationFeedback          = &overall_feedback;
        feedback_info.pipelineStageCreationFeedbackCount = 0U;
        // THE RENDERING INFO IS THE TAIL OF THE CHAIN either way: feedback first, then the attachment formats.
        feedback_info.pNext                              = &rendering;
        info.pNext                                       = &feedback_info;
    }

    GraphicsPipelineBuildResult result;
    if (table.vkCreateGraphicsPipelines(build.device, build.pipeline_cache, 1U, &info, nullptr, &result.pipeline) != VK_SUCCESS) {
        result.pipeline  = VK_NULL_HANDLE;
        result.cache_hit = false;
        return result;
    }
    result.cache_hit =
        build.creation_feedback && (overall_feedback.flags & VK_PIPELINE_CREATION_FEEDBACK_APPLICATION_PIPELINE_CACHE_HIT_BIT) != 0U;
    return result;
}

VN_BACKEND_VK_NS_END
