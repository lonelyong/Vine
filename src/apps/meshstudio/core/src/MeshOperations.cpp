#include <vine/meshstudio/MeshOperations.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <functional>
#include <limits>
#include <span>
#include <unordered_map>
#include <unordered_set>

#include <vine/geom/spatial/Aabb.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/math/Point3.hpp>
#include <vine/math/Transform3.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/meshio/MeshExporter.hpp>
#include <vine/models/Material.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/TriangleMesh.hpp>

namespace vn::meshstudio::ops
{

vn::String pathText(const std::filesystem::path& path)
{
    return vn::String::fromLocal8Bit(path.string().c_str());
}

std::vector<vn::String> formatNames()
{
    std::vector<vn::String> names;
    const auto              last = static_cast<std::uint8_t>(vn::meshio::MeshFormat::ThreeMf);
    for (std::uint8_t value = 1; value <= last; ++value) {
        const auto format = static_cast<vn::meshio::MeshFormat>(value);
        names.push_back(vn::String::fromUtf8(vn::meshio::formatName(format)));
    }
    return names;
}

vn::meshio::MeshFormat formatFromName(const vn::String& name)
{
    const auto last = static_cast<std::uint8_t>(vn::meshio::MeshFormat::ThreeMf);
    for (std::uint8_t value = 1; value <= last; ++value) {
        const auto format = static_cast<vn::meshio::MeshFormat>(value);
        if (name == vn::String::fromUtf8(vn::meshio::formatName(format))) {
            return format;
        }
    }
    return vn::meshio::MeshFormat::Unknown;
}

vn::io::Result<vn::intrusive_ptr<vn::models::Model>> loadModel(const std::filesystem::path& input)
{
    vn::meshio::MeshLoader loader(loadOptions());
    return loader.load(input);
}

vn::io::IoError exportModel(const vn::models::Model& model, const std::filesystem::path& output, vn::meshio::MeshFormat format, bool text)
{
    vn::meshio::MeshExporter::Options options;
    options.encoding = text ? vn::meshio::MeshExporter::Encoding::Text : vn::meshio::MeshExporter::Encoding::Binary;
    vn::meshio::MeshExporter exporter(options);
    return exporter.exportAs(model, format, output);
}

ModelBounds modelBounds(const vn::models::Model& model)
{
    ModelBounds bounds;
    if (model.nodes().empty() || model.root() >= model.nodes().size()) {
        return bounds;
    }

    // One walk with the accumulated transform. A cyclic reference is cut at the second visit - the same rule
    // sceneFromModel() applies - because a malformed file must not make a readout recurse forever.
    std::vector<bool> on_path(model.nodes().size(), false);
    const auto        visit = [&](auto&& self, std::uint32_t index, const vn::math::Mat4d& parent) -> void {
        if (index >= model.nodes().size() || on_path[index]) {
            return;
        }
        on_path[index] = true;

        const vn::models::Model::Node& node  = model.nodes()[index];
        const vn::math::Mat4d          world = parent * node.transform;
        for (const std::uint32_t entry_index : node.meshes) {
            if (entry_index >= model.meshes().size()) {
                continue;
            }
            const vn::models::Model::Entry& entry = model.meshes()[entry_index];
            if (entry.mesh == nullptr) {
                continue;
            }

            vn::geom::spatial::Aabbd local = vn::geom::spatial::Aabbd::empty();
            for (const vn::math::Vec3f& position : entry.mesh->positions()) {
                local.expandBy(vn::math::Point3d(position.x, position.y, position.z));
            }
            const vn::geom::spatial::Aabbd placed = local.transformed(world);
            if (!placed.isValid()) {
                continue;
            }

            const vn::math::Point3d low  = placed.min();
            const vn::math::Point3d high = placed.max();
            if (bounds.empty) {
                bounds.minimum = vn::math::Vec3d(low.x, low.y, low.z);
                bounds.maximum = vn::math::Vec3d(high.x, high.y, high.z);
                bounds.empty   = false;
            }
            else {
                bounds.minimum = vn::math::Vec3d(std::min(bounds.minimum.x, low.x), std::min(bounds.minimum.y, low.y), std::min(bounds.minimum.z, low.z));
                bounds.maximum = vn::math::Vec3d(std::max(bounds.maximum.x, high.x), std::max(bounds.maximum.y, high.y), std::max(bounds.maximum.z, high.z));
            }
        }

        for (const std::uint32_t child_index : node.children) {
            self(self, child_index, world);
        }
        on_path[index] = false;
    };
    visit(visit, model.root(), vn::math::Mat4d{});
    return bounds;
}

namespace detail
{

/// One triangle's three corner indices into a mesh's vertex arrays.
using Corners = std::array<std::uint32_t, 3>;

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
 * @brief Widens a float position into the double accumulator the geometry math uses.
 *
 * @param value The float position.
 * @return The same position in double precision.
 */
inline vn::math::Vec3d widen(const vn::math::Vec3f& value)
{
    return vn::math::Vec3d(value.x, value.y, value.z);
}

/**
 * @brief Narrows an accumulated vector back to the mesh's float storage.
 *
 * @param value The accumulated vector.
 * @return The same vector in float precision.
 */
inline vn::math::Vec3f narrow(const vn::math::Vec3d& value)
{
    return vn::math::Vec3f(static_cast<float>(value.x), static_cast<float>(value.y), static_cast<float>(value.z));
}

/**
 * @brief The area vector of one triangle: its unnormalised normal, whose length is twice the triangle's area.
 *
 * @param mesh    The mesh the corners index into.
 * @param corners The three corner indices of one triangle.
 * @return The area vector in double precision.
 */
inline vn::math::Vec3d areaVector(const vn::models::Mesh& mesh, const Corners& corners)
{
    const auto            positions = mesh.positions();
    const vn::math::Vec3d a         = widen(positions[corners[0]]);
    const vn::math::Vec3d b         = widen(positions[corners[1]]);
    const vn::math::Vec3d c         = widen(positions[corners[2]]);
    return (b - a).cross(c - a);
}

/**
 * @brief A unit normal from the summed area vectors of the faces around one vertex.
 *
 * @details
 * - A vertex no face reaches (an unused vertex, or a mesh of degenerate faces only) still needs a direction the
 *   renderer can use; +Z is that fixed answer, and it is stated here rather than left as a zero vector.
 *
 * @param accumulated Sum of the surrounding faces' area vectors.
 * @return The unit normal, or +Z when the sum has no direction.
 */
inline vn::math::Vec3f unitNormal(const vn::math::Vec3d& accumulated)
{
    const double length2 = accumulated.length2();
    if (!(length2 > 0.0)) {
        return vn::math::Vec3f(0.0f, 0.0f, 1.0f);
    }
    return narrow(accumulated / std::sqrt(length2));
}

/**
 * @brief Builds a triangle soup whose corners each carry their own face normal.
 *
 * @details
 * - One vertex cannot hold two normals, so a flat normal needs one vertex per corner. The corner attributes move
 *   with the position, so a textured or coloured mesh keeps its values; a channel whose length disagrees with the
 *   positions is dropped, exactly as the consumers would drop it.
 *
 * @param mesh Mesh to author; must state a triangle topology.
 * @return A new non-indexed triangle mesh carrying flat normals.
 */
inline vn::intrusive_ptr<vn::models::TriangleMesh> flatNormalMesh(const vn::models::Mesh& mesh)
{
    const auto positions = mesh.positions();
    const auto texcoords = mesh.texcoords();
    const auto colors    = mesh.colors();

    const bool carry_texcoords = texcoords.size() == positions.size();
    const bool carry_colors    = colors.size() == positions.size();

    vn::models::Vec3fArray new_positions;
    vn::models::Vec3fArray new_normals;
    vn::models::Vec2fArray new_texcoords;
    vn::models::Vec4fArray new_colors;

    const std::size_t triangles = mesh.triangleCount();
    new_positions.reserve(triangles * 3u);
    new_normals.reserve(triangles * 3u);
    if (carry_texcoords) {
        new_texcoords.reserve(triangles * 3u);
    }
    if (carry_colors) {
        new_colors.reserve(triangles * 3u);
    }

    for (std::size_t triangle = 0; triangle < triangles; ++triangle) {
        Corners corners;
        if (!mesh.triangleCorners(triangle, corners)) {
            continue;
        }
        const vn::math::Vec3f normal = unitNormal(areaVector(mesh, corners));
        for (const std::uint32_t corner : corners) {
            new_positions.push_back(positions[corner]);
            new_normals.push_back(normal);
            if (carry_texcoords) {
                new_texcoords.push_back(texcoords[corner]);
            }
            if (carry_colors) {
                new_colors.push_back(colors[corner]);
            }
        }
    }

    auto result = vn::make_intrusive<vn::models::TriangleMesh>();
    result->setPositions(std::move(new_positions));
    result->setNormals(std::move(new_normals));
    if (carry_texcoords) {
        result->setTexcoords(std::move(new_texcoords));
    }
    if (carry_colors) {
        result->setColors(std::move(new_colors));
    }
    result->setName(mesh.name());
    return result;
}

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
        Corners corners;
        if (!mesh.triangleCorners(triangle, corners)) {
            continue;
        }
        const Corners mapped{ assignment.of_vertex[corners[0]], assignment.of_vertex[corners[1]], assignment.of_vertex[corners[2]] };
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
 * @param mesh   The mesh to cluster.
 * @param target The triangle budget the caller asked for.
 * @return The resolution to cluster at.
 */
inline std::size_t chooseResolution(const vn::models::Mesh& mesh, std::size_t target)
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
inline vn::intrusive_ptr<vn::models::TriangleMesh> buildClusteredMesh(const vn::models::Mesh& source, ClusteredMesh clustered)
{
    vn::models::UInt32Array indices;
    indices.reserve(clustered.triangles.size() * 3u);
    for (const Corners& corners : clustered.triangles) {
        indices.insert(indices.end(), corners.begin(), corners.end());
    }

    auto result = vn::make_intrusive<vn::models::TriangleMesh>();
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

namespace detail
{

/// "No index" sentinel for the remap tables and the node/entry references.
constexpr std::uint32_t kNoIndex = 0xFFFFFFFFu;

/**
 * @brief Builds the mesh an entry has after the named triangles are removed.
 *
 * @details
 * - The surviving triangles keep their source order; the vertex channels are ADOPTED from @p mesh, so an
 *   index-sized edit does not copy a vertex-sized array. A non-indexed mesh becomes indexed over the same
 *   vertices; a quad or mixed mesh is a different layout and the caller normalizes it first.
 * - An out-of-range ordinal is ignored. When every triangle is removed the function answers null and the
 *   caller prunes the entry (an indexed mesh with no index is not a valid mesh).
 *
 * @param mesh    Mesh to read; borrowed for the call.
 * @param removed Triangle ordinals to drop.
 * @return The new mesh, or null when nothing survives or nothing was removed.
 */
inline vn::intrusive_ptr<vn::models::TriangleMesh> meshWithoutTriangles(const vn::models::Mesh& mesh, const std::unordered_set<std::size_t>& removed)
{
    const std::size_t triangles = mesh.triangleCount();
    if (triangles == 0u || removed.empty()) {
        return {};
    }

    vn::models::UInt32Array indices;
    indices.reserve(triangles * 3u);
    std::size_t kept = 0;
    for (std::size_t triangle = 0; triangle < triangles; ++triangle) {
        if (removed.contains(triangle)) {
            continue;
        }
        Corners corners;
        if (!mesh.triangleCorners(triangle, corners)) {
            continue;
        }
        indices.push_back(corners[0]);
        indices.push_back(corners[1]);
        indices.push_back(corners[2]);
        ++kept;
    }
    if (kept == 0u || kept == triangles) {
        return {}; // every triangle went (the caller prunes), or nothing did
    }

    auto result = vn::make_intrusive<vn::models::TriangleMesh>();
    (void)result->setPositionsBuffer(mesh.positionsBuffer());
    const auto positions = mesh.positions();
    if (mesh.normals().size() == positions.size()) {
        (void)result->setNormalsBuffer(mesh.normalsBuffer());
    }
    if (mesh.texcoords().size() == positions.size()) {
        (void)result->setTexcoordsBuffer(mesh.texcoordsBuffer());
    }
    if (mesh.colors().size() == positions.size()) {
        (void)result->setColorsBuffer(mesh.colorsBuffer());
    }
    result->setIndices(std::move(indices));
    result->setName(mesh.name());
    return result;
}

/// One material's share of a merge: the material object and the global corner indices its triangles use.
struct MergeGroup {
    vn::intrusive_ptr<vn::models::Material> material;
    vn::String                              name;
    std::vector<std::uint32_t>              corners;
};

/// The vertex arrays a merge bakes, plus the flags that decide which channels survive.
struct MergeBake {
    vn::models::Vec3fArray      positions;
    vn::models::Vec3fArray      normals;
    vn::models::Vec2fArray      texcoords;
    vn::models::Vec4fArray      colors;
    bool                        any_colors{ false };
    bool                        all_texcoords{ true };
    bool                        all_normals{ true };
    bool                        normals_ok{ true };
    std::vector<MergeGroup>     groups;
    std::unordered_map<const vn::models::Material*, std::size_t> group_of;
};

/**
 * @brief Appends one placement's vertices and triangles to a merge bake.
 *
 * @details
 * - Positions are placed by @p relative; normals by its inverse-transpose and normalized. A negative
 *   determinant swaps a corner pair so the winding still faces out.
 * - Missing attributes follow the `loadMerged` rule: a colour-less mesh contributes opaque white, texture
 *   coordinates are all-or-nothing, and a normal array is dropped whole when any placement lacks it (the
 *   caller then re-authors smooth normals through `smoothNormals()`).
 *
 * @param bake     Target arrays and groups.
 * @param entry    Model entry the placement draws (its material selects the group).
 * @param mesh     Mesh to append.
 * @param relative Transform from the mesh's local space to the merge's output space.
 */
inline void appendMergePlacement(MergeBake& bake, const vn::models::Model::Entry& entry, const vn::models::Mesh& mesh, const vn::math::Mat4d& relative)
{
    const auto positions = mesh.positions();
    if (positions.empty()) {
        return;
    }
    const auto normals   = mesh.normals();
    const auto texcoords = mesh.texcoords();
    const auto colors    = mesh.colors();
    const bool has_normals = normals.size() == positions.size();
    const bool has_uv      = texcoords.size() == positions.size();
    const bool has_colors  = colors.size() == positions.size();
    if (!has_normals) {
        bake.all_normals = false;
    }
    if (!has_uv) {
        bake.all_texcoords = false;
    }
    if (has_colors) {
        bake.any_colors = true;
    }

    const double determinant = relative.determinant();
    const bool   invertible  = std::abs(determinant) > 1.0e-12;
    if (has_normals && !invertible) {
        bake.normals_ok = false;
    }
    const vn::math::Mat4d normal_matrix = invertible ? relative.inverted().transposed() : vn::math::Mat4d{};

    const auto base = static_cast<std::uint32_t>(bake.positions.size());
    bake.positions.reserve(bake.positions.size() + positions.size());
    bake.normals.reserve(bake.normals.size() + positions.size());
    bake.texcoords.reserve(bake.texcoords.size() + positions.size());
    bake.colors.reserve(bake.colors.size() + positions.size());

    for (std::size_t vertex = 0; vertex < positions.size(); ++vertex) {
        const vn::math::Vec3f     source = positions[vertex];
        const vn::math::Point3d   placed = relative * vn::math::Point3d(source.x, source.y, source.z);
        bake.positions.emplace_back(static_cast<float>(placed.x), static_cast<float>(placed.y), static_cast<float>(placed.z));

        if (has_normals && invertible) {
            const vn::math::Vec3d transformed = normal_matrix * vn::math::Vec3d(normals[vertex].x, normals[vertex].y, normals[vertex].z);
            const double          length2     = transformed.length2();
            const double          scale       = length2 > 0.0 ? 1.0 / std::sqrt(length2) : 0.0;
            bake.normals.emplace_back(static_cast<float>(transformed.x * scale),
                                      static_cast<float>(transformed.y * scale),
                                      static_cast<float>(transformed.z * scale));
        }
        else {
            // Placeholder; the array is cleared whole when any placement lacks normals (see all_normals).
            bake.normals.emplace_back(0.0f, 0.0f, 1.0f);
        }
        bake.texcoords.push_back(has_uv ? texcoords[vertex] : vn::math::Vec2f(0.0f, 0.0f));
        bake.colors.push_back(has_colors ? colors[vertex] : vn::math::Vec4f(1.0f, 1.0f, 1.0f, 1.0f));
    }

    const vn::models::Material* const key = entry.material.get();
    auto [found, inserted]                = bake.group_of.try_emplace(key, bake.groups.size());
    if (inserted) {
        bake.groups.push_back(MergeGroup{ entry.material, mesh.name(), {} });
    }
    MergeGroup& group = bake.groups[found->second];
    if (group.name.empty()) {
        group.name = mesh.name();
    }
    group.corners.reserve(group.corners.size() + mesh.triangleCount() * 3u);

    const std::size_t triangles = mesh.triangleCount();
    for (std::size_t triangle = 0; triangle < triangles; ++triangle) {
        Corners corners;
        if (!mesh.triangleCorners(triangle, corners)) {
            continue;
        }
        if (determinant < 0.0) {
            std::swap(corners[1], corners[2]);
        }
        group.corners.push_back(base + corners[0]);
        group.corners.push_back(base + corners[1]);
        group.corners.push_back(base + corners[2]);
    }
}

} // namespace detail

OperationResult deleteTriangles(vn::models::Model& model, std::span<const TriangleRef> triangles)
{
    OperationResult result;
    if (triangles.empty()) {
        result.ok      = true;
        result.changed = false;
        result.message = vn::String(u8"the selection holds no triangle");
        return result;
    }

    std::unordered_map<std::uint32_t, std::unordered_set<std::size_t>> by_entry;
    for (const TriangleRef& ref : triangles) {
        if (ref.entry < model.meshes().size()) {
            by_entry[ref.entry].insert(ref.triangle);
        }
    }
    if (by_entry.empty()) {
        result.ok      = true;
        result.changed = false;
        result.message = vn::String(u8"the selection names no mesh entry");
        return result;
    }

    std::vector<vn::models::Model::Entry> entries(model.meshes().begin(), model.meshes().end());
    std::vector<bool>                      removed_entry(entries.size(), false);
    bool                                   changed = false;

    for (const auto& [entry_index, selected] : by_entry) {
        vn::models::Model::Entry& entry = entries[entry_index];
        auto* const               mesh  = vn::obj_cast<vn::models::Mesh>(entry.mesh.get());
        if (mesh == nullptr) {
            continue;
        }
        const std::size_t triangles_in_mesh = mesh->triangleCount();
        std::size_t       valid_removed     = 0;
        for (const std::size_t triangle : selected) {
            if (triangle < triangles_in_mesh) {
                ++valid_removed;
            }
        }
        if (valid_removed == 0) {
            continue;
        }
        if (valid_removed >= triangles_in_mesh) {
            removed_entry[entry_index] = true; // its last triangle goes: prune the entry (C5)
            changed                    = true;
            continue;
        }
        auto edited = detail::meshWithoutTriangles(*mesh, selected);
        if (edited == nullptr) {
            continue;
        }
        entry.mesh = std::move(edited);
        changed    = true;
    }

    if (!changed) {
        result.ok      = true;
        result.changed = false;
        result.message = vn::String(u8"none of the selected triangles is in the model");
        return result;
    }

    std::vector<vn::models::Model::Entry> kept_entries;
    std::vector<std::uint32_t>            entry_map(entries.size(), detail::kNoIndex);
    for (std::size_t index = 0; index < entries.size(); ++index) {
        if (removed_entry[index]) {
            continue;
        }
        entry_map[index] = static_cast<std::uint32_t>(kept_entries.size());
        kept_entries.push_back(std::move(entries[index]));
    }

    std::vector<vn::models::Model::Node> nodes(model.nodes().begin(), model.nodes().end());
    for (vn::models::Model::Node& node : nodes) {
        std::vector<std::uint32_t> meshes;
        meshes.reserve(node.meshes.size());
        for (const std::uint32_t index : node.meshes) {
            if (index < entry_map.size() && entry_map[index] != detail::kNoIndex) {
                meshes.push_back(entry_map[index]);
            }
        }
        node.meshes = std::move(meshes);
    }

    model.setNodes(std::move(nodes));
    model.setMeshes(std::move(kept_entries));
    result.ok = true;
    return result;
}

MergeResult mergeNodes(vn::models::Model& model, std::span<const std::uint32_t> roots, const MergeOptions& options)
{
    MergeResult out;
    const std::vector<vn::models::Model::Node>& nodes = model.nodes();
    const std::size_t                            count = nodes.size();
    if (count == 0 || model.root() >= count) {
        out.result.ok      = false;
        out.result.changed = false;
        out.result.message = vn::String(u8"the model holds no node to merge");
        return out;
    }

    std::vector<std::uint32_t> wanted;
    if (options.scope == MergeScope::Model || roots.empty()) {
        wanted.push_back(model.root());
    }
    else {
        for (const std::uint32_t root : roots) {
            if (root < count) {
                wanted.push_back(root);
            }
        }
    }
    if (wanted.empty()) {
        out.result.ok      = false;
        out.result.changed = false;
        out.result.message = vn::String(u8"no node was named to merge");
        return out;
    }
    std::sort(wanted.begin(), wanted.end());
    wanted.erase(std::unique(wanted.begin(), wanted.end()), wanted.end());

    const auto subtree_contains = [&](std::uint32_t start, std::uint32_t target) {
        std::vector<bool> visited(count, false);
        std::vector<std::uint32_t> stack{ start };
        while (!stack.empty()) {
            const std::uint32_t index = stack.back();
            stack.pop_back();
            if (index >= count || visited[index]) {
                continue;
            }
            if (index == target) {
                return true;
            }
            visited[index] = true;
            for (const std::uint32_t child : nodes[index].children) {
                stack.push_back(child);
            }
        }
        return false;
    };

    std::vector<std::uint32_t> effective;
    for (const std::uint32_t root : wanted) {
        bool inside_another = false;
        for (const std::uint32_t other : wanted) {
            if (other != root && subtree_contains(other, root)) {
                inside_another = true;
                break;
            }
        }
        if (!inside_another) {
            effective.push_back(root);
        }
    }
    if (effective.empty()) {
        out.result.ok      = true;
        out.result.changed = false;
        out.result.message = vn::String(u8"nothing to merge");
        return out;
    }

    std::vector<bool> selected(count, false);
    for (const std::uint32_t root : effective) {
        std::vector<bool> visited(count, false);
        std::vector<std::uint32_t> stack{ root };
        while (!stack.empty()) {
            const std::uint32_t index = stack.back();
            stack.pop_back();
            if (index >= count || visited[index]) {
                continue;
            }
            visited[index] = true;
            selected[index] = true;
            for (const std::uint32_t child : nodes[index].children) {
                stack.push_back(child);
            }
        }
    }

    // Parents of every node, so "is this node drawn from outside the selection" has one answer.
    std::vector<std::vector<std::uint32_t>> parents(count);
    for (std::size_t index = 0; index < count; ++index) {
        for (const std::uint32_t child : nodes[index].children) {
            if (child < count) {
                parents[child].push_back(static_cast<std::uint32_t>(index));
            }
        }
    }
    std::vector<bool> effective_root(count, false);
    for (const std::uint32_t root : effective) {
        effective_root[root] = true;
    }
    for (std::size_t index = 0; index < count; ++index) {
        if (!selected[index]) {
            continue;
        }
        std::size_t outside_parents = 0;
        for (const std::uint32_t parent : parents[index]) {
            if (!selected[parent]) {
                ++outside_parents;
            }
        }
        // A selected ROOT is lifted from the one parent it hangs under; two outside parents would mean one of the
        // placements is baked and both are removed - a silent loss - so that is refused like a shared descendant.
        if (effective_root[index]) {
            if (outside_parents > 1) {
                out.result.ok      = false;
                out.result.changed = false;
                out.result.message = vn::String(u8"the selected part is drawn from more than one parent; nothing was merged");
                return out;
            }
        }
        else if (outside_parents > 0) {
            out.result.ok      = false;
            out.result.changed = false;
            out.result.message = vn::String(u8"the selection shares a node with a part outside it; nothing was merged");
            return out;
        }
    }

    // The model's first-parent tree, its world transforms and the roots' nearest common ancestor.
    std::vector<std::uint32_t>  first_parent(count, detail::kNoIndex);
    std::vector<vn::math::Mat4d> world(count, vn::math::Mat4d{});
    std::vector<bool>            seen(count, false);
    {
        const auto walk_world = [&](auto&& self, std::uint32_t index) -> void {
            seen[index] = true;
            for (const std::uint32_t child : nodes[index].children) {
                if (child < count && !seen[child]) {
                    first_parent[child] = index;
                    world[child]        = world[index] * nodes[child].transform;
                    self(self, child);
                }
            }
        };
        world[model.root()] = nodes[model.root()].transform;
        walk_world(walk_world, model.root());
    }

    const auto ancestor_chain = [&](std::uint32_t index) {
        std::vector<std::uint32_t> chain;
        while (index < count && chain.size() <= count) {
            chain.push_back(index);
            if (index == model.root()) {
                break;
            }
            index = first_parent[index];
        }
        return chain;
    };

    std::uint32_t lca = model.root();
    {
        const std::vector<std::uint32_t> head = ancestor_chain(effective.front());
        for (const std::uint32_t candidate : head) {
            bool common = true;
            for (const std::uint32_t root : effective) {
                const std::vector<std::uint32_t> chain = ancestor_chain(root);
                if (std::find(chain.begin(), chain.end(), candidate) == chain.end()) {
                    common = false;
                    break;
                }
            }
            if (common) {
                lca = candidate; // the first common node walking up from the selected root is the deepest
                break;
            }
        }
    }

    // The merged node goes under the nearest ancestor that SURVIVES the merge (the model root case has none).
    std::uint32_t attachment = lca;
    while (attachment < count && selected[attachment]) {
        attachment = first_parent[attachment];
    }
    if (attachment >= count && !selected[model.root()]) {
        attachment = model.root(); // a malformed tree: keep the merged part under the surviving root
    }
    if (attachment < count && !seen[attachment]) {
        attachment = detail::kNoIndex;
    }
    vn::math::Mat4d attach_world{};
    if (attachment < count) {
        attach_world = world[attachment];
        if (std::abs(attach_world.determinant()) <= 1.0e-12) {
            attachment   = detail::kNoIndex;
            attach_world = vn::math::Mat4d{};
        }
    }
    const vn::math::Mat4d attach_inverse = attach_world.inverted();

    // A single part with nothing to bake is content-identical: report it and leave the model alone.
    if (effective.size() == 1) {
        const vn::models::Model::Node& only = nodes[effective.front()];
        if (only.children.empty() && only.meshes.size() == 1) {
            const vn::math::Mat4d relative = attach_inverse * world[effective.front()];
            if (relative.isIdentity()) {
                out.result.ok      = true;
                out.result.changed = false;
                out.result.message = vn::String(u8"the selection is already one part with nothing to bake");
                out.node           = effective.front();
                return out;
            }
        }
    }

    detail::MergeBake bake;
    {
        std::vector<bool> on_path(count, false);
        const auto        walk_geometry = [&](auto&& self, std::uint32_t index, const vn::math::Mat4d& node_world) -> void {
            if (index >= count || on_path[index]) {
                return;
            }
            on_path[index] = true;
            const vn::math::Mat4d relative = attach_inverse * node_world;
            for (const std::uint32_t entry_index : nodes[index].meshes) {
                if (entry_index >= model.meshes().size()) {
                    continue;
                }
                const vn::models::Model::Entry& entry = model.meshes()[entry_index];
                const auto* const               mesh  = vn::obj_cast<vn::models::Mesh>(entry.mesh.get());
                if (mesh == nullptr || mesh->triangleCount() == 0u) {
                    continue;
                }
                detail::appendMergePlacement(bake, entry, *mesh, relative);
            }
            for (const std::uint32_t child : nodes[index].children) {
                if (child < count) {
                    self(self, child, node_world * nodes[child].transform);
                }
            }
            on_path[index] = false;
        };
        for (const std::uint32_t root : effective) {
            walk_geometry(walk_geometry, root, world[root]);
        }
    }

    if (bake.groups.empty() || bake.positions.empty()) {
        out.result.ok      = true;
        out.result.changed = false;
        out.result.message = vn::String(u8"the selection draws no triangle");
        out.node           = effective.front();
        return out;
    }

    const bool carry_normals = bake.all_normals && bake.normals_ok && bake.normals.size() == bake.positions.size();
    const bool carry_uv      = bake.all_texcoords && bake.texcoords.size() == bake.positions.size();
    const bool carry_colors  = bake.any_colors && bake.colors.size() == bake.positions.size();

    std::vector<vn::models::Model::Entry> merged_entries;
    merged_entries.reserve(bake.groups.size());
    for (const detail::MergeGroup& group : bake.groups) {
        std::vector<std::uint32_t> remap(bake.positions.size(), detail::kNoIndex);
        vn::models::Vec3fArray     positions;
        vn::models::UInt32Array    indices;
        vn::models::Vec3fArray     normals;
        vn::models::Vec2fArray     texcoords;
        vn::models::Vec4fArray     colors;
        positions.reserve(group.corners.size());
        indices.reserve(group.corners.size());
        if (carry_normals) {
            normals.reserve(group.corners.size());
        }
        if (carry_uv) {
            texcoords.reserve(group.corners.size());
        }
        if (carry_colors) {
            colors.reserve(group.corners.size());
        }

        for (const std::uint32_t global : group.corners) {
            std::uint32_t& local = remap[global];
            if (local == detail::kNoIndex) {
                local = static_cast<std::uint32_t>(positions.size());
                positions.push_back(bake.positions[global]);
                if (carry_normals) {
                    normals.push_back(bake.normals[global]);
                }
                if (carry_uv) {
                    texcoords.push_back(bake.texcoords[global]);
                }
                if (carry_colors) {
                    colors.push_back(bake.colors[global]);
                }
            }
            indices.push_back(local);
        }

        auto mesh = vn::make_intrusive<vn::models::TriangleMesh>();
        mesh->setPositions(std::move(positions));
        mesh->setIndices(std::move(indices));
        if (carry_normals) {
            mesh->setNormals(std::move(normals));
        }
        if (carry_uv) {
            mesh->setTexcoords(std::move(texcoords));
        }
        if (carry_colors) {
            mesh->setColors(std::move(colors));
        }
        mesh->setName(group.name.empty() ? vn::String(u8"merged") : group.name);
        if (!carry_normals) {
            // A document mesh must be drawable by the smooth stage (location 1); re-authoring is that one rule.
            smoothNormals(*mesh);
        }
        merged_entries.push_back(vn::models::Model::Entry{ std::move(mesh), group.material });
    }

    std::vector<vn::models::Model::Node> new_nodes;
    std::vector<std::uint32_t>            node_map(count, detail::kNoIndex);
    const std::size_t                     removed_nodes = static_cast<std::size_t>(std::count(selected.begin(), selected.end(), true));
    new_nodes.reserve(count - removed_nodes + 1u);
    for (std::size_t index = 0; index < count; ++index) {
        if (selected[index]) {
            continue;
        }
        node_map[index] = static_cast<std::uint32_t>(new_nodes.size());
        new_nodes.push_back(nodes[index]);
    }
    for (vn::models::Model::Node& node : new_nodes) {
        std::vector<std::uint32_t> children;
        children.reserve(node.children.size());
        for (const std::uint32_t child : node.children) {
            if (child < count && node_map[child] != detail::kNoIndex) {
                children.push_back(node_map[child]);
            }
        }
        node.children = std::move(children);
    }

    std::unordered_set<std::uint32_t> used_entries;
    for (const vn::models::Model::Node& node : new_nodes) {
        for (const std::uint32_t entry : node.meshes) {
            if (entry < model.meshes().size()) {
                used_entries.insert(entry);
            }
        }
    }
    std::vector<vn::models::Model::Entry> new_entries;
    std::vector<std::uint32_t>            entry_map(model.meshes().size(), detail::kNoIndex);
    for (std::size_t index = 0; index < model.meshes().size(); ++index) {
        if (!used_entries.contains(static_cast<std::uint32_t>(index))) {
            continue;
        }
        entry_map[index] = static_cast<std::uint32_t>(new_entries.size());
        new_entries.push_back(model.meshes()[index]);
    }
    for (vn::models::Model::Node& node : new_nodes) {
        std::vector<std::uint32_t> meshes;
        meshes.reserve(node.meshes.size());
        for (const std::uint32_t entry : node.meshes) {
            if (entry < entry_map.size() && entry_map[entry] != detail::kNoIndex) {
                meshes.push_back(entry_map[entry]);
            }
        }
        node.meshes = std::move(meshes);
    }

    const std::uint32_t entry_base = static_cast<std::uint32_t>(new_entries.size());
    for (vn::models::Model::Entry& entry : merged_entries) {
        new_entries.push_back(std::move(entry));
    }

    const std::uint32_t merged_index = static_cast<std::uint32_t>(new_nodes.size());
    vn::models::Model::Node merged_node;
    merged_node.name = effective.size() == 1 ? nodes[effective.front()].name : vn::String(u8"merged");
    for (std::uint32_t index = 0; index < static_cast<std::uint32_t>(merged_entries.size()); ++index) {
        merged_node.meshes.push_back(entry_base + index);
    }
    if (attachment < count && node_map[attachment] != detail::kNoIndex) {
        new_nodes[node_map[attachment]].children.push_back(merged_index);
    }
    new_nodes.push_back(std::move(merged_node));

    const std::uint32_t mapped_root = node_map[model.root()];
    const std::uint32_t new_root    = mapped_root != detail::kNoIndex ? mapped_root : merged_index;
    model.setNodes(std::move(new_nodes));
    model.setMeshes(std::move(new_entries));
    model.setRoot(new_root);

    out.result.ok = true;
    out.node      = merged_index;
    return out;
}

void smoothNormals(vn::models::Mesh& mesh)
{
    const std::size_t            vertices = mesh.vertexCount();
    std::vector<vn::math::Vec3d> accumulated(vertices, vn::math::Vec3d{});

    const std::size_t triangles = mesh.triangleCount();
    for (std::size_t triangle = 0; triangle < triangles; ++triangle) {
        detail::Corners corners;
        if (!mesh.triangleCorners(triangle, corners)) {
            continue;
        }
        const vn::math::Vec3d area = detail::areaVector(mesh, corners);
        for (const std::uint32_t corner : corners) {
            accumulated[corner] += area;
        }
    }

    vn::models::Vec3fArray normals;
    normals.reserve(vertices);
    for (const vn::math::Vec3d& sum : accumulated) {
        normals.push_back(detail::unitNormal(sum));
    }
    mesh.setNormals(std::move(normals));
}

OperationResult simplify(vn::models::Model& model, const SimplifyOptions& options)
{
    OperationResult result;
    if (!(options.ratio > 0.0) || options.ratio > 1.0) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"the triangle ratio must be in (0, 1]");
        return result;
    }

    std::vector<vn::models::Model::Entry> entries(model.meshes().begin(), model.meshes().end());
    std::size_t                           reduced = 0;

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

        const std::size_t         resolution = detail::chooseResolution(*mesh, std::max<std::size_t>(target, 1u));
        const detail::ClusterGrid grid       = detail::makeGrid(*mesh, resolution);
        detail::ClusteredMesh     clustered  = detail::clusterTriangles(*mesh, detail::assignClusters(*mesh, grid));
        if (clustered.triangles.empty() || clustered.triangles.size() >= triangles) {
            continue; // This grid cannot remove anything without destroying the mesh; keep what was there.
        }

        entry.mesh = detail::buildClusteredMesh(*mesh, std::move(clustered));
        ++reduced;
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

OperationResult generateNormals(vn::models::Model& model, const NormalsOptions& options)
{
    OperationResult result;
    if (model.meshes().empty()) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"the model holds no mesh to give normals to");
        return result;
    }

    std::vector<vn::models::Model::Entry> entries(model.meshes().begin(), model.meshes().end());
    std::size_t                           authored = 0;

    for (vn::models::Model::Entry& entry : entries) {
        auto* mesh = vn::obj_cast<vn::models::Mesh>(entry.mesh.get());
        if (mesh == nullptr || mesh->triangleCount() == 0u) {
            continue; // A point cloud, or a mesh without faces, has no normal to author.
        }
        if (options.smooth) {
            smoothNormals(*mesh);
        }
        else {
            entry.mesh = detail::flatNormalMesh(*mesh);
        }
        ++authored;
    }

    if (authored == 0) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"the model holds no mesh with faces to give normals to");
        return result;
    }
    if (!options.smooth) {
        model.setMeshes(std::move(entries));
    }
    result.ok = true;
    return result;
}

OperationResult convert(const ConvertOptions& options)
{
    OperationResult result;
    if (options.input.empty() || options.output.empty()) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"convert needs both an input and an output path");
        return result;
    }

    const vn::meshio::MeshFormat format = options.format != vn::meshio::MeshFormat::Unknown ? options.format : vn::meshio::formatFromPath(options.output);
    if (format == vn::meshio::MeshFormat::Unknown) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"no mesh format is named by the output path; pass --format");
        return result;
    }

    auto loaded = loadModel(options.input);
    if (!loaded) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"could not read ") + pathText(options.input) + vn::String(u8" (") +
                         vn::String::fromUtf8(vn::io::ioErrorName(loaded.error())) + vn::String(u8")");
        return result;
    }

    vn::models::Model& model = *loaded.value();
    if (options.simplify.has_value()) {
        SimplifyOptions simplify_options;
        simplify_options.ratio     = *options.simplify;
        const OperationResult step = simplify(model, simplify_options);
        if (!step.ok) {
            result.ok      = false;
            result.changed = false;
            result.message = vn::String(u8"could not simplify the model: ") + step.message;
            return result;
        }
    }
    if (options.normals.has_value()) {
        const OperationResult step = generateNormals(model, *options.normals);
        if (!step.ok) {
            result.ok      = false;
            result.changed = false;
            result.message = vn::String(u8"could not generate normals: ") + step.message;
            return result;
        }
    }

    const vn::io::IoError error = exportModel(model, options.output, format, options.text);
    if (error != vn::io::IoError::Ok) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"could not write ") + pathText(options.output) + vn::String(u8" (") + vn::String::fromUtf8(vn::io::ioErrorName(error)) +
                         vn::String(u8")");
        return result;
    }

    result.ok = true;
    return result;
}

} // namespace vn::meshstudio::ops
