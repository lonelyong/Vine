#pragma once

#include "brep_global.hpp"

#include <compare>
#include <cstdint>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/models/BrepShape.hpp>

#include "Topology.hpp"

VN_BREP_NS_BEGIN

/**
 * @brief Stable identity of one body definition inside a part definition.
 *
 * @details
 * - `BodyId` stays with the body across immutable body revisions: an edit creates a new `Body` revision carrying the
 *   same id, while a structurally new body receives a new id. Zero is invalid.
 */
class BodyId {
  public:
    using Value = std::uint64_t;

    /// Constructs an unset id (value zero).
    constexpr BodyId() noexcept = default;

    /**
     * @brief Constructs an id from its numeric value.
     *
     * @param value Numeric identity; zero means unset.
     */
    explicit constexpr BodyId(Value value) noexcept
      : value_(value)
    {}

    /**
     * @brief Returns the numeric value.
     *
     * @return The value; zero when unset.
     */
    constexpr Value value() const noexcept
    {
        return value_;
    }

    /**
     * @brief Reports whether the id is set.
     *
     * @return true when the value is non-zero.
     */
    constexpr bool isValid() const noexcept
    {
        return value_ != 0;
    }

    friend constexpr auto operator<=>(const BodyId&, const BodyId&) noexcept = default;

  private:
    Value value_{ 0 };
};

/**
 * @brief One immutable B-rep body revision.
 *
 * @details
 * - A body owns a stable `BodyId`, a `models::BrepShape` handle and the ordered element tables of the same revision.
 *   Editing a body creates a new `Body` with the same `BodyId`; no method mutates a live body.
 * - The OpenCASCADE shape stays opaque through `models::BrepShape`; backend types do not enter this public header.
 */
class VN_BREP_API Body {
  public:
    /**
     * @brief Constructs a body revision.
     *
     * @param id       Stable body definition id inside its part.
     * @param name     Display name; may be empty.
     * @param shape    Backend shape handle; may be null for an empty body.
     * @param topology Ordered element tables of the shape's revision.
     */
    Body(BodyId id, vn::String name, vn::sptr<const vn::models::BrepShape> shape, Topology topology);

    /**
     * @brief Returns the stable body definition id.
     *
     * @return The body id; invalid for a default-constructed/malformed value.
     */
    BodyId id() const noexcept;

    /**
     * @brief Returns the body name.
     *
     * @return The name; empty when unnamed.
     */
    const vn::String& name() const noexcept;

    /**
     * @brief Returns the borrowed shape handle.
     *
     * @return The shape, or null when this body has no shape.
     */
    vn::rptr<const vn::models::BrepShape> shape() const noexcept;

    /**
     * @brief Returns the topology tables.
     *
     * @return Borrowed ordered element tables.
     */
    const Topology& topology() const noexcept;

  private:
    BodyId                                id_;
    vn::String                            name_;
    vn::sptr<const vn::models::BrepShape> shape_;
    Topology                              topology_;
};

/**
 * @brief Builds a body with fresh stable element ids for @p shape.
 *
 * @details
 * - Vertices, edges, faces and shells receive ids from one sequence in `ElementKind` table order (vertices first,
 *   then edges, faces and shells), using the same face/edge order tessellation consumes. A shape with no faces or
 *   edges produces no body. The result is a new body revision carrying @p id; a later edit keeps that body id and
 *   allocates element ids above the maximum id of its input body.
 *
 * @param id    Stable body definition id to attach to the new revision.
 * @param shape Shape handle to index; borrowed by value as an owning handle for the new body.
 * @return The body revision, or null when this build has no backend, the shape is empty, or it has no elements.
 */
[[nodiscard]] VN_BREP_API vn::sptr<const Body> makeBody(BodyId id,
                                                        vn::sptr<const vn::models::BrepShape> shape);

VN_BREP_NS_END
