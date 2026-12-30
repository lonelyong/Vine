#include <vine/graphics/Material.hpp>

#include <optional>
#include <utility>

#include <vine/graphics/MaterialDescription.hpp>

#include "ContentChange.hpp"

VN_GRAPHICS_NS_BEGIN

namespace
{

/**
 * @brief Stores @p value in @p field and moves @p revision only when the value differs.
 *
 * @details
 * - EACH SETTER COMPARES FIRST (see Material::revision): a host that re-applies the values it already set - the
 *   common "recompute my settings every frame" shape - costs nothing, and a consumer keyed on the revision keeps
 *   what it has instead of rebuilding an identical row.
 *
 * @param field    The stored parameter.
 * @param value    The value being stated.
 * @param revision The material's revision counter.
 */
template <typename T>
void assignIfChanged(T& field, const T& value, std::uint64_t& revision)
{
    if (field == value) {
        return;
    }
    field = value;
    ++revision;
    detail::announceContentValueChange();
}

} // namespace

MaterialDescription::MaterialDescription(ContentRef ref, MaterialParameters values)
  : ref_(ref)
  , values_(std::move(values))
{}

ContentRef MaterialDescription::ref() const noexcept
{
    return ref_;
}

std::uint64_t MaterialDescription::revision() const noexcept
{
    return ref_.revision;
}

const MaterialParameters& MaterialDescription::values() const noexcept
{
    return values_;
}

bool alphaModeSortsTransparent(AlphaMode mode, float opacity) noexcept
{
    if (mode == AlphaMode::Blend) {
        return true; // the mode alone says so: a blended surface is see-through at any opacity
    }
    if (mode == AlphaMode::Mask) {
        return false; // a cut-out occludes itself; fading it would let the background through the holes
    }
    return opacity < 1.0f - 1e-6f;
}

Material::Material()
  : id_(ContentRegistry::instance().allocate<MaterialTag>())
{}

Material::~Material()
{
    // The id leaves with the object: a plan or a facts row that still names it afterwards reads "gone" instead of
    // resolving to whatever the slot holds next (see ContentId.hpp).
    ContentRegistry::instance().release(id_.handle());
}

MaterialId Material::id() const noexcept
{
    return id_;
}

String Material::name() const
{
    return name_;
}

void Material::setName(const String& name)
{
    // A NAME IS NOT SHADING: it never moves the revision (see revision()), so renaming a material cannot make a
    // consumer rebuild what it already answered.
    name_ = name;
}

void Material::setBaseColor(const Colorf& color)
{
    assignIfChanged(parameters_.base_color, color, revision_);
}

void Material::setEmissive(const Colorf& color)
{
    assignIfChanged(parameters_.emissive, color, revision_);
}

void Material::setMetallic(float metallic)
{
    assignIfChanged(parameters_.metallic, metallic, revision_);
}

void Material::setRoughness(float roughness)
{
    assignIfChanged(parameters_.roughness, roughness, revision_);
}

void Material::setOcclusion(float occlusion)
{
    assignIfChanged(parameters_.occlusion, occlusion, revision_);
}

void Material::setNormalScale(float scale)
{
    assignIfChanged(parameters_.normal_scale, scale, revision_);
}

void Material::setOcclusionStrength(float strength)
{
    assignIfChanged(parameters_.occlusion_strength, strength, revision_);
}

void Material::setDoubleSided(bool double_sided)
{
    assignIfChanged(parameters_.double_sided, std::optional<bool>{ double_sided }, revision_);
}

void Material::clearDoubleSided()
{
    assignIfChanged(parameters_.double_sided, std::optional<bool>{}, revision_);
}

void Material::setAlphaMode(AlphaMode mode)
{
    assignIfChanged(parameters_.alpha_mode, mode, revision_);
}

void Material::setAlphaCutoff(float cutoff)
{
    assignIfChanged(parameters_.alpha_cutoff, cutoff, revision_);
}

void Material::setTexture(TextureSlot slot, sptr<Texture> texture, const Sampler& sampler)
{
    TextureSlotBinding& binding = parameters_.textures[static_cast<std::size_t>(slot)];
    // A slot is (map, state): either one changing is one edit, and re-stating what the material already holds
    // is none - the same rule every other setter follows (see revision()).
    if (binding.texture.get() == texture.get() && binding.sampler == sampler) {
        return;
    }
    binding.texture = std::move(texture);
    binding.sampler = sampler;
    ++revision_;
    detail::announceContentValueChange();
}

void Material::clearTexture(TextureSlot slot)
{
    // The STATE stays with the slot: clearing the map is not a statement about the next map's filtering.
    setTexture(slot, nullptr, parameters_.textures[static_cast<std::size_t>(slot)].sampler);
}

const MaterialParameters& Material::resolved() const noexcept
{
    return parameters_;
}

std::uint64_t Material::revision() const noexcept
{
    return revision_;
}

sptr<const MaterialDescription> Material::description() const
{
    // The revision IS the value's identity (see revision()): a description is built once per revision and then shared,
    // so a steady frame compares an integer and a backend row keyed on the value stays put.
    return description_.get(
        [this] { return revision(); },
        [this](const std::uint64_t revision) {
            return vn::make_shared<MaterialDescription>(contentRefOf(id(), revision), resolved());
        });
}

sptr<const MaterialDescription> Material::cachedDescription() const noexcept
{
    return description_.peek([this] { return revision(); });
}

VN_GRAPHICS_NS_END
