#pragma once
#include "graphics_global.hpp"

#include <cstdint>

#include <vine/Colorf.hpp>
#include <vine/Ptr.hpp>
#include <vine/String.hpp>

#include "ContentId.hpp"
#include "DescriptionCache.hpp"
#include "MaterialDescription.hpp"
#include "MaterialParameters.hpp"
#include "Sampler.hpp"
#include "Texture.hpp"

VN_GRAPHICS_NS_BEGIN

/**
 * @brief A surface's appearance, as an ASSET: one set of values shared by every drawable that names it.
 *
 * @details
 * - The engine's ONE shading model is metallic-roughness with glTF 2.0's vocabulary - base colour, emissive,
 *   metallic, roughness, occlusion - because the import boundary can express an asset in it without an
 *   approximation, and both drawing paths (forward and deferred) read the same bytes (graphics-material.md §2.1).
 * - Phong does not exist here: a Phong source asset is converted by the importer (`SceneBuild.cpp`'s
 *   `materialFrom`), so the engine has one set of surface parameters instead of two branches per path.
 * - The material counts its own edits (`revision()`), because every shading value travels through a setter; a
 *   consumer that answers for a material caches on that number instead of reading the values back every frame.
 * - Textures are a five-slot SET (`TextureSlot`): each slot is a map plus its `Sampler`, the slot's identity
 *   decides its binding and colour space, and a material carrying any slot takes the program's `VN_TEXTURED`
 *   variant (five samplers; an absent slot is short-circuited by the block's flags - graphics-material.md §2.5).
 * - A drawable names an asset directly or a `MaterialInstance` over one through a `MaterialBinding`
 *   (graphics-material.md 2.2); a host that wants a per-object tint or a swapped normal map says so with an
 *   instance, and editing the asset still reaches every instance that does not override that item.
 *
 * @note
 * - Transparency is not a material value: `AlphaMode` says how alpha is USED, and the per-drawable opacity
 *   (`Node::setOpacity` / `Scene::setOpacity`) is the only magnitude, because one material is shared by every
 *   drawable that uses it (graphics-material.md §2.7).
 * - THREAD [CONTENT THREAD] (default): material setters and live reads belong to the owning content thread;
 *   `description()` / `cachedDescription()` are `THREAD [ANY-THREAD LOCKED]` through the description cache (C22).
 * - Emissive is HDR: its colour is linear and unbounded, and its ALPHA is the strength the colour is scaled by
 *   (`Colorf`'s fourth component is a scalar slot here, not an opacity, exactly as the block's `emissive.a`
 *   states).
 */
class VN_GRAPHICS_API Material final {
    VN_DISABLE_COPY_MOVE(Material);

  public:
    /** @brief Constructs a material with the engine's default appearance and no texture. */
    Material();
    ~Material();

  public:
    /**
     * @brief Gets this material's identity.
     *
     * @details
     * - ALLOCATED AT CONSTRUCTION, released with the object, so a table that outlived the material reads "gone"
     *   instead of resolving to whatever is built at the same address next (see ContentId.hpp).
     * - THE NAME IS NOT THE IDENTITY (see name()): two materials may share a name, and a rename keeps the identity.
     *
     * @return The material id; never null for a constructed material.
     */
    MaterialId id() const noexcept;

    /**
     * @brief Gets the name this material was given.
     *
     * @return The name, empty when never set.
     */
    String name() const;

    /**
     * @brief Sets a name for this material.
     *
     * @details
     * - A name is a label, not shading: it never moves `revision()`.
     *
     * @param name New name.
     */
    void setName(const String& name);

    /** @brief Sets the base (albedo) colour.
     *
     * @details
     * - This is the diffuse albedo of a dielectric and the reflection tint of a metal; the split between the two
     *   is `resolved().metallic`.
     * - Setting it does NOT make the drawable translucent on its own: the effective alpha is the mode's business
     *   and the magnitude is the drawable's opacity (see the class note).
     *
     * @param color Linear RGBA; alpha in [0, 1].
     */
    void setBaseColor(const Colorf& color);

    /** @brief Sets the emissive colour and strength.
     *
     * @param color Linear RGB plus the strength in A; the product is what the surface emits on top of shading.
     */
    void setEmissive(const Colorf& color);

    /** @brief Sets the metallic factor.
     *
     * @param metallic Metallic in [0, 1].
     */
    void setMetallic(float metallic);

    /** @brief Sets the perceived roughness.
     *
     * @details
     * - 0 is a mirror and 1 fully diffuse; the value is the one an asset authors (glTF's `roughnessFactor` and
     *   Filament's `roughness` are the same quantity). How it turns into the BRDF's width is the shading model's
     *   business, not this class's.
     *
     * @param roughness Roughness in [0, 1].
     */
    void setRoughness(float roughness);

    /** @brief Sets the ambient-occlusion factor.
     *
     * @param occlusion Occlusion in [0, 1]; it scales the ambient term only, never a direct light.
     */
    void setOcclusion(float occlusion);

    /** @brief Sets the normal map's tangent-space XY scale (glTF normalTexture.scale).
     *
     * @param scale Multiplier applied to the normal map's xy before normalization.
     */
    void setNormalScale(float scale);

    /** @brief Sets the occlusion map's strength (glTF occlusionTexture.strength).
     *
     * @details
     * - The map's red channel is blended toward 1 by this value: 0 means the map has no effect, 1 means it is
     *   fully applied. The `occlusion` factor still scales the ambient term independently.
     *
     * @param strength Strength; 0 disables the map, 1 applies it fully.
     */
    void setOcclusionStrength(float strength);

    /** @brief States that this material is drawn two-sided or single-sided.
     *
     * @details
     * - A material's two-sidedness is a MATERIAL fact (glTF's `doubleSided`): an explicit StateNode cull mode still
     *   overrides it, and an unstated material leaves the engine default (no culling) in force.
     *
     * @param double_sided true for both sides, false to cull back faces.
     */
    void setDoubleSided(bool double_sided);

    /** @brief Removes the material's two-sided statement, returning culling to scene state and the engine default. */
    void clearDoubleSided();

    /** @brief Sets how the material's alpha is interpreted.
     *
     * @param mode New alpha mode (read back as `resolved().alpha_mode`).
     */
    void setAlphaMode(AlphaMode mode);

    /** @brief Sets the alpha threshold used by AlphaMode::Mask.
     *
     * @param cutoff Cutoff in [0, 1]; fragments with a lower effective alpha are discarded.
     */
    void setAlphaCutoff(float cutoff);

    /** @brief Sets (or replaces) the texture and its read state in one slot.
     *
     * @details
     * - Passing a null @p texture clears the slot, exactly like clearTexture().
     * - The slot contract (kind and colour space) is checked where the draw resolves (graphics-material.md
     *   §2.9): a mismatched texture leaves the slot's presence bit clear, so the shader uses its constant fallback,
     *   and reports once per episode through the existing material-texture-skipped code.
     *
     * @param slot    The slot to write.
     * @param texture The map, or null to clear the slot.
     * @param sampler How the map is read (defaults when omitted).
     */
    void setTexture(TextureSlot slot, sptr<Texture> texture, const Sampler& sampler = {});

    /** @brief Clears one slot (its texture is released; the sampler value is kept).
     *
     * @param slot The slot to clear.
     */
    void clearTexture(TextureSlot slot);

    /** @brief Gets the values every drawable naming this material is shaded with.
     *
     * @return This material's own parameters.
     */
    const MaterialParameters& resolved() const noexcept;

    /** @brief Gets the revision, which moves whenever a shading value of this material changes.
     *
     * @details
     * - THE MATERIAL MOVES ITS OWN REVISION. Geometry's shape setters do the same for the shape description,
     *   while bytes stay with the buffer that holds them (`Buffer::edit()`; `setRevision()` only for writes outside it) - a material has no such byte
     *   hole: every one of its shading values travels through a setter, so the setter can report the change
     *   itself and nobody has to remember to.
     * - WHAT MOVES IT: the base colour, emissive, metallic, roughness, occlusion, normal scale, occlusion
     *   strength, alpha mode, alpha cutoff, two-sided statement and every texture slot (its map and its sampler) -
     *   each only when the value actually DIFFERS (assigning what a material already holds is not a change, so a
     *   host that re-applies its settings every frame costs nothing). The NAME does not move it: a label is not
     *   shading.
     * - WHAT READS IT: a consumer that answers for this material caches on the number instead of reading the
     *   values back every frame (see the backend's material tables).
     *
     * @return Monotonic revision, 0 until the first change.
     */
    std::uint64_t revision() const noexcept;

    /** @brief Gets these values as an immutable value, building it when the revision moved.
     *
     * @details
     * - THE CONVERSION, the same shape as `Geometry::description`: call it where the values may still be read - the
     *   publish that copies a scene's rows, a row fact built for a delta. It caches, so the second call in a revision is
     *   an integer compare.
     * - What the RENDER side reads is the value that was handed to it (`DrawItem::material_description`), never this
     *   call: a material edit must reach a frame at a publication boundary, not in the middle of one (design
     *   graphics-threading.md C18).
     *
     * - THREAD [ANY-THREAD LOCKED]: measures, compares and builds under the description cache's lock, so concurrent
     *   readers of one revision share the one immutable value; edits remain content-thread acts.
     *
     * @return The cached description for the current revision.
     */
    sptr<const MaterialDescription> description() const;

    /** @brief Gets the cached description WITHOUT building one - null when the revision moved since it was built.
     *
     * @details
     * - What a frame-side reader uses: it answers "the values this material was published with" without ever writing the
     *   cache from a thread that does not own the content. A null answer means the material moved on since it was
     *   published, and the picture keeps the values it was given (one publication of lag - the rule every other content
     *   fact follows).
     *
     * - THREAD [ANY-THREAD LOCKED]: reads the cache under its lock and never builds into it.
     *
     * @return The value built for the current revision, or null.
     */
    sptr<const MaterialDescription> cachedDescription() const noexcept;

  private:
    MaterialId                                id_;
    String                                    name_;
    MaterialParameters                        parameters_{};
    /// Moves when a shading value changes (see revision()); the name is deliberately not part of it.
    std::uint64_t                             revision_ = 0;
    /// The one value per revision (see description()).
    mutable detail::DescriptionCache<MaterialDescription> description_;
};

VN_GRAPHICS_NS_END
