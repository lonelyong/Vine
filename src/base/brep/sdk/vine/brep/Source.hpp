#pragma once

#include "brep_global.hpp"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/models/BrepShape.hpp>

VN_BREP_NS_BEGIN

/**
 * @brief Stable identity of one face or edge inside a B-rep body.
 *
 * @details
 * - An id is unique across both element tables of one body and survives body edits when the backend preserves the
 *   element. It is never a table position: ordinals are revision-local positions in `Topology`.
 * - Zero is the invalid/unset value; ids allocated by the module start at one.
 */
class ElementId {
  public:
    using Value = std::uint64_t;

    /// Constructs an unset id (value zero).
    constexpr ElementId() noexcept = default;

    /**
     * @brief Constructs an id from its numeric value.
     *
     * @param value Numeric identity; zero means unset.
     */
    explicit constexpr ElementId(Value value) noexcept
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

    friend constexpr auto operator<=>(const ElementId&, const ElementId&) noexcept = default;

  private:
    Value value_{ 0 };
};

/**
 * @brief The ordered face/edge identity table of one B-rep body revision.
 *
 * @details
 * - The table positions are the revision-local ordinals; the values are stable `ElementId`s. One traversal helper
 *   builds the table and tessellation's `TopologyMap` from the same order, so a face ordinal and its display record
 *   always name the same element.
 * - Ids are unique across both tables of a body. The class is an immutable value after construction.
 */
class VN_BREP_API Topology {
  public:
    /**
     * @brief Constructs an empty topology table.
     */
    Topology();

    /**
     * @brief Constructs a topology table from ordered face and edge ids.
     *
     * @param faces Face ids in face order.
     * @param edges Edge ids in edge order.
     */
    Topology(std::vector<ElementId> faces, std::vector<ElementId> edges);

    /**
     * @brief Returns the number of face elements.
     *
     * @return Face count, including faces without geometry.
     */
    std::size_t faceCount() const noexcept;

    /**
     * @brief Returns the number of edge elements.
     *
     * @return Edge count, including edges without geometry.
     */
    std::size_t edgeCount() const noexcept;

    /**
     * @brief Returns the ordered face ids.
     *
     * @return Face ids; position is the face ordinal.
     */
    std::span<const ElementId> faces() const noexcept;

    /**
     * @brief Returns the ordered edge ids.
     *
     * @return Edge ids; position is the edge ordinal.
     */
    std::span<const ElementId> edges() const noexcept;

    /**
     * @brief Returns one face id.
     *
     * @param ordinal Face ordinal; must be below faceCount().
     * @return Borrowed face id.
     */
    const ElementId& face(std::uint32_t ordinal) const noexcept;

    /**
     * @brief Returns one edge id.
     *
     * @param ordinal Edge ordinal; must be below edgeCount().
     * @return Borrowed edge id.
     */
    const ElementId& edge(std::uint32_t ordinal) const noexcept;

    /**
     * @brief Finds a face id's ordinal.
     *
     * @param id Face id to look up.
     * @return The face ordinal, or no value when the id is not a face of this revision.
     */
    std::optional<std::uint32_t> faceOrdinal(ElementId id) const noexcept;

    /**
     * @brief Finds an edge id's ordinal.
     *
     * @param id Edge id to look up.
     * @return The edge ordinal, or no value when the id is not an edge of this revision.
     */
    std::optional<std::uint32_t> edgeOrdinal(ElementId id) const noexcept;

  private:
    std::vector<ElementId> faces_;
    std::vector<ElementId> edges_;
};

/**
 * @brief One immutable B-rep body revision.
 *
 * @details
 * - A body owns a `models::BrepShape` handle and the ordered topology table of the same revision. Editing a body
 *   creates a new `Body`; no method mutates a live body.
 * - The OpenCASCADE shape stays opaque through `models::BrepShape`; backend types do not enter this public header.
 */
class VN_BREP_API Body {
  public:
    /**
     * @brief Constructs a body revision.
     *
     * @param name Display name; may be empty.
     * @param shape Backend shape handle; may be null for an empty body.
     * @param topology Ordered face/edge identity table of the shape's revision.
     */
    Body(vn::String name, vn::sptr<const vn::models::BrepShape> shape, Topology topology);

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
     * @brief Returns the topology table.
     *
     * @return Borrowed face/edge identity table.
     */
    const Topology& topology() const noexcept;

  private:
    vn::String                            name_;
    vn::sptr<const vn::models::BrepShape> shape_;
    Topology                         topology_;
};

/**
 * @brief A named, shared part definition holding one or more bodies.
 *
 * @details
 * - Assembly nodes reference a part definition; they do not copy its bodies. Editing the definition changes every
 *   instance, while per-instance overrides require an explicit unique copy.
 */
class VN_BREP_API Part {
  public:
    /**
     * @brief Constructs a part definition.
     *
     * @param name Part name; may be empty.
     * @param bodies Bodies of the part in its local space.
     */
    Part(vn::String name, std::vector<vn::sptr<const Body>> bodies);

    /**
     * @brief Returns the part name.
     *
     * @return The name; empty when unnamed.
     */
    const vn::String& name() const noexcept;

    /**
     * @brief Returns the bodies of the part.
     *
     * @return Borrowed body list; bodies are shared with the definition.
     */
    std::span<const vn::sptr<const Body>> bodies() const noexcept;

  private:
    vn::String                                   name_;
    std::vector<vn::sptr<const Body>>        bodies_;
};

/**
 * @brief One node of the product/assembly tree.
 *
 * @details
 * - An assembly node has children and no part reference; a part-instance node references one shared `Part` and
 *   carries its local transform. Indices refer to the `Assembly` that holds the node.
 */
struct Node {
    vn::String                     name;      ///< Node/instance name; empty when unnamed.
    vn::math::Mat4d                transform; ///< Local transform relative to the parent node.
    std::vector<std::uint32_t>     children;  ///< Indices of child nodes in the same assembly.
    std::optional<std::uint32_t>   part;      ///< Index of the referenced part definition, or no value for an assembly node.
};

/**
 * @brief The immutable editable source snapshot of a B-rep assembly.
 *
 * @details
 * - The assembly is a product-structure tree of named nodes, instance transforms and shared part definitions. It is
 *   the source of truth for a B-rep document; tessellation produces a separate generic display model plus an
 *   `AssemblyTopology` sidecar.
 * - A snapshot is immutable after construction; an edit constructs a new snapshot sharing every unchanged part and
 *   body.
 */
class VN_BREP_API Assembly {
  public:
    /**
     * @brief Constructs an empty assembly.
     */
    Assembly();

    /**
     * @brief Constructs an assembly snapshot.
     *
     * @param root Root node index; must be below nodes.size() for a filled assembly.
     * @param nodes Product nodes in index order.
     * @param parts Shared part definitions referenced by part-instance nodes.
     */
    Assembly(std::uint32_t root, std::vector<Node> nodes, std::vector<vn::sptr<const Part>> parts);

    /**
     * @brief Returns the root node index.
     *
     * @return The root index; 0 for an empty/default assembly.
     */
    std::uint32_t root() const noexcept;

    /**
     * @brief Returns the product nodes.
     *
     * @return Nodes in index order.
     */
    const std::vector<Node>& nodes() const noexcept;

    /**
     * @brief Returns the shared part definitions.
     *
     * @return Part definitions in index order.
     */
    const std::vector<vn::sptr<const Part>>& parts() const noexcept;

  private:
    std::uint32_t                              root_{ 0 };
    std::vector<Node>                      nodes_;
    std::vector<vn::sptr<const Part>>      parts_;
};

/**
 * @brief Builds a body with fresh stable element ids for @p shape.
 *
 * @details
 * - Faces receive ids 1..face_count and edges receive the following ids, in the same order tessellation uses. A
 *   shape with no faces or edges produces no body. The result is a new body revision; a later edit allocates ids
 *   above the maximum id of its input body so ids remain unique within a body.
 *
 * @param shape Shape handle to index; borrowed by value as an owning handle for the new body.
 * @return The body revision, or null when this build has no backend, the shape is empty, or it has no elements.
 */
[[nodiscard]] VN_BREP_API vn::sptr<const Body> makeBrepBody(vn::sptr<const vn::models::BrepShape> shape);

VN_BREP_NS_END
