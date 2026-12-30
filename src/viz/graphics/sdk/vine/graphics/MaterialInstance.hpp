#pragma once
#include "graphics_global.hpp"

#include <cstdint>

#include <vine/Colorf.hpp>
#include <vine/Ptr.hpp>
#include <vine/String.hpp>

#include "ContentId.hpp"
#include "DescriptionCache.hpp"
#include "Material.hpp"
#include "MaterialDescription.hpp"
#include "MaterialParameters.hpp"
#include "Sampler.hpp"
#include "Texture.hpp"

VN_GRAPHICS_NS_BEGIN

/**
 * @brief One drawable's DELTA over an asset: a reference to a `Material` plus the items it states itself.
 *
 * @details
 * - The two-level model (graphics-material.md 2.2): a material is an asset - one definition, shared, where an
 *   edit reaches everything that does not override that item; an instance is a sparse overlay on exactly that
 *   asset, for the per-object cases (a highlight, a hover tint, a swapped normal map).
 * - WHY A SECOND TYPE instead of "a material with an optional parent": the question "does editing this change
 *   anything else?" is answered by the TYPE here, and an instance can answer "which items do I state?" -
 *   `overrideMask()`. With one class both answers become run-time data a host has to reason about.
 * - A drawable carries a `MaterialBinding` (either a `Material` or a `MaterialInstance`), so nothing downstream
 *   branches on which kind it got.
 *
 * @note
 * - The parent is a `Material`, never another instance (C1): one hop, so resolution is one copy and "what does
 *   this inherit from" has one answer.
 * - Resolution is CACHED: `resolved()` recomputes only when the parent's revision or this instance's own
 *   revision moved (R1), so reading a resolved instance every frame costs two number comparisons.
 * - Transparency follows the resolved value: an instance that overrides the alpha mode to `Blend` is sorted as
 *   blended even when its asset is opaque (`resolved().alpha_mode`).
 * - THREAD [CONTENT THREAD] (default): instance setters and live reads belong to the owning content thread;
 *   `description()` / `cachedDescription()` are `THREAD [ANY-THREAD LOCKED]` through the description cache (C22).
 */
class VN_GRAPHICS_API MaterialInstance final {
    VN_DISABLE_COPY_MOVE(MaterialInstance);

  public:
    /**
     * @brief Constructs an instance over @p parent (the engine's default material when it is null).
     *
     * @param parent The asset this instance starts by inheriting everything from.
     */
    explicit MaterialInstance(sptr<Material> parent = nullptr);
    ~MaterialInstance();

  public:
    /**
     * @brief Gets this instance's identity.
     *
     * @return The material id; never null for a constructed instance.
     */
    MaterialId id() const noexcept;

    /**
     * @brief Gets the name this instance was given.
     *
     * @return The name, empty when never set.
     */
    String name() const;

    /**
     * @brief Sets a name for this instance.
     *
     * @details
     * - A name is a label, not shading: it never moves `revision()`.
     *
     * @param name New name.
     */
    void setName(const String& name);

    /**
     * @brief Gets the asset this instance inherits from.
     *
     * @return The parent handle, or null (the instance then starts from the engine's default material).
     */
    sptr<Material> parent() const;

    /**
     * @brief Points this instance at another asset.
     *
     * @details
     * - Every item this instance does not override follows the new parent from the next resolution.
     * - The swap moves the revision even when the pointers are the same kind: the values behind them may differ.
     *
     * @param parent The new asset, or nullptr for the engine's default material.
     */
    void setParent(sptr<Material> parent);

    /**
     * @brief States a base colour for this instance (the parent's stops applying to it).
     *
     * @param color Linear RGBA; alpha is the material's own alpha (see AlphaMode).
     */
    void setBaseColor(const Colorf& color);

    /**
     * @brief States an emissive colour and strength for this instance.
     *
     * @param color Linear RGB plus the strength in A.
     */
    void setEmissive(const Colorf& color);

    /**
     * @brief States a metallic factor for this instance.
     *
     * @param metallic Metallic in [0, 1].
     */
    void setMetallic(float metallic);

    /**
     * @brief States a roughness factor for this instance.
     *
     * @param roughness Perceptual roughness in [0, 1].
     */
    void setRoughness(float roughness);

    /**
     * @brief States an occlusion factor for this instance.
     *
     * @param occlusion Occlusion in [0, 1].
     */
    void setOcclusion(float occlusion);

    /**
     * @brief States a normal-map XY scale for this instance.
     *
     * @param scale Multiplier applied to the normal map's tangent-space xy before normalization.
     */
    void setNormalScale(float scale);

    /**
     * @brief States an occlusion-map strength for this instance.
     *
     * @param strength Occlusion strength: 0 leaves the map off, 1 applies it fully.
     */
    void setOcclusionStrength(float strength);

    /**
     * @brief States a two-sidedness for this instance (clearOverride(MaterialParameterId::DoubleSided) restores the asset).
     *
     * @param double_sided true for both sides, false to cull back faces.
     */
    void setDoubleSided(bool double_sided);

    /**
     * @brief States an alpha mode for this instance.
     *
     * @param mode New alpha mode (read back as `resolved().alpha_mode`).
     */
    void setAlphaMode(AlphaMode mode);

    /**
     * @brief States an alpha cutoff for this instance.
     *
     * @param cutoff Cutoff in [0, 1].
     */
    void setAlphaCutoff(float cutoff);

    /**
     * @brief Replaces one texture slot for this instance.
     *
     * @details
     * - A null @p texture still STATES the slot - as absent - which is how an instance removes a map its asset
     *   carries. To go back to the asset's map, clear the override instead (clearOverride()).
     *
     * @param slot    The slot to write.
     * @param texture The map, or null to state that the slot is absent for this instance.
     * @param sampler How the map is read (defaults when omitted).
     */
    void setTexture(TextureSlot slot, sptr<Texture> texture, const Sampler& sampler = {});

    /**
     * @brief Gets whether this instance states one item itself.
     *
     * @param item The item to test.
     * @return true when the item is overridden (the parent's value does not apply).
     */
    bool hasOverride(MaterialParameterId item) const;

    /**
     * @brief Gets every item this instance states.
     *
     * @return The override mask (empty when it inherits everything).
     */
    MaterialParameterMask overrideMask() const;

    /**
     * @brief Stops overriding one item: the parent's value applies again from the next resolution.
     *
     * @details
     * - Clearing an item that was not overridden is not a change and does not move the revision.
     * - Clearing a texture item restores the asset's whole slot: its map AND its sampler, because a slot is one
     *   item (see `TextureSlotBinding`).
     *
     * @param item The item to stop stating.
     */
    void clearOverride(MaterialParameterId item);

    /**
     * @brief Gets this instance's values: the parent's, with every overridden item replaced.
     *
     * @details
     * - Recomputed only when the parent's revision or this instance's own revision moved (R1); the returned
     *   reference is valid until the next such change.
     *
     * @return The resolved parameters.
     */
    const MaterialParameters& resolved() const noexcept;

    /**
     * @brief Gets the revision of the resolved values.
     *
     * @details
     * - A COMPOSITE number (2.11): every resolution in which the parent's values or this instance's own changed
     *   moves it, so a consumer keyed on it rewrites the instance's block when either side moved - an asset edit
     *   reaching every instance is exactly this number changing, with no walk over the instances.
     *
     * @return A per-instance monotonic number, 0 until the first resolution.
     */
    std::uint64_t revision() const noexcept;

    /**
     * @brief Gets the resolved values as an immutable value, building it when the revision moved.
     *
     * - THREAD [ANY-THREAD LOCKED]: resolves and caches the value under the description cache's lock, so concurrent
     *   readers share one immutable value; edits remain content-thread acts.
     *
     * @return The cached description for the current revision.
     */
    sptr<const MaterialDescription> description() const;

    /**
     * @brief Gets the cached description WITHOUT building one - null when the revision moved since it was built.
     *
     * - THREAD [ANY-THREAD LOCKED]: reads the cache under its lock and never builds into it.
     *
     * @return The value built for the current revision, or null.
     */
    sptr<const MaterialDescription> cachedDescription() const noexcept;

  private:
    /** @brief Recomputes the cache from the parent plus this instance's overrides. */
    void resolve() const noexcept;

  private:
    MaterialId                                        id_;
    String                                            name_;
    sptr<Material>                                    parent_;
    /// Only the items whose bit is set in `overrides_mask_` are meaningful (a sparse overlay, see the class note).
    MaterialParameters                                overrides_{};
    MaterialParameterMask                            overrides_mask_{};
    /// Moves on every edit of this instance's own overrides or of the parent asset it points at.
    std::uint64_t                                     own_revision_ = 0;

    /// The resolution cache and the two keys it was computed with (R1).
    mutable MaterialParameters                        resolved_{};
    mutable std::uint64_t                             resolved_parent_revision_ = 0;
    mutable std::uint64_t                             resolved_own_revision_    = 0;
    mutable std::uint64_t                             resolved_revision_        = 0;
    /// The one value per revision (see description()).
    mutable detail::DescriptionCache<MaterialDescription> description_;
};

VN_GRAPHICS_NS_END
