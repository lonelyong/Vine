#pragma once

#include "brep_global.hpp"

#include <vine/Ptr.hpp>
#include <vine/models/BrepShape.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/TriangleMesh.hpp>

#include "Backend.hpp"

VN_BREP_NS_BEGIN

/**
 * @brief Options that trade triangle count against how closely the mesh follows a curved face.
 */
struct TessellationOptions {
    /// Maximum distance between a face and the triangles that stand in for it, in the solid's units.
    double deflection{ 0.1 };

    /// Maximum angle between the normals of two adjacent triangles inside one curved face, in radians.
    double angle{ 0.5 };

    /// Whether a normal is produced for every vertex; false keeps positions and indices only.
    bool compute_normals{ true };
};

/**
 * @brief Triangulates a B-rep solid into a triangle mesh.
 *
 * @details
 * - The mesh stays in the solid's own space: nothing is placed, scaled or transformed here, so a caller applies
 *   its own transform to the result.
 * - Vertices are per face, not welded across a seam: two faces meeting at an edge keep one vertex each, because
 *   their normals differ there. The index stream is wound counter-clockwise as the owning face sees it.
 * - The result carries no bounds: a caller that needs them measures the returned positions with `Aabb::compute()`.
 * - Failure is a null mesh, and it has exactly two causes: this build has no backend (ask hasBackend() when the
 *   reason matters) or the solid holds no shape.
 *
 * @note
 * - The OpenCASCADE body is compiled only when the backend is found (`VN_BREP_HAS_OCCT`); a build without it
 *   returns a null mesh and reports false from hasBackend(). That branch still needs a build with the backend to be
 *   verified (see `.ai/backlog/brep.md`).
 *
 * @param shape   The solid to triangulate.
 * @param options Deflection, angular tolerance and normal production.
 * @return The triangle mesh, or null when nothing was produced.
 */
[[nodiscard]] VN_BREP_API vn::sptr<vn::models::TriangleMesh>
tessellate(const vn::models::BrepShape& shape, const TessellationOptions& options = {});

/**
 * @brief Converts a B-rep solid into a model with one mesh entry per face.
 *
 * @details
 * - The model holds one root node (index 0) named after the solid's `name()`, and its `meshes` list names every
 *   entry in face order: one entry per face that produced triangles.
 * - Each entry's mesh is a `TriangleMesh` in the solid's own space - nothing is placed, scaled or transformed - with
 *   zero-based vertex indices and, when `compute_normals` is set, one normal per vertex. `Entry::material` is null
 *   because a B-rep declares no material.
 * - Faces are meshed by the same pass as tessellate(): `deflection` and `angle` mean the same thing, vertices are
 *   not welded across a face seam, and each face's index stream is wound counter-clockwise as the face sees it.
 * - Edges and vertices of the B-rep are not converted: the model carries face geometry only.
 * - A face the mesher could not triangulate, or whose triangulation holds no triangle, contributes no entry; the
 *   entries that remain keep face order.
 * - Failure is a null model: this build has no backend (ask hasBackend()), the solid holds no shape, or the solid
 *   produced no triangulated face.
 *
 * @note
 * - The backend body is compiled only when the backend is found (`VN_BREP_HAS_OCCT`); a build without it returns a
 *   null model and reports false from hasBackend().
 *
 * @param shape   The solid to convert.
 * @param options Deflection, angular tolerance and normal production for each face.
 * @return The model holding the face entries, or null when nothing was produced.
 */
[[nodiscard]] VN_BREP_API vn::sptr<vn::models::Model>
modelFromBrep(const vn::models::BrepShape& shape, const TessellationOptions& options = {});

VN_BREP_NS_END
