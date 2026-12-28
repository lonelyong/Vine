#include "TopologyOrder.hpp"

#if defined(VN_BREP_HAS_OCCT)
#    include <TopAbs_ShapeEnum.hxx>
#    include <TopoDS.hxx>
#    include <TopoDS_Iterator.hxx>

#    include <cstddef>
#    include <utility>

namespace vn::brep::detail
{

namespace
{

constexpr unsigned kVertexMask = 1u << 0u;
constexpr unsigned kEdgeMask   = 1u << 1u;
constexpr unsigned kFaceMask   = 1u << 2u;
constexpr unsigned kShellMask  = 1u << 3u;
constexpr unsigned kAllMask    = kVertexMask | kEdgeMask | kFaceMask | kShellMask;

/**
 * @brief The per-kind shapes collected during one traversal, in encounter order.
 */
struct CollectedShapes {
    ShapeIndexMap vertices;
    ShapeIndexMap edges;
    ShapeIndexMap faces;
    ShapeIndexMap shells;
};

/**
 * @brief Whether a node of @p type can contain a shape of any kind selected by @p mask.
 *
 * @details
 * - Topological subshapes always have a simpler `TopAbs_ShapeEnum` value than their parent (`SHELL` 3 < `FACE` 4,
 *   `EDGE` 6 < `VERTEX` 7), so descending is needed exactly when a selected kind is simpler than the node type.
 *   This is the same `toFind > type` comparison `TopExp_Explorer` uses.
 *
 * @param mask Selection of element kinds to collect.
 * @param type Shape type of the node about to be descended.
 * @return true when at least one selected kind can live below the node.
 */
constexpr bool needsDescend(const unsigned mask, const TopAbs_ShapeEnum type) noexcept
{
    return ((mask & kVertexMask) != 0u && type < TopAbs_VERTEX) ||
           ((mask & kEdgeMask) != 0u && type < TopAbs_EDGE) ||
           ((mask & kFaceMask) != 0u && type < TopAbs_FACE) ||
           ((mask & kShellMask) != 0u && type < TopAbs_SHELL);
}

/**
 * @brief Collects the selected element kinds of @p shape in pre-order into @p out.
 *
 * @details
 * - `TopoDS_Iterator` composes orientation and location cumulatively, matching `TopExp_Explorer`'s default
 *   traversal. Each kind's map deduplicates by shape identity in encounter order, which is the order those maps
 *   and vectors expose afterwards.
 *
 * @tparam Mask Bitmask of the kinds to collect.
 *
 * @param shape Shape to traverse; borrowed.
 * @param out   Collects the selected shapes in visitation order.
 */
template <unsigned Mask>
void collectOrdered(const TopoDS_Shape& shape, CollectedShapes& out)
{
    if (shape.IsNull()) {
        return;
    }
    const TopAbs_ShapeEnum type = shape.ShapeType();
    if constexpr ((Mask & kVertexMask) != 0u) {
        if (type == TopAbs_VERTEX) {
            out.vertices.Add(shape);
        }
    }
    if constexpr ((Mask & kEdgeMask) != 0u) {
        if (type == TopAbs_EDGE) {
            out.edges.Add(shape);
        }
    }
    if constexpr ((Mask & kFaceMask) != 0u) {
        if (type == TopAbs_FACE) {
            out.faces.Add(shape);
        }
    }
    if constexpr ((Mask & kShellMask) != 0u) {
        if (type == TopAbs_SHELL) {
            out.shells.Add(shape);
        }
    }
    if (!needsDescend(Mask, type)) {
        return;
    }
    for (TopoDS_Iterator it(shape, true, true); it.More(); it.Next()) {
        collectOrdered<Mask>(it.Value(), out);
    }
}

/**
 * @brief Converts one collected index map into its typed vector without changing its order.
 *
 * @tparam Shape Element shape wrapper type (`TopoDS_Face`, `TopoDS_Edge`, ...).
 * @tparam Cast  Callable `(const TopoDS_Shape&) -> Shape`.
 *
 * @param shapes Index map whose keys are the collected shapes.
 * @param cast   Typed conversion for one key.
 * @return The map's keys in position order.
 */
template <typename Shape, typename Cast>
std::vector<Shape> toVector(const ShapeIndexMap& shapes, Cast cast)
{
    std::vector<Shape> result;
    result.reserve(static_cast<std::size_t>(shapes.Extent()));
    for (int index = 1; index <= shapes.Extent(); ++index) {
        result.push_back(cast(shapes.FindKey(index)));
    }
    return result;
}

} // namespace

std::vector<TopoDS_Face> mapFaces(const TopoDS_Shape& shape)
{
    CollectedShapes collected;
    collectOrdered<kFaceMask>(shape, collected);
    return toVector<TopoDS_Face>(collected.faces,
                                 [](const TopoDS_Shape& value) { return TopoDS::Face(value); });
}

OrderedSubshapes mapOrderedSubshapes(const TopoDS_Shape& shape)
{
    CollectedShapes collected;
    collectOrdered<kAllMask>(shape, collected);

    OrderedSubshapes result;
    result.vertices = toVector<TopoDS_Vertex>(
      collected.vertices, [](const TopoDS_Shape& value) { return TopoDS::Vertex(value); });
    result.edges = toVector<TopoDS_Edge>(
      collected.edges, [](const TopoDS_Shape& value) { return TopoDS::Edge(value); });
    result.faces = toVector<TopoDS_Face>(
      collected.faces, [](const TopoDS_Shape& value) { return TopoDS::Face(value); });
    result.shells = toVector<TopoDS_Shell>(
      collected.shells, [](const TopoDS_Shape& value) { return TopoDS::Shell(value); });
    result.vertex_index = std::move(collected.vertices);
    result.edge_index   = std::move(collected.edges);
    result.face_index   = std::move(collected.faces);
    result.shell_index  = std::move(collected.shells);
    return result;
}

OrderedFacesAndEdges mapFacesAndEdges(const TopoDS_Shape& shape)
{
    CollectedShapes collected;
    collectOrdered<kEdgeMask | kFaceMask>(shape, collected);

    OrderedFacesAndEdges result;
    result.faces = toVector<TopoDS_Face>(
      collected.faces, [](const TopoDS_Shape& value) { return TopoDS::Face(value); });
    result.edges = toVector<TopoDS_Edge>(
      collected.edges, [](const TopoDS_Shape& value) { return TopoDS::Edge(value); });
    return result;
}

} // namespace vn::brep::detail

#endif // defined(VN_BREP_HAS_OCCT)
