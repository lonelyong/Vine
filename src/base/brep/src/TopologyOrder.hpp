#pragma once

#if defined(VN_BREP_HAS_OCCT)
#    include <TopoDS_Edge.hxx>
#    include <TopoDS_Face.hxx>
#    include <TopoDS_Shape.hxx>

#    include <vector>

namespace vn::brep::detail
{

/**
 * @brief Maps one shape's faces in its stable face order.
 *
 * @details
 * - One traversal helper serves the source topology index and tessellation, so a body's face ordinals and a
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

} // namespace vn::brep::detail

#endif // defined(VN_BREP_HAS_OCCT)
