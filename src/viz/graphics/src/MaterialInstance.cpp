#include <vine/graphics/MaterialInstance.hpp>

#include <optional>

VN_GRAPHICS_NS_BEGIN

VN_OBJECT_META_IMPL(MaterialInstance, MaterialValues);

namespace
{

/**
 * @brief Stores an override and sets its item bit unless the item already stated the same value.
 *
 * @details
 * - ONE RULE FOR EVERY SCALAR SETTER: an override is an (item, value) pair, and re-stating the value an instance
 *   already states is not an edit. Keeping the comparison here keeps every setter's revision behavior identical.
 *
 * @param item     The item being stated.
 * @param slot     The override storage for the item.
 * @param value    The stated value.
 * @param mask     The instance's override mask.
 * @param revision The instance's own revision.
 */
template <typename T>
void assignOverride(const MaterialItem item, T& slot, const T& value, std::uint32_t& mask, std::uint64_t& revision)
{
    const std::uint32_t bit = materialItemBit(item);
    if ((mask & bit) != 0U && slot == value) {
        return;
    }
    slot = value;
    mask |= bit;
    ++revision;
}

/**
 * @brief Copies @p source into @p target when @p item is overridden in @p mask.
 *
 * @param mask   The instance's override mask.
 * @param item   The item to test.
 * @param target The resolved value to write.
 * @param source The instance's override value.
 */
template <typename T>
void copyOverride(const std::uint32_t mask, const MaterialItem item, T& target, const T& source)
{
    if ((mask & materialItemBit(item)) != 0U) {
        target = source;
    }
}

} // namespace

MaterialInstance::MaterialInstance(intrusive_ptr<Material> parent)
  : parent_(std::move(parent))
{}

raw_ptr<Material> MaterialInstance::parent() const
{
    return parent_.get();
}

void MaterialInstance::setParent(intrusive_ptr<Material> parent)
{
    if (parent_.get() == parent.get()) {
        return;
    }
    parent_ = std::move(parent);
    // The values behind the two pointers may differ even when the KIND is the same, so a swap is an edit: the
    // next resolution compares this number, sees the move and recomputes.
    ++own_revision_;
}

void MaterialInstance::setBaseColor(const Colorf& color)
{
    assignOverride(MaterialItem::BaseColor, overrides_.base_color, color, overrides_mask_, own_revision_);
}

void MaterialInstance::setEmissive(const Colorf& color)
{
    assignOverride(MaterialItem::Emissive, overrides_.emissive, color, overrides_mask_, own_revision_);
}

void MaterialInstance::setMetallic(float metallic)
{
    assignOverride(MaterialItem::Metallic, overrides_.metallic, metallic, overrides_mask_, own_revision_);
}

void MaterialInstance::setRoughness(float roughness)
{
    assignOverride(MaterialItem::Roughness, overrides_.roughness, roughness, overrides_mask_, own_revision_);
}

void MaterialInstance::setOcclusion(float occlusion)
{
    assignOverride(MaterialItem::Occlusion, overrides_.occlusion, occlusion, overrides_mask_, own_revision_);
}

void MaterialInstance::setNormalScale(float scale)
{
    assignOverride(MaterialItem::NormalScale, overrides_.normal_scale, scale, overrides_mask_, own_revision_);
}

void MaterialInstance::setOcclusionStrength(float strength)
{
    assignOverride(MaterialItem::OcclusionStrength, overrides_.occlusion_strength, strength, overrides_mask_, own_revision_);
}

void MaterialInstance::setDoubleSided(bool double_sided)
{
    assignOverride(MaterialItem::DoubleSided, overrides_.double_sided, std::optional<bool>{ double_sided }, overrides_mask_, own_revision_);
}

void MaterialInstance::setAlphaMode(AlphaMode mode)
{
    assignOverride(MaterialItem::AlphaMode, overrides_.alpha_mode, mode, overrides_mask_, own_revision_);
}

void MaterialInstance::setAlphaCutoff(float cutoff)
{
    assignOverride(MaterialItem::AlphaCutoff, overrides_.alpha_cutoff, cutoff, overrides_mask_, own_revision_);
}

void MaterialInstance::setTexture(TextureSlot slot, intrusive_ptr<Texture> texture, const Sampler& sampler)
{
    const std::size_t   index   = static_cast<std::size_t>(slot);
    TextureSlotBinding& binding = overrides_.textures[index];
    const MaterialItem  item    = materialItemOf(slot);
    if (hasOverride(item) && binding.texture.get() == texture.get() && binding.sampler == sampler) {
        return;
    }
    // A NULL texture is a statement too: it says "this slot is absent for this instance", which is how an
    // instance removes a map its asset carries (see the header).
    binding.texture = std::move(texture);
    binding.sampler = sampler;
    markOverridden(item);
}

bool MaterialInstance::hasOverride(MaterialItem item) const
{
    return (overrides_mask_ & materialItemBit(item)) != 0U;
}

std::uint32_t MaterialInstance::overrideMask() const
{
    return overrides_mask_;
}

void MaterialInstance::clearOverride(MaterialItem item)
{
    if (!hasOverride(item)) {
        return;
    }
    overrides_mask_ &= ~materialItemBit(item);
    ++own_revision_;
}

const MaterialParameters& MaterialInstance::resolved() const noexcept
{
    // The parent's own revision is the cheap half of the key: an asset counts its edits itself, so "the asset
    // moved" is one number read, not a comparison of values (R1 / P3).
    const std::uint64_t parent_revision = parent_ != nullptr ? parent_->revision() : 0U;
    if (parent_revision != resolved_parent_revision_ || own_revision_ != resolved_own_revision_) {
        resolve();
        resolved_parent_revision_ = parent_revision;
        resolved_own_revision_    = own_revision_;
        // The COMPOSITE revision: the cache's own generation. It moves exactly when a resolution found new
        // values, which is what a consumer keys on (2.11) - two number comparisons per read, no per-frame copy.
        ++resolved_revision_;
    }
    return resolved_;
}

std::uint64_t MaterialInstance::revision() const noexcept
{
    (void)resolved(); // the read is what refreshes the cache and, with it, the number
    return resolved_revision_;
}

void MaterialInstance::resolve() const noexcept
{
    resolved_ = parent_ != nullptr ? parent_->resolved() : MaterialParameters{};
    copyOverride(overrides_mask_, MaterialItem::BaseColor, resolved_.base_color, overrides_.base_color);
    copyOverride(overrides_mask_, MaterialItem::Emissive, resolved_.emissive, overrides_.emissive);
    copyOverride(overrides_mask_, MaterialItem::Metallic, resolved_.metallic, overrides_.metallic);
    copyOverride(overrides_mask_, MaterialItem::Roughness, resolved_.roughness, overrides_.roughness);
    copyOverride(overrides_mask_, MaterialItem::Occlusion, resolved_.occlusion, overrides_.occlusion);
    copyOverride(overrides_mask_, MaterialItem::NormalScale, resolved_.normal_scale, overrides_.normal_scale);
    copyOverride(overrides_mask_, MaterialItem::OcclusionStrength, resolved_.occlusion_strength, overrides_.occlusion_strength);
    copyOverride(overrides_mask_, MaterialItem::DoubleSided, resolved_.double_sided, overrides_.double_sided);
    copyOverride(overrides_mask_, MaterialItem::AlphaMode, resolved_.alpha_mode, overrides_.alpha_mode);
    copyOverride(overrides_mask_, MaterialItem::AlphaCutoff, resolved_.alpha_cutoff, overrides_.alpha_cutoff);
    // A slot is one item: its map AND its read state come from the same side, so a host that swaps a map cannot
    // end up filtering it with the asset's state.
    for (std::uint32_t index = 0U; index < kTextureSlotCount; ++index) {
        copyOverride(overrides_mask_, materialItemOf(static_cast<TextureSlot>(index)), resolved_.textures[index],
                     overrides_.textures[index]);
    }
}

void MaterialInstance::markOverridden(MaterialItem item)
{
    overrides_mask_ |= materialItemBit(item);
    ++own_revision_;
}

VN_GRAPHICS_NS_END
