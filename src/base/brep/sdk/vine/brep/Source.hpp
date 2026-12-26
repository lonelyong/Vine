#pragma once

#include "brep_global.hpp"

#include <array>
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
 * @brief Topological domain of one source element inside a body.
 *
 * @details
 * - The value selects which ordered table of `brep::Topology` holds the element: vertices, edges, faces or shells.
 *   Coedges, loops and wires are incidence structure rather than independently indexed elements in this round.
 * - The underlying type is fixed because an `ElementKind` travels in public selection and edit values.
 */
enum class ElementKind : std::uint8_t
{
    Vertex = 0,
    Edge   = 1,
    Face   = 2,
    Shell  = 3,
};

/// All source element kinds in table order (vertices, edges, faces, shells).
inline constexpr std::array<ElementKind, 4> kElementKinds{
    ElementKind::Vertex, ElementKind::Edge, ElementKind::Face, ElementKind::Shell
};

/**
 * @brief Stable identity of one topology element inside a B-rep body.
 *
 * @details
 * - An id names a vertex, edge, face or shell; `ElementKind` says which table owns it. Ids are unique across all
 *   element tables of one body and survive body edits when the backend preserves the element. It is never a table
 *   position: ordinals are revision-local positions in `Topology`.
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
 * @brief Stable identity of one shared part definition inside a source snapshot.
 *
 * @details
 * - `PartId` names the definition across assembly snapshots and edits; a part's held bodies each carry their own
 *   stable `BodyId`. Zero is invalid.
 */
class PartId {
  public:
    using Value = std::uint64_t;

    /// Constructs an unset id (value zero).
    constexpr PartId() noexcept = default;

    /**
     * @brief Constructs an id from its numeric value.
     *
     * @param value Numeric identity; zero means unset.
     */
    explicit constexpr PartId(Value value) noexcept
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

    friend constexpr auto operator<=>(const PartId&, const PartId&) noexcept = default;

  private:
    Value value_{ 0 };
};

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
 * @brief Stable identity of one shared assembly definition inside a source snapshot.
 *
 * @details
 * - A definition owns occurrences, which reference part definitions or other assembly definitions. Repeated
 *   occurrences reference the same definition id without copying its contents; zero is invalid.
 */
class AssemblyId {
  public:
    using Value = std::uint64_t;

    /// Constructs an unset id (value zero).
    constexpr AssemblyId() noexcept = default;

    /**
     * @brief Constructs an id from its numeric value.
     *
     * @param value Numeric identity; zero means unset.
     */
    explicit constexpr AssemblyId(Value value) noexcept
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

    friend constexpr auto operator<=>(const AssemblyId&, const AssemblyId&) noexcept = default;

  private:
    Value value_{ 0 };
};

/**
 * @brief Stable identity of one occurrence inside an assembly definition.
 *
 * @details
 * - An occurrence id is unique within its owning `AssemblyDefinition`. Because one definition can be referenced by
 *   several parent occurrences, an occurrence id alone is not a placement identity; an `OccurrencePath` from the
 *   snapshot root names one expanded placement. Zero is invalid.
 */
class OccurrenceId {
  public:
    using Value = std::uint64_t;

    /// Constructs an unset id (value zero).
    constexpr OccurrenceId() noexcept = default;

    /**
     * @brief Constructs an id from its numeric value.
     *
     * @param value Numeric identity; zero means unset.
     */
    explicit constexpr OccurrenceId(Value value) noexcept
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

    friend constexpr auto operator<=>(const OccurrenceId&, const OccurrenceId&) noexcept = default;

  private:
    Value value_{ 0 };
};

/**
 * @brief The occurrence ids from an assembly snapshot root to one expanded placement.
 *
 * @details
 * - The empty path names the root assembly node. Each appended `OccurrenceId` descends one occurrence edge, so the
 *   same shared assembly definition instanced twice yields two distinct paths even though the occurrence ids inside
 *   the definition are the same.
 */
class OccurrencePath {
  public:
    /// Constructs the root/empty path.
    OccurrencePath() = default;

    /**
     * @brief Constructs a path from ordered occurrence ids.
     *
     * @param ids Occurrence ids from the snapshot root toward the placement.
     */
    explicit OccurrencePath(std::vector<OccurrenceId> ids);

    /**
     * @brief Reports whether this is the root/empty path.
     *
     * @return true when no occurrence id is present.
     */
    bool empty() const noexcept;

    /**
     * @brief Returns the number of occurrence edges on this path.
     *
     * @return Path depth; zero for the root path.
     */
    std::size_t depth() const noexcept;

    /**
     * @brief Returns the ordered occurrence ids.
     *
     * @return Borrowed occurrence ids from root toward the placement.
     */
    std::span<const OccurrenceId> ids() const noexcept;

    /**
     * @brief Returns a copy of this path with one more occurrence appended.
     *
     * @param id Occurrence id to descend through.
     * @return The extended path.
     */
    [[nodiscard]] OccurrencePath appended(OccurrenceId id) const;

    friend bool operator==(const OccurrencePath&, const OccurrencePath&) = default;

    friend auto operator<=>(const OccurrencePath&, const OccurrencePath&) = default;

  private:
    std::vector<OccurrenceId> ids_;
};

/// Hash of an `OccurrencePath` for display-map and visibility lookup tables.
struct OccurrencePathHash {
    /**
     * @brief Hashes one occurrence path.
     *
     * @param path Path to hash.
     * @return Combined hash value.
     */
    std::size_t operator()(const OccurrencePath& path) const noexcept;
};

/**
 * @brief The ordered element tables of one B-rep body revision.
 *
 * @details
 * - One table exists per `ElementKind` (vertices, edges, faces and shells). Table positions are revision-local
 *   ordinals; values are stable `ElementId`s. One traversal helper builds the source tables and tessellation's
 *   face/edge `TopologyMap` from the same shape order, so a face or edge ordinal and its display record always name
 *   the same source element.
 * - Ids are unique across all element tables of a body. The class is an immutable value after construction.
 */
class VN_BREP_API Topology {
  public:
    /**
     * @brief Constructs an empty set of element tables.
     */
    Topology();

    /**
     * @brief Constructs the element tables from ordered ids.
     *
     * @param vertices Vertex ids in vertex order.
     * @param edges    Edge ids in edge order.
     * @param faces    Face ids in face order.
     * @param shells   Shell ids in shell order.
     */
    Topology(std::vector<ElementId> vertices, std::vector<ElementId> edges,
             std::vector<ElementId> faces, std::vector<ElementId> shells);

    /**
     * @brief Returns the number of elements of one kind.
     *
     * @param kind Element kind whose table is queried.
     * @return Element count in that table, including elements without display geometry.
     */
    std::size_t elementCount(ElementKind kind) const noexcept;

    /**
     * @brief Returns the ordered ids of one element kind.
     *
     * @param kind Element kind whose table is returned.
     * @return Element ids; position is the ordinal inside @p kind.
     */
    std::span<const ElementId> elements(ElementKind kind) const noexcept;

    /**
     * @brief Returns one element id.
     *
     * @param kind    Element kind whose table is addressed.
     * @param ordinal Ordinal inside @p kind; must be below elementCount(kind).
     * @return Borrowed element id.
     */
    const ElementId& element(ElementKind kind, std::uint32_t ordinal) const noexcept;

    /**
     * @brief Finds an element id's ordinal inside its kind table.
     *
     * @param kind Element kind whose table is searched.
     * @param id   Element id to look up.
     * @return The ordinal, or no value when @p id is not in the @p kind table of this revision.
     */
    std::optional<std::uint32_t> ordinalOf(ElementKind kind, ElementId id) const noexcept;

  private:
    std::array<std::vector<ElementId>, kElementKinds.size()> tables_;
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
 * @brief A named, shared part definition holding one or more bodies.
 *
 * @details
 * - Assembly occurrences reference a part definition by `PartId`; they do not copy its bodies. Editing the definition
 *   changes every placement, while per-instance overrides require an explicit unique copy.
 * - Bodies are kept in ascending `BodyId` order so lookup and derived projection do not depend on insertion order.
 */
class VN_BREP_API Part {
  public:
    /**
     * @brief Constructs a part definition.
     *
     * @param id     Stable part definition id.
     * @param name   Part name; may be empty.
     * @param bodies Bodies of the part in its local space; sorted by body id.
     */
    Part(PartId id, vn::String name, std::vector<vn::sptr<const Body>> bodies);

    /**
     * @brief Returns the stable part definition id.
     *
     * @return The part id.
     */
    PartId id() const noexcept;

    /**
     * @brief Returns the part name.
     *
     * @return The name; empty when unnamed.
     */
    const vn::String& name() const noexcept;

    /**
     * @brief Returns the bodies of the part.
     *
     * @return Borrowed body list in ascending body id order.
     */
    std::span<const vn::sptr<const Body>> bodies() const noexcept;

    /**
     * @brief Resolves one body by stable id.
     *
     * @param id Body definition id to look up.
     * @return Borrowed body revision, or null when this part has no such body.
     */
    vn::rptr<const Body> body(BodyId id) const noexcept;

  private:
    PartId                              id_;
    vn::String                          name_;
    std::vector<vn::sptr<const Body>>   bodies_;
};

/**
 * @brief One occurrence of a part definition or a shared assembly definition.
 *
 * @details
 * - Exactly one of `part` or `assembly` is set for a valid occurrence: a part occurrence places geometry, an assembly
 *   occurrence places another shared definition. `id` is unique inside the owning `AssemblyDefinition`.
 * - `transform` is the occurrence's local transform relative to its owning definition.
 */
struct Occurrence {
    OccurrenceId                   id;        ///< Stable occurrence id inside the owning definition.
    vn::String                     name;      ///< Occurrence/instance name; may be empty.
    vn::math::Mat4d                transform; ///< Local transform relative to the parent definition.
    std::optional<PartId>          part;      ///< Referenced part definition, or no value.
    std::optional<AssemblyId>      assembly;  ///< Referenced shared assembly definition, or no value.
};

/**
 * @brief A shared, named product-structure definition holding occurrences.
 *
 * @details
 * - An assembly definition is a reusable subtree. Occurrences reference part definitions or other assembly
 *   definitions by id, so repeated references share the definition without copying its nodes. Cycles are invalid and
 *   refused by validation/projection.
 */
class VN_BREP_API AssemblyDefinition {
  public:
    /**
     * @brief Constructs an assembly definition.
     *
     * @param id          Stable definition id.
     * @param name        Definition name; may be empty.
     * @param occurrences Occurrences in product-tree order.
     */
    AssemblyDefinition(AssemblyId id, vn::String name, std::vector<Occurrence> occurrences);

    /**
     * @brief Returns the stable definition id.
     *
     * @return The assembly definition id.
     */
    AssemblyId id() const noexcept;

    /**
     * @brief Returns the definition name.
     *
     * @return The name; empty when unnamed.
     */
    const vn::String& name() const noexcept;

    /**
     * @brief Returns the occurrences of this definition.
     *
     * @return Borrowed occurrences in product-tree order.
     */
    std::span<const Occurrence> occurrences() const noexcept;

    /**
     * @brief Resolves one occurrence by its id inside this definition.
     *
     * @param id Occurrence id to look up.
     * @return Borrowed occurrence, or null when this definition has no such occurrence.
     */
    vn::rptr<const Occurrence> occurrence(OccurrenceId id) const noexcept;

  private:
    AssemblyId                 id_;
    vn::String                 name_;
    std::vector<Occurrence>    occurrences_;
};

/**
 * @brief The immutable editable source snapshot of a B-rep product.
 *
 * @details
 * - The snapshot owns shared part definitions and shared assembly definitions, referenced by stable ids. The root is
 *   an `AssemblyId` definition; a synthetic root definition can hold several free top-level products. The structure
 *   is a definition graph (DAG), not a flattened shape or a copied tree: editing a definition affects every placement
 *   that reaches it.
 * - A snapshot is immutable after construction; an edit constructs a new snapshot sharing every unchanged
 *   definition, part and body. Definitions and parts are kept in ascending id order for deterministic lookup.
 */
class VN_BREP_API Assembly {
  public:
    /**
     * @brief Constructs an empty assembly snapshot.
     */
    Assembly();

    /**
     * @brief Constructs an assembly snapshot.
     *
     * @param root        Root assembly definition id; must name an entry in @p definitions for a filled snapshot.
     * @param definitions Shared assembly definitions; sorted by definition id.
     * @param parts       Shared part definitions; sorted by part id.
     */
    Assembly(AssemblyId root, std::vector<vn::sptr<const AssemblyDefinition>> definitions,
             std::vector<vn::sptr<const Part>> parts);

    /**
     * @brief Returns the root assembly definition id.
     *
     * @return The root id; invalid for an empty/default snapshot.
     */
    AssemblyId root() const noexcept;

    /**
     * @brief Returns the shared assembly definitions.
     *
     * @return Definitions in ascending id order.
     */
    std::span<const vn::sptr<const AssemblyDefinition>> definitions() const noexcept;

    /**
     * @brief Returns the shared part definitions.
     *
     * @return Parts in ascending id order.
     */
    std::span<const vn::sptr<const Part>> parts() const noexcept;

    /**
     * @brief Resolves one assembly definition by stable id.
     *
     * @param id Assembly definition id to look up.
     * @return Borrowed definition, or null when absent.
     */
    vn::rptr<const AssemblyDefinition> definition(AssemblyId id) const noexcept;

    /**
     * @brief Resolves one part definition by stable id.
     *
     * @param id Part definition id to look up.
     * @return Borrowed part, or null when absent.
     */
    vn::rptr<const Part> part(PartId id) const noexcept;

    /**
     * @brief Finds one assembly definition's dense storage index.
     *
     * @param id Assembly definition id to look up.
     * @return Dense index, or no value when absent.
     */
    std::optional<std::uint32_t> definitionIndex(AssemblyId id) const noexcept;

    /**
     * @brief Finds one part definition's dense storage index.
     *
     * @param id Part definition id to look up.
     * @return Dense index, or no value when absent.
     */
    std::optional<std::uint32_t> partIndex(PartId id) const noexcept;

  private:
    AssemblyId                                         root_;
    std::vector<vn::sptr<const AssemblyDefinition>>    definitions_;
    std::vector<vn::sptr<const Part>>                  parts_;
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
[[nodiscard]] VN_BREP_API vn::sptr<const Body> makeBrepBody(BodyId id,
                                                           vn::sptr<const vn::models::BrepShape> shape);

VN_BREP_NS_END
