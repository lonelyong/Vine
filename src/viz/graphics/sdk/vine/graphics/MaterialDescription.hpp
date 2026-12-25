#pragma once
#include "graphics_global.hpp"

#include <cstdint>

#include <vine/Ptr.hpp>

#include "ContentId.hpp"
#include "MaterialParameters.hpp"

VN_GRAPHICS_NS_BEGIN

/**
 * @brief A material's values AT ONE REVISION, as an immutable value.
 *
 * @details
 * - THE SAME SHAPE AS `GeometryDescription`, for the same reason: what a frame draws must not be read from a live object
 *   on the frame's own thread. A command carries this value, and the backend describes its tables from it - so a material
 *   edit is a NEW VALUE that reaches the render side the way every other content fact does: at a publication boundary
 *   (one frame, or one edit batch - see `Scene::beginEdit`), never by a live re-read in the middle of one.
 * - ONE PER REVISION: `Material::description()` / `MaterialInstance::description()` return the cached instance for the
 *   current revision, so a frame with no material edit shares one object and the backend's rows stay put.
 * - THREAD [ANY-THREAD VALUE]: every field is set by the constructor and read-only afterwards, so concurrent
 *   readers need no lock; the type has no mutator.
 *
 * @note
 * - `values` is the RESOLVED set (an instance answers with its parent's values overlaid), so an asset and an instance
 *   describe themselves the same way and nothing downstream can tell them apart.
 * - IT CARRIES ITS OWN IDENTITY (`ref()`), the shape `GeometryDescription` / `ShaderProgramDescription` state: a
 *   backend table keys its row by the material's `(id, revision)` without reading the live material.
 */
class VN_GRAPHICS_API MaterialDescription final {
  public:
    /**
     * @brief Constructs a description.
     *
     * @param ref    The material's identity and the revision these values were read at (see contentRefOf).
     * @param values The resolved values.
     */
    MaterialDescription(ContentRef ref, MaterialParameters values);

    /**
     * @brief Gets this value's identity: the material's id and the revision the values were read at.
     *
     * @return The ref the value was built for.
     */
    ContentRef ref() const noexcept;

    /**
     * @brief Gets the revision these values were read at.
     *
     * @return The revision these values were read at.
     */
    std::uint64_t revision() const noexcept;

    /**
     * @brief Gets the resolved values.
     *
     * @return The resolved values.
     */
    const MaterialParameters& values() const noexcept;

  private:
    ContentRef         ref_;
    MaterialParameters values_;
};

VN_GRAPHICS_NS_END
