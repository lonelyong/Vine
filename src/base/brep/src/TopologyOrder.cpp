#include "TopologyOrder.hpp"

#if defined(VN_BREP_HAS_OCCT)
#    include <TopAbs_ShapeEnum.hxx>
#    include <TopExp.hxx>
#    include <TopTools_ShapeMapHasher.hxx>
#    include <TopoDS.hxx>
#    include <NCollection_IndexedMap.hxx>
#endif

namespace vn::brep::detail
{

#if defined(VN_BREP_HAS_OCCT)

namespace
{

/// Maps one shape's subshapes of @p ShapeKind in OCCT's traversal order via @p as_shape.
template <TopAbs_ShapeEnum ShapeKind, typename Shape, typename AsShape>
std::vector<Shape> mapOrderedShapes(const TopoDS_Shape& shape, AsShape as_shape)
{
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> shapes;
    TopExp::MapShapes(shape, ShapeKind, shapes);

    std::vector<Shape> result;
    result.reserve(static_cast<std::size_t>(shapes.Extent()));
    for (int index = 1; index <= shapes.Extent(); ++index) {
        result.push_back(as_shape(shapes.FindKey(index)));
    }
    return result;
}

} // namespace

std::vector<TopoDS_Vertex> mapVertices(const TopoDS_Shape& shape)
{
    return mapOrderedShapes<TopAbs_VERTEX, TopoDS_Vertex>(shape, [](const TopoDS_Shape& value) {
        return TopoDS::Vertex(value);
    });
}

std::vector<TopoDS_Face> mapFaces(const TopoDS_Shape& shape)
{
    return mapOrderedShapes<TopAbs_FACE, TopoDS_Face>(shape, [](const TopoDS_Shape& value) {
        return TopoDS::Face(value);
    });
}

std::vector<TopoDS_Edge> mapEdges(const TopoDS_Shape& shape)
{
    return mapOrderedShapes<TopAbs_EDGE, TopoDS_Edge>(shape, [](const TopoDS_Shape& value) {
        return TopoDS::Edge(value);
    });
}

std::vector<TopoDS_Shell> mapShells(const TopoDS_Shape& shape)
{
    return mapOrderedShapes<TopAbs_SHELL, TopoDS_Shell>(shape, [](const TopoDS_Shape& value) {
        return TopoDS::Shell(value);
    });
}

#endif // defined(VN_BREP_HAS_OCCT)

} // namespace vn::brep::detail
