#pragma once

#include <vine/brep/brep_global.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#if defined(VN_BREP_HAS_OCCT) || defined(VN_BREP_TEST_HAS_OCCT)
#    include <BRep_Tool.hxx>
#    include <GeomLib.hxx>
#    include <Geom_Surface.hxx>
#    include <Poly_Triangle.hxx>
#    include <Poly_Triangulation.hxx>
#    include <Precision.hxx>
#    include <TopAbs_Orientation.hxx>
#    include <TopLoc_Location.hxx>
#    include <TopoDS.hxx>
#    include <TopoDS_Face.hxx>
#    include <gp_Dir.hxx>
#    include <gp_Pnt.hxx>
#    include <gp_Trsf.hxx>
#    include <gp_XYZ.hxx>
#endif

#include <vine/brep/Tessellation.hpp>
#include <vine/geom/spatial/Aabb.hpp>
#include <vine/models/Array.hpp>
#include <vine/models/BrepShape.hpp>
#include <vine/progress/ProgressRange.hpp>

#include "FaceSanitizer.hpp"

VN_BREP_NS_BEGIN

namespace detail {

/**
 * @brief One face's triangles in the solid's own space, with zero-based vertex indices.
 *
 * @details
 * - `positions` holds only the face's own vertices and `indices` name them from 0, so a caller merging blocks
 *   offsets each block by the base its positions landed at, while a caller keeping a block as its own mesh uses
 *   the indices unchanged.
 * - `normals` is filled only when the options asked for normals, and then has one entry per position.
 */
struct FaceTriangulation {
    vn::models::Vec3fArray  positions;
    vn::models::UInt32Array indices;
    vn::models::Vec3fArray  normals;
};

#if defined(VN_BREP_HAS_OCCT) || defined(VN_BREP_TEST_HAS_OCCT)

/**
 * @brief Writes one normal per node of @p triangulation into the pre-sized @p normals slice, in the solid's space.
 *
 * @details
 * - Normals stored in the triangulation are used when present; otherwise the surface normal at the node's UV
 *   coordinate is estimated, and a face without UV nodes falls back to the average of its incident triangles.
 * - Each direction is oriented to the winding of the triangles that actually render around it, so a coarse triangle
 *   or an imported normal block cannot shade opposite to its own face.
 * - A reversed face flips the written normals, because its triangulation carries the surface's own orientation.
 *
 * @param face          The face the triangulation belongs to.
 * @param triangulation The face's triangulation, one node per entry of @p normals.
 * @param location      Placement of the triangulation inside the solid.
 * @param normals       Output slice with exactly one entry per triangulation node; overwritten in place.
 * @param incident      Reusable per-node accumulation scratch; resized to the face's node count and overwritten.
 */
inline void writeFaceNormals(const TopoDS_Face& face,
                             const Handle(Poly_Triangulation) & triangulation,
                             const TopLoc_Location&     location,
                             std::span<vn::math::Vec3f> normals,
                             std::vector<gp_XYZ>&       incident)
{
    const int     node_count     = triangulation->NbNodes();
    const gp_Trsf transformation = location.Transformation();
    const bool    mirrored       = transformation.VectorialPart().Determinant() < 0.0;

    std::size_t cursor          = 0u;
    const auto  write_direction = [&](const gp_Dir& direction) {
        gp_Dir placed = direction;
        placed.Transform(transformation);
        if (mirrored) {
            placed.Reverse(); // a reflection reverses the surface orientation as well as its vectors
        }
        normals[cursor++] = vn::math::Vec3f(static_cast<float>(placed.X()), static_cast<float>(placed.Y()), static_cast<float>(placed.Z()));
    };

    // Sum the unit normals of the triangles around each node in one pass, so a large triangle does not outweigh a
    // small one; the sums also give the winding direction each node normal must agree with.
    incident.assign(static_cast<std::size_t>(node_count), gp_XYZ(0.0, 0.0, 0.0));
    for (int triangle_index = 1; triangle_index <= triangulation->NbTriangles(); ++triangle_index) {
        int first  = 0;
        int second = 0;
        int third  = 0;
        triangulation->Triangle(triangle_index).Get(first, second, third);

        const gp_XYZ edge_a = triangulation->Node(second).Coord() - triangulation->Node(first).Coord();
        const gp_XYZ edge_b = triangulation->Node(third).Coord() - triangulation->Node(second).Coord();
        const gp_XYZ cross  = edge_a ^ edge_b;

        const double length = cross.Modulus();
        if (length <= Precision::Confusion()) {
            continue;
        }
        const gp_XYZ unit = cross / length;
        incident[static_cast<std::size_t>(first - 1)] += unit;
        incident[static_cast<std::size_t>(second - 1)] += unit;
        incident[static_cast<std::size_t>(third - 1)] += unit;
    }

    if (triangulation->HasNormals()) {
        for (int node = 1; node <= node_count; ++node) {
            gp_Dir        direction = triangulation->Normal(node);
            const gp_XYZ& sum       = incident[static_cast<std::size_t>(node - 1)];
            if (sum.Modulus() > Precision::Confusion() && direction.XYZ().Dot(sum) < 0.0) {
                direction.Reverse();
            }
            write_direction(direction);
        }
    }
    else {
        // The face's location is cleared first: BRep_Tool::Surface wants the surface the face lies on, and the
        // placement is applied to the normal through @p location afterwards.
        const Handle(Geom_Surface) surface = BRep_Tool::Surface(TopoDS::Face(face.Located(TopLoc_Location{})));

        for (int node = 1; node <= node_count; ++node) {
            gp_Dir estimated;

            // NormEstim answers 0 (D1), 1 (quasi-singular D2 estimate) or >= 2 (undefined): only the first two carry a
            // usable direction, and a failed status leaves `estimated` untouched.
            const bool    has_estimate = !surface.IsNull() && triangulation->HasUVNodes() &&
                                         GeomLib::NormEstim(surface, triangulation->UVNode(node), Precision::Confusion(), estimated) <= 1;
            const gp_XYZ& sum          = incident[static_cast<std::size_t>(node - 1)];

            if (has_estimate) {
                if (sum.Modulus() > Precision::Confusion() && estimated.XYZ().Dot(sum) < 0.0) {
                    estimated.Reverse();
                }
                write_direction(estimated);
                continue;
            }

            if (sum.Modulus() > Precision::Confusion()) {
                estimated.SetCoord(sum.X(), sum.Y(), sum.Z());
                write_direction(estimated);
            }
            else {
                // A degenerate corner still needs a unit normal: +Z is as good as any and keeps the array in step
                // with the positions.
                write_direction(gp_Dir(0.0, 0.0, 1.0));
            }
        }
    }

    if (face.Orientation() == TopAbs_REVERSED) {
        for (vn::math::Vec3f& normal : normals) {
            normal = -normal;
        }
    }
}

/**
 * @brief Writes one face's positions, indices and optional normals into exact pre-sized slices.
 *
 * @details
 * - The caller has already validated @p triangulation's node and triangle counts and sized every slice exactly
 *   (nodes for positions/normals, triangles * 3 for indices). The face's location is applied to every position and
 *   normal, and its orientation selects the winding (and flips the normals).
 * - `vertex_base` lets a chunk write directly into its shared vertex array: each zero-based corner is shifted by the
 *   face's position base. A standalone block passes 0 so its indices stay zero-based.
 *
 * @param face            Face whose triangulation is written.
 * @param triangulation   Sanitized face triangulation.
 * @param location        Placement of the triangulation inside the solid.
 * @param positions       Output slice with exactly `NbNodes()` entries.
 * @param indices         Output slice with exactly `NbTriangles() * 3` entries.
 * @param vertex_base     Base added to every emitted index (0 for a standalone block).
 * @param compute_normals Whether normals are written.
 * @param normals         Output slice with exactly `NbNodes()` entries when @p compute_normals is true; ignored
 *                        otherwise.
 * @param incident        Reusable normal accumulation scratch.
 */
inline void writeFaceGeometry(const TopoDS_Face& face,
                              const Handle(Poly_Triangulation) & triangulation,
                              const TopLoc_Location&     location,
                              std::span<vn::math::Vec3f> positions,
                              std::span<std::uint32_t>   indices,
                              const std::uint32_t        vertex_base,
                              const bool                 compute_normals,
                              std::span<vn::math::Vec3f> normals,
                              std::vector<gp_XYZ>&       incident)
{
    const int     node_count     = triangulation->NbNodes();
    const int     triangle_count = triangulation->NbTriangles();
    const gp_Trsf transformation = location.Transformation();
    for (int node = 1; node <= node_count; ++node) {
        gp_Pnt vertex = triangulation->Node(node);
        vertex.Transform(transformation);
        positions[static_cast<std::size_t>(node - 1)] =
            vn::math::Vec3f(static_cast<float>(vertex.X()), static_cast<float>(vertex.Y()), static_cast<float>(vertex.Z()));
    }

    const bool  reversed = face.Orientation() == TopAbs_REVERSED;
    std::size_t cursor   = 0u;
    for (int triangle_index = 1; triangle_index <= triangle_count; ++triangle_index) {
        int first  = 0;
        int second = 0;
        int third  = 0;
        triangulation->Triangle(triangle_index).Get(first, second, third);

        if (reversed) {
            std::swap(first, second); // the winding follows the face, not the surface
        }

        indices[cursor++] = vertex_base + static_cast<std::uint32_t>(first - 1);
        indices[cursor++] = vertex_base + static_cast<std::uint32_t>(second - 1);
        indices[cursor++] = vertex_base + static_cast<std::uint32_t>(third - 1);
    }

    if (compute_normals) {
        writeFaceNormals(face, triangulation, location, normals, incident);
    }
}

/**
 * @brief One extraction task's reusable buffers: avoids a heap allocation per face across a chunk.
 *
 * @details
 * - `block` is cleared and refilled for each face; `incident` and `sanitize` stay with the task and are overwritten
 *   across its faces by `writeFaceNormals` and `sanitizeFaceTriangulation` respectively.
 */
struct FaceExtractionScratch {
    FaceTriangulation   block;
    std::vector<gp_XYZ> incident;
    FaceSanitizeScratch sanitize;
};

/**
 * @brief Refills @p scratch.block with one meshed face's triangulation, in the solid's own space.
 *
 * @details
 * - Used by the direct mesh path, which has no planning pass: this is that path's one sanitize call site.
 * - A read-only walk over the meshed shape: the triangulation is already attached to the face, so several faces
 *   are extracted concurrently; `scratch` is this task's own reusable storage.
 *
 * @param face            Face whose triangulation the mesher produced.
 * @param compute_normals Whether one normal per vertex is produced.
 * @param deflection      Linear deflection the mesh was produced with, in model units.
 * @param scratch         Reusable buffers; @ref FaceExtractionScratch::block holds the answer on true.
 * @return true when the face holds triangles and the block was filled.
 */
[[nodiscard]] inline bool extractFaceInto(const TopoDS_Face& face, const bool compute_normals, const double deflection, FaceExtractionScratch& scratch)
{
    FaceTriangulation& block = scratch.block;
    block.positions.clear();
    block.indices.clear();
    block.normals.clear();

    TopLoc_Location location;
    const Handle(Poly_Triangulation) triangulation = BRep_Tool::Triangulation(face, location);
    if (triangulation.IsNull()) {
        return false; // a face the mesher could not triangulate contributes nothing
    }
    if (triangulation->NbNodes() <= 0 || triangulation->NbTriangles() <= 0) {
        return false; // no node or no triangle means no drawable face: an empty block would make an invalid mesh
    }
    (void)sanitizeFaceTriangulation(face, triangulation, deflection, scratch.sanitize);

    const std::size_t node_count = static_cast<std::size_t>(triangulation->NbNodes());
    block.positions.resize(node_count);
    block.indices.resize(static_cast<std::size_t>(triangulation->NbTriangles()) * 3u);
    if (compute_normals) {
        block.normals.resize(node_count);
    }
    writeFaceGeometry(face, triangulation, location, block.positions, block.indices, 0u, compute_normals, block.normals, scratch.incident);
    return true;
}

/**
 * @brief Where one tessellated face lands in its chunk's buffers.
 */
struct FacePlacement {
    std::uint32_t chunk_index{ 0xFFFFFFFFu };
    std::uint32_t position_base{ 0 };
    std::uint32_t index_base{ 0 };
    std::uint32_t normal_base{ 0 };
    std::uint32_t first_triangle{ 0 };
    std::uint32_t node_count{ 0 };
    std::uint32_t triangle_count{ 0 };
};

/**
 * @brief A face chunk under construction: bounded contiguous buffers plus each face's output slot.
 */
struct FaceChunkBuild {
    std::vector<std::uint32_t>              face_indices; ///< Faces in this chunk in face order.
    vn::models::Vec3fArray                  positions;    ///< Chunk positions, pre-sized to the exact count.
    vn::models::UInt32Array                 indices;      ///< Chunk triangle indices, pre-sized.
    vn::models::Vec3fArray                  normals;      ///< Chunk normals; empty when normals were not requested.
    std::vector<std::optional<ElementSpan>> spans;        ///< One output slot per face in this chunk.
};

/**
 * @brief Measures one meshed face and sanitizes its triangulation in place before sizing and bounds are read.
 *
 * @details
 * - This is the chunk path's one sanitize call site: the fill pass later trusts the repaired face under the same
 *   body lock. Sizes and bounds come from the sanitized nodes, so an uninitialized OCCT slot cannot poison the plan.
 * - `sanitize_scratch` is task-local and reused across faces; it keeps the validity vector's capacity between faces.
 *
 * @param face             Face whose triangulation is measured; borrowed.
 * @param deflection       Linear deflection the mesh was produced with, in model units.
 * @param sanitize_scratch Task-local reusable validity scratch.
 * @param node_count       Receives the sanitized node count.
 * @param triangle_count   Receives the sanitized triangle count.
 * @param bounds           Receives the face's transformed node bounds.
 * @return true when the face has a triangulation with triangles; false when it contributes no face geometry.
 */
[[nodiscard]] inline bool measureFaceForChunk(const TopoDS_Face&        face,
                                              const double              deflection,
                                              FaceSanitizeScratch&      sanitize_scratch,
                                              std::uint32_t&            node_count,
                                              std::uint32_t&            triangle_count,
                                              vn::geom::spatial::Aabbf& bounds)
{
    TopLoc_Location location;
    const Handle(Poly_Triangulation) triangulation = BRep_Tool::Triangulation(face, location);
    if (triangulation.IsNull() || triangulation->NbNodes() <= 0 || triangulation->NbTriangles() <= 0) {
        return false;
    }
    (void)sanitizeFaceTriangulation(face, triangulation, deflection, sanitize_scratch);
    node_count                   = static_cast<std::uint32_t>(triangulation->NbNodes());
    triangle_count               = static_cast<std::uint32_t>(triangulation->NbTriangles());
    bounds                       = vn::geom::spatial::Aabbf::empty();
    const gp_Trsf transformation = location.Transformation();
    for (int node = 1; node <= triangulation->NbNodes(); ++node) {
        gp_Pnt point = triangulation->Node(node);
        point.Transform(transformation);
        bounds.expandBy(vn::math::Vec3f(static_cast<float>(point.X()), static_cast<float>(point.Y()), static_cast<float>(point.Z())));
    }
    return true;
}

/**
 * @brief Writes one sanitized face's triangulation directly into its pre-sized chunk slot.
 *
 * @details
 * - The fill pass trusts @ref measureFaceForChunk: it does not sanitize again and only verifies that the attached
 *   triangulation still has the planned node and triangle counts and that the placement's slices fit the chunk
 *   arrays. Any mismatch returns false before touching the chunk, so the caller can fail that body's extraction
 *   instead of leaving zero-filled triangles behind.
 *
 * @param face            Face whose triangulation is written; borrowed.
 * @param compute_normals Whether normals are written.
 * @param chunk           Chunk buffers receiving the face at @p placement; borrowed.
 * @param placement       Planned offsets and counts for @p face.
 * @param incident        Task-local reusable normal accumulation scratch.
 * @return true when the face was written; false when the face or placement no longer matches the plan.
 */
[[nodiscard]] inline bool
fillFaceChunkSlot(const TopoDS_Face& face, const bool compute_normals, FaceChunkBuild& chunk, const FacePlacement& placement, std::vector<gp_XYZ>& incident)
{
    TopLoc_Location location;
    const Handle(Poly_Triangulation) triangulation = BRep_Tool::Triangulation(face, location);
    if (triangulation.IsNull()) {
        return false;
    }
    const int node_count     = triangulation->NbNodes();
    const int triangle_count = triangulation->NbTriangles();
    if (node_count <= 0 || triangle_count <= 0 || static_cast<std::uint32_t>(node_count) != placement.node_count ||
        static_cast<std::uint32_t>(triangle_count) != placement.triangle_count)
    {
        return false;
    }

    const std::size_t index_count = static_cast<std::size_t>(triangle_count) * 3u;
    if (static_cast<std::size_t>(placement.position_base) + static_cast<std::size_t>(node_count) > chunk.positions.size() ||
        static_cast<std::size_t>(placement.index_base) + index_count > chunk.indices.size() ||
        (compute_normals && static_cast<std::size_t>(placement.normal_base) + static_cast<std::size_t>(node_count) > chunk.normals.size()))
    {
        return false;
    }

    const std::span<vn::math::Vec3f> positions(chunk.positions.data() + placement.position_base, static_cast<std::size_t>(node_count));
    const std::span<std::uint32_t>   indices(chunk.indices.data() + placement.index_base, index_count);
    std::span<vn::math::Vec3f>       normals;
    if (compute_normals) {
        normals = std::span<vn::math::Vec3f>(chunk.normals.data() + placement.normal_base, static_cast<std::size_t>(node_count));
    }
    writeFaceGeometry(face, triangulation, location, positions, indices, placement.position_base, compute_normals, normals, incident);
    return true;
}

#endif // defined(VN_BREP_HAS_OCCT) || defined(VN_BREP_TEST_HAS_OCCT)

/**
 * @brief Triangulates every face of @p shape once and returns one block per face that produced triangles.
 *
 * @details
 * - Blocks follow the solid's face order; a face the mesher could not triangulate, or whose triangulation holds no
 *   triangle, contributes no block.
 * - An empty result means "no backend, no shape, or a backend failure": the backend branch catches its failures the
 *   same way the public operations do.
 * - The faces are extracted in bounded face-range tasks on `vn::ThreadPool::defaultPool()` after OCCT finishes
 *   meshing; a failure in one task marks the run failed, stops tasks that have not started and returns an empty
 *   vector once every running task has drained.
 *
 * @param shape    The solid to triangulate.
 * @param options  Deflection, angular tolerance and whether normals are produced.
 * @param progress Caller-owned progress portion for the mesher and extraction; empty = unobserved.
 * @return One block per face with triangles, or an empty vector when nothing was produced or the run was cancelled.
 */
std::vector<FaceTriangulation> tessellateFaces(const vn::models::BrepShape& shape, const TessellationOptions& options,
                                               vn::progress::ProgressRange progress = {});

} // namespace detail

VN_BREP_NS_END
