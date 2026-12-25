#pragma once
#include "graphics_global.hpp"

#include <cstdint>
#include <variant>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>

#include "ContentId.hpp"
#include "Material.hpp"
#include "MaterialDescription.hpp"
#include "MaterialInstance.hpp"
#include "MaterialParameters.hpp"

VN_GRAPHICS_NS_BEGIN

/**
 * @brief What a draw is shaded with: a `Material` asset or a `MaterialInstance` over one.
 *
 * @details
 * - ONE VALUE FOR "which material shades this drawable" (graphics-material.md 2.2): `Geometry` / `Primitive` /
 *   `StateNode` / `DrawItem` hold a `MaterialBinding`, and nothing downstream branches on whether an asset or an
 *   instance was attached.
 * - The binding owns the shared handle of whichever it names; an empty binding is the engine's default material.
 * - It is a value, not a content object: it has no identity, name, revision or cache of its own - each method
 *   forwards to the `Material` or `MaterialInstance` it names.
 */
class VN_GRAPHICS_API MaterialBinding final {
  public:
    /** @brief Constructs an empty binding (the engine's default material). */
    MaterialBinding() = default;

    /**
     * @brief Constructs an empty binding from nullptr.
     *
     * @param nullptr_value The null pointer value (ignored).
     */
    MaterialBinding(std::nullptr_t nullptr_value) noexcept
    {
        (void)nullptr_value;
    }

    /**
     * @brief Binds a material asset.
     *
     * @param asset The asset to bind; an empty handle produces an empty binding.
     */
    MaterialBinding(sptr<Material> asset);

    /**
     * @brief Binds a material instance.
     *
     * @param instance The instance to bind; an empty handle produces an empty binding.
     */
    MaterialBinding(sptr<MaterialInstance> instance);

  public:
    /**
     * @brief Gets whether this binding names no material.
     *
     * @return true when the binding is empty (the engine's default material applies).
     */
    bool empty() const noexcept;

    /**
     * @brief Gets whether this binding names a `MaterialInstance`.
     *
     * @return true when the bound object is an instance, false for an asset or an empty binding.
     */
    bool isInstance() const noexcept;

    /**
     * @brief Gets the asset that defines the bound material.
     *
     * @details
     * - For an instance, this is its parent asset; for an empty binding or an instance with no parent, this is null.
     * - The returned handle keeps the asset alive for the caller, so a call site that only held the binding can
     *   still inspect or edit the asset.
     *
     * @return The asset handle, or null when the binding names no asset.
     */
    sptr<Material> asset() const;

    /**
     * @brief Gets the bound instance, when the binding names one.
     *
     * @details
     * - The same ownership answer as asset(): the returned handle keeps the instance alive for the caller, so a
     *   call site that only held the binding can still inspect or edit the instance it names.
     *
     * @return The instance, or null for an asset or an empty binding.
     */
    sptr<MaterialInstance> instance() const;

    /**
     * @brief Gets the values this drawable is shaded with.
     *
     * @return The resolved parameters; the engine's default material when the binding is empty.
     */
    const MaterialParameters& resolved() const noexcept;

    /**
     * @brief Gets the revision of the bound material's resolved values.
     *
     * @return The material's revision, or 0 for an empty binding.
     */
    std::uint64_t revision() const noexcept;

    /**
     * @brief Gets the bound material's immutable values at its current revision.
     *
     * @return The cached description, or null for an empty binding.
     */
    sptr<const MaterialDescription> description() const;

    /**
     * @brief Gets the bound material's cached description without building one.
     *
     * @return The cached value, or null for an empty binding or a moved revision.
     */
    sptr<const MaterialDescription> cachedDescription() const noexcept;

    /**
     * @brief Gets the bound material's identity.
     *
     * @return The material id, or a null id for an empty binding.
     */
    MaterialId id() const noexcept;

    /**
     * @brief Gets the bound material's name.
     *
     * @return The name, empty for an empty binding or an unnamed material.
     */
    String name() const;

    /** @brief Compares two bindings by the object they name. */
    friend bool operator==(const MaterialBinding&, const MaterialBinding&) noexcept = default;

  private:
    std::variant<std::monostate, sptr<Material>, sptr<MaterialInstance>> target_{};
};

VN_GRAPHICS_NS_END
