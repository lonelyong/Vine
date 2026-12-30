#include <vine/graphics/MaterialInstance.hpp>

#include "ContentChange.hpp"

#include <optional>
#include <utility>

VN_GRAPHICS_NS_BEGIN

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
void assignOverride(const MaterialParameterId item, T& slot, const T& value, MaterialParameterMask& mask, std::uint64_t& revision)
{
    if (mask.has(item) && slot == value) {
        return;
    }
    slot = value;
    mask.add(item);
    ++revision;
    detail::announceContentValueChange();
}

} // namespace

MaterialInstance::MaterialInstance(sptr<Material> parent)
  : id_(ContentRegistry::instance().allocate<MaterialTag>())
  , parent_(std::move(parent))
{}

MaterialInstance::~MaterialInstance()
{
    ContentRegistry::instance().release(id_.handle());
}

MaterialId MaterialInstance::id() const noexcept
{
    return id_;
}

String MaterialInstance::name() const
{
    return name_;
}

void MaterialInstance::setName(const String& name)
{
    // A NAME IS NOT SHADING: it never moves the revision (see revision()).
    name_ = name;
}

sptr<Material> MaterialInstance::parent() const
{
    return parent_;
}

void MaterialInstance::setParent(sptr<Material> parent)
{
    if (parent_.get() == parent.get()) {
        return;
    }
    parent_ = std::move(parent);
    // The values behind the two pointers may differ even when the KIND is the same, so a swap is an edit: the
    // next resolution compares this number, sees the move and recomputes.
    ++own_revision_;
    detail::announceContentValueChange();
}

void MaterialInstance::setBaseColor(const Colorf& color)
{
    assignOverride(MaterialParameterId::BaseColor, overrides_.base_color, color, overrides_mask_, own_revision_);
}

void MaterialInstance::setEmissive(const Colorf& color)
{
    assignOverride(MaterialParameterId::Emissive, overrides_.emissive, color, overrides_mask_, own_revision_);
}

void MaterialInstance::setMetallic(float metallic)
{
    assignOverride(MaterialParameterId::Metallic, overrides_.metallic, metallic, overrides_mask_, own_revision_);
}

void MaterialInstance::setRoughness(float roughness)
{
    assignOverride(MaterialParameterId::Roughness, overrides_.roughness, roughness, overrides_mask_, own_revision_);
}

void MaterialInstance::setOcclusion(float occlusion)
{
    assignOverride(MaterialParameterId::Occlusion, overrides_.occlusion, occlusion, overrides_mask_, own_revision_);
}

void MaterialInstance::setNormalScale(float scale)
{
    assignOverride(MaterialParameterId::NormalScale, overrides_.normal_scale, scale, overrides_mask_, own_revision_);
}

void MaterialInstance::setOcclusionStrength(float strength)
{
    assignOverride(MaterialParameterId::OcclusionStrength, overrides_.occlusion_strength, strength, overrides_mask_, own_revision_);
}

void MaterialInstance::setDoubleSided(bool double_sided)
{
    assignOverride(MaterialParameterId::DoubleSided, overrides_.double_sided, std::optional<bool>{ double_sided }, overrides_mask_, own_revision_);
}

void MaterialInstance::setAlphaMode(AlphaMode mode)
{
    assignOverride(MaterialParameterId::AlphaMode, overrides_.alpha_mode, mode, overrides_mask_, own_revision_);
}

void MaterialInstance::setAlphaCutoff(float cutoff)
{
    assignOverride(MaterialParameterId::AlphaCutoff, overrides_.alpha_cutoff, cutoff, overrides_mask_, own_revision_);
}

void MaterialInstance::setTexture(TextureSlot slot, sptr<Texture> texture, const Sampler& sampler)
{
    const std::size_t   index   = static_cast<std::size_t>(slot);
    TextureSlotBinding& binding = overrides_.textures[index];
    const MaterialParameterId item = materialParameterIdOf(slot);
    if (overrides_mask_.has(item) && binding.texture.get() == texture.get() && binding.sampler == sampler) {
        return;
    }
    // A NULL texture is a statement too: it says "this slot is absent for this instance", which is how an
    // instance removes a map its asset carries (see the header).
    binding.texture = std::move(texture);
    binding.sampler = sampler;
    overrides_mask_.add(item);
    ++own_revision_;
    detail::announceContentValueChange();
}

bool MaterialInstance::hasOverride(MaterialParameterId item) const
{
    return overrides_mask_.has(item);
}

MaterialParameterMask MaterialInstance::overrideMask() const
{
    return overrides_mask_;
}

void MaterialInstance::clearOverride(MaterialParameterId item)
{
    if (!overrides_mask_.has(item)) {
        return;
    }
    overrides_mask_.remove(item);
    ++own_revision_;
    detail::announceContentValueChange();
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

sptr<const MaterialDescription> MaterialInstance::description() const
{
    return description_.get(
        [this] { return revision(); },
        [this](const std::uint64_t revision) {
            return vn::make_shared<MaterialDescription>(contentRefOf(id(), revision), resolved());
        });
}

sptr<const MaterialDescription> MaterialInstance::cachedDescription() const noexcept
{
    return description_.peek([this] { return revision(); });
}

void MaterialInstance::resolve() const noexcept
{
    resolved_ = parent_ != nullptr ? parent_->resolved() : MaterialParameters{};
    applyMaterialOverrides(resolved_, overrides_, overrides_mask_);
}

VN_GRAPHICS_NS_END
