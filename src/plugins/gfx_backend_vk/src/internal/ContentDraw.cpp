#include <vine/backend_vk/internal/ContentDraw.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <utility>
#include <vector>

#include <vine/backend_vk/internal/BarrierPlan.hpp>
#include <vine/backend_vk/internal/ContentCaches.hpp>
#include <vine/backend_vk/internal/ContentImages.hpp>
#include <vine/backend_vk/internal/DrawState.hpp>
#include <vine/backend_vk/internal/FrameScratch.hpp>
#include <vine/backend_vk/internal/StateMapping.hpp>
#include <vine/backend_vk/internal/TargetObjects.hpp>
#include <vine/graphics/DrawAbi.hpp>
#include <vine/graphics/LightAbi.hpp>
#include <vine/graphics/MaterialAbi.hpp>
#include <vine/graphics/ShaderAbi.hpp>

VN_BACKEND_VK_NS_BEGIN

namespace
{

using detail::kBaseColorSlot;
using detail::kFullscreenSamplerBindings;
using detail::kTextureSlots;

/**
 * @brief Copies a column-major double matrix into a column-major float array.
 *
 * @param source      The matrix (element (row, column) access).
 * @param destination The sixteen floats, column-major.
 */
void copyMatrix(const vn::math::Mat4d& source, std::array<float, 16>& destination) noexcept
{
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            destination[column * 4 + row] = static_cast<float>(source(row, column));
        }
    }
}

/**
 * @brief Answers whether two viewports state the same rectangle and depth range.
 *
 * @param left  One viewport.
 * @param right The other.
 * @return true when recording either one would leave the command buffer in the same state.
 */
bool sameViewport(const VkViewport& left, const VkViewport& right) noexcept
{
    return left.x == right.x && left.y == right.y && left.width == right.width && left.height == right.height &&
           left.minDepth == right.minDepth && left.maxDepth == right.maxDepth;
}

/**
 * @brief Answers whether two scissors state the same rectangle.
 *
 * @param left  One scissor.
 * @param right The other.
 * @return true when recording either one would leave the command buffer in the same state.
 */
bool sameScissor(const VkRect2D& left, const VkRect2D& right) noexcept
{
    return left.offset.x == right.offset.x && left.offset.y == right.offset.y && left.extent.width == right.extent.width &&
           left.extent.height == right.extent.height;
}

/**
 * @brief Folds the SDK's clip space into the device's: y down, and z into the [0, 1] reverse-Z range.
 *
 * @details
 * - The SDK's camera builds an OpenGL-style projection (y up, near at clip z = -1, far at +1) - it is
 *   backend-neutral - while Vulkan defines framebuffer coordinates with the origin at the TOP-left and a depth
 *   range of [0, 1] that this backend reads with the GREATER comparison (see StateMapping::compareOp): a nearer
 *   fragment must own the LARGER stored value.
 * - One matrix carries both parts: y is negated (diag(1, -1, 1, 1) makes the picture upright in the device's
 *   top-left framebuffer space) and z is mapped to `0.5 - 0.5 z` (near -1 -> 1, far +1 -> 0, matching the depth the
 *   pass clears to). The winding this leaves is stated once, by measurement, in StateMapping::kFrontFace.
 * - FOLDING ONLY Y WAS A DEPTH BUG: the fragments' stored depths kept the OpenGL direction, so with GREATER the
 *   FARTHER fragment won whenever two overlapped. A test that states its depths in the folded direction agrees with
 *   itself and misses it - the depth has to be read back against the folded convention.
 *
 * @param projection The camera's clip-space projection.
 * @return The same projection in the device's clip convention.
 */
vn::math::Mat4d foldToDeviceClip(const vn::math::Mat4d& projection) noexcept
{
    vn::math::Mat4d fold{}; // identity: x and w are the same in both conventions
    fold(1, 1) = -1.0;      // the device's NDC is y-down
    fold(2, 2) = -0.5;      // reverse-Z: the SDK's near (-1) becomes 1, its far (+1) becomes 0
    fold(2, 3) = 0.5;
    return fold * projection;
}

/**
 * @brief Fills the push range from a camera projection ALREADY folded to the device's clip convention and one
 *        drawable's model-view placement.
 *
 * @details
 * - THE MODEL-VIEW PRODUCT IS THE CALLER'S (`view * model`): the draw block's normal matrix is the inverse transpose
 *   of the same product (`packDrawBlock`), so a recorded command multiplies it ONCE and hands the one value to both
 *   consumers.
 * - THE FOLDED PROJECTION IS THE PACKET'S: the camera belongs to the draw packet, not to one command of it, so the
 *   caller folds it once per packet (see ContentDraw::record) and this function only copies the bytes.
 *
 * @param folded_projection The camera's projection in the device's clip convention (see foldToDeviceClip).
 * @param model_view        `view * model` for THIS drawable, column-major.
 * @return The range's bytes.
 */
detail::PushRangeConstants pushConstantsOf(const vn::math::Mat4d& folded_projection, const vn::math::Mat4d& model_view) noexcept
{
    detail::PushRangeConstants push{};
    copyMatrix(folded_projection, push.projection);
    copyMatrix(model_view, push.model_view);
    return push;
}

/**
 * @brief Packs a draw's announced lights and counts what the block does not represent.
 *
 * @details
 * - THE ONE ARITHMETIC `LightAbi.hpp` DESCRIBES, in the party that packs the block (`G4`): `packLightBlock` answers how
 *   many announced lights the block represents (the synthesized ambient fill excluded), and the difference from how many
 *   TYPED lights the draw announced is what a backend reports once per episode. Counting the ambient out is why the two
 *   halves are counted here rather than by comparing `values().size()` with the count: an ambient light takes no slot.
 * - A light that takes no slot for its own reason (a positional light nobody placed) lands in the difference too: it is
 *   a light the picture does not have, which is exactly what the report states.
 * - It runs once per draw on the recording path and adds no allocation: one walk over the announced values.
 *
 * @param draw  The draw whose light announcement is packed.
 * @param block Receives the block (every field written; see `packLightBlock`).
 * @return The announced / represented typed-light counts (see ContentDraw::LightCounts).
 */
ContentDraw::LightCounts packLights(const vn::graphics::DrawPacket& draw, vn::graphics::VineLightsBlock& block) noexcept
{
    if (draw.light_values == nullptr) {
        (void)vn::graphics::packLightBlock({}, draw.view.camera, block);
        return {}; // nothing announced, nothing left out
    }
    const std::span<const vn::graphics::LightValue> values      = draw.light_values->values();
    const std::size_t                               represented = vn::graphics::packLightBlock(values, draw.view.camera, block);
    ContentDraw::LightCounts                        counts{};
    bool                                             ambient_announced = false;
    for (const vn::graphics::LightValue& light : values) {
        if (!light.enabled) {
            continue;
        }
        if (light.type == vn::graphics::LightType::Ambient) {
            ambient_announced = true; // the ambient field is not a slot (see kMaxLights' note)
            continue;
        }
        ++counts.announced;
    }
    // AN UNLIT BLOCK (no camera) REPRESENTS NOTHING, the ambient included: every announced typed light is then in the
    // difference, which is the truth - the picture is unlit (`packLightBlock` answers 0 for that case).
    counts.represented = represented - ((ambient_announced && represented > 0U) ? 1U : 0U);
    return counts;
}

/**
 * @brief Packs the shadow block one draw packet shades with (see ShaderAbi.hpp `VineShadowBlock`).
 *
 * @details
 * - THE MAP'S IDENTITY IS SOMEBODY ELSE'S STATEMENT: the target says whose shadow it is (`RenderTarget::shadowOf`) and
 *   the producer published how to read it (`setProducerViewProjection`). This function only checks whether that map can
 *   shade THIS call - it never infers a map from an input's depth.
 * - FOUR FACTS DECIDE THE SWITCH, and each of them can turn it off on its own: no map, no published matrix, no view to
 *   map from, or a map whose light this call did not announce as an enabled caster of a kind that has a map
 *   (directional or spot). The light must also have taken a slot in the light block, because `params.w` names the
 *   light whose term the map scales - a slot the block cannot carry would scale somebody else's.
 * - THE MATRIX IS `light clip <- world` TIMES `world <- this view`: a fragment's view position is what the shading
 *   has, and the map's space is where it must be compared. It stays in the SDK's clip convention (y up, z in [-1, 1]):
 *   the shader's own conversion to the map's texel space and reverse-Z depth is the ABI's statement, and a matrix
 *   folded here would be a second one.
 * - `params` is {enabled, the casting light's OWN bias, its strength, its slot}: the bias and the strength come from
 *   `ShadowSettings` (a private default would be the second answer this ABI exists to prevent).
 *
 * @param shadow The map this pass samples (see ShadowSource), or an empty one for none.
 * @param draw   The draw packet: its camera (the view space to map from) and the lights it announced.
 * @return The block; every field is written and the switch is off when the map cannot shade this call.
 */
vn::graphics::VineShadowBlock buildShadowBlock(const ShadowSource& shadow, const vn::graphics::DrawPacket& draw) noexcept
{
    vn::graphics::VineShadowBlock block{};
    if (shadow.light.isNull() || !shadow.has_view_projection || shadow.view == VK_NULL_HANDLE || !draw.view.camera.present ||
        draw.light_values == nullptr)
    {
        return block;
    }

    const std::span<const vn::graphics::LightValue> announced = draw.light_values->values();
    const vn::graphics::LightValue*                caster    = nullptr;
    for (const vn::graphics::LightValue& light : announced) {
        if (light.id == shadow.light) {
            caster = &light;
            break;
        }
    }
    if (caster == nullptr || !caster->enabled || !caster->cast_shadow ||
        (caster->type != vn::graphics::LightType::Directional && caster->type != vn::graphics::LightType::Spot))
    {
        return block;
    }

    const std::size_t slot = vn::graphics::packedSlotOf(announced, shadow.light);
    if (slot >= vn::graphics::kMaxLights) {
        return block;
    }

    const vn::math::Mat4d view_to_light = shadow.view_projection * draw.view.camera.view.inverted();
    copyMatrix(view_to_light, block.view_to_light);
    block.params = { 1.0F, caster->shadow_bias, caster->shadow_strength, static_cast<float>(slot) };
    return block;
}

} // namespace

ContentDraw::ContentDraw(ContentCaches& device_caches, FrameScratch& frame_scratch) noexcept
  : caches_(device_caches)
  , scratch_(frame_scratch)
{
}

void ContentDraw::beginFrame(const std::size_t material_count)
{
    // A NEW COMMAND BUFFER HOLDS NOTHING (see the header): what the last frame set is not a fact about this one.
    recorded_ = RecordedState{};
    // Clearing in place keeps the binding shadows' capacity across frames (they are compared and copied per draw).
    bound_buffers_.clear();
    bound_offsets_.clear();
    // The frame head's material entries are new values for the new ring; the states are one vector slot each, with
    // capacity kept when the material count fits.
    material_states_.assign(material_count, MaterialState{});
}

std::uint64_t ContentDraw::stateCommands() const noexcept
{
    return state_commands_;
}

std::uint64_t ContentDraw::bufferBinds() const noexcept
{
    return buffer_binds_;
}

std::uint64_t ContentDraw::materialPacks() const noexcept
{
    return material_packs_;
}

std::uint64_t ContentDraw::contentSetReuses() const noexcept
{
    return content_set_reuses_;
}

std::uint64_t ContentDraw::batchCount() const noexcept
{
    return batch_count_;
}

std::uint64_t ContentDraw::batchRuns() const noexcept
{
    return batch_runs_;
}

std::uint64_t ContentDraw::indirectDraws() const noexcept
{
    return indirect_draws_;
}

std::uint64_t ContentDraw::batchRecords() const noexcept
{
    return batch_records_;
}

std::uint64_t ContentDraw::fallbackDraws() const noexcept
{
    return fallback_draws_;
}

void ContentDraw::bindPipeline(const VolkDeviceTable& table, const VkCommandBuffer commands, const VkPipeline pipeline) noexcept
{
    if (recorded_.pipeline == pipeline) {
        return;
    }
    table.vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    ++state_commands_;
    // THE STATE SURVIVES THE BIND, BECAUSE THE DYNAMIC SET IS A CONSTANT HERE. A bind resets no dynamic state, and a
    // value only stops being usable when the NEW pipeline does not declare that state. Every pipeline this backend
    // builds - content and full-screen alike - comes from `buildPipeline`, which declares one list of twelve dynamic
    // states, so every value the buffer holds is still a value the new pipeline reads: re-stating the rectangle after
    // each bind would be one command per item with no new meaning (the case `TwoAlternatingPipelinesRestateNoState`
    // pins it). An edit that gives a SECOND builder a narrower list must reset the shadow where it binds.
    recorded_.pipeline = pipeline;
}

void ContentDraw::recordCallState(const VolkDeviceTable& table,
                                  const VkCommandBuffer commands,
                                  const VkViewport&     viewport,
                                  const VkRect2D&       scissor,
                                  const DynamicState&   dynamic,
                                  const std::uint32_t   color_attachments,
                                  const bool            reverses_winding) noexcept
{
    // THE RECTANGLE IS A PASS FACT (it is computed from the pass' draw size), so a pass with N draws used to state it N
    // times. Now it is stated when it differs - which, inside one pass, is never after the first draw.
    if (!recorded_.wasSet(DynamicStateField::Viewport) || !sameViewport(recorded_.viewport, viewport)) {
        table.vkCmdSetViewport(commands, 0U, 1U, &viewport);
        recorded_.viewport     = viewport;
        recorded_.markSet(DynamicStateField::Viewport);
        ++state_commands_;
    }
    if (!recorded_.wasSet(DynamicStateField::Scissor) || !sameScissor(recorded_.scissor, scissor)) {
        table.vkCmdSetScissor(commands, 0U, 1U, &scissor);
        recorded_.scissor     = scissor;
        recorded_.markSet(DynamicStateField::Scissor);
        ++state_commands_;
    }

    // THE STATE SNAPSHOT IS `DynamicState`, resolved once by the caller; the device's range is this layer's clamp
    // (a width above it is an invalid command).
    const float line_width = std::clamp(dynamic.line_width, 1.0F, caches_.lineWidthLimit());
    if (!recorded_.wasSet(DynamicStateField::LineWidth) || recorded_.line_width != line_width) {
        table.vkCmdSetLineWidth(commands, line_width);
        recorded_.line_width     = line_width;
        recorded_.markSet(DynamicStateField::LineWidth);
        ++state_commands_;
    }
    if (!recorded_.wasSet(DynamicStateField::DepthBias) || recorded_.depth_bias_units != dynamic.polygon_offset.units ||
        recorded_.depth_bias_factor != dynamic.polygon_offset.factor) {
        table.vkCmdSetDepthBias(commands, dynamic.polygon_offset.units, 0.0F, dynamic.polygon_offset.factor);
        recorded_.depth_bias_units  = dynamic.polygon_offset.units;
        recorded_.depth_bias_factor = dynamic.polygon_offset.factor;
        recorded_.markSet(DynamicStateField::DepthBias);
        ++state_commands_;
    }

    // THE RASTER HALF: cull, polygon mode, depth test/write/compare and blend - commands since `T54`, each stated only
    // when it differs from what the buffer already holds.
    const VkPolygonMode polygon = StateMapping::polygonMode(dynamic.polygon_mode, caches_.fillModeNonSolid());
    if (!recorded_.wasSet(DynamicStateField::Raster) || recorded_.polygon != polygon) {
        table.vkCmdSetPolygonModeEXT(commands, polygon);
        recorded_.polygon = polygon;
        ++state_commands_;
    }
    const VkCullModeFlags cull = StateMapping::cullMode(dynamic.cull_mode);
    if (!recorded_.wasSet(DynamicStateField::Raster) || recorded_.cull != cull) {
        table.vkCmdSetCullMode(commands, cull);
        recorded_.cull = cull;
        ++state_commands_;
    }
    // THE FRONT FACE FOLLOWS THE DRAW, NOT THE PICTURE (graphics-scene.md §2.13, `DrawItem::reversesWinding`): a
    // mirrored placement presents the authored front clockwise, so this draw is told which enumerator is its front -
    // and then `CullMode` and `gl_FrontFacing` (two-sided shading) both mean the AUTHORED side. Unmirrored draws keep
    // the pipeline's constant, so the usual pass states nothing here.
    const VkFrontFace front_face = StateMapping::frontFace(reverses_winding);
    if (!recorded_.wasSet(DynamicStateField::Raster) || recorded_.front_face != front_face) {
        table.vkCmdSetFrontFace(commands, front_face);
        recorded_.front_face = front_face;
        ++state_commands_;
    }
    const VkBool32 depth_test = dynamic.depth.test ? VK_TRUE : VK_FALSE;
    if (!recorded_.wasSet(DynamicStateField::Raster) || recorded_.depth_test != depth_test) {
        table.vkCmdSetDepthTestEnable(commands, depth_test);
        recorded_.depth_test = depth_test;
        ++state_commands_;
    }
    const VkBool32 depth_write = dynamic.depth.write ? VK_TRUE : VK_FALSE;
    if (!recorded_.wasSet(DynamicStateField::Raster) || recorded_.depth_write != depth_write) {
        table.vkCmdSetDepthWriteEnable(commands, depth_write);
        recorded_.depth_write = depth_write;
        ++state_commands_;
    }
    const VkCompareOp depth_compare = StateMapping::compareOp(dynamic.depth.compare);
    if (!recorded_.wasSet(DynamicStateField::Raster) || recorded_.depth_compare != depth_compare) {
        table.vkCmdSetDepthCompareOp(commands, depth_compare);
        recorded_.depth_compare = depth_compare;
        ++state_commands_;
    }
    recorded_.markSet(DynamicStateField::Raster);

    // A DEPTH-ONLY PASS HAS NO ATTACHMENT TO BLEND INTO, so it states no blend at all - the content rule for an MRT
    // target too (its attachments hold data, not a surface), which is why "enabled" is decided here rather than sent.
    if (color_attachments == 0U) {
        return;
    }
    const VkBool32      blend_enabled = color_attachments == 1U && dynamic.blend.enabled ? VK_TRUE : VK_FALSE;
    const VkBlendFactor blend_src     = StateMapping::blendFactor(dynamic.blend.src);
    const VkBlendFactor blend_dst     = StateMapping::blendFactor(dynamic.blend.dst);
    if (recorded_.wasSet(DynamicStateField::Blend) && recorded_.blend_enabled == blend_enabled && recorded_.blend_src == blend_src && recorded_.blend_dst == blend_dst &&
        recorded_.blend_attachments == color_attachments) {
        return;
    }
    constexpr std::uint32_t kChunk = 8U;
    VkColorBlendEquationEXT equations[kChunk]{};
    for (VkColorBlendEquationEXT& equation : equations) {
        equation.srcColorBlendFactor = blend_src;
        equation.dstColorBlendFactor = blend_dst;
        equation.colorBlendOp        = VK_BLEND_OP_ADD;
        equation.srcAlphaBlendFactor = blend_src;
        equation.dstAlphaBlendFactor = blend_dst;
        equation.alphaBlendOp        = VK_BLEND_OP_ADD;
    }
    for (std::uint32_t first = 0; first < color_attachments; first += kChunk) {
        const std::uint32_t count = std::min(kChunk, color_attachments - first);
        VkBool32            flags[kChunk]{};
        for (std::uint32_t index = 0; index < count; ++index) {
            flags[index] = blend_enabled;
        }
        table.vkCmdSetColorBlendEnableEXT(commands, first, count, flags);
        table.vkCmdSetColorBlendEquationEXT(commands, first, count, equations);
        state_commands_ += 2U;
    }
    recorded_.blend_enabled     = blend_enabled;
    recorded_.blend_src         = blend_src;
    recorded_.blend_dst         = blend_dst;
    recorded_.blend_attachments = color_attachments;
    recorded_.markSet(DynamicStateField::Blend);
}

void ContentDraw::writeMaterialSlice(const VkDeviceSize slice, const vn::graphics::VineMaterialBlock& material) const noexcept
{
    std::byte* const bytes = scratch_.slicePointer(slice);
    if (bytes == nullptr) {
        return;
    }
    std::memcpy(bytes, &material, sizeof(material));
}

void ContentDraw::writeDrawSlice(const VkDeviceSize slice, const vn::graphics::VineDrawBlock& draw) const noexcept
{
    std::byte* const bytes = scratch_.slicePointer(slice);
    if (bytes == nullptr) {
        return;
    }
    std::memcpy(bytes, &draw, sizeof(draw));
}

void ContentDraw::writePacketSlice(const VkDeviceSize                    slice,
                                   const vn::graphics::VineLightsBlock&  lights,
                                   const vn::graphics::VineShadowBlock&  shadow) const noexcept
{
    std::byte* const bytes = scratch_.slicePointer(slice);
    if (bytes == nullptr) {
        return;
    }
    std::memcpy(bytes, &lights, sizeof(lights));
    // THE SHADOW BLOCK is the call's own statement (see buildShadowBlock); its `params.x = 0` is the engine's "no
    // shadow reached this pass" switch, which is what a pass that samples no map states.
    std::memcpy(bytes + scratch_.shadowOffset(), &shadow, sizeof(shadow));
}

ContentDraw::FullscreenSource ContentDraw::FullscreenSource::fromTarget(const TargetObjects& target) noexcept
{
    FullscreenSource source;
    source.views       = target.colors.pictureViews();
    source.view_tokens = target.colors.pictureTokens();
    // THE DEPTH PICTURE IS PART OF THE PICTURE SET WHILE THE ABI HAS A SLOT LEFT FOR IT: a borrowed depth owns no
    // sampleable picture (`depthPictureView` is null), and an unread multisampled depth owns no resolve picture.
    if (target.desc.sampled_depth && target.colors.pictureViews().size() < kFullscreenSamplerBindings) {
        source.depth_view  = target.depthPictureView();
        source.depth_token = target.depthPictureViewToken();
    }
    return source;
}

ContentDraw::DrawScope ContentDraw::DrawScope::forPass(const VkCommandBuffer         commands,
                                                      const VkExtent2D              extent,
                                                      const FrameHead&              head,
                                                      const ShadowSource            shadow,
                                                      const vn::graphics::PassDraw& pass) noexcept
{
    DrawScope scope;
    scope.commands = commands;
    scope.head     = &head;
    scope.shadow   = shadow;
    // THE PASS' RECTANGLE, OR THE WHOLE TARGET (a pass without a viewport draws all of it) - computed ONCE for the
    // pass instead of once per draw (see the header: it is a pass fact, `T54`).
    if (pass.viewport.has_value() && pass.viewport->isValid()) {
        scope.viewport.x      = static_cast<float>(pass.viewport->x);
        scope.viewport.y      = static_cast<float>(pass.viewport->y);
        scope.viewport.width  = static_cast<float>(pass.viewport->width);
        scope.viewport.height = static_cast<float>(pass.viewport->height);
        scope.scissor.offset  = VkOffset2D{ pass.viewport->x, pass.viewport->y };
        scope.scissor.extent  = VkExtent2D{ static_cast<std::uint32_t>(pass.viewport->width), static_cast<std::uint32_t>(pass.viewport->height) };
    }
    else {
        scope.viewport.x      = 0.0F;
        scope.viewport.y      = 0.0F;
        scope.viewport.width  = static_cast<float>(extent.width);
        scope.viewport.height = static_cast<float>(extent.height);
        scope.scissor.offset  = VkOffset2D{ 0, 0 };
        scope.scissor.extent  = extent;
    }
    scope.viewport.minDepth = 0.0F;
    scope.viewport.maxDepth = 1.0F;
    if (pass.depth_range.has_value() && pass.depth_range->isValid()) {
        // The pass' depth BAND: min is the far end, max the near end (see DepthRange), which is exactly Vulkan's
        // minDepth/maxDepth pair under reverse-Z.
        const std::pair<float, float> depth = StateMapping::viewportDepth(pass.depth_range);
        scope.viewport.minDepth            = depth.first;
        scope.viewport.maxDepth            = depth.second;
    }
    return scope;
}

ContentDraw::CallSetup ContentDraw::setupCall(const DrawScope& scope, const vn::graphics::DrawPacket& draw) const noexcept
{
    CallSetup setup;
    setup.commands       = scope.commands;
    setup.head           = scope.head;
    setup.shadow         = scope.shadow;
    setup.viewport       = scope.viewport;
    setup.scissor        = scope.scissor;
    setup.sampled_layout = stateOf(ImageLayout::ShaderReadOnly).layout;
    const bool has_shadow_view = setup.shadow.view != VK_NULL_HANDLE;
    setup.shadow_view         = has_shadow_view ? setup.shadow.view : setup.head->stand_in_view;
    setup.shadow_view_token   = has_shadow_view ? setup.shadow.view_token : setup.head->stand_in_view_token;
    const bool has_shadow_sampler = setup.head->shadow_sampler != VK_NULL_HANDLE;
    setup.shadow_sampler        = has_shadow_sampler ? setup.head->shadow_sampler : setup.head->stand_in_sampler;
    setup.shadow_sampler_token  = has_shadow_sampler ? setup.head->shadow_sampler_token : setup.head->stand_in_sampler_token;
    setup.packed_lights  = packLights(draw, setup.lights_block);
    setup.shadow_block   = buildShadowBlock(setup.shadow, draw);
    return setup;
}

void ContentDraw::record(const DrawScope&                         scope,
                         const vn::graphics::DrawPacket&          draw,
                         const std::span<const FrameHead::DrawPlan> plans,
                         ContentRefusal* const                    refusal,
                         LightCounts* const                       lights)
{
    ContentRefusal  local;
    ContentRefusal& out = refusal != nullptr ? *refusal : local;
    out.clear();
    if (lights != nullptr) {
        *lights = LightCounts{};
    }
    if (!caches_.ready() || !scratch_.ready() || scope.head == nullptr || scope.commands == VK_NULL_HANDLE || draw.commands == nullptr) {
        return;
    }
    recordContentCommands(scope, draw, *draw.commands, plans, out, lights, false);
}

void ContentDraw::recordContentCommands(const DrawScope&                           scope,
                                         const vn::graphics::DrawPacket&            draw,
                                         const std::span<const vn::graphics::DrawItem> command_items,
                                         const std::span<const FrameHead::DrawPlan> plans,
                                         ContentRefusal&                            out,
                                         LightCounts* const                         lights,
                                         const bool                                 count_fallback)
{
    // NO CAMERA MEANS NO DRAW (see DrawPacket::camera): the pass issues nothing, and that is not a failure.
    if (!draw.view.camera.present) {
        return;
    }
    if (draw.kind != vn::graphics::DrawKind::Scene) {
        out.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                   contentRefusalCode(ContentRefusalCause::WrongPath),
                   vn::String(u8"vk: a full-screen draw reached the content path (it has its own recordFullscreen)"));
        return;
    }
    // ONE PLAN PER COMMAND IS THE FRAME HEAD'S CONTRACT (see FrameHead::DrawPlan): a caller that resolved only
    // some of them would record a draw nobody resolved, so this call refuses rather than guessing.
    if (plans.size() < command_items.size()) {
        out.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                   contentRefusalCode(ContentRefusalCause::PlanMissing),
                   vn::String(u8"vk: the frame head did not resolve every command of this draw packet"));
        return;
    }
    // THE 1x1 WHITE STAND-IN was made at the frame head (see ContentPlanner::resolveTextures), outside the render
    // pass - the only place its copy is legal. A frame without one binds nothing, so it records nothing.
    if (command_items.empty()) {
        return; // nothing named, nothing drawn (not a refusal: the call is simply empty)
    }
    if (scope.head->stand_in_view == VK_NULL_HANDLE) {
        out.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                   contentRefusalCode(ContentRefusalCause::StandInMissing),
                   vn::String(u8"vk: the 1x1 stand-in every absent texture slot binds could not be made"));
        return;
    }

    // THE PASS' RECTANGLE comes with the scope (see DrawScope::forPass): it is a pass fact, resolved once.
    const CallSetup setup = setupCall(scope, draw);
    const vn::math::Mat4d folded_projection = foldToDeviceClip(draw.view.camera.projection);
    // THE PACKET'S CONSTANTS ARE WRITTEN ONCE (see FrameScratch): the light and shadow blocks belong to the packet,
    // not to one of its commands, so every draw slice shares this packet slice through its dynamic offsets.
    VkDeviceSize packet_slice = 0;
    if (!scratch_.reservePacketSlice(packet_slice)) {
        out.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                   contentRefusalCode(ContentRefusalCause::UniformRingFull),
                   vn::String(u8"vk: the frame's uniform ring is full; this draw packet was skipped"));
        return;
    }
    writePacketSlice(packet_slice, setup.lights_block, setup.shadow_block);
    recordContentCommandsUsing(scope, draw, command_items, plans, out, lights, count_fallback, setup, packet_slice, folded_projection);
}

void ContentDraw::recordContentCommandsUsing(const DrawScope&                           scope,
                                             const vn::graphics::DrawPacket&            draw,
                                             const std::span<const vn::graphics::DrawItem> command_items,
                                             const std::span<const FrameHead::DrawPlan> plans,
                                             ContentRefusal&                            out,
                                             LightCounts* const                         lights,
                                             const bool                                 count_fallback,
                                             const CallSetup&                           setup,
                                             const VkDeviceSize                         packet_slice,
                                             const vn::math::Mat4d&                     folded_projection)
{
    const FrameHead&       head          = *scope.head;
    const VkCommandBuffer  commands      = setup.commands;
    const VolkDeviceTable& table         = caches_.table();
    const VkPipelineLayout content_layout = caches_.contentPipelineLayout();
    const VkImageLayout    sampled_layout = setup.sampled_layout;
    const VkImageView      shadow_view    = setup.shadow_view;
    const VkSampler        shadow_sampler = setup.shadow_sampler;

    const auto refuse = [&out](vn::graphics::DiagnosticCategory kind, const char8_t* const code, vn::String text) {
        out.refuse(kind, code, std::move(text));
    };


    for (std::size_t command_index = 0; command_index < command_items.size(); ++command_index) {
        const vn::graphics::DrawItem& command = command_items[command_index];
        const FrameHead::DrawPlan&         plan    = plans[command_index];
        // A COMMAND THE HEAD COULD NOT RESOLVE IS SKIPPED, AND THE HEAD ALREADY SAID WHY (see planCommand): the
        // draw packet's refusal carries that reason, and a later command still records.
        if (plan.pipeline == VK_NULL_HANDLE) {
            continue;
        }
        // THE MATERIAL ENTRY IS THE FRAME HEAD'S: one value per declaration, shared by every draw that names it.
        // Its slots, presence bits and description were resolved once under the cache lock, so the recorder reads the
        // entry directly by the plan's index and never copies a five-slot array per plan.
        const FrameHead::Material& material_plan = head.materials()[plan.material_entry];
        // THE BASE COLOR SLOT IS THE ONLY ONE A CUBE BINDING CAN USE (see graphics-material.md §2.9): when its binding
        // is the stand-in rather than an uploaded cube, the cube stand-in must exist.
        if (plan.variant.cube_texcoord && !material_plan.slots[kBaseColorSlot].present && head.stand_in_cube_view == VK_NULL_HANDLE) {
            out.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                       contentRefusalCode(ContentRefusalCause::StandInMissing),
                       vn::String(u8"vk: the 1x1 cube stand-in a cube-sampled BaseColor slot binds could not be made"));
            continue;
        }
        const vn::graphics::ResolvedCommandState& resolved = plan.resolved;
        MaterialState&                            material_state = material_states_[plan.material_entry];

        // ONE MATERIAL SLICE PER RESOLVED MATERIAL ENTRY, SHARED BY EVERY DRAW OF THIS FRAME (see FrameScratch): the
        // material block is 80 B and is the same bytes for every chunk placement of one material, so packing and
        // writing it once removes both the per-draw copy and most of the ring's per-draw growth. The entry's presence
        // bits are part of what `packMaterialBlock` writes, so two draws whose slots resolved differently have two
        // entries and never share bytes.
        if (!material_state.slice_reserved) {
            VkDeviceSize material_slice = 0;
            if (!scratch_.reserveMaterialSlice(material_slice)) {
                refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                       contentRefusalCode(ContentRefusalCause::UniformRingFull),
                       vn::String(u8"vk: the frame's uniform ring is full; this draw was skipped"));
                continue;
            }
            // The material block's DEFAULTS are the default material's values, so a call with no material packs nothing
            // (see packMaterialBlock).
            vn::graphics::VineMaterialBlock material_block{};
            if (material_plan.description != nullptr) {
                vn::graphics::packMaterialBlock(material_plan.description->values(), material_plan.texture_flags, material_block);
            }
            writeMaterialSlice(material_slice, material_block);
            material_state.slice          = material_slice;
            material_state.slice_reserved = true;
            ++material_packs_;
        }
        const VkDeviceSize material_slice = material_state.slice;

        // ONE DRAW SLICE OF THE FRAME'S RING, WRITTEN BY OFFSET (see UniformRing): no buffer is created for this
        // draw, and a frame that does not fit skips the draw and grows the ring before the next one.
        VkDeviceSize slice = 0;
        if (!scratch_.reserveDrawSlice(slice)) {
            refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                   contentRefusalCode(ContentRefusalCause::UniformRingFull),
                   vn::String(u8"vk: the frame's uniform ring is full; this draw was skipped"));
            continue;
        }
        // THE PLACEMENT, BUILT ONCE: `view * model` feeds the push range below and the draw block's normal matrix
        // (the inverse transpose of the same product), so the two consumers cannot see two placements.
        const vn::math::Mat4d       model_view = draw.view.camera.view * command.model_matrix;
        vn::graphics::VineDrawBlock draw_block{};
        (void)vn::graphics::packDrawBlock(command.model_matrix, model_view, command.opacity, resolved.state.pointSize, draw_block);
        writeDrawSlice(slice, draw_block);

        // THE CONTENT SET BELONGS TO THE MATERIAL ENTRY AND THE PASS' SHADOW PAIR: the first draw of a material in a
        // pass builds the five-slot descriptor key and asks the set cache, and every later draw of that material in
        // the same pass reuses the handle. The pass' shadow is constant across its draws, so the one cached set serves
        // the whole pass without a per-draw hash lookup.
        VkDescriptorSet content_set = VK_NULL_HANDLE;
        if (material_state.set_attempted && material_state.set_shadow_view == shadow_view &&
            material_state.set_shadow_sampler == shadow_sampler && material_state.set_shadow_view_token == setup.shadow_view_token &&
            material_state.set_shadow_sampler_token == setup.shadow_sampler_token) {
            content_set = material_state.content_set;
            if (content_set != VK_NULL_HANDLE) {
                ++content_set_reuses_;
            }
        }
        else {
            // THE SLOTS: the frame head resolved each one (uploaded view or the stand-in), and the presence bits are
            // the shading's own switch - a slot the cache could not serve stays absent rather than reading stale
            // bytes.
            std::array<SampledBinding, kTextureSlots> slots{};
            for (std::uint32_t slot_index = 0; slot_index < kTextureSlots; ++slot_index) {
                const FrameHead::SlotBinding& binding = material_plan.slots[slot_index];
                slots[slot_index].view          = binding.view;
                slots[slot_index].view_token    = binding.view_token;
                slots[slot_index].sampler       = binding.sampler;
                slots[slot_index].sampler_token = binding.sampler_token;
                slots[slot_index].layout        = sampled_layout;
            }
            content_set                               = scratch_.contentSetFor(slots, shadow_view, setup.shadow_view_token, shadow_sampler, setup.shadow_sampler_token);
            material_state.content_set                = content_set;
            material_state.set_shadow_view            = shadow_view;
            material_state.set_shadow_sampler         = shadow_sampler;
            material_state.set_shadow_view_token      = setup.shadow_view_token;
            material_state.set_shadow_sampler_token   = setup.shadow_sampler_token;
            material_state.set_attempted              = true;
        }
        const VkDescriptorSet draw_set = content_set != VK_NULL_HANDLE ? scratch_.drawSetFor() : VK_NULL_HANDLE;
        if (content_set == VK_NULL_HANDLE || draw_set == VK_NULL_HANDLE) {
            refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                   contentRefusalCode(ContentRefusalCause::DescriptorSetMissing),
                   vn::String(u8"vk: the descriptor cache could not hand out a set"));
            continue;
        }

        bindPipeline(table, commands, plan.pipeline);
        // THE STATE, ONE SHADOW DIFF (see recordCallState): the pass' rectangle, the dynamic half and the raster half are
        // each stated when they differ from what this command buffer already holds - so a pass with N draws that share a
        // state states it once, and a pass whose draws differ pays exactly for the differences.
        const DynamicState dynamic = resolveDynamicState(resolved);
        recordCallState(table, commands, setup.viewport, setup.scissor, dynamic, plan.color_attachments, command.reversesWinding());
        const VkDescriptorSet sets[2]{ content_set, draw_set };
        // THE SLICES REACH THE SHADERS AS DYNAMIC OFFSETS, in binding order across both sets - the order the table in
        // ContentAbi names: the material slice, the shared packet slice's lights and shadow, then this draw's block.
        const std::uint32_t offsets[4]{ static_cast<std::uint32_t>(material_slice),
                                        static_cast<std::uint32_t>(packet_slice),
                                        static_cast<std::uint32_t>(packet_slice + scratch_.shadowOffset()),
                                        static_cast<std::uint32_t>(slice) };
        table.vkCmdBindDescriptorSets(commands,
                                      VK_PIPELINE_BIND_POINT_GRAPHICS,
                                      content_layout,
                                      0U,
                                      2U,
                                      sets,
                                      4U,
                                      offsets);

        const detail::PushRangeConstants push = pushConstantsOf(folded_projection, model_view);
        table.vkCmdPushConstants(commands,
                                 content_layout,
                                 VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                 0U,
                                 sizeof(push),
                                 &push);

        // THE BIND LISTS ARE THE RECORDER'S, NOT THE CALL'S (see bind_buffers_ in the header): a pass binds once per
        // command, and two vectors built per command made the recording path's allocations grow with its draw count
        // (measured: the per-frame count in `vk-backend.md` §9.1, most of it small vectors). Cleared and refilled here,
        // their storage is allocated once - when the widest geometry this driver has seen binds for the first time.
        bind_buffers_.clear();
        bind_offsets_.clear();
        const FrameHead::GeometryPlan& geometry_plan = head.geometryPlan(plan.geometry_plan);
        for (const FrameHead::DrawPlan::VertexBinding& stream : geometry_plan.vertex_streams) {
            // THE OFFSET IS THE CHANNEL'S, not zero: a segment of an arena binds the shared upload where its own first
            // vertex is (`ContentGeometry` derived it as first_scalar * sizeof(float)).
            bind_buffers_.push_back(stream.buffer);
            bind_offsets_.push_back(stream.offset);
        }
        if (plan.instance_buffer != VK_NULL_HANDLE) {
            // THE INSTANCE STREAM is the LAST binding; its arena slice offset is part of the bind offset.
            bind_buffers_.push_back(plan.instance_buffer);
            bind_offsets_.push_back(plan.instance_offset);
        }
        if (bind_buffers_ != bound_buffers_ || bind_offsets_ != bound_offsets_) {
            if (!bind_buffers_.empty()) {
                table.vkCmdBindVertexBuffers(
                  commands, 0U, static_cast<std::uint32_t>(bind_buffers_.size()), bind_buffers_.data(), bind_offsets_.data());
                ++buffer_binds_;
            }
            bound_buffers_ = bind_buffers_;
            bound_offsets_ = bind_offsets_;
        }

        const std::uint32_t instance_count = plan.instance_buffer != VK_NULL_HANDLE ? command.instance_count : 1U;
        const std::uint32_t first_instance = plan.instance_buffer != VK_NULL_HANDLE ? command.first_instance : 0U;
        if (plan.index_buffer != VK_NULL_HANDLE) {
            // ONE UPLOAD, N PRIMITIVES: the shared index stream starts at the buffer's own first element, so where this
            // primitive begins is `firstIndex` - a draw argument, not a second copy of the arena. The binding is
            // shadowed like the vertex streams: it persists until another index buffer replaces it.
            if (recorded_.index_buffer != plan.index_buffer || recorded_.index_offset != plan.index_offset) {
                table.vkCmdBindIndexBuffer(commands, plan.index_buffer, plan.index_offset, VK_INDEX_TYPE_UINT32);
                recorded_.index_buffer = plan.index_buffer;
                recorded_.index_offset = plan.index_offset;
                ++buffer_binds_;
            }
            if (lights != nullptr) {
                *lights = setup.packed_lights; // only a draw that is actually issued reports its light counts
            }
            if (count_fallback) {
                ++fallback_draws_;
            }
            table.vkCmdDrawIndexed(commands, plan.index_count, instance_count, plan.first_index, 0, first_instance);
        }
        else if (plan.vertex_count > 0U) {
            if (lights != nullptr) {
                *lights = setup.packed_lights;
            }
            if (count_fallback) {
                ++fallback_draws_;
            }
            table.vkCmdDraw(commands, plan.vertex_count, instance_count, 0U, first_instance);
        }
        else {
            refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                   contentRefusalCode(ContentRefusalCause::NothingToDraw),
                   vn::String(u8"vk: a draw named neither an index stream nor vertices"));
        }
    }
}

void ContentDraw::recordBatchPacket(const DrawScope&                              scope,
                                    const vn::graphics::DrawPacket&               draw,
                                    std::span<const FrameHead::BatchPlan>         batch_plans,
                                    std::span<const FrameHead::BatchRun>          runs,
                                    std::span<const vn::graphics::DrawItem>       fallback_commands,
                                    std::span<const FrameHead::DrawPlan>          fallback_plans,
                                    VkBuffer                                      batch_buffer,
                                    VkDescriptorSet                               batch_set,
                                    ContentRefusal* const                         refusal,
                                    LightCounts* const                            lights)
{
    ContentRefusal  local;
    ContentRefusal& out = refusal != nullptr ? *refusal : local;
    out.clear();
    if (lights != nullptr) {
        *lights = LightCounts{};
    }
    if (!caches_.ready() || !scratch_.ready() || scope.head == nullptr || scope.commands == VK_NULL_HANDLE) {
        return;
    }
    if (!draw.view.camera.present) {
        return;
    }
    if (draw.kind != vn::graphics::DrawKind::Scene) {
        out.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                   contentRefusalCode(ContentRefusalCause::WrongPath),
                   vn::String(u8"vk: a full-screen draw reached the batch content path"));
        return;
    }

    bool has_work = false;
    for (const FrameHead::BatchPlan& plan : batch_plans) {
        if (plan.fallback_count != 0U || plan.run_count != 0U) {
            has_work = true;
            break;
        }
    }
    if (!has_work) {
        return;
    }
    if (scope.head->stand_in_view == VK_NULL_HANDLE) {
        out.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                   contentRefusalCode(ContentRefusalCause::StandInMissing),
                   vn::String(u8"vk: the 1x1 stand-in every absent texture slot binds could not be made"));
        return;
    }
    if (fallback_plans.size() < fallback_commands.size()) {
        out.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                   contentRefusalCode(ContentRefusalCause::PlanMissing),
                   vn::String(u8"vk: the frame head did not resolve every command of this draw packet"));
        return;
    }

    const CallSetup       setup             = setupCall(scope, draw);
    const vn::math::Mat4d folded_projection = foldToDeviceClip(draw.view.camera.projection);
    VkDeviceSize          packet_slice      = 0;
    if (!scratch_.reservePacketSlice(packet_slice)) {
        out.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                   contentRefusalCode(ContentRefusalCause::UniformRingFull),
                   vn::String(u8"vk: the frame's uniform ring is full; this batch packet was skipped"));
        return;
    }
    writePacketSlice(packet_slice, setup.lights_block, setup.shadow_block);

    bool pushed_view = false;
    for (const FrameHead::BatchPlan& plan : batch_plans) {
        if (plan.fallback_count != 0U) {
            const std::size_t begin = plan.fallback_begin;
            const std::size_t count = plan.fallback_count;
            if (begin > fallback_commands.size() || count > fallback_commands.size() - begin ||
                begin > fallback_plans.size() || count > fallback_plans.size() - begin) {
                out.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                           contentRefusalCode(ContentRefusalCause::PlanMissing),
                           vn::String(u8"vk: a batch fallback plan range is out of bounds"));
                continue;
            }
            recordContentCommandsUsing(scope,
                                       draw,
                                       fallback_commands.subspan(begin, count),
                                       fallback_plans.subspan(begin, count),
                                       out,
                                       lights,
                                       true,
                                       setup,
                                       packet_slice,
                                       folded_projection);
            // A legacy command pushes the 128-byte legacy range over the batch view; the next batch run must push
            // VineBatchView again before binding its batch pipeline.
            pushed_view = false;
        }
        if (plan.run_count != 0U) {
            const std::size_t begin = plan.run_begin;
            const std::size_t count = plan.run_count;
            if (begin > runs.size() || count > runs.size() - begin) {
                out.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                           contentRefusalCode(ContentRefusalCause::PlanMissing),
                           vn::String(u8"vk: a batch run range is out of bounds"));
                continue;
            }
            if (batch_buffer == VK_NULL_HANDLE || batch_set == VK_NULL_HANDLE) {
                out.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                           contentRefusalCode(ContentRefusalCause::DescriptorSetMissing),
                           vn::String(u8"vk: the frame's batch record buffer is unavailable"));
                continue;
            }
            recordBatchRunsUsing(scope,
                                 draw,
                                 batch_plans,
                                 runs.subspan(begin, count),
                                 batch_buffer,
                                 batch_set,
                                 out,
                                 lights,
                                 setup,
                                 packet_slice,
                                 folded_projection,
                                 pushed_view);
        }
    }
}

void ContentDraw::recordBatchRunsUsing(const DrawScope&                       scope,
                                       const vn::graphics::DrawPacket&        draw,
                                       std::span<const FrameHead::BatchPlan>  batch_plans,
                                       std::span<const FrameHead::BatchRun>   runs,
                                       const VkBuffer                         batch_buffer,
                                       const VkDescriptorSet                  batch_set,
                                       ContentRefusal&                        out,
                                       LightCounts* const                     lights,
                                       const CallSetup&                       setup,
                                       const VkDeviceSize                     packet_slice,
                                       const vn::math::Mat4d&                 folded_projection,
                                       bool&                                  pushed_view)
{
    if (runs.empty() || batch_buffer == VK_NULL_HANDLE || batch_set == VK_NULL_HANDLE) {
        return;
    }

    const FrameHead&       head                   = *scope.head;
    const VkCommandBuffer  commands               = setup.commands;
    const VolkDeviceTable& table                  = caches_.table();
    const VkPipelineLayout batch_layout_constants = caches_.batchContentPipelineLayout();
    const VkImageLayout    sampled_layout         = setup.sampled_layout;
    const VkImageView      shadow_view            = setup.shadow_view;
    const VkSampler        shadow_sampler         = setup.shadow_sampler;
    const auto refuse = [&out](vn::graphics::DiagnosticCategory kind, const char8_t* const code, vn::String text) {
        out.refuse(kind, code, std::move(text));
    };

    vn::graphics::VineBatchView view_push{};
    vn::graphics::packBatchView(folded_projection, draw.view.camera.view, view_push);
    std::uint32_t last_counted_batch = std::numeric_limits<std::uint32_t>::max();

    for (const FrameHead::BatchRun& run : runs) {
        if (run.record_count == 0U || run.batch_plan >= batch_plans.size() || run.geometry_plan == FrameHead::kNoGeometryPlan ||
            run.record_buffer_offset > std::numeric_limits<std::uint32_t>::max())
        {
            continue;
        }
        const FrameHead::BatchPlan& plan = batch_plans[run.batch_plan];
        if (!plan.batch_abi || plan.pipeline == VK_NULL_HANDLE || plan.material_entry == FrameHead::kNoMaterial) {
            continue;
        }
        const FrameHead::Material& material_plan = head.materials()[plan.material_entry];
        if (plan.variant.cube_texcoord && !material_plan.slots[kBaseColorSlot].present && head.stand_in_cube_view == VK_NULL_HANDLE) {
            out.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                       contentRefusalCode(ContentRefusalCause::StandInMissing),
                       vn::String(u8"vk: the 1x1 cube stand-in a cube-sampled BaseColor slot binds could not be made"));
            continue;
        }
        MaterialState& material_state = material_states_[plan.material_entry];
        if (!material_state.slice_reserved) {
            VkDeviceSize material_slice = 0;
            if (!scratch_.reserveMaterialSlice(material_slice)) {
                refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                       contentRefusalCode(ContentRefusalCause::UniformRingFull),
                       vn::String(u8"vk: the frame's uniform ring is full; this batch draw was skipped"));
                continue;
            }
            vn::graphics::VineMaterialBlock material_block{};
            if (material_plan.description != nullptr) {
                vn::graphics::packMaterialBlock(material_plan.description->values(), material_plan.texture_flags, material_block);
            }
            writeMaterialSlice(material_slice, material_block);
            material_state.slice          = material_slice;
            material_state.slice_reserved = true;
            ++material_packs_;
        }
        const VkDeviceSize material_slice = material_state.slice;

        VkDescriptorSet content_set = VK_NULL_HANDLE;
        if (material_state.set_attempted && material_state.set_shadow_view == shadow_view &&
            material_state.set_shadow_sampler == shadow_sampler && material_state.set_shadow_view_token == setup.shadow_view_token &&
            material_state.set_shadow_sampler_token == setup.shadow_sampler_token) {
            content_set = material_state.content_set;
            if (content_set != VK_NULL_HANDLE) {
                ++content_set_reuses_;
            }
        }
        else {
            std::array<SampledBinding, kTextureSlots> slots{};
            for (std::uint32_t slot_index = 0; slot_index < kTextureSlots; ++slot_index) {
                const FrameHead::SlotBinding& binding = material_plan.slots[slot_index];
                slots[slot_index].view          = binding.view;
                slots[slot_index].view_token    = binding.view_token;
                slots[slot_index].sampler       = binding.sampler;
                slots[slot_index].sampler_token = binding.sampler_token;
                slots[slot_index].layout        = sampled_layout;
            }
            content_set = scratch_.contentSetFor(slots, shadow_view, setup.shadow_view_token, shadow_sampler, setup.shadow_sampler_token);
            material_state.content_set              = content_set;
            material_state.set_shadow_view          = shadow_view;
            material_state.set_shadow_sampler       = shadow_sampler;
            material_state.set_shadow_view_token    = setup.shadow_view_token;
            material_state.set_shadow_sampler_token = setup.shadow_sampler_token;
            material_state.set_attempted            = true;
        }
        if (content_set == VK_NULL_HANDLE) {
            refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                   contentRefusalCode(ContentRefusalCause::DescriptorSetMissing),
                   vn::String(u8"vk: the descriptor cache could not hand out a set"));
            continue;
        }

        bindPipeline(table, commands, plan.pipeline);
        const DynamicState dynamic = resolveDynamicState(plan.resolved);
        recordCallState(table, commands, setup.viewport, setup.scissor, dynamic, plan.color_attachments, run.reverses_winding);

        const VkDescriptorSet sets[2]{ content_set, batch_set };
        // THE DYNAMIC OFFSETS, in binding order across both sets: set 0's material/lights/shadow block, then set 1's
        // record chunk (the run's `record_buffer_offset` selects the chunk whose dynamic range fits the device limit).
        const std::uint32_t offsets[4]{ static_cast<std::uint32_t>(material_slice),
                                        static_cast<std::uint32_t>(packet_slice),
                                        static_cast<std::uint32_t>(packet_slice + scratch_.shadowOffset()),
                                        static_cast<std::uint32_t>(run.record_buffer_offset) };
        table.vkCmdBindDescriptorSets(commands,
                                      VK_PIPELINE_BIND_POINT_GRAPHICS,
                                      batch_layout_constants,
                                      0U,
                                      2U,
                                      sets,
                                      4U,
                                      offsets);
        if (!pushed_view) {
            table.vkCmdPushConstants(commands,
                                     batch_layout_constants,
                                     VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                     0U,
                                     sizeof(view_push),
                                     &view_push);
            pushed_view = true;
        }

        bind_buffers_.clear();
        bind_offsets_.clear();
        const FrameHead::GeometryPlan& geometry_plan = head.geometryPlan(run.geometry_plan);
        for (const FrameHead::DrawPlan::VertexBinding& stream : geometry_plan.vertex_streams) {
            bind_buffers_.push_back(stream.buffer);
            bind_offsets_.push_back(stream.offset);
        }
        if (bind_buffers_ != bound_buffers_ || bind_offsets_ != bound_offsets_) {
            if (!bind_buffers_.empty()) {
                table.vkCmdBindVertexBuffers(
                  commands, 0U, static_cast<std::uint32_t>(bind_buffers_.size()), bind_buffers_.data(), bind_offsets_.data());
                ++buffer_binds_;
            }
            bound_buffers_ = bind_buffers_;
            bound_offsets_ = bind_offsets_;
        }
        if (run.indexed) {
            if (recorded_.index_buffer != run.index_buffer || recorded_.index_offset != run.index_offset) {
                table.vkCmdBindIndexBuffer(commands, run.index_buffer, run.index_offset, VK_INDEX_TYPE_UINT32);
                recorded_.index_buffer = run.index_buffer;
                recorded_.index_offset = run.index_offset;
                ++buffer_binds_;
            }
            table.vkCmdDrawIndexedIndirect(commands, batch_buffer, run.command_offset, run.record_count, sizeof(VkDrawIndexedIndirectCommand));
        }
        else {
            table.vkCmdDrawIndirect(commands, batch_buffer, run.command_offset, run.record_count, sizeof(VkDrawIndirectCommand));
        }
        if (last_counted_batch != run.batch_plan) {
            ++batch_count_;
            last_counted_batch = run.batch_plan;
        }
        ++batch_runs_;
        ++indirect_draws_;
        batch_records_ += run.record_count;
        if (lights != nullptr) {
            *lights = setup.packed_lights;
        }
    }
}

void ContentDraw::recordFullscreen(const DrawScope&                scope,
                                   const vn::graphics::DrawPacket& draw,
                                   const FrameHead::DrawPlan&      plan,
                                   const FullscreenSource          source,
                                   ContentRefusal* const           refusal,
                                   LightCounts* const              lights)
{
    ContentRefusal  local;
    ContentRefusal& out = refusal != nullptr ? *refusal : local;
    out.clear();
    if (lights != nullptr) {
        *lights = LightCounts{};
    }

    if (!caches_.ready() || !scratch_.ready() || scope.head == nullptr || scope.commands == VK_NULL_HANDLE) {
        return;
    }
    // The same contract a content draw follows: no camera names no picture.
    if (!draw.view.camera.present) {
        return;
    }
    // THE VERB IS THE SCREEN PATH'S: a scene packet reaching it by mistake is refused with the same WrongPath code as
    // the content path's reverse guard instead of being recorded as a full-screen triangle.
    if (draw.kind != vn::graphics::DrawKind::Fullscreen) {
        out.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                   contentRefusalCode(ContentRefusalCause::WrongPath),
                   vn::String(u8"vk: a scene draw reached the full-screen path (it has its own record)"));
        return;
    }
    // THE HEAD'S REFUSAL IS THE DRAW'S REFUSAL: a plan without a pipeline was already reported by the frame loop, and a
    // refused draw needs neither a stand-in nor a source - return before validating what it will never bind.
    if (plan.pipeline == VK_NULL_HANDLE) {
        return;
    }
    // A DEPTH-ONLY SOURCE IS A SOURCE: it has no colour views, but its readable depth picture occupies
    // binding 0 below. Only a source with neither a colour picture nor a depth picture names nothing to sample.
    if (!source.hasPicture()) {
        out.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                   contentRefusalCode(ContentRefusalCause::FullscreenNoSource),
                   vn::String(u8"vk: a full-screen draw named no source target, so there is nothing to sample"));
        return;
    }
    // THE FULL-SCREEN ABI'S SAMPLER SPAN IS FIVE BINDINGS: a source wider than it has attachments no full-screen
    // shader can name at all. Report it by its own cause and skip the draw before asking for any stand-in: the draw
    // never binds one, and a missing stand-in must not hide the source's own refusal.
    const std::uint32_t color_count = static_cast<std::uint32_t>(source.views.size());
    if (!source.fitsAbi()) {
        out.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                   contentRefusalCode(ContentRefusalCause::FullscreenSourceTooWide),
                   vn::String(u8"vk: a full-screen draw's source target has ") + vn::String::number(color_count) +
                       u8" colour attachments; the full-screen ABI binds at most " + vn::String::number(kFullscreenSamplerBindings) +
                       u8", so the draw was skipped");
        return;
    }
    if (scope.head->stand_in_view == VK_NULL_HANDLE) {
        out.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                   contentRefusalCode(ContentRefusalCause::StandInMissing),
                   vn::String(u8"vk: the 1x1 stand-in every absent texture slot binds could not be made"));
        return;
    }
    const vn::graphics::ResolvedCommandState& resolved = plan.resolved;
    const VkPipeline                          pipeline = plan.pipeline;

    // THE SCOPE'S FACTS, NAMED ONCE (see DrawScope): the same command buffer, head, map and rectangle for every call
    // of the pass - the rectangle included, because it is a PASS fact.
    const FrameHead& head = *scope.head;
    const CallSetup  setup = setupCall(scope, draw);
    const VkCommandBuffer commands = setup.commands;
    const VolkDeviceTable& table = caches_.table();
    const VkPipelineLayout fullscreen_layout = caches_.fullscreenPipelineLayout();

    // THE SLOTS, IN ONE DECLARED ORDER (see FullscreenSource, kFullscreenSamplerBindings and the pass' declared
    // imports): binding N is the source's colour attachment N, the source's DEPTH picture follows them at C, and the
    // pass' IMPORTED textures take the bindings after that picture set, in declaration order (resolved by the frame
    // head into plan.imports). A binding past all three reads the stand-in. The layout is the same SAMPLED ROW the
    // source's entry moves name, taken once (see BarrierPlan).
    const VkImageLayout sampled_layout = setup.sampled_layout;
    const std::uint32_t used_bindings = source.samplerBindingCount();
    const bool          depth_bound   = used_bindings > color_count;
    const std::uint32_t depth_slot    = color_count;
    const std::uint32_t first_import  = used_bindings;
    // THE DECLARATION THAT HAS NO BINDING IS REPORTED, not folded into the stand-in silently: the recorder is the party
    // that knows the source's picture set, so it is where "does this import fit" is answered.
    if (first_import + plan.import_count > kFullscreenSamplerBindings) {
        out.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                   contentRefusalCode(ContentRefusalCause::FullscreenImportSkipped),
                   vn::String(u8"vk: a full-screen pass declared an imported texture its source's picture set leaves no "
                              u8"binding for; the binding samples the 1x1 stand-in"));
    }
    std::array<SampledBinding, kFullscreenSamplerBindings> slots{};
    for (std::uint32_t slot_index = 0; slot_index < kFullscreenSamplerBindings; ++slot_index) {
        const FrameHead::SlotBinding* import = nullptr;
        if (slot_index >= first_import && slot_index - first_import < plan.import_count) {
            import = &plan.imports[slot_index - first_import];
        }
        if (slot_index < color_count) {
            slots[slot_index].view          = source.views[slot_index];
            slots[slot_index].view_token    = slot_index < source.view_tokens.size() ? source.view_tokens[slot_index] : ResourceToken{};
            slots[slot_index].sampler       = head.stand_in_sampler;
            slots[slot_index].sampler_token = head.stand_in_sampler_token;
        }
        else if (slot_index == depth_slot && depth_bound) {
            slots[slot_index].view          = source.depth_view;
            slots[slot_index].view_token    = source.depth_token;
            slots[slot_index].sampler       = head.stand_in_sampler;
            slots[slot_index].sampler_token = head.stand_in_sampler_token;
        }
        else if (import != nullptr && import->present) {
            // THE DECLARATION'S OWN SAMPLER when it named one (resolved where the view was), else the input sampler.
            slots[slot_index].view          = import->view;
            slots[slot_index].view_token    = import->view_token;
            slots[slot_index].sampler       = import->sampler;
            slots[slot_index].sampler_token = import->sampler_token;
        }
        else {
            slots[slot_index].view          = head.stand_in_view;
            slots[slot_index].view_token    = head.stand_in_view_token;
            slots[slot_index].sampler       = head.stand_in_sampler;
            slots[slot_index].sampler_token = head.stand_in_sampler_token;
        }
        slots[slot_index].layout = sampled_layout;
    }

    // THE SHADOW THIS CALL SHADES WITH: the map the pass resolved (the same resolution a content draw uses - see
    // FrameDriver::resolveShadowSource), packed into this call's block. An empty source packs the engine's "no shadow reaches
    // this pass" block (`params.x = 0`) and the set binds the white stand-in - which is what a full-screen pass that
    // declares the shadow ABI but resolved no map states.
    // THE SAME RING AND THE SAME RULE as the content path: the packet's light and shadow blocks are written into one
    // packet slice and bound as dynamic offsets; the set itself depends only on the images it names. A full-screen set
    // binds neither a material nor a draw block, so it reserves no draw slice.
    VkDeviceSize packet_slice = 0;
    if (!scratch_.reservePacketSlice(packet_slice)) {
        out.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                   contentRefusalCode(ContentRefusalCause::UniformRingFull),
                   vn::String(u8"vk: the frame's uniform ring is full; this draw was skipped"));
        return;
    }
    writePacketSlice(packet_slice, setup.lights_block, setup.shadow_block);

    const VkDescriptorSet set = scratch_.fullscreenSetFor(slots, setup.shadow_view, setup.shadow_view_token, setup.shadow_sampler, setup.shadow_sampler_token);
    if (set == VK_NULL_HANDLE) {
        out.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                   contentRefusalCode(ContentRefusalCause::DescriptorSetMissing),
                   vn::String(u8"vk: the descriptor cache could not hand out a set"));
        return;
    }

    bindPipeline(table, commands, pipeline);
    // THE SAME STATE PATH AS THE CONTENT DRAW (see recordCallState), except the bias: this draw is the canonical triangle
    // at the far plane, so it states zero rather than the pass' polygon offset. It also states the SDK's front face
    // (false): a full-screen rectangle is generated in clip space and carries no placement to mirror.
    DynamicState dynamic = resolveDynamicState(resolved);
    dynamic.polygon_offset = {}; // the canonical full-screen triangle states no depth bias
    recordCallState(table, commands, setup.viewport, setup.scissor, dynamic, plan.color_attachments, false);
    // The full-screen set's dynamic bindings are the lights and the shadow block, in binding order (see ContentAbi).
    const std::uint32_t offsets[2]{ static_cast<std::uint32_t>(packet_slice),
                                     static_cast<std::uint32_t>(packet_slice + scratch_.shadowOffset()) };
    table.vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, fullscreen_layout, 0U, 1U, &set, 2U, offsets);
    if (lights != nullptr) {
        *lights = setup.packed_lights; // only a draw that is actually issued reports its light counts
    }
    // The full-screen triangle: three vertices generated from gl_VertexIndex, no buffer, no index stream.
    table.vkCmdDraw(commands, 3U, 1U, 0U, 0U);
}

VN_BACKEND_VK_NS_END
