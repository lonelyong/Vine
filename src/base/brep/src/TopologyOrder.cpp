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

std::vector<TopoDS_Face> mapFaces(const TopoDS_Shape& shape)
{
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> faces;
    TopExp::MapShapes(shape, TopAbs_FACE, faces);

    std::vector<TopoDS_Face> face_list;
    face_list.reserve(static_cast<std::size_t>(faces.Extent()));
    for (int face_index = 1; face_index <= faces.Extent(); ++face_index) {
        face_list.push_back(TopoDS::Face(faces.FindKey(face_index)));
    }
    return face_list;
}

std::vector<TopoDS_Edge> mapEdges(const TopoDS_Shape& shape)
{
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> edges;
    TopExp::MapShapes(shape, TopAbs_EDGE, edges);

    std::vector<TopoDS_Edge> edge_list;
    edge_list.reserve(static_cast<std::size_t>(edges.Extent()));
    for (int edge_index = 1; edge_index <= edges.Extent(); ++edge_index) {
        edge_list.push_back(TopoDS::Edge(edges.FindKey(edge_index)));
    }
    return edge_list;
}

#endif // defined(VN_BREP_HAS_OCCT)

} // namespace vn::brep::detail
