#pragma once
#include "graphics_global.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include <vine/Colorf.hpp>
#include <vine/Ptr.hpp>

#include "Sampler.hpp"
#include "Texture.hpp"

VN_GRAPHICS_NS_BEGIN

/**
 * @brief How a material's alpha is interpreted where the surface is shaded.
 *
 * @details
 * - The MODE is a material fact while the MAGNITUDE is a per-drawable one (`VineDrawBlock::params.x`); the
 *   effective alpha is the product of the two times the base-colour texture's own alpha and the vertex colour's alpha
 *   where the geometry feeds one (graphics-material.md §2.7), so the sort and the shading read the same inputs
 *   instead of two different notions of "translucent".
 * - `Opaque` keeps the drawable in the opaque queue and ignores alpha; `Mask` cuts out fragments below
 *   `MaterialParameters::alpha_cutoff` but is still opaque to the sort (a cut-out leaf must occlude itself);
 *   `Blend` is the only mode the transparent queue accepts, and it is drawn by the forward overlay - the
 *   deferred G-buffer records opaque and masked content only.
 */
enum class AlphaMode : std::uint8_t
{
    Opaque, // Alpha is ignored: drawn in the opaque queue.
    Mask,   // Alpha below the cutoff is discarded; the surviving fragment is opaque to the sort.
    Blend,  // Alpha is blended: the drawable belongs in the transparent queue (forward overlay).
};

/**
 * @brief Returns whether a draw with alpha @p mode and drawable @p opacity belongs in the transparent queue.
 *
 * @details
 * - ONE DEFINITION OF A TWO-INPUT RULE (graphics-material.md §2.7): `Blend` is transparent whatever the opacity;
 *   `Mask` is opaque to the sort even at opacity < 1 (its alpha cuts fragments out instead of fading the surface);
 *   everything else is transparent exactly when the effective opacity is below 1.
 * - Both readers call it: `DrawItem::isTransparent()` and `ProgramVariant`'s material decision, so the sort order
 *   and the recorded blend enable cannot disagree.
 *
 * @param mode    The material's resolved alpha mode.
 * @param opacity The drawable's effective opacity, in [0, 1].
 * @return true when the draw belongs in the transparent queue.
 */
VN_GRAPHICS_API bool alphaModeSortsTransparent(AlphaMode mode, float opacity) noexcept;

/**
 * @brief The five semantic texture slots a material carries.
 *
 * @details
 * - The slot's IDENTITY decides its binding and its colour space, not the host: base colour and emissive are
 *   sampled as colour (sRGB formats, hardware-decoded), metallic-roughness / normal / occlusion as data (linear
 *   formats). A texture that does not fit its slot is reported, never silently interpreted as another colour
 *   space (graphics-material.md §2.9).
 * - `metallic_roughness` is glTF's packing: G = roughness, B = metallic; `occlusion` is read from R.
 * - Only `BaseColor` may be a cube map; its kind selects the sampler (`Cube` -> `samplerCube` reading the
 *   geometry's three-scalar texcoord as direction, `D2` -> `sampler2D` reading the UV pair). The other four are
 *   2D only. The UV set is always 0 - a second one would be a geometry format change, not a material one.
 */
enum class TextureSlot : std::uint8_t
{
    BaseColor,         // Albedo / reflectance tint (RGB; alpha drives AlphaMode).
    MetallicRoughness, // G = roughness, B = metallic (linear data).
    Normal,            // Tangent-space normal (linear data).
    Occlusion,         // Ambient occlusion in R (linear data).
    Emissive,          // Emission colour (sRGB colour).
};

/** @brief The number of texture slots a material carries (see TextureSlot). */
constexpr std::uint32_t kTextureSlotCount = 5U;

/** @brief One texture slot: the texture (when the slot exists) and how it is READ. */
struct VN_GRAPHICS_API TextureSlotBinding {
    sptr<Texture> texture;   // The map, or null when the slot is absent.
    Sampler       sampler{}; // Filter / wrap / mip state (a value: equal state = one sampler).

    /** @brief Compares two bindings (the identity is the map and the read state). */
    friend bool operator==(const TextureSlotBinding&, const TextureSlotBinding&) noexcept = default;
};

/**
 * @brief One overridable item of `MaterialParameters`, as its stable bit.
 *
 * @details
 * - An instance overrides ITEMS, not the whole material: a bit set in its `MaterialParameterMask` means "this
 *   instance states this value, the parent's does not apply" (graphics-material.md 2.3). Each texture slot is its
 *   own item because a host may replace a normal map and keep the base colour.
 * - The values are STABLE BITS, not ordinals: `MaterialParameterMask` reports them, a host stores them, and a bit
 *   that moved would silently change what an override means. Keep `materialParameterIdOf()` in step when a slot is
 *   added.
 */
enum class MaterialParameterId : std::uint32_t
{
    BaseColor                = 1U << 0,  // `base_color`.
    Emissive                 = 1U << 1,  // `emissive`.
    Metallic                 = 1U << 2,  // `metallic`.
    Roughness                = 1U << 3,  // `roughness`.
    Occlusion                = 1U << 4,  // `occlusion`.
    AlphaMode                = 1U << 5,  // `alpha_mode`.
    AlphaCutoff              = 1U << 6,  // `alpha_cutoff`.
    BaseColorTexture         = 1U << 7,  // `textures[TextureSlot::BaseColor]`.
    MetallicRoughnessTexture = 1U << 8,  // `textures[TextureSlot::MetallicRoughness]`.
    NormalTexture            = 1U << 9,  // `textures[TextureSlot::Normal]`.
    OcclusionTexture         = 1U << 10, // `textures[TextureSlot::Occlusion]`.
    EmissiveTexture          = 1U << 11, // `textures[TextureSlot::Emissive]`.
    NormalScale              = 1U << 12, // `normal_scale`.
    OcclusionStrength        = 1U << 13, // `occlusion_strength`.
    DoubleSided              = 1U << 14, // `double_sided`.
};

/**
 * @brief The set of items a `MaterialInstance` states itself.
 *
 * @details
 * - One bit per `MaterialParameterId`. The mask hides the storage word, so widening past 32 parameters needs no
 *   API change; the stable bits above are the vocabulary.
 * - A value type: copying, comparing and passing a mask by value is cheap and has no shared state.
 */
class VN_GRAPHICS_API MaterialParameterMask final {
  public:
    /** @brief Constructs an empty mask. */
    constexpr MaterialParameterMask() noexcept = default;

    /**
     * @brief Builds a mask from raw stable bits.
     *
     * @param bits The bits to keep, as `MaterialParameterId` values.
     */
    explicit constexpr MaterialParameterMask(std::uint32_t bits) noexcept
      : bits_(bits)
    {}

  public:
    /**
     * @brief Gets whether one item is stated.
     *
     * @param item The item to test.
     * @return true when @p item is in the mask.
     */
    constexpr bool has(MaterialParameterId item) const noexcept
    {
        return (bits_ & static_cast<std::uint32_t>(item)) != 0U;
    }

    /**
     * @brief Adds one item to the mask.
     *
     * @param item The item to add.
     */
    constexpr void add(MaterialParameterId item) noexcept
    {
        bits_ |= static_cast<std::uint32_t>(item);
    }

    /**
     * @brief Removes one item from the mask.
     *
     * @param item The item to remove.
     */
    constexpr void remove(MaterialParameterId item) noexcept
    {
        bits_ &= ~static_cast<std::uint32_t>(item);
    }

    /**
     * @brief Gets whether no item is stated.
     *
     * @return true when the mask is empty.
     */
    constexpr bool empty() const noexcept
    {
        return bits_ == 0U;
    }

    /**
     * @brief Gets the raw stable bits.
     *
     * @return The bits, as `MaterialParameterId` values.
     */
    constexpr std::uint32_t bits() const noexcept
    {
        return bits_;
    }

    /** @brief Compares two masks by their bits. */
    friend constexpr bool operator==(MaterialParameterMask, MaterialParameterMask) noexcept = default;

  private:
    std::uint32_t bits_{ 0 };
};

/**
 * @brief Gets the override item of one texture slot.
 *
 * @param slot The slot to name.
 * @return The bit that overrides that slot.
 */
constexpr MaterialParameterId materialParameterIdOf(TextureSlot slot) noexcept
{
    switch (slot) {
    case TextureSlot::BaseColor: return MaterialParameterId::BaseColorTexture;
    case TextureSlot::MetallicRoughness: return MaterialParameterId::MetallicRoughnessTexture;
    case TextureSlot::Normal: return MaterialParameterId::NormalTexture;
    case TextureSlot::Occlusion: return MaterialParameterId::OcclusionTexture;
    case TextureSlot::Emissive: return MaterialParameterId::EmissiveTexture;
    }
    return MaterialParameterId::BaseColorTexture;
}

/**
 * @brief The engine's ONE set of surface values: what a material (or a resolved instance) IS.
 *
 * @details
 * - One definition serves three consumers: `Material` holds one, `MaterialInstance` resolves into one, and the
 *   backend's packer reads one (`buildMaterialFacts`). A second spelling of "the shading values" is how an
 *   instance's override and the asset it inherits from would come to disagree about what a field means.
 * - The defaults ARE the engine's default material, and they are the same values `VineMaterialBlock` defaults
 *   to: a material nobody configured shades exactly like a drawable without one.
 * - The values are stored as authored. Nothing here clamps or sanitises: a material is host data, and the
 *   shader clamps what it draws (graphics-material.md N2).
 *
 * @note
 * - Transparency is not a value here: `alpha_mode` says how alpha is USED, the per-drawable opacity is the only
 *   magnitude, and `base_color.a` is the material's own alpha that the mode decides what to do with (§2.7).
 * - Emission is HDR: `emissive`'s colour is linear and unbounded, and its ALPHA is the strength the colour is
 *   scaled by (a scalar slot, not an opacity - exactly as the block's `emissive.a` states).
 */
struct VN_GRAPHICS_API MaterialParameters {
    Colorf                                            base_color{ 0.8f, 0.8f, 0.8f, 1.0f }; // Linear RGB + the material's own alpha.
    Colorf                                            emissive{ 0.0f, 0.0f, 0.0f, 1.0f };   // Linear RGB + the emission strength in A.
    float                                             metallic{ 0.0f };                     // 0 = dielectric, 1 = metal.
    float                                             roughness{ 0.5f };                    // Perceptual roughness, 0 = mirror, 1 = diffuse.
    float                                             occlusion{ 1.0f };                    // Ambient-occlusion factor (scales ambient only).
    float                                             normal_scale{ 1.0f };                 // Multiplier on the normal map's tangent-space XY.
    float                                             occlusion_strength{ 1.0f };           // Occlusion map strength: 0 = map off, 1 = full map.
    AlphaMode                                         alpha_mode{ AlphaMode::Opaque };      // How alpha is used where the surface is shaded.
    float                                             alpha_cutoff{ 0.5f };                 // Mask threshold (ignored by the other modes).
    std::optional<bool>                               double_sided{};                       // Unset = material says nothing; true = both sides, false = cull back.
    std::array<TextureSlotBinding, kTextureSlotCount> textures{};                           // One entry per TextureSlot, in that order.

    /** @brief Compares two resolved parameter sets field by field. */
    friend bool operator==(const MaterialParameters&, const MaterialParameters&) noexcept = default;
};

/**
 * @brief Applies the overridden parameters of @p source onto @p target according to @p mask.
 *
 * @details
 * - One rule for every overridable item: the scalar fields and the texture slots are copied when their
 *   `MaterialParameterId` bit is set. Keep the list in step with `MaterialParameterId` and `TextureSlot`.
 *
 * @param target Receives the overridden values.
 * @param source Holds the override values.
 * @param mask   The items the instance states.
 */
inline void applyMaterialOverrides(MaterialParameters& target, const MaterialParameters& source, MaterialParameterMask mask) noexcept
{
    if (mask.has(MaterialParameterId::BaseColor)) {
        target.base_color = source.base_color;
    }
    if (mask.has(MaterialParameterId::Emissive)) {
        target.emissive = source.emissive;
    }
    if (mask.has(MaterialParameterId::Metallic)) {
        target.metallic = source.metallic;
    }
    if (mask.has(MaterialParameterId::Roughness)) {
        target.roughness = source.roughness;
    }
    if (mask.has(MaterialParameterId::Occlusion)) {
        target.occlusion = source.occlusion;
    }
    if (mask.has(MaterialParameterId::NormalScale)) {
        target.normal_scale = source.normal_scale;
    }
    if (mask.has(MaterialParameterId::OcclusionStrength)) {
        target.occlusion_strength = source.occlusion_strength;
    }
    if (mask.has(MaterialParameterId::AlphaMode)) {
        target.alpha_mode = source.alpha_mode;
    }
    if (mask.has(MaterialParameterId::AlphaCutoff)) {
        target.alpha_cutoff = source.alpha_cutoff;
    }
    if (mask.has(MaterialParameterId::DoubleSided)) {
        target.double_sided = source.double_sided;
    }
    if (mask.has(MaterialParameterId::BaseColorTexture)) {
        target.textures[static_cast<std::size_t>(TextureSlot::BaseColor)] =
            source.textures[static_cast<std::size_t>(TextureSlot::BaseColor)];
    }
    if (mask.has(MaterialParameterId::MetallicRoughnessTexture)) {
        target.textures[static_cast<std::size_t>(TextureSlot::MetallicRoughness)] =
            source.textures[static_cast<std::size_t>(TextureSlot::MetallicRoughness)];
    }
    if (mask.has(MaterialParameterId::NormalTexture)) {
        target.textures[static_cast<std::size_t>(TextureSlot::Normal)] =
            source.textures[static_cast<std::size_t>(TextureSlot::Normal)];
    }
    if (mask.has(MaterialParameterId::OcclusionTexture)) {
        target.textures[static_cast<std::size_t>(TextureSlot::Occlusion)] =
            source.textures[static_cast<std::size_t>(TextureSlot::Occlusion)];
    }
    if (mask.has(MaterialParameterId::EmissiveTexture)) {
        target.textures[static_cast<std::size_t>(TextureSlot::Emissive)] =
            source.textures[static_cast<std::size_t>(TextureSlot::Emissive)];
    }
}

VN_GRAPHICS_NS_END
