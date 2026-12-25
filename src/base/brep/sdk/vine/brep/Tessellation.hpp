#pragma once

#include "brep_global.hpp"

#include <vine/Ptr.hpp>
#include <vine/models/BrepShape.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/TriangleMesh.hpp>

#include "Backend.hpp"
#include "TopologyMap.hpp"

VN_BREP_NS_BEGIN

/**
 * @brief Options that trade triangle count against how closely the mesh follows a curved face, and select which
 *        parts of the solid the tessellation converts.
 */
struct TessellationOptions {
    /// Maximum distance between a face and the triangles that stand in for it, in the solid's units.
    double deflection{ 1.0 };

    /// Maximum angle between the normals of two adjacent triangles inside one curved face, in radians.
    double angle{ 0.5 };

    /// Whether a normal is produced for every vertex; false keeps positions and indices only.
    bool compute_normals{ true };

    /// Whether faces are triangulated into face chunk entries of the model.
    bool faces{ true };

    /// Whether edges are discretized into line chunk entries of the model using the generic line-mesh family.
    bool edges{ false };
};

/**
 * @brief The materialised tessellation result: a generic model paired with the topology map of the same revision.
 *
 * @details
 * - `model` holds one solid node referring to bounded face and/or edge chunk entries; `topology_map` holds the ordered
 *   face and edge element records of the solid, with an `ElementSpan` on each element whose chunk geometry exists.
 * - Both values describe the same solid and must be kept together by their owner. The topology map is not stored on
 *   the model or on any geometry value; the document slot owns the pair and its revision token.
 */
struct TessellatedModel {
    /// Generic model holding the solid node and its bounded chunk entries.
    vn::sptr<vn::models::Model> model;
    /// Ordered face/edge element records paired with `model`.
    vn::sptr<const TopologyMap> topology_map;
};

/**
 * @brief Tessellates a B-rep solid into one generic model plus its topology-map sidecar.
 *
 * @details
 * - The model holds one solid node (index 0) named after `shape.name()` whose `meshes` list references bounded chunk
 *   entries: face chunks are `TriangleMesh` entries and edge chunks are `LineMesh` entries. A chunk budget stops a
 *   chunk before its triangle or segment budget would be exceeded; one element larger than the budget occupies a chunk
 *   of its own and is never split across chunks. No face or edge gets its own node or mesh, and extraction tasks work
 *   over face/edge ranges rather than creating one task per element.
 * - Every entry's mesh is in the solid's own space - nothing is placed, scaled or transformed - with entry-local vertex
 *   indices and, when `compute_normals` is set, one normal per vertex. `Entry::material` is null because a B-rep
 *   declares no material. Vertices are not welded across a face seam; each face keeps its winding and triangle count.
 * - `topology_map` lists every face and edge of the solid in its own order, whatever the options asked for. A record
 *   carries an `ElementSpan { entry, first_ordinal, count, bounds }` when the element has geometry in the model and no
 *   span when it does not; records never store coordinates or duplicate index ranges.
 * - Edges use independent line segments (`LineMesh`, equivalent to `graphics::Topology::Lines` pairs), never a line
 *   strip, because consecutive edges must not connect across their shared endpoints and the engine has no primitive
 *   restart.
 * - A face the mesher could not triangulate, or whose triangulation holds no triangle, contributes no face geometry
 *   and keeps its record without a span. An edge that discretizes to fewer than two points or produces no segment is
 *   handled the same way.
 * - `tessellateToMesh()` runs the same face triangulation pass and serializes the per-face blocks directly into one
 *   `TriangleMesh`, for a caller that needs triangles and no structure.
 * - Failure is a null result: this build has no backend (ask `hasBackend()`), the solid holds no shape, or nothing
 *   the options asked for produced geometry (no face triangle or no edge segment, or both options are false).
 *
 * @note
 * - The OpenCASCADE body is compiled only when the backend is found (`VN_BREP_HAS_OCCT`); a build without it
 *   returns null and reports false from `hasBackend()`.
 *
 * @param shape   The solid to tessellate.
 * @param options Deflection, angular tolerance, normal production and which parts of the solid to convert.
 * @return The paired model and topology map, or null when nothing was produced.
 */
[[nodiscard]] VN_BREP_API vn::sptr<TessellatedModel>
tessellateToModel(const vn::models::BrepShape& shape, const TessellationOptions& options = {});

/**
 * @brief Triangulates a B-rep solid into one triangle mesh: the direct serialization of its tessellation.
 *
 * @details
 * - Every face's block lands back to back in one mesh: each block's vertices land at a fixed base and its
 *   zero-based indices are shifted by that base. A caller that needs per-face identity uses `tessellateToModel()`'s
 *   paired topology map instead.
 * - The mesh stays in the solid's own space: nothing is placed, scaled or transformed here, so a caller applies
 *   its own transform to the result.
 * - Vertices are per face, not welded across a seam: two faces meeting at an edge keep one vertex each, because
 *   their normals differ there. The index stream is wound counter-clockwise as the owning face sees it.
 * - The result carries no bounds: a caller that needs them measures the returned positions with `Aabb::compute()`.
 * - `faces` selects the faces and `edges` the edges; this triangle-only entry point ignores `edges`, because a line
 *   segment has no triangles to serialize into a `TriangleMesh`.
 * - Failure is a null mesh: this build has no backend (ask `hasBackend()`), the solid holds no shape, or nothing the
 *   options asked for produced geometry (no triangulated face, or `faces` is false).
 *
 * @note
 * - The OpenCASCADE body is compiled only when the backend is found (`VN_BREP_HAS_OCCT`); a build without it
 *   returns a null mesh and reports false from `hasBackend()`.
 *
 * @param shape   The solid to triangulate.
 * @param options Deflection, angular tolerance, normal production and which parts of the solid to convert.
 * @return The triangle mesh, or null when nothing was produced.
 */
[[nodiscard]] VN_BREP_API vn::sptr<vn::models::TriangleMesh>
tessellateToMesh(const vn::models::BrepShape& shape, const TessellationOptions& options = {});

VN_BREP_NS_END
