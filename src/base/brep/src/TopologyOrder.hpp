#pragma once

#if defined(VN_BREP_HAS_OCCT)
#    include <TopoDS_Edge.hxx>
#    include <TopoDS_Face.hxx>
#    include <TopoDS_Shape.hxx>
#    include <TopoDS_Shell.hxx>
#    include <TopoDS_Vertex.hxx>

#    include <vector>

namespace vn::brep::detail
{

/**
 * @brief Maps one shape's vertices in their stable vertex order.
 *
 * @details
 * - The vertex counterpart of mapFaces(); source topology tables use this order for `ElementKind::Vertex` ordinals.
 *
 * @param shape Shape whose vertices are mapped; borrowed.
 * @return Vertices in vertex order.
 */
[[nodiscard]] std::vector<TopoDS_Vertex> mapVertices(const TopoDS_Shape& shape);

/**
 * @brief Maps one shape's faces in its stable face order.
 *
 * @details
 * - One traversal helper serves the source topology tables and tessellation, so a body's face ordinals and a
 *   `TopologyMap`'s face records can never be produced in two different orders.
 *
 * @param shape Shape whose faces are mapped; borrowed.
 * @return Faces in face order.
 */
[[nodiscard]] std::vector<TopoDS_Face> mapFaces(const TopoDS_Shape& shape);

/**
 * @brief Maps one shape's edges in its stable edge order.
 *
 * @details
 * - The edge counterpart of mapFaces(); it is the single source of edge order for topology and tessellation.
 *
 * @param shape Shape whose edges are mapped; borrowed.
 * @return Edges in edge order.
 */
[[nodiscard]] std::vector<TopoDS_Edge> mapEdges(const TopoDS_Shape& shape);

/**
 * @brief Maps one shape's shells in their stable shell order.
 *
 * @details
 * - The shell counterpart of mapFaces(); source topology tables use this order for `ElementKind::Shell` ordinals.
 *
 * @param shape Shape whose shells are mapped; borrowed.
 * @return Shells in shell order.
 */
[[nodiscard]] std::vector<TopoDS_Shell> mapShells(const TopoDS_Shape& shape);

} // namespace vn::brep::detail

#endif // defined(VN_BREP_HAS_OCCT)
