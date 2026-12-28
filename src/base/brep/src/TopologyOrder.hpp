#pragma once

#if defined(VN_BREP_HAS_OCCT)
#    include <TopoDS_Edge.hxx>
#    include <TopoDS_Face.hxx>
#    include <TopoDS_Shape.hxx>
#    include <TopoDS_Shell.hxx>
#    include <TopoDS_Vertex.hxx>

#    include <NCollection_IndexedMap.hxx>
#    include <TopTools_ShapeMapHasher.hxx>

#    include <vector>

namespace vn::brep::detail
{

/// Shape-to-ordinal index for one element kind; key equality is backend shape identity (`IsSame`).
using ShapeIndexMap = NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher>;

/**
 * @brief All four element kinds of one shape in canonical order, with the index that produced that order.
 *
 * @details
 * - `vertices`, `edges`, `faces` and `shells` follow the single ordered traversal defined by `mapOrderedSubshapes()`.
 * - Each index map's 1-based position corresponds to the same element in its vector, so binding and relation lookup
 *   reuse the map that deduplicated the traversal instead of building a second shape lookup table.
 */
struct OrderedSubshapes {
    std::vector<TopoDS_Vertex> vertices;
    std::vector<TopoDS_Edge>   edges;
    std::vector<TopoDS_Face>   faces;
    std::vector<TopoDS_Shell>  shells;

    ShapeIndexMap vertex_index; ///< `vertices[n]` is at position n + 1.
    ShapeIndexMap edge_index;   ///< `edges[n]` is at position n + 1.
    ShapeIndexMap face_index;   ///< `faces[n]` is at position n + 1.
    ShapeIndexMap shell_index;  ///< `shells[n]` is at position n + 1.
};

/// The face and edge subshapes of one shape in canonical order, mapped in one traversal.
struct OrderedFacesAndEdges {
    std::vector<TopoDS_Face> faces;
    std::vector<TopoDS_Edge> edges;
};

/**
 * @brief Maps one shape's faces in their stable face order.
 *
 * @details
 * - Uses the same ordered traversal as `mapOrderedSubshapes()`, so source topology tables and tessellation can
 *   never produce two different face orders.
 *
 * @param shape Shape whose faces are mapped; borrowed.
 * @return Faces in face order.
 */
[[nodiscard]] std::vector<TopoDS_Face> mapFaces(const TopoDS_Shape& shape);

/**
 * @brief Maps all four element kinds of @p shape in one traversal, building both vectors and shape indexes.
 *
 * @details
 * - The traversal matches each `TopExp::MapShapes(shape, kind)` order: a pre-order depth-first walk of
 *   `TopoDS_Iterator` with composed orientation and location, visiting a node before its children and keeping the
 *   first occurrence of each shape identity per kind. It stops descending below a kind when no requested kind is
 *   simpler than that node type, which is the same pruning rule `TopExp_Explorer` uses.
 * - One traversal serves all four kinds instead of four full passes, and each index map keeps the visited order so
 *   later binding and relation lookup use one shape table instead of rebuilding another hash map.
 *
 * @param shape Shape to map; borrowed.
 * @return The four element vectors and their aligned shape indexes; empty when @p shape is null.
 */
[[nodiscard]] OrderedSubshapes mapOrderedSubshapes(const TopoDS_Shape& shape);

/**
 * @brief Maps one shape's faces and edges in one traversal.
 *
 * @details
 * - Tessellation consumes faces and edges together; this avoids two traversals while preserving the exact per-kind
 *   order of `mapFaces()` and `mapEdges()`.
 *
 * @param shape Shape to map; borrowed.
 * @return The face and edge vectors in canonical order.
 */
[[nodiscard]] OrderedFacesAndEdges mapFacesAndEdges(const TopoDS_Shape& shape);

} // namespace vn::brep::detail

#endif // defined(VN_BREP_HAS_OCCT)
