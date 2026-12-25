#pragma once

#include "brep_global.hpp"

#include <vine/Ptr.hpp>
#include <vine/models/BrepShape.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/TriangleMesh.hpp>

#include "Backend.hpp"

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

    /// Whether faces are triangulated into the model, one node and one mesh entry per face.
    bool faces{ true };

    /// Whether edges are converted into the model; `models` has no curve geometry yet, so an edge produces nothing today.
    bool edges{ false };
};

/**
 * @brief Tessellates a B-rep solid into a model: one node and one mesh entry per face.
 *
 * @details
 * - The model holds one root node (index 0) named after the solid's `name()`, and one child node per face that
 *   produced triangles, in face order. Each face node draws one mesh entry of its own - the same index as the
 *   face's ordinal among triangulated faces - and carries no name, because a B-rep face names none.
 * - Every entry's mesh is a `TriangleMesh` of that face alone, in the solid's own space - nothing is placed,
 *   scaled or transformed - with zero-based vertex indices and, when `compute_normals` is set, one normal per
 *   vertex. `Entry::material` is null because a B-rep declares no material.
 * - Vertices are not welded across a face seam: two faces meeting at an edge keep one vertex each, because their
 *   normals differ there. Each face's index stream is wound counter-clockwise as the face sees it.
 * - `faces` selects the faces and `edges` the edges: `models` has no curve geometry yet, so `edges` produces no
 *   entry today and an edge request is answered with the face entries alone (`.ai/backlog/brep.md`).
 * - A face the mesher could not triangulate, or whose triangulation holds no triangle, contributes no node and no
 *   entry; the nodes and entries that remain keep face order.
 * - `tessellateToMesh()` runs the same per-face pass and serializes the blocks directly into one `TriangleMesh`,
 *   for a caller that needs the triangles and no structure.
 * - Failure is a null model: this build has no backend (ask hasBackend()), the solid holds no shape, or nothing
 *   the options asked for produced geometry (no triangulated face, or `faces` is false).
 *
 * @note
 * - The OpenCASCADE body is compiled only when the backend is found (`VN_BREP_HAS_OCCT`); a build without it
 *   returns a null model and reports false from hasBackend().
 *
 * @param shape   The solid to tessellate.
 * @param options Deflection, angular tolerance, normal production and which parts of the solid to convert.
 * @return The model holding one node and one mesh entry per triangulated face, or null when nothing was produced.
 */
[[nodiscard]] VN_BREP_API vn::sptr<vn::models::Model>
tessellateToModel(const vn::models::BrepShape& shape, const TessellationOptions& options = {});

/**
 * @brief Triangulates a B-rep solid into one triangle mesh: the direct serialization of its tessellation.
 *
 * @details
 * - Every face's block lands back to back in one mesh: each block's vertices land at a fixed base and its
 *   zero-based indices are shifted by that base. A caller that needs per-face identity uses
 *   tessellateToModel()'s model instead.
 * - The mesh stays in the solid's own space: nothing is placed, scaled or transformed here, so a caller applies
 *   its own transform to the result.
 * - Vertices are per face, not welded across a seam: two faces meeting at an edge keep one vertex each, because
 *   their normals differ there. The index stream is wound counter-clockwise as the owning face sees it.
 * - The result carries no bounds: a caller that needs them measures the returned positions with `Aabb::compute()`.
 * - `faces` selects the faces and `edges` the edges: `models` has no curve geometry yet, so `edges` produces
 *   nothing today (`.ai/backlog/brep.md`).
 * - Failure is a null mesh: this build has no backend (ask hasBackend()), the solid holds no shape, or nothing the
 *   options asked for produced geometry (no triangulated face, or `faces` is false).
 *
 * @note
 * - The OpenCASCADE body is compiled only when the backend is found (`VN_BREP_HAS_OCCT`); a build without it
 *   returns a null mesh and reports false from hasBackend().
 *
 * @param shape   The solid to triangulate.
 * @param options Deflection, angular tolerance, normal production and which parts of the solid to convert.
 * @return The triangle mesh, or null when nothing was produced.
 */
[[nodiscard]] VN_BREP_API vn::sptr<vn::models::TriangleMesh>
tessellateToMesh(const vn::models::BrepShape& shape, const TessellationOptions& options = {});

VN_BREP_NS_END
