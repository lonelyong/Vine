#pragma once

#include <vine/brep/brep_global.hpp>

#include <cstdint>
#include <vector>

#include <vine/brep/Tessellation.hpp>
#include <vine/models/Array.hpp>
#include <vine/models/BrepShape.hpp>
#include <vine/progress/ProgressRange.hpp>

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
