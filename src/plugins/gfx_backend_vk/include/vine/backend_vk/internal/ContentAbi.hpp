#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <volk.h>

#include <vine/backend_vk/backend_vk_global.hpp>
#include <vine/graphics/LightAbi.hpp>
#include <vine/graphics/MaterialParameters.hpp>
#include <vine/graphics/Sampler.hpp>
#include <vine/graphics/ShaderAbi.hpp>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief The numbers the content path's halves share: the ABI as this backend implements it.
 *
 * @details
 * - ONE HOME FOR THE ABI CONSTANTS, AND FOUR PARTIES THAT MUST AGREE. The numbers below are stated by the set LAYOUTS
 *   the caches create, the descriptor WRITES the frame scratch records, the dynamic-offset ORDER the recorder supplies,
 *   and the GLSL the engine compiles (`vine_params.glsl`, the texture slots, `BuiltinShaders`' generated shadow pair) -
 *   so this header is the C++ home, and `scripts/check_vk_bindings.py` (ctest `vk_bindings`) reads the GLSL side and
 *   the engine's generator against it. Before the sweep the numbers were spelled independently, and the SDK's own
 *   header had already drifted: it documented the shadow pair at 5/6 while the generated text and the layout said 7/8.
 * - THE BUFFER FACTORY IS NOT HERE: the create/destroy verbs live in `HostBuffer.hpp` - they are about
 *   buffers, not about the content ABI, and a unit kept low-level enough for a tool to use beside the plugin (C10)
 *   includes the factory without this header's whole vocabulary. What is left here is the ABI: the numbers.
 *
 * @note This is an internal header: it names Vulkan types, which the plugin's shell headers do not (see
 *       `scripts/check_vk_exposure.py`).
 */
namespace detail {

/// @brief The alignment used when the device reports none (Vulkan's minimum for uniform-buffer offsets).
inline constexpr std::uint32_t kDefaultUniformAlignment = 256U;

/// @brief Set 0 of a content or full-screen program: material (content only), the slots, the lights, the shadow pair.
inline constexpr std::uint32_t kContentSet = 0U;

/// @brief Set 0's material block (`VineMaterialBlock`), declared by `vine_params.glsl` (content programs only).
inline constexpr std::uint32_t kMaterialBinding = 0U;

/// @brief Set 0's first texture slot; slot S of `TextureSlot` sits at `kTextureBindingBase + S`.
inline constexpr std::uint32_t kTextureBindingBase = 1U;

/// @brief The content ABI's texture-slot count (see `TextureSlot`): the slots occupy this many consecutive bindings.
inline constexpr std::uint32_t kTextureSlots = vn::graphics::kTextureSlotCount;

/// @brief The BaseColor slot index: the one slot that may carry a cube map (graphics-material.md §2.9).
inline constexpr std::uint32_t kBaseColorSlot = static_cast<std::uint32_t>(vn::graphics::TextureSlot::BaseColor);

/// @brief Set 0's light block (`VineLightsBlock`) - the ONE binding the content and the full-screen paths share.
inline constexpr std::uint32_t kLightsBinding = 6U;

/// @brief Set 0's shadow map: `forwardFragmentSource()` and the shadowed full-screen variant declare it here.
///
/// The engine's `forwardFragmentSource()` declares both shadow bindings UNCONDITIONALLY (its `vn_shadow.params.x` is
/// the runtime switch), so a backend that wants its own forward programs must offer the binding even while it casts
/// no shadow.
inline constexpr std::uint32_t kShadowMapBinding = 7U;

/// @brief Set 0's shadow block; `BuiltinShaders::shadowBindings` states the block at the map's binding plus one.
inline constexpr std::uint32_t kShadowBlockBinding = 8U;

/// @brief The full-screen ABI's first sampler binding: attachment N of the source is sampled at `base + N`.
inline constexpr std::uint32_t kFullscreenSamplerBindingBase = 0U;

/// @brief How many sampler bindings the full-screen ABI offers: the source's colour attachments at 0..C-1, its depth
///        picture at C - the canonical G-buffer (four colours and a depth) filling all of them.
///
/// The depth is bound ONLY when the source has a sampleable picture and a slot is left for it (a source with this many
/// colour attachments fills every binding itself, and a colour-only source answers a null depth): see
/// `ContentDraw::FullscreenSource` and `graphics-rendering.md` F14.
///
/// The pass' IMPORTED textures then take whatever bindings the source's picture set leaves, in declaration order: a
/// one-colour source with no depth picture binds its first import at 1, one with a depth picture at 2. A declaration
/// with no binding left is reported (`vk.content.screen_import_skipped`) and samples the 1x1 stand-in (F14); a
/// source with more colour attachments than this span is refused (`vk.content.screen_source_too_wide`).
inline constexpr std::uint32_t kFullscreenSamplerBindings = 5U;

/// @brief Set 1: the per-draw block (`VineDrawBlock`), declared by `vine_params.glsl`.
inline constexpr std::uint32_t kDrawSet = 1U;

/// @brief Set 1's only binding.
inline constexpr std::uint32_t kDrawBinding = 0U;

// THE TABLE'S OWN ARITHMETIC, AS COMPILE-TIME GUARDS. The slots fit between the material and the lights, the shadow
// block follows its map (the engine's generator states `+ 1`), and the full-screen samplers end before the lights - the
// gap at 5 is the depth slot's, which the lights' shared spelling leaves free.
static_assert(kTextureBindingBase + kTextureSlots <= kLightsBinding,
              "the texture slots must fit between the material and the lights");
static_assert(kBaseColorSlot < kTextureSlots, "the BaseColor slot is one of the material's texture slots");
static_assert(kShadowBlockBinding == kShadowMapBinding + 1U,
              "BuiltinShaders::shadowBindings states the shadow block at the map's binding + 1");
static_assert(kFullscreenSamplerBindingBase + kFullscreenSamplerBindings <= kLightsBinding,
              "the full-screen samplers must fit before the lights");
// AND THE TABLE FITS UNDER THE DEVICE'S FLOOR, so no sampler count has to be asked at `initialize`: Vulkan guarantees
// `maxPerStageDescriptorSamplers >= 16`, and a content pass binds the texture slots plus the shadow map.
static_assert(kTextureSlots + 1U <= 16U,
              "Vulkan guarantees maxPerStageDescriptorSamplers >= 16: the texture slots and the shadow map must fit under it");
// THE FULL-SCREEN ABI OWNS ITS SAMPLER SPAN: `ContentPrograms::create` lays out `kFullscreenSamplerBindings` sampler
// bindings at `kFullscreenSamplerBindingBase + slot`, and `DescriptorSetCache::buildFullscreenSet` writes the same span - so
// the full-screen set never depends on the material's kTextureSlots, and the sampler bindings cannot overwrite the
// lights binding (the static_assert above bounds the span).

/**
 * @brief How a shadow map is read: nearest texels, clamped to the edge, no mip interpolation.
 *
 * @details
 * - THE ENGINE'S TERM COMPARES ONE TEXEL (see BuiltinShaders' shadow term): filtering would average a caster's depth
 *   with the surface behind it and move every silhouette, so the map is read exactly. The three fields below are that
 *   term's whole sampler contract.
 * - Clamp rather than repeat is the other half: map coordinates are clamped into the rectangle by the shader's own
 *   range test, and a wrapped read would sample the opposite edge if that test ever disagreed with the sampler.
 */
inline constexpr vn::graphics::Sampler kShadowSampler{
    .min_filter   = vn::graphics::Sampler::Filter::Nearest,
    .mag_filter   = vn::graphics::Sampler::Filter::Nearest,
    .mipmap_mode  = vn::graphics::Sampler::MipmapMode::Nearest,
    .address_u    = vn::graphics::Sampler::AddressMode::ClampToEdge,
    .address_v    = vn::graphics::Sampler::AddressMode::ClampToEdge,
    .address_w    = vn::graphics::Sampler::AddressMode::ClampToEdge,
};

/**
 * @brief The 128-byte push range the engine's content programs read: the SDK's `VinePushRange`.
 *
 * @details
 * - THE LAYOUT IS NOT THIS BACKEND'S: `vn::graphics::VinePushRange` declares the two matrices and the
 *   conventions they carry, in the SDK, because a HOST-authored program reads the same bytes. A copy here would be a
 *   second owner of the host-program contract - and the first thing to fall behind it.
 * - This backend owns only WHERE the bytes go (a push-constant range on the content pipeline's layout, sized from
 *   `sizeof(VinePushRange)`) and WHAT they contain (the pass' projection folded into the device's clip convention, and
 *   `view * model` - see ContentDraw's `pushConstantsOf`).
 */
using PushRangeConstants = vn::graphics::VinePushRange;
// THE SIZE IS UNDER THE DEVICE'S FLOOR, NOT AT ITS CEILING: Vulkan guarantees `maxPushConstantsSize >= 128`, so a
// 128-byte range is accepted by every device this backend can come up on, and no limit has to be asked. A range that
// grew past this would have to be checked against the device at `initialize` instead.
static_assert(sizeof(PushRangeConstants) == 128U, "the push range is two mat4, and Vulkan guarantees 128 bytes of push constants");

// THE DESCRIPTOR RANGES FOLLOW THE SAME RULE: `maxUniformBufferRange` is guaranteed to be at least 16384 bytes, and every
// `VkDescriptorBufferInfo::range` this backend writes for a uniform block is one of these four compile-time sizes - so a
// runtime check would compare a constant against a floor no device may undercut. A block that grew past the floor fails
// the build here instead of writing an invalid descriptor at run time. The batch draw-record descriptor is the one
// storage-buffer binding and the one runtime-sized range: `DeviceFacts::batchRecordBufferLayout` derives a dynamic chunk
// from `maxStorageBufferRange` and `minStorageBufferOffsetAlignment` (see DeviceFacts.hpp), and each run binds one chunk
// through a dynamic offset, with `VineDrawBlock` itself checked against the array stride below.
static_assert(sizeof(vn::graphics::VineMaterialBlock) <= 16384U && sizeof(vn::graphics::VineLightsBlock) <= 16384U &&
                  sizeof(vn::graphics::VineDrawBlock) <= 16384U && sizeof(vn::graphics::VineShadowBlock) <= 16384U,
              "every uniform descriptor range must stay under the device's guaranteed maxUniformBufferRange (16384)");
static_assert(sizeof(vn::graphics::VineDrawBlock) == 128U && alignof(vn::graphics::VineDrawBlock) == 16U,
              "the batch record array's std430 element stride must equal the 128-byte VineDrawBlock layout");
static_assert(sizeof(vn::graphics::VineBatchView) == sizeof(vn::graphics::VinePushRange) &&
                  alignof(vn::graphics::VineBatchView) == 16U,
              "the batch view push must fit the same 128-byte push-constant range as the legacy push range");

/**
 * @brief Rounds @p value up to the next multiple of @p alignment.
 *
 * @param value     Value to round.
 * @param alignment Multiple to round to (0 is treated as 1).
 * @return The rounded value.
 */
inline VkDeviceSize alignedUp(VkDeviceSize value, VkDeviceSize alignment) noexcept
{
    const VkDeviceSize step = alignment != 0U ? alignment : 1U;
    return ((value + step - 1U) / step) * step;
}

/**
 * @brief Gets the vertex format for a channel's component count.
 *
 * @param components Scalars per vertex (1..4).
 * @return The `VkFormat`, or `VK_FORMAT_UNDEFINED` for a count this backend cannot serve.
 */
inline VkFormat vertexFormatOf(std::uint32_t components) noexcept
{
    switch (components) {
    case 1: return VK_FORMAT_R32_SFLOAT;
    case 2: return VK_FORMAT_R32G32_SFLOAT;
    case 3: return VK_FORMAT_R32G32B32_SFLOAT;
    case 4: return VK_FORMAT_R32G32B32A32_SFLOAT;
    default: return VK_FORMAT_UNDEFINED;
    }
}

} // namespace detail

VN_BACKEND_VK_NS_END
