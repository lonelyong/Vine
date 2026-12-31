#include <meshstudio/kit/Operations.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <vine/models/TriangleMesh.hpp>
#include <vine/progress/ProgressScope.hpp>

#include "OperationDetail.hpp"
#include "OperationProgress.hpp"

namespace meshstudio::kit
{

namespace detail
{

/**
 * @brief Orders a corner triple so two triangles with the same corners share one key.
 *
 * @param corners The three corner indices of one triangle.
 * @return The same triple in ascending order.
 */
inline Corners sortedCorners(Corners corners)
{
    std::sort(corners.begin(), corners.end());
    return corners;
}

/**
 * @brief Hash for the triangle key that deduplicates overlapping triangles of one cluster.
 */
struct CornersHash {
    std::size_t operator()(const Corners& corners) const noexcept
    {
        std::size_t hash = 1469598103934665603ull;
        for (const std::uint32_t corner : corners) {
            hash ^= static_cast<std::size_t>(corner);
            hash *= 1099511628211ull;
        }
        return hash;
    }
};

/**
 * @brief The drawn-vertex mask, optional boundary mask and the box the drawn vertices span.
 *
 * @details
 * - Only vertices a valid triangle names take part in clustering: a vertex triangle deletion left behind (or a
 *   stray far outlier in a malformed source) must not stretch the grid, pull a cell's average or supply the
 *   representative texture coordinate of a cell whose real vertices sit elsewhere.
 * - `boundary` is filled only when boundary preservation was requested: a vertex is on an open boundary when an edge
 *   of the triangle topology belongs to exactly one valid triangle. An empty mask means every vertex is free.
 */
struct MeshExtent {
    std::vector<bool> drawn;
    std::vector<bool> boundary;
    std::size_t       drawn_vertices{ 0 };
    vn::math::Vec3d   minimum{};
    vn::math::Vec3d   maximum{};
    bool              has_vertices{ false };
};

/**
 * @brief Collects the vertices triangles of @p mesh name, the box they span and optionally its boundary vertices.
 *
 * @param mesh             Mesh to inspect; borrowed.
 * @param out              Filled with the drawn-vertex mask, the optional boundary mask and the box.
 * @param collect_boundary When true, fills `out.boundary` from the edges of the valid triangles.
 */
inline void buildMeshExtent(const vn::models::Mesh& mesh, MeshExtent& out, const bool collect_boundary = false)
{
    out = {};
    const auto positions = mesh.positions();
    out.drawn.assign(positions.size(), false);
    std::unordered_map<EdgeKey, std::uint32_t, EdgeKeyHash> edge_uses;
    if (collect_boundary) {
        edge_uses.reserve(mesh.triangleCount() * 2u);
    }
    const std::size_t triangles = mesh.triangleCount();
    for (std::size_t triangle = 0; triangle < triangles; ++triangle) {
        const auto corners = mesh.triangleAt(triangle);
        if (!corners.has_value()) {
            continue;
        }
        for (const std::uint32_t corner : *corners) {
            if (corner >= positions.size()) {
                continue;
            }
            const vn::math::Vec3f& position = positions[corner];
            if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z)) {
                continue; // A non-finite corner cannot be placed in a cell; leave it unreferenced.
            }
            if (!out.drawn[corner]) {
                out.drawn[corner] = true;
                ++out.drawn_vertices;
            }
            const vn::math::Vec3d value = widen(position);
            if (!out.has_vertices) {
                out.minimum      = value;
                out.maximum      = value;
                out.has_vertices = true;
            }
            else {
                out.minimum = vn::math::Vec3d(std::min(out.minimum.x, value.x), std::min(out.minimum.y, value.y),
                                              std::min(out.minimum.z, value.z));
                out.maximum = vn::math::Vec3d(std::max(out.maximum.x, value.x), std::max(out.maximum.y, value.y),
                                              std::max(out.maximum.z, value.z));
            }
        }
        if (!collect_boundary) {
            continue;
        }
        const std::uint32_t a = (*corners)[0];
        const std::uint32_t b = (*corners)[1];
        const std::uint32_t c = (*corners)[2];
        if (a >= out.drawn.size() || b >= out.drawn.size() || c >= out.drawn.size()) {
            continue;
        }
        if (!out.drawn[a] || !out.drawn[b] || !out.drawn[c]) {
            continue;
        }
        // Key edges by geometric endpoint positions rather than vertex indices: the loader keeps per-corner vertices,
        // so an edge shared by two faces would otherwise look like two open boundary edges.
        const PositionKey pa = positionKey(positions[a]);
        const PositionKey pb = positionKey(positions[b]);
        const PositionKey pc = positionKey(positions[c]);
        for (const auto& [first, second] : { std::pair{ pa, pb }, std::pair{ pb, pc }, std::pair{ pc, pa } }) {
            if (first == second) {
                continue;
            }
            ++edge_uses[edgeKey(first, second)];
        }
    }
    if (collect_boundary) {
        std::unordered_set<PositionKey, PositionKeyHash> boundary_points;
        for (const auto& [key, uses] : edge_uses) {
            if (uses != 1u) {
                continue;
            }
            boundary_points.insert(key.first);
            boundary_points.insert(key.second);
        }
        out.boundary.assign(positions.size(), false);
        for (std::size_t vertex = 0; vertex < positions.size(); ++vertex) {
            if (out.drawn[vertex] && boundary_points.contains(positionKey(positions[vertex]))) {
                out.boundary[vertex] = true;
            }
        }
    }
}

/**
 * @brief The box a clustering grid divides, and how many cells per axis it uses.
 */
struct ClusterGrid {
    std::size_t     resolution{ kMinClusterResolution };
    vn::math::Vec3d origin{};
    vn::math::Vec3d extent{};
};

/**
 * @brief The grid that spans @p extent at @p resolution cells per axis.
 *
 * @param extent     Box of the drawn vertices.
 * @param resolution Cells per axis; clamped to the resolution bounds.
 * @return The grid.
 */
inline ClusterGrid makeGrid(const MeshExtent& extent, std::size_t resolution)
{
    ClusterGrid grid;
    grid.resolution = std::clamp(resolution, kMinClusterResolution, kMaxClusterResolution);
    if (!extent.has_vertices) {
        return grid;
    }
    grid.origin = extent.minimum;
    grid.extent = extent.maximum - extent.minimum;
    return grid;
}

/**
 * @brief The cell a position falls in, as one key of the grid.
 *
 * @param grid     The grid the key is expressed in.
 * @param position The position to place.
 * @return The cell key: `(x * resolution + y) * resolution + z`.
 */
inline std::uint64_t cellKey(const ClusterGrid& grid, const vn::math::Vec3f& position)
{
    const auto axis = [&grid](double value, double origin, double extent) -> std::size_t {
        if (!(extent > 0.0) || !std::isfinite(extent) || !std::isfinite(value) || !std::isfinite(origin)) {
            return 0u; // A flat or non-finite axis has one layer of cells instead of an undefined cast.
        }
        const double normalized = std::clamp((value - origin) / extent, 0.0, 1.0);
        if (!std::isfinite(normalized)) {
            return 0u;
        }
        const double scaled = normalized * static_cast<double>(grid.resolution);
        const auto   index  = static_cast<std::size_t>(scaled);
        return index < grid.resolution ? index : grid.resolution - 1u;
    };
    const std::uint64_t x = axis(position.x, grid.origin.x, grid.extent.x);
    const std::uint64_t y = axis(position.y, grid.origin.y, grid.extent.y);
    const std::uint64_t z = axis(position.z, grid.origin.z, grid.extent.z);
    return (x * grid.resolution + y) * grid.resolution + z;
}

/**
 * @brief The cluster every drawn vertex falls into, numbered in first-seen order.
 *
 * @details
 * - `first_vertex` is the vertex each cluster takes its non-positional attributes from: a texture coordinate is a
 *   place ON the surface rather than a point in space, so it cannot be averaged the way a position can.
 * - A vertex no triangle names keeps `kNoIndex` and joins no cluster.
 * - A vertex marked in `extent.boundary` is locked into a cluster of its own, so boundary preservation keeps every
 *   open-edge vertex and the outline exact while interior vertices still cluster.
 */
struct ClusterAssignment {
    std::vector<std::uint32_t> of_vertex;
    std::vector<std::uint32_t> first_vertex;
    std::size_t                count{ 0 };
};

/**
 * @brief Assigns every drawn vertex of @p mesh to a cell of @p grid, locking boundary vertices when requested.
 *
 * @param mesh   The mesh whose vertices are assigned.
 * @param grid   The grid the assignment is made in.
 * @param extent The drawn-vertex mask, optional boundary mask and box of @p mesh.
 * @return The cluster of every drawn vertex, numbered in first-seen order.
 */
inline ClusterAssignment assignClusters(const vn::models::Mesh& mesh, const ClusterGrid& grid, const MeshExtent& extent)
{
    ClusterAssignment assignment;
    const auto        positions = mesh.positions();
    assignment.of_vertex.assign(positions.size(), kNoIndex);

    const bool                lock_boundary = !extent.boundary.empty();
    std::unordered_map<std::uint64_t, std::uint32_t> cluster_of_cell;
    cluster_of_cell.reserve(extent.drawn_vertices);
    for (std::size_t vertex = 0; vertex < positions.size(); ++vertex) {
        if (!extent.drawn[vertex]) {
            continue;
        }
        if (lock_boundary && extent.boundary[vertex]) {
            assignment.of_vertex[vertex] = static_cast<std::uint32_t>(assignment.count);
            assignment.first_vertex.push_back(static_cast<std::uint32_t>(vertex));
            ++assignment.count;
            continue;
        }
        const std::uint64_t key   = cellKey(grid, positions[vertex]);
        const auto [entry, first] = cluster_of_cell.try_emplace(key, static_cast<std::uint32_t>(assignment.count));
        if (first) {
            assignment.first_vertex.push_back(static_cast<std::uint32_t>(vertex));
            ++assignment.count;
        }
        assignment.of_vertex[vertex] = entry->second;
    }
    return assignment;
}

/**
 * @brief Appends the triangles @p assignment keeps: collapsed ones (two corners in one cluster) and repeats are dropped.
 *
 * @param mesh       The mesh the triangles come from.
 * @param assignment The cluster of every drawn vertex.
 * @param triangles  Output: the kept triangles, appended in source order.
 */
inline void appendClusteredTriangles(const vn::models::Mesh& mesh, const ClusterAssignment& assignment, std::vector<Corners>& triangles)
{
    // Two source triangles can land on the same three clusters; one copy is what a mesh draws.
    std::unordered_set<Corners, CornersHash> seen;
    seen.reserve(mesh.triangleCount());

    const std::size_t count = mesh.triangleCount();
    for (std::size_t triangle = 0; triangle < count; ++triangle) {
        const auto corners = mesh.triangleAt(triangle);
        if (!corners) {
            continue;
        }
        const Corners mapped{ assignment.of_vertex[(*corners)[0]], assignment.of_vertex[(*corners)[1]],
                              assignment.of_vertex[(*corners)[2]] };
        if (mapped[0] == kNoIndex || mapped[1] == kNoIndex || mapped[2] == kNoIndex) {
            continue;
        }
        if (mapped[0] == mapped[1] || mapped[1] == mapped[2] || mapped[0] == mapped[2]) {
            continue; // Its three corners share a cluster: no area is left to draw.
        }
        if (!seen.insert(sortedCorners(mapped)).second) {
            continue;
        }
        triangles.push_back(mapped);
    }
}

/**
 * @brief The clustered triangle count of one resolution, which is what the resolution search compares.
 *
 * @param mesh       The mesh to cluster.
 * @param resolution Cells per axis.
 * @param extent     The drawn-vertex mask and box of @p mesh.
 * @return The number of triangles the clustered mesh keeps.
 */
inline std::size_t countClusteredTriangles(const vn::models::Mesh& mesh, std::size_t resolution, const MeshExtent& extent)
{
    const ClusterGrid       grid       = makeGrid(extent, resolution);
    const ClusterAssignment assignment = assignClusters(mesh, grid, extent);
    std::vector<Corners>    triangles;
    appendClusteredTriangles(mesh, assignment, triangles);
    return triangles.size();
}

/**
 * @brief The resolution whose clustered triangle count is closest to @p target; a tie keeps the finer grid.
 *
 * @details
 * - The search measures up to three candidate grids, and each measurement is a full clustering pass over the mesh.
 *   `after_measurement` is therefore the run's progress and cancellation point: it is called once per measurement and
 *   answers whether the run may continue.
 *
 * @param mesh             The mesh to cluster.
 * @param target           The triangle budget the caller asked for.
 * @param extent           The drawn-vertex mask and box of @p mesh.
 * @param after_measurement Called after each candidate was measured; false means "stop the run".
 * @return The resolution to cluster at, or std::nullopt when the run was told to stop.
 */
inline std::optional<std::size_t> chooseResolution(const vn::models::Mesh& mesh, std::size_t target, const MeshExtent& extent,
                                                   const std::function<bool()>& after_measurement)
{
    // The candidates are clamped into the legal grid window before the search, so a target above the cap's
    // capacity still measures the finest legal grid instead of skipping every candidate and collapsing to resolution 2.
    std::array<std::size_t, 3> candidates = clusterResolutionCandidates(target);
    if (!extent.boundary.empty()) {
        // Locked boundary vertices cannot cluster, so the interior must be coarser than the free-mesh estimate to reach
        // the same target; spend the third measurement on a half-resolution candidate instead of a finer one.
        candidates[2] = std::max(kMinClusterResolution, candidates[2] / 2u);
        std::sort(candidates.begin(), candidates.end());
    }

    std::optional<std::size_t> best_resolution;
    std::size_t                best_distance = std::numeric_limits<std::size_t>::max();
    std::size_t                best_count    = 0;
    std::size_t                measured      = std::numeric_limits<std::size_t>::max();
    for (const std::size_t resolution : candidates) {
        if (resolution == measured) {
            continue; // The clamp or the coarser boundary candidate can make two candidates equal.
        }
        measured                   = resolution;
        const std::size_t count    = countClusteredTriangles(mesh, resolution, extent);
        const std::size_t distance = count > target ? count - target : target - count;
        if (!best_resolution.has_value() || distance < best_distance || (distance == best_distance && count > best_count)) {
            best_resolution = resolution;
            best_distance   = distance;
            best_count      = count;
        }
        if (!after_measurement()) {
            return std::nullopt;
        }
    }
    return best_resolution;
}

/**
 * @brief A mesh reduced to the vertices and triangles a cluster assignment keeps.
 */
struct ClusteredMesh {
    vn::models::Vec3fArray     positions;
    std::vector<Corners>       triangles;
    std::vector<std::uint32_t> representatives;
};

/**
 * @brief Clusters @p mesh's geometry: positions are averaged per cell, one cluster becoming one vertex.
 *
 * @details
 * - Only clusters a surviving triangle names keep a vertex, so the result stores no unreferenced vertex even when
 *   the source had unreferenced vertices or a cluster's faces all collapsed. Clusters stay in first-seen order.
 *
 * @param mesh       The mesh to cluster.
 * @param assignment The cluster of every drawn vertex.
 * @return The clustered geometry.
 */
inline ClusteredMesh clusterTriangles(const vn::models::Mesh& mesh, const ClusterAssignment& assignment)
{
    ClusteredMesh                clustered;
    const auto                   positions = mesh.positions();
    std::vector<vn::math::Vec3d> sums(assignment.count, vn::math::Vec3d{});
    std::vector<std::size_t>     counts(assignment.count, 0u);

    for (std::size_t vertex = 0; vertex < positions.size(); ++vertex) {
        const std::uint32_t cluster = assignment.of_vertex[vertex];
        if (cluster == kNoIndex) {
            continue;
        }
        sums[cluster] += widen(positions[vertex]);
        ++counts[cluster];
    }

    appendClusteredTriangles(mesh, assignment, clustered.triangles);

    std::vector<bool> used(assignment.count, false);
    for (const Corners& corners : clustered.triangles) {
        for (const std::uint32_t corner : corners) {
            used[corner] = true;
        }
    }
    std::vector<std::uint32_t> remap(assignment.count, kNoIndex);
    for (std::size_t cluster = 0; cluster < assignment.count; ++cluster) {
        if (!used[cluster]) {
            continue;
        }
        remap[cluster] = static_cast<std::uint32_t>(clustered.positions.size());
        const vn::math::Vec3d mean =
          counts[cluster] > 0 ? sums[cluster] / static_cast<double>(counts[cluster]) : vn::math::Vec3d{};
        clustered.positions.push_back(narrow(mean));
        clustered.representatives.push_back(assignment.first_vertex[cluster]);
    }
    for (Corners& corners : clustered.triangles) {
        for (std::uint32_t& corner : corners) {
            corner = remap[corner];
        }
    }
    return clustered;
}

/**
 * @brief Builds the mesh a clustered description names, keeping the source's channels where they still mean
 * something.
 *
 * @details
 * - Texture coordinates and colours come from the cluster's representative vertex, because a cluster is a cell
 *   of space, not a place on the surface the mapping was authored for.
 * - A normal channel is re-authored when the source had one: the old normals describe triangles that no longer
 *   exist, so carrying them would be a wrong answer instead of a missing one. A source without normals keeps
 *   having none - filling that in is the opener's policy, not this operation's.
 *
 * @param source    Mesh the clustered description came from.
 * @param clustered Reduced geometry.
 * @return The new indexed triangle mesh.
 */
inline vn::sptr<vn::models::TriangleMesh> buildClusteredMesh(const vn::models::Mesh& source, ClusteredMesh clustered)
{
    vn::models::UInt32Array indices;
    indices.reserve(clustered.triangles.size() * 3u);
    for (const Corners& corners : clustered.triangles) {
        indices.insert(indices.end(), corners.begin(), corners.end());
    }

    auto result = vn::make_shared<vn::models::TriangleMesh>();
    result->setPositions(std::move(clustered.positions));
    result->setIndices(std::move(indices));
    result->setName(source.name());

    const auto source_positions = source.positions();
    const auto texcoords        = source.texcoords();
    if (texcoords.size() == source_positions.size()) {
        vn::models::Vec2fArray carried;
        carried.reserve(clustered.representatives.size());
        for (const std::uint32_t vertex : clustered.representatives) {
            carried.push_back(texcoords[vertex]);
        }
        result->setTexcoords(std::move(carried));
    }
    const auto colors = source.colors();
    if (colors.size() == source_positions.size()) {
        vn::models::Vec4fArray carried;
        carried.reserve(clustered.representatives.size());
        for (const std::uint32_t vertex : clustered.representatives) {
            carried.push_back(colors[vertex]);
        }
        result->setColors(std::move(carried));
    }
    if (source.normals().size() == source_positions.size()) {
        smoothNormals(*result);
    }
    return result;
}

} // namespace detail

OperationResult simplify(vn::models::Model& model, const SimplifyOptions& options, vn::progress::ProgressRange progress)
{
    OperationResult result;
    if (!(options.ratio > kMinimumTriangleRatio) || options.ratio > kMaximumTriangleRatio) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"the triangle ratio must be in (0, 1]");
        return result;
    }
    if (options.boundary != SimplifyBoundary::Free && options.boundary != SimplifyBoundary::Preserve) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"the boundary mode is not supported");
        return result;
    }

    std::vector<vn::models::Model::Entry> entries(model.meshes().begin(), model.meshes().end());

    // The run's work: a mesh the ratio leaves untouched is no work at all, and a mesh that IS processed costs its
    // triangles once per pass - the drawn-vertex extent scan, up to three resolution measurements, the clustering and
    // the rebuild. The weights make the fraction follow the actual cost (a big mesh moves the bar more than a small
    // one).
    constexpr std::size_t kPassesPerMesh = 6;
    std::size_t           total_work     = 0;
    for (const vn::models::Model::Entry& entry : entries) {
        const auto* mesh = vn::obj_cast<vn::models::Mesh>(entry.mesh.get());
        if (mesh == nullptr) {
            continue;
        }
        const std::size_t triangles = mesh->triangleCount();
        if (triangles == 0u) {
            continue;
        }
        const auto target = static_cast<std::size_t>(std::llround(options.ratio * static_cast<double>(triangles)));
        if (target < triangles) {
            total_work += triangles * kPassesPerMesh;
        }
    }

    // One stage over the whole run, whose local length is the measured work: a unit is one triangle of one pass, so a
    // big mesh moves the bar more than a small one and no fraction is computed by hand here.
    vn::progress::ProgressScope scope(std::move(progress), {}, total_work > 0u ? static_cast<double>(total_work) : 1.0);
    const auto                  advance = [&scope](std::size_t units) { scope.next(static_cast<double>(units)); };

    std::size_t reduced   = 0;
    bool        cancelled = false;
    for (vn::models::Model::Entry& entry : entries) {
        auto* mesh = vn::obj_cast<vn::models::Mesh>(entry.mesh.get());
        if (mesh == nullptr) {
            continue;
        }
        const std::size_t triangles = mesh->triangleCount();
        if (triangles == 0u) {
            continue;
        }

        const auto target = static_cast<std::size_t>(std::llround(options.ratio * static_cast<double>(triangles)));
        if (target >= triangles) {
            continue; // Nothing to remove from this mesh.
        }
        if (scope.isCancelled()) {
            cancelled = true;
            break;
        }

        // The extent scan and drawn-vertex mask are the first pass; unreferenced vertices are deliberately absent
        // from the grid, the cell averages and the cluster representatives.
        detail::MeshExtent extent;
        detail::buildMeshExtent(*mesh, extent, options.boundary == SimplifyBoundary::Preserve);
        advance(triangles);
        if (scope.isCancelled()) {
            cancelled = true;
            break;
        }
        if (!extent.has_vertices) {
            continue; // Every triangle names an invalid corner: there is no drawn vertex to cluster.
        }

        // Each measurement, the clustering and the rebuild are one pass; the callback is where the run observes both
        // the fraction and the stop request, so a huge mesh does not run to its end after the user pressed Cancel.
        const auto measured = [&advance, &scope, triangles] {
            advance(triangles);
            return !scope.isCancelled();
        };
        const std::optional<std::size_t> resolution =
          detail::chooseResolution(*mesh, std::max<std::size_t>(target, 1u), extent, measured);
        if (!resolution.has_value()) {
            cancelled = true;
            break;
        }

        const detail::ClusterGrid grid       = detail::makeGrid(extent, *resolution);
        const detail::ClusterAssignment assignment = detail::assignClusters(*mesh, grid, extent);
        detail::ClusteredMesh          clustered = detail::clusterTriangles(*mesh, assignment);
        advance(triangles);
        if (scope.isCancelled()) {
            cancelled = true;
            break;
        }
        if (clustered.triangles.empty() || clustered.triangles.size() >= triangles) {
            continue; // This grid cannot remove anything without destroying the mesh; keep what was there.
        }

        entry.mesh = detail::buildClusteredMesh(*mesh, std::move(clustered));
        advance(triangles);
        if (scope.isCancelled()) {
            cancelled = true;
            break;
        }
        ++reduced;
    }

    // Nothing has been written back yet, so a cancelled run leaves the model exactly as it was: "stop" is not "half a
    // model was simplified".
    if (cancelled) {
        return detail::cancelledResult();
    }

    if (reduced == 0) {
        result.ok      = true;
        result.changed = false;
        result.message = vn::String(u8"no mesh could be reduced at this ratio");
        return result;
    }

    model.setMeshes(std::move(entries));
    result.ok      = true;
    result.changed = true;
    return result;
}

OperationResult simplify(vn::models::Model& model, const SimplifyOptions& options)
{
    return simplify(model, options, vn::progress::ProgressRange{});
}

} // namespace meshstudio::kit
