#pragma once

#include "brep_global.hpp"

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

VN_BREP_NS_BEGIN

/**
 * @brief Topological domain of one source element inside a body.
 *
 * @details
 * - The value selects which ordered table of `brep::Topology` holds the element: vertices, edges, faces or shells.
 *   Coedges, loops and wires are boundary incidence structure of one revision, not independently indexed elements:
 *   they carry no `ElementKind` and no stable identity across edits.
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
 * @brief Direction of one boundary use of an edge or face.
 *
 * @details
 * - `Forward` traverses an edge from its canonical start vertex to its end vertex (or uses a face in its canonical
 *   orientation); `Reversed` traverses from end to start (or uses the face opposite to its canonical orientation).
 * - The underlying type is fixed because the value travels in public topology records.
 */
enum class Orientation : std::uint8_t
{
    Forward  = 0,
    Reversed = 1,
};

/**
 * @brief Returns the opposite boundary orientation.
 *
 * @param orientation Orientation to invert.
 * @return `Reversed` for `Forward`, `Forward` for `Reversed`.
 */
constexpr Orientation flipped(Orientation orientation) noexcept
{
    return orientation == Orientation::Forward ? Orientation::Reversed : Orientation::Forward;
}

/**
 * @brief The two endpoint vertices of one edge relative to its canonical direction.
 *
 * @details
 * - `start` is the vertex at increasing curve parameter and `end` the vertex at decreasing parameter, both stored
 *   as stable `ElementId`s of the owning body. A closed edge has `start == end`; an edge without a vertex at one end
 *   stores an invalid id there. The relation describes incidence, not geometry or orientation.
 */
struct EdgeEndpoints {
    ElementId start; ///< Vertex at the canonical start; invalid when the edge has none.
    ElementId end;   ///< Vertex at the canonical end; invalid when the edge has none.

    friend bool operator==(const EdgeEndpoints&, const EdgeEndpoints&) = default;
};

/**
 * @brief One oriented edge use inside a face boundary wire.
 *
 * @details
 * - A coedge belongs to one wire (and through it one face) of one body revision. Its `edge` is a stable edge id;
 *   its orientation says whether the wire traverses that edge forward (start -> end) or reversed (end -> start).
 *   Coedge positions are revision-local incidence indices and are not stable element identities.
 */
struct Coedge {
    ElementId   edge;                                  ///< Stable id of the used edge.
    Orientation orientation{ Orientation::Forward }; ///< Traversal sense relative to the edge's canonical direction.

    friend bool operator==(const Coedge&, const Coedge&) = default;
};

/**
 * @brief One closed boundary loop of a face in one body revision.
 *
 * @details
 * - A wire is stored as a contiguous range of coedges in the topology's coedge stream. Its position and coedge range
 *   are revision-local incidence indices: a face edit renumbers/recreates wires and coedges, while the face and edge
 *   ids they reference remain stable. `outer` marks the face's outer boundary; inner (hole) wires have it false.
 */
struct Wire {
    std::uint32_t first_coedge{ 0 }; ///< Offset of the first coedge in the topology's coedge stream.
    std::uint32_t coedge_count{ 0 }; ///< Number of coedges in the loop.
    bool          outer{ false };    ///< Whether this is the outer boundary wire of its face.

    friend bool operator==(const Wire&, const Wire&) = default;
};

/**
 * @brief One oriented face use inside a shell.
 *
 * @details
 * - `face` is a stable face id and `orientation` is the face's cumulative orientation relative to the body shape
 *   (including any shell orientation), so it is directly usable for outward-normal or winding decisions. A face can
 *   appear in more than one shell of a non-manifold body; each occurrence is a separate use.
 */
struct ShellFace {
    ElementId   face;                                  ///< Stable id of the used face.
    Orientation orientation{ Orientation::Forward };  ///< Face orientation relative to the body shape.

    friend bool operator==(const ShellFace&, const ShellFace&) = default;
};

namespace detail
{
struct TopologyData;
class TopologyAccess;
} // namespace detail

/**
 * @brief The complete ordered boundary topology of one B-rep body revision.
 *
 * @details
 * - Element tables: one table exists per `ElementKind` (vertices, edges, faces and shells). Table positions are
 *   revision-local ordinals; values are stable `ElementId`s. One traversal helper builds the source tables and
 *   tessellation's face/edge `TopologyMap` from the same shape order, so a face or edge ordinal and its display
 *   record always name the same source element. Ids are unique across all element tables of a body.
 * - Boundary incidence: every edge records its endpoint vertices; every face records ordered wires of oriented
 *   coedges (one loop per boundary contour); every shell records ordered oriented face uses. Wires, coedges and
 *   loops are incidence structure of one revision, not indexed element kinds and not stable identities across edits;
 *   they are rebuilt from the backend shape with the element tables on every revision.
 * - Reverse adjacency (`vertexEdges`, `edgeFaces`, `faceShells`) and id lookup are indexed at construction, so
 *   edit/modeling code can ask which faces share an edge or a shell without traversing the backend shape or scanning
 *   element tables. All queries are read-only; the class is an immutable value after construction.
 * - Non-manifold or partial shapes are represented without invented relationships: edges may have no face, faces may
 *   have no shell, and a shell may list several faces. Missing references are simply absent from the corresponding
 *   adjacency query.
 */
class VN_BREP_API Topology {
  public:
    /**
     * @brief Constructs an empty topology (no element tables and no incidence).
     */
    Topology();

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
     * @details
     * - Uses the topology's id index, so the lookup is logarithmic in the table size rather than a linear scan.
     *
     * @param kind Element kind whose table is searched.
     * @param id   Element id to look up.
     * @return The ordinal, or no value when @p id is not in the @p kind table of this revision.
     */
    std::optional<std::uint32_t> ordinalOf(ElementKind kind, ElementId id) const noexcept;

    /**
     * @brief Returns every edge's endpoint vertices in edge table order.
     *
     * @return Endpoint records; position is the edge ordinal.
     */
    std::span<const EdgeEndpoints> edgeEndpoints() const noexcept;

    /**
     * @brief Resolves one edge's endpoint vertices by stable id.
     *
     * @param edge Stable edge id.
     * @return The endpoints, or no value when @p edge is not an edge of this revision.
     */
    std::optional<EdgeEndpoints> edgeEndpoints(ElementId edge) const noexcept;

    /**
     * @brief Returns the boundary wires of one face in face-local order.
     *
     * @param face Stable face id.
     * @return Borrowed wires; empty when @p face is unknown or has no wire.
     */
    std::span<const Wire> wiresOfFace(ElementId face) const noexcept;

    /**
     * @brief Returns the coedges of one wire in loop traversal order.
     *
     * @param wire Wire borrowed from this topology (`wiresOfFace()`); it must refer to this topology's stream.
     * @return Borrowed coedges of @p wire; empty for a wire with no coedge.
     */
    std::span<const Coedge> coedgesOfWire(const Wire& wire) const noexcept;

    /**
     * @brief Returns the oriented face uses of one shell in shell order.
     *
     * @param shell Stable shell id.
     * @return Borrowed face uses; empty when @p shell is unknown or has no face use.
     */
    std::span<const ShellFace> facesOfShell(ElementId shell) const noexcept;

    /**
     * @brief Returns the edges incident to one vertex in ascending `ElementId` order.
     *
     * @param vertex Stable vertex id.
     * @return Borrowed edge ids, each listed once; empty when @p vertex is unknown or unused by an edge.
     */
    std::span<const ElementId> vertexEdges(ElementId vertex) const noexcept;

    /**
     * @brief Returns the faces incident to one edge in ascending `ElementId` order.
     *
     * @details
     * - Derived from face boundary coedges; a face that uses @p edge more than once is listed once. An edge with no
     *   face use returns an empty span.
     *
     * @param edge Stable edge id.
     * @return Borrowed face ids; empty when @p edge is unknown or belongs to no face.
     */
    std::span<const ElementId> edgeFaces(ElementId edge) const noexcept;

    /**
     * @brief Returns the shells containing one face in ascending `ElementId` order.
     *
     * @param face Stable face id.
     * @return Borrowed shell ids, each listed once; empty when @p face is unknown or belongs to no shell.
     */
    std::span<const ElementId> faceShells(ElementId face) const noexcept;

  private:
    struct IdOrdinal {
        ElementId     id;
        std::uint32_t ordinal{ 0 };
    };

    /**
     * @brief Builds the complete topology from tables, boundary records and lookup data.
     *
     * @param data Complete immutable records; moved into the new topology.
     */
    explicit Topology(detail::TopologyData&& data);

    /// Builds id lookup tables and reverse adjacency indexes from the element and incidence records.
    void buildIndexes();

    std::array<std::vector<ElementId>, kElementKinds.size()> tables_;
    std::array<std::vector<IdOrdinal>, kElementKinds.size()> id_index_;
    std::vector<EdgeEndpoints>                              edge_endpoints_;
    std::vector<Wire>                                       wires_;
    std::vector<std::uint32_t>                              face_wire_offsets_;
    std::vector<Coedge>                                     coedges_;
    std::vector<ShellFace>                                  shell_face_uses_;
    std::vector<std::uint32_t>                              shell_face_offsets_;
    std::vector<std::uint32_t>                              vertex_edge_offsets_;
    std::vector<ElementId>                                  vertex_edges_;
    std::vector<std::uint32_t>                              edge_face_offsets_;
    std::vector<ElementId>                                  edge_faces_;
    std::vector<std::uint32_t>                              face_shell_offsets_;
    std::vector<ElementId>                                  face_shells_;

    friend class detail::TopologyAccess;
};

VN_BREP_NS_END
