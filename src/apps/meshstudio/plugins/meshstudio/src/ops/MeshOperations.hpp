#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <vine/String.hpp>
#include <vine/intrusive_ptr.hpp>
#include <vine/io/IoError.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/meshio/MeshExporter.hpp>
#include <vine/meshio/MeshFormat.hpp>
#include <vine/meshio/MeshLoader.hpp>
#include <vine/models/Mesh.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/TriangleMesh.hpp>

namespace vn::meshstudio::ops
{

/**
 * @brief What one in-memory operation produced.
 *
 * @details
 * - `implemented` is false for an operation this build DECLARES but has not built yet: the command layer
 *   answers `NotApplicable` with `message` instead of pretending the request failed, so the skeleton is
 *   visible in `--list-commands` and the GUI without lying about a working feature.
 * - `changed` says whether the model is different: a successful operation that found nothing to do (a model
 *   already at the requested ratio) reports `ok` with `changed == false`, and the caller then leaves the
 *   document alone instead of marking it dirty for a no-op.
 * - `message` is a diagnostic (English, never translated): the CLI prints it and the GUI shows it.
 */
struct OperationResult {
    bool       ok{ false };
    bool       implemented{ true };
    bool       changed{ true };
    vn::String message;
};

/**
 * @brief Options for simplifying a model in memory.
 *
 * @details
 * - `ratio` is the fraction of triangles to KEEP, in (0, 1]. It is a target, not a promise: the grid the
 *   operation reduces with can only hit the counts its own cells allow, so the result is the resolution whose
 *   triangle count is closest to `ratio * triangleCount()`.
 */
struct SimplifyOptions {
    double ratio{ 0.5 };
};

/**
 * @brief Options for generating normals on a model in memory.
 *
 * @details
 * - `smooth` asks for one normal per shared vertex (area-weighted across the faces that meet there); `false`
 *   asks for a flat normal per face, which duplicates each corner because one vertex cannot carry two normals.
 */
struct NormalsOptions {
    bool smooth{ true };
};

/**
 * @brief Options for the headless one-shot conversion (the `convert` command).
 *
 * @details
 * - This is the only operation that still names files: it is the batch composition "load -> (process) -> export"
 *   used when no document is open (a shell script, CI). The document commands act on an in-memory `Model`.
 * - `simplify` and `normals` name the processing steps of that composition; both are optional, and the fixed
 *   order is simplify first, then normals - a decimated surface needs its normals authored against the
 *   triangles that remain, not the ones that were removed.
 */
struct ConvertOptions {
    std::filesystem::path         input;
    std::filesystem::path         output;
    vn::meshio::MeshFormat        format{ vn::meshio::MeshFormat::Unknown };
    bool                          text{ false };
    std::optional<double>         simplify;
    std::optional<NormalsOptions> normals;
};

/**
 * @brief The loader options every operation uses.
 *
 * @details
 * - Scaling is DISABLED on purpose: an operation moves or transforms a model's geometry, so it must not
 *   change the coordinates the source stated. `ScaleMode::Auto` (the loader's default, built for robot
 *   packages) would rewrite a model's units as a side effect.
 *
 * @return Options with scaling disabled.
 */
inline vn::meshio::MeshLoader::Options loadOptions()
{
    vn::meshio::MeshLoader::Options options;
    options.scale_mode = vn::meshio::MeshLoader::ScaleMode::Disabled;
    return options;
}

/**
 * @brief Renders a path as the diagnostic text the operation results carry.
 *
 * @param path Path to render.
 * @return The path in the platform's local encoding, as a Vine string.
 */
inline vn::String pathText(const std::filesystem::path& path)
{
    return vn::String::fromLocal8Bit(path.string().c_str());
}

/**
 * @brief The output formats a user may name, in the enum's order.
 *
 * @details
 * - The spelling comes from `vn::meshio::formatName()`, so the `--format` choices and the exporter's own
 *   vocabulary cannot drift (`G1`). The enum is contiguous after `Unknown` by design; a value added to
 *   it appears here without a second list.
 *
 * @return One name per writable format.
 */
inline std::vector<vn::String> formatNames()
{
    std::vector<vn::String> names;
    const auto              last = static_cast<std::uint8_t>(vn::meshio::MeshFormat::ThreeMf);
    for (std::uint8_t value = 1; value <= last; ++value) {
        const auto format = static_cast<vn::meshio::MeshFormat>(value);
        names.push_back(vn::String::fromUtf8(vn::meshio::formatName(format)));
    }
    return names;
}

/**
 * @brief Resolves a format name (the spelling `formatNames()` produces) to its enum value.
 *
 * @param name Name to resolve; matched case-sensitively against `vn::meshio::formatName()`.
 * @return The format, or `MeshFormat::Unknown` when the name is not one.
 */
inline vn::meshio::MeshFormat formatFromName(const vn::String& name)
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

/**
 * @brief Reads a mesh file into an in-memory model, keeping its structure.
 *
 * @details
 * - The one loader the product uses: `MeshLoader::load()` with scaling disabled, so a read never rewrites
 *   a coordinate. The opened document and the headless `convert` command both go through here.
 *
 * @param input File to read; its extension selects the format.
 * @return The model, or the failure class (see `MeshLoader::load`).
 */
inline vn::io::Result<vn::intrusive_ptr<vn::models::Model>> loadModel(const std::filesystem::path& input)
{
    vn::meshio::MeshLoader loader(loadOptions());
    return loader.load(input);
}

/**
 * @brief Writes an in-memory model to a file in the chosen format.
 *
 * @details
 * - A `Model` carries no file name, so the format is stated here: the export REQUEST owns it, the document
 *   does not. The exporter applies its own flattening rule for a format that cannot carry transforms.
 *
 * @param model  Model to write.
 * @param output File to write; missing parent directories are created by the exporter.
 * @param format Target format.
 * @param text   Text variant for a format that offers both (STL, PLY, FBX).
 * @return IoError::Ok on success, otherwise the exporter's failure class.
 */
inline vn::io::IoError exportModel(const vn::models::Model& model, const std::filesystem::path& output, vn::meshio::MeshFormat format, bool text)
{
    vn::meshio::MeshExporter::Options options;
    options.encoding = text ? vn::meshio::MeshExporter::Encoding::Text : vn::meshio::MeshExporter::Encoding::Binary;
    vn::meshio::MeshExporter exporter(options);
    return exporter.exportAs(model, format, output);
}

/**
 * @brief Replaces a mesh's normal channel with area-weighted per-vertex normals.
 *
 * @details
 * - The weight is the triangle's area vector (its cross product), so a large face steers a shared vertex more
 *   than a sliver does, and the result is a smooth surface normal rather than an average of unit face normals.
 * - The vertex set does not change: this is the smooth answer, and it is also why the panel's vertex and
 *   triangle counts stay where they were.
 * - It is the one implementation of "a smooth normal for this mesh": the `generate_normals` command, the
 *   clustered result of `simplify`, and the opener's "a source without normals still needs some to be drawn"
 *   all go through it.
 *
 * @param mesh Mesh to author; its faces are read through the mesh's own triangle topology, so a quad or mixed
 *             mesh is accepted and keeps its vertices.
 */
inline void smoothNormals(vn::models::Mesh& mesh);

namespace detail
{

/// One triangle's three corner indices into a mesh's vertex arrays.
using Corners = std::array<std::uint32_t, 3>;

/// Orders a corner triple so two triangles with the same corners share one key.
inline Corners sortedCorners(Corners corners)
{
    std::sort(corners.begin(), corners.end());
    return corners;
}

/// Hash for the triangle key that deduplicates overlapping triangles of one cluster.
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

/// Widens a float position into the double accumulator the geometry math uses.
inline vn::math::Vec3d widen(const vn::math::Vec3f& value)
{
    return vn::math::Vec3d(value.x, value.y, value.z);
}

/// Narrows an accumulated vector back to the mesh's float storage.
inline vn::math::Vec3f narrow(const vn::math::Vec3d& value)
{
    return vn::math::Vec3f(static_cast<float>(value.x), static_cast<float>(value.y), static_cast<float>(value.z));
}

/// The area vector of one triangle: its unnormalised normal, whose length is twice the triangle's area.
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

/// The box a clustering grid divides, and how many cells per axis it uses.
struct ClusterGrid {
    std::size_t     resolution{ kMinClusterResolution };
    vn::math::Vec3d origin{};
    vn::math::Vec3d extent{};
};

/// The grid that spans @p mesh's vertices at @p resolution cells per axis.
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

/// The cell a position falls in, as one key of the grid.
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

/// Assigns every vertex of @p mesh to a cell of @p grid.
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

/// Appends the triangles @p assignment keeps: collapsed ones (two corners in one cluster) and repeats are dropped.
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

/// The clustered triangle count of one resolution, which is what the resolution search compares.
inline std::size_t countClusteredTriangles(const vn::models::Mesh& mesh, std::size_t resolution)
{
    const ClusterGrid       grid       = makeGrid(mesh, resolution);
    const ClusterAssignment assignment = assignClusters(mesh, grid);
    std::vector<Corners>    triangles;
    appendClusteredTriangles(mesh, assignment, triangles);
    return triangles.size();
}

/// The resolution whose clustered triangle count is closest to @p target; a tie keeps the finer grid.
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

/// A mesh reduced to the vertices and triangles a cluster assignment keeps.
struct ClusteredMesh {
    vn::models::Vec3fArray     positions;
    std::vector<Corners>       triangles;
    std::vector<std::uint32_t> representatives;
};

/// Clusters @p mesh's geometry: positions are averaged per cell, one cluster becoming one vertex.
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

inline void smoothNormals(vn::models::Mesh& mesh)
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

/**
 * @brief Simplifies a model in memory by clustering its vertices into a grid of cells.
 *
 * @details
 * - Every mesh with faces is reduced independently: its vertices are clustered into one cell of a grid that
 *   spans its bounding box, each cell becomes one vertex (the average of the vertices in it), and triangles that
 *   collapse onto a cell are dropped. The grid's resolution is the one whose triangle count lands closest to
 *   `ratio * triangleCount()`, so the ratio is a target the geometry can actually reach.
 * - The approach is deliberately the robust one: a vertex clustering cannot produce a non-manifold result or a
 *   self-intersection that was not there before, which a greedy edge collapse can, and it is deterministic -
 *   the same input and ratio always produce the same mesh.
 * - A mesh the grid cannot reduce without destroying it is left untouched, and the model is not marked changed
 *   when nothing at all was reduced: a caller then has nothing to announce.
 *
 * @param model   Model to transform in place.
 * @param options Target triangle ratio, in (0, 1].
 * @return `ok` with `changed` telling whether any mesh was reduced; `ok == false` with a diagnostic otherwise.
 */
inline OperationResult simplify(vn::models::Model& model, const SimplifyOptions& options)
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

/**
 * @brief Authors a normal channel on a model in memory.
 *
 * @details
 * - Smooth mode replaces the normal channel of every mesh that states faces, with area-weighted per-vertex
 *   normals; it adds no vertex, so the counts the panel shows do not move.
 * - Flat mode rebuilds each such mesh as a triangle soup with one normal per corner, because one vertex cannot
 *   carry two face normals. That is a geometry change (more vertices, no indices), and it is what makes the
 *   faces visibly flat.
 * - A model with no mesh stating faces is a genuine refusal, not an empty success: there is nothing to author.
 *
 * @param model   Model to transform in place.
 * @param options Smoothing choice.
 * @return `ok` on success; `ok == false` with a diagnostic when there was no face to author a normal for.
 */
inline OperationResult generateNormals(vn::models::Model& model, const NormalsOptions& options)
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

/**
 * @brief The headless one-shot conversion: load a file, optionally process it, and write it back in another
 * format.
 *
 * @details
 * - This is the `convert` command's body. It is the batch composition of `loadModel()`, the in-memory operations
 *   and `exportModel()`; the document commands call the same functions on the current document instead, so the
 *   conversion has one implementation and the batch path is not a second algorithm.
 * - The processing steps run in a fixed order - simplify, then normals - because authoring normals against the
 *   triangles that survive is the only order that describes the written file.
 *
 * @param options Input, output, format, encoding and the optional processing steps.
 * @return `ok` on success; otherwise the diagnostic naming what failed.
 */
inline OperationResult convert(const ConvertOptions& options)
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
