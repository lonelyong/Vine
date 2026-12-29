#pragma once

#include <vine/brep/brep_global.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#if defined(VN_BREP_HAS_OCCT) || defined(VN_BREP_TEST_HAS_OCCT)
#    include <Bnd_Box.hxx>
#    include <BRepBndLib.hxx>
#    include <BRep_Tool.hxx>
#    include <BRepTools.hxx>
#    include <Geom_Surface.hxx>
#    include <Poly_Triangle.hxx>
#    include <Poly_Triangulation.hxx>
#    include <Precision.hxx>
#    include <TopLoc_Location.hxx>
#    include <TopoDS.hxx>
#    include <TopoDS_Face.hxx>
#    include <gp_Dir.hxx>
#    include <gp_Pnt.hxx>
#    include <gp_Pnt2d.hxx>
#endif

VN_BREP_NS_BEGIN

#if defined(VN_BREP_HAS_OCCT) || defined(VN_BREP_TEST_HAS_OCCT)

namespace detail {

/**
 * @brief Reusable per-task storage for face triangulation sanitization.
 *
 * @details
 * - `valid` is indexed by 1-based node id and overwritten for every face; reusing it keeps one allocation per
 *   extraction task instead of one per face on a large model.
 * - One scratch must stay task-local: the extraction tasks run concurrently and a shared scratch would race.
 * - `calls` records sanitize invocations made through this scratch; it is a diagnostic witness for the
 *   once-per-face contract, not read by the sanitizer.
 */
struct FaceSanitizeScratch {
    std::vector<std::uint8_t> valid;
    std::size_t               calls{ 0u };
};

/**
 * @brief Repairs uninitialized triangulation slots an OCCT mesher defect leaves on one face.
 *
 * @details
 * - OCCT 8.0.2's `BRepMesh_BaseMeshAlgo::collectTriangles()` mixes pre-bound frontier/fixed node ids with compact
 *   free-node ids, so a face's `Poly_Triangulation` can carry holes: node slots written by nobody (whatever memory
 *   they held: zeros, denormals, or `RealLast`) and triangles naming them. One such point poisons the face, chunk
 *   and scene bounding boxes, which then breaks shadow camera framing / view fitting, and draws a wild triangle.
 * - A node is valid when its point is finite, inside the face's own geometry box (taken without the face's location,
 *   the frame `BRepMesh_ShapeTool::AddInFace()` stores nodes in), and - when the triangulation has UV nodes and the
 *   face has a surface - within the meshing contract of the surface point at its UV. BRepMesh guarantees a node is
 *   within the linear deflection of the face, so both tolerances use twice the deflection plus a size-scaled floor;
 *   uninitialized memory lies far outside them.
 * - REPAIR, NOT DROP, keeps every count (`NbNodes`, `NbTriangles`) stable: the chunk planner, `ElementSpan`s, the
 *   normals array and the edge polygons all index by them. A triangle naming an invalid or out-of-range node
 *   collapses onto a valid vertex of itself (a zero-area triangle) and the invalid slot takes an anchor node's
 *   point, UV and normal (the geometry box centre when no node is valid). Valid geometry is untouched.
 *
 * @param face          Face whose triangulation is checked; borrowed.
 * @param triangulation Triangulation to validate; repaired in place when it has an invalid slot.
 * @param deflection    Linear deflection the mesh was produced with, in model units.
 * @param scratch       Reusable node-validity storage and invocation counter; overwritten for this face.
 * @return true when the triangulation was repaired.
 */
inline bool
sanitizeFaceTriangulation(const TopoDS_Face& face, const Handle(Poly_Triangulation) & triangulation, const double deflection, FaceSanitizeScratch& scratch)
{
    ++scratch.calls;
    if (triangulation.IsNull()) {
        return false;
    }
    const int node_count     = triangulation->NbNodes();
    const int triangle_count = triangulation->NbTriangles();
    if (node_count <= 0) {
        return false;
    }

    // The triangulation lives in the face's location-free frame: BRepMesh_ShapeTool::AddInFace() subtracts the
    // face's TopoDS location from every node, and extractFaceInto() re-applies it later.
    const TopoDS_Face local_face = TopoDS::Face(face.Located(TopLoc_Location{}));
    Bnd_Box           box;
    BRepBndLib::Add(local_face, box, false);
    const bool have_box = !box.IsVoid();
    double     xmin = 0.0, ymin = 0.0, zmin = 0.0, xmax = 0.0, ymax = 0.0, zmax = 0.0;
    double     diagonal = 0.0;
    if (have_box) {
        box.Get(xmin, ymin, zmin, xmax, ymax, zmax);
        diagonal = std::sqrt((xmax - xmin) * (xmax - xmin) + (ymax - ymin) * (ymax - ymin) + (zmax - zmin) * (zmax - zmin));
    }
    const double box_tolerance     = std::max({ 2.0 * deflection, diagonal * 1e-4, Precision::Confusion() });
    const double surface_tolerance = std::max({ 2.0 * deflection, diagonal * 1e-3, Precision::Confusion() });
    const Handle(Geom_Surface) surface = BRep_Tool::Surface(local_face);
    const bool                      has_uv  = triangulation->HasUVNodes();

    std::vector<std::uint8_t>& valid = scratch.valid;
    valid.assign(static_cast<std::size_t>(node_count) + 1u, 1u);
    bool any_invalid = false;
    for (int node = 1; node <= node_count; ++node) {
        const gp_Pnt point = triangulation->Node(node);
        bool         ok    = std::isfinite(point.X()) && std::isfinite(point.Y()) && std::isfinite(point.Z());
        if (ok && have_box) {
            ok = point.X() >= xmin - box_tolerance && point.X() <= xmax + box_tolerance &&
                 point.Y() >= ymin - box_tolerance && point.Y() <= ymax + box_tolerance &&
                 point.Z() >= zmin - box_tolerance && point.Z() <= zmax + box_tolerance;
        }
        if (ok && has_uv && !surface.IsNull()) {
            const gp_Pnt2d uv = triangulation->UVNode(node);
            if (!std::isfinite(uv.X()) || !std::isfinite(uv.Y())) {
                ok = false;
            }
            else {
                const gp_Pnt on_surface = surface->Value(uv.X(), uv.Y());
                const double distance   = point.Distance(on_surface);
                ok                      = std::isfinite(distance) && distance <= surface_tolerance;
            }
        }
        if (!ok) {
            valid[static_cast<std::size_t>(node)] = 0u;
            any_invalid                           = true;
        }
    }
    const auto index_ok = [&valid, node_count](const int index) {
        return index >= 1 && index <= node_count && valid[static_cast<std::size_t>(index)] != 0u;
    };

    bool any_bad_triangle = false;
    for (int triangle = 1; triangle <= triangle_count && !any_bad_triangle; ++triangle) {
        int first = 0, second = 0, third = 0;
        triangulation->Triangle(triangle).Get(first, second, third);
        if (!index_ok(first) || !index_ok(second) || !index_ok(third)) {
            any_bad_triangle = true;
        }
    }
    if (!any_invalid && !any_bad_triangle) {
        return false;
    }

    int anchor = 0;
    for (int node = 1; node <= node_count && anchor == 0; ++node) {
        if (valid[static_cast<std::size_t>(node)] != 0u) {
            anchor = node;
        }
    }
    gp_Pnt anchor_point(0.0, 0.0, 0.0);
    if (anchor != 0) {
        anchor_point = triangulation->Node(anchor);
    }
    else if (have_box) {
        anchor_point = gp_Pnt(0.5 * (xmin + xmax), 0.5 * (ymin + ymax), 0.5 * (zmin + zmax));
    }
    gp_Pnt2d anchor_uv(0.0, 0.0);
    bool     have_anchor_uv = false;
    if (has_uv) {
        if (anchor != 0) {
            anchor_uv      = triangulation->UVNode(anchor);
            have_anchor_uv = true;
        }
        else {
            double u1 = 0.0, u2 = 0.0, v1 = 0.0, v2 = 0.0;
            BRepTools::UVBounds(local_face, u1, u2, v1, v2);
            anchor_uv      = gp_Pnt2d(0.5 * (u1 + u2), 0.5 * (v1 + v2));
            have_anchor_uv = true;
        }
    }
    const bool has_normals = triangulation->HasNormals();
    gp_Dir     anchor_normal(0.0, 0.0, 1.0);
    if (has_normals && anchor != 0 && valid[static_cast<std::size_t>(anchor)] != 0u) {
        anchor_normal = triangulation->Normal(anchor);
    }
    if (anchor == 0) {
        anchor = 1; // every node is invalid: the repaired slots still need an index inside the node list
    }

    for (int triangle = 1; triangle <= triangle_count; ++triangle) {
        int first = 0, second = 0, third = 0;
        triangulation->Triangle(triangle).Get(first, second, third);
        int replacement = 0;
        if (index_ok(first)) {
            replacement = first;
        }
        else if (index_ok(second)) {
            replacement = second;
        }
        else if (index_ok(third)) {
            replacement = third;
        }
        if (replacement == 0) {
            replacement = anchor;
        }
        const int fixed_first  = index_ok(first) ? first : replacement;
        const int fixed_second = index_ok(second) ? second : replacement;
        const int fixed_third  = index_ok(third) ? third : replacement;
        if (fixed_first != first || fixed_second != second || fixed_third != third) {
            triangulation->SetTriangle(triangle, Poly_Triangle(fixed_first, fixed_second, fixed_third));
        }
    }
    for (int node = 1; node <= node_count; ++node) {
        if (valid[static_cast<std::size_t>(node)] != 0u) {
            continue;
        }
        triangulation->SetNode(node, anchor_point);
        if (has_uv && have_anchor_uv) {
            triangulation->SetUVNode(node, anchor_uv);
        }
        if (has_normals) {
            triangulation->SetNormal(node, anchor_normal);
        }
    }
    if (triangulation->HasCachedMinMax()) {
        triangulation->SetCachedMinMax(Bnd_Box());
    }
    return true;
}

/**
 * @brief Sanitizes one face with a one-shot scratch for callers that sanitize a single triangulation.
 *
 * @param face          Face whose triangulation is checked; borrowed.
 * @param triangulation Triangulation to validate; repaired in place when it has an invalid slot.
 * @param deflection    Linear deflection the mesh was produced with, in model units.
 * @return true when the triangulation was repaired.
 */
inline bool sanitizeFaceTriangulation(const TopoDS_Face& face, const Handle(Poly_Triangulation) & triangulation, const double deflection)
{
    FaceSanitizeScratch scratch;
    return sanitizeFaceTriangulation(face, triangulation, deflection, scratch);
}

} // namespace detail

#endif // defined(VN_BREP_HAS_OCCT) || defined(VN_BREP_TEST_HAS_OCCT)

VN_BREP_NS_END
