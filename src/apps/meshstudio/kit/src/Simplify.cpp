#include <meshstudio/kit/Operations.hpp>

#include <algorithm>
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

/// Fewer cells than this merge a whole model into a handful of triangles, which is not a simplification.
constexpr std::size_t kMinClusterResolution = 2;

/// Beyond this the grid is finer than any saved mesh needs, and the cell table would only cost memory.
constexpr std::size_t kMaxClusterResolution = 4096;

/**
 * @brief The box a clustering grid divides, and how many cells per axis it uses.
 */
struct ClusterGrid {
    std::size_t     resolution{ kMinClusterResolution };
    vn::math::Vec3d origin{};
    vn::math::Vec3d extent{};
};

/**
 * @brief The grid that spans @p mesh's vertices at @p resolution cells per axis.
 *
 * @param mesh       The mesh whose vertices the grid spans.
 * @param resolution Cells per axis; clamped to the resolution bounds.
 * @return The grid.
 */
inline ClusterGrid makeGrid(const vn::models::Mesh& mesh, std::size_t resolution)
{
    ClusterGrid grid;
    grid.resolution = std::clamp(resolution, kMinClusterResolution, kMaxClusterResolution);

    const auto positions = mesh.positions();
    if (positions.empty()) {
        return grid;
    }

    vn::math::Vec3d minimum = widen(positions.front());
    vn::math::Vec3d maximum = minimum;
    for (const vn::math::Vec3f& position : positions) {
        const vn::math::Vec3d value = widen(position);
        minimum                     = vn::math::Vec3d(std::min(minimum.x, value.x), std::min(minimum.y, value.y), std::min(minimum.z, value.z));
        maximum                     = vn::math::Vec3d(std::max(maximum.x, value.x), std::max(maximum.y, value.y), std::max(maximum.z, value.z));
    }
    grid.origin = minimum;
    grid.extent = maximum - minimum;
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
        if (!(extent > 0.0)) {
            return 0u; // A flat axis has one layer of cells, and every vertex of it is one layer deep.
        }
        const double normalized = std::clamp((value - origin) / extent, 0.0, 1.0);
        const double scaled     = normalized * static_cast<double>(grid.resolution);
        const auto   index      = static_cast<std::size_t>(scaled);
        return index < grid.resolution ? index : grid.resolution - 1u;
    };
    const std::uint64_t x = axis(position.x, grid.origin.x, grid.extent.x);
    const std::uint64_t y = axis(position.y, grid.origin.y, grid.extent.y);
    const std::uint64_t z = axis(position.z, grid.origin.z, grid.extent.z);
    return (x * grid.resolution + y) * grid.resolution + z;
}

/**
 * @brief The cluster every vertex falls into, numbered in first-seen order.
 *
 * @details
 * - `first_vertex` is the vertex each cluster takes its non-positional attributes from: a texture coordinate is a
 *   place ON the surface rather than a point in space, so it cannot be averaged the way a position can.
 */
struct ClusterAssignment {
    std::vector<std::uint32_t> of_vertex;
    std::vector<std::uint32_t> first_vertex;
    std::size_t                count{ 0 };
};

/**
 * @brief Assigns every vertex of @p mesh to a cell of @p grid.
 *
 * @param mesh The mesh whose vertices are assigned.
 * @param grid The grid the assignment is made in.
 * @return The cluster of every vertex, numbered in first-seen order.
 */
inline ClusterAssignment assignClusters(const vn::models::Mesh& mesh, const ClusterGrid& grid)
{
    ClusterAssignment assignment;
    const auto        positions = mesh.positions();
    assignment.of_vertex.resize(positions.size(), 0u);

    std::unordered_map<std::uint64_t, std::uint32_t> cluster_of_cell;
    cluster_of_cell.reserve(positions.size());
    for (std::size_t vertex = 0; vertex < positions.size(); ++vertex) {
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
 * @param assignment The cluster of every vertex.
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
 * @return The number of triangles the clustered mesh keeps.
 */
inline std::size_t countClusteredTriangles(const vn::models::Mesh& mesh, std::size_t resolution)
{
    const ClusterGrid       grid       = makeGrid(mesh, resolution);
    const ClusterAssignment assignment = assignClusters(mesh, grid);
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
 * @param after_measurement Called after each candidate was measured; false means "stop the run".
 * @return The resolution to cluster at, or std::nullopt when the run was told to stop.
 */
inline std::optional<std::size_t> chooseResolution(const vn::models::Mesh& mesh, std::size_t target, const std::function<bool()>& after_measurement)
{
    // A surface covers about resolution² cells and each cell about two triangles, so sqrt(target) is the estimate;
    // the neighbours are measured because that relation is only rough.
    const auto        estimate = static_cast<std::size_t>(std::ceil(std::sqrt(static_cast<double>(target))));
    const std::size_t lower    = estimate > kMinClusterResolution + 1u ? estimate - 1u : kMinClusterResolution;

    std::size_t best_resolution = kMinClusterResolution;
    std::size_t best_distance   = std::numeric_limits<std::size_t>::max();
    std::size_t best_count      = 0;
    for (const std::size_t resolution : { lower, estimate, estimate + 1u }) {
        if (resolution > kMaxClusterResolution) {
            continue;
        }
        const std::size_t count    = countClusteredTriangles(mesh, resolution);
        const std::size_t distance = count > target ? count - target : target - count;
        if (distance < best_distance || (distance == best_distance && count > best_count)) {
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
 * @param mesh       The mesh to cluster.
 * @param assignment The cluster of every vertex.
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
        sums[cluster] += widen(positions[vertex]);
        ++counts[cluster];
    }

    clustered.positions.reserve(assignment.count);
    for (std::size_t cluster = 0; cluster < assignment.count; ++cluster) {
        const vn::math::Vec3d mean = counts[cluster] > 0 ? sums[cluster] / static_cast<double>(counts[cluster]) : vn::math::Vec3d{};
        clustered.positions.push_back(narrow(mean));
    }
    clustered.representatives = assignment.first_vertex;

    appendClusteredTriangles(mesh, assignment, clustered.triangles);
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

    std::vector<vn::models::Model::Entry> entries(model.meshes().begin(), model.meshes().end());

    // The run's work: a mesh the ratio leaves untouched is no work at all, and a mesh that IS processed costs its
    // triangles once per pass - up to three resolution measurements, the clustering and the rebuild. The weights make
    // the fraction follow the actual cost (a big mesh moves the bar more than a small one).
    constexpr std::size_t kPassesPerMesh = 5;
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

        // Each measurement, the clustering and the rebuild are one pass; the callback is where the run observes both
        // the fraction and the stop request, so a huge mesh does not run to its end after the user pressed Cancel.
        const auto measured = [&advance, &scope, triangles] {
            advance(triangles);
            return !scope.isCancelled();
        };
        const std::optional<std::size_t> resolution = detail::chooseResolution(*mesh, std::max<std::size_t>(target, 1u), measured);
        if (!resolution.has_value()) {
            cancelled = true;
            break;
        }

        const detail::ClusterGrid grid      = detail::makeGrid(*mesh, *resolution);
        detail::ClusteredMesh     clustered = detail::clusterTriangles(*mesh, detail::assignClusters(*mesh, grid));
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
        result.ok      = true;
        result.changed = false;
        result.message = vn::String(u8"the operation was cancelled");
        return result;
    }

    if (reduced == 0) {
        result.ok      = true;
        result.changed = false;
        result.message = vn::String(u8"no mesh could be reduced at this ratio");
        return result;
    }

    model.setMeshes(std::move(entries));
    result.ok = true;
    return result;
}

OperationResult simplify(vn::models::Model& model, const SimplifyOptions& options)
{
    return simplify(model, options, vn::progress::ProgressRange{});
}

} // namespace meshstudio::kit
