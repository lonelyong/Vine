#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include <vine/String.hpp>
#include <vine/brep/Edit.hpp>
#include <vine/brep/Topology.hpp>

#if defined(VN_BREP_HAS_OCCT)
#    include <NCollection_DataMap.hxx>
#    include <TopTools_ShapeMapHasher.hxx>
#    include <TopoDS_Edge.hxx>
#    include <TopoDS_Face.hxx>
#    include <TopoDS_Shape.hxx>
#    include <TopoDS_Shell.hxx>
#    include <TopoDS_Vertex.hxx>
#endif

namespace vn::brep::detail
{

/**
 * @brief The complete immutable records of one body topology before lookup indexes are built.
 *
 * @details
 * - The builder fills element tables plus boundary incidence (edge endpoints, face wires over one coedge stream,
 *   shell face uses); `Topology` moves this value in and builds its id and adjacency indexes from it.
 */
struct TopologyData {
    std::array<std::vector<ElementId>, kElementKinds.size()> tables;
    std::vector<EdgeEndpoints>                              edge_endpoints;
    std::vector<Wire>                                       wires;
    std::vector<std::uint32_t>                              face_wire_offsets;
    std::vector<Coedge>                                     coedges;
    std::vector<ShellFace>                                  shell_face_uses;
    std::vector<std::uint32_t>                              shell_face_offsets;
};

/**
 * @brief The only door into a non-empty `Topology`: the builder constructs complete records and moves them in.
 */
class TopologyAccess {
  public:
    /**
     * @brief Constructs a topology from complete records and builds its indexes.
     *
     * @param data Complete tables and incidence records for one body revision.
     * @return The immutable topology value.
     */
    [[nodiscard]] static Topology create(TopologyData&& data);
};

#if defined(VN_BREP_HAS_OCCT)

/// Orientation-free shape key -> stable element id map used while mapping one backend shape.
using ShapeIdMap = NCollection_DataMap<TopoDS_Shape, ElementId, TopTools_ShapeMapHasher>;

/**
 * @brief The mapped subshapes and stable ids of one body revision.
 *
 * @details
 * - Shape vectors follow the same `mapVertices`/`mapEdges`/`mapFaces`/`mapShells` order used by tessellation, so
 *   ordinals in the source tables and display maps cannot disagree. The per-kind id maps let an edit look up a new
 *   shape's preserved old identity through backend shape identity (`IsSame`, orientation-independent).
 */
struct ShapeElementBinding {
    std::vector<TopoDS_Vertex> vertices;
    std::vector<TopoDS_Edge>   edges;
    std::vector<TopoDS_Face>   faces;
    std::vector<TopoDS_Shell>  shells;

    std::array<std::vector<ElementId>, kElementKinds.size()> ids;

    ShapeIdMap vertex_ids;
    ShapeIdMap edge_ids;
    ShapeIdMap face_ids;
    ShapeIdMap shell_ids;

    /// Next id to hand to a newly created element; above every existing id.
    ElementId::Value next_id{ 1 };
};

/**
 * @brief Binds an existing body's topology to its backend shape before an edit.
 *
 * @details
 * - Maps the shape's vertices/edges/faces/shells in the shared order, verifies that each table count matches the
 *   body's topology, and records the old id of every shape for identity preservation in the rebuild. The old
 *   topology's incidence is not trusted through the edit; the new topology is built from the edited shape.
 *
 * @param shape    Body shape to bind; borrowed.
 * @param topology Body topology paired with @p shape; borrowed.
 * @param out      Receives the shape vectors, id tables and shape-to-id maps; must start empty.
 * @param reason   Receives an English diagnostic when binding refuses.
 * @return true when the topology tables describe the same element counts as @p shape.
 */
[[nodiscard]] bool bindShapeElements(const TopoDS_Shape& shape, const Topology& topology, ShapeElementBinding& out,
                                     vn::String& reason);

/**
 * @brief Builds a fresh topology with new element ids for @p shape.
 *
 * @details
 * - Ids start at one and are allocated in table order: vertices, edges, faces, shells. Any shape without at least one
 *   face or edge produces no topology. Incidence is extracted from the same shape traversal as the element tables.
 *
 * @param shape Shape to index; borrowed.
 * @return The complete topology, or no value when the shape is empty/has no elements or the backend refuses it.
 */
[[nodiscard]] std::optional<Topology> buildFreshTopology(const TopoDS_Shape& shape);

/**
 * @brief The new topology and complete identity transition of one body edit.
 */
struct RebuiltTopology {
    Topology   topology; ///< New complete topology of the edited shape.
    ElementMap elements; ///< All-kind old-to-new identity transition.
};

/**
 * @brief Rebuilds a topology for an edited shape while preserving provably unchanged element identities.
 *
 * @details
 * - Every new element subshape that is `IsSame` to a previous element of the same kind keeps its old `ElementId`;
 *   every new subshape receives a fresh id above the maximum id of @p previous. Old ids absent from the new shape
 *   are deleted, surviving ids are kept (old == new), and fresh ids are listed in creation order. The new body's
 *   boundary incidence is extracted from @p shape, never copied from the old revision.
 *
 * @param shape    Edited backend shape; borrowed.
 * @param previous Binding of the input body revision, created by `bindShapeElements()`.
 * @return The complete rebuilt topology and map, or no value when the shape has no elements or relation extraction
 *         fails.
 */
[[nodiscard]] std::optional<RebuiltTopology> rebuildTopology(const TopoDS_Shape& shape,
                                                             const ShapeElementBinding& previous);

#endif // defined(VN_BREP_HAS_OCCT)

} // namespace vn::brep::detail
