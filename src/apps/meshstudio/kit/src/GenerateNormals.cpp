#include <meshstudio/kit/Operations.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include <vine/models/MixedMesh.hpp>
#include <vine/models/QuadMesh.hpp>
#include <vine/models/TriangleMesh.hpp>

#include "OperationDetail.hpp"
#include "OperationProgress.hpp"

namespace meshstudio::kit
{

namespace detail
{

/// Ticks one unit of a normal pass and flips @p cancelled when the meter requested a stop.
inline bool advanceNormalStage(WorkMeter* meter, bool* cancelled)
{
    if (meter != nullptr && !meter->tick()) {
        if (cancelled != nullptr) {
            *cancelled = true;
        }
        return false;
    }
    return true;
}

/// @return The unit direction of an area vector, or zero when the face is degenerate / non-finite.
inline vn::math::Vec3d unitAreaNormal(const vn::math::Vec3d& area)
{
    const double length2 = area.length2();
    if (!(length2 > 0.0) || !std::isfinite(length2)) {
        return {};
    }
    return area / std::sqrt(length2);
}

/// @return The interior angle at @p slot of one triangle, in radians; zero for a degenerate corner.
inline double cornerAngle(const std::span<const vn::math::Vec3f> positions, const Corners& corners,
                          const std::size_t slot)
{
    const vn::math::Vec3d origin = widen(positions[corners[slot]]);
    const vn::math::Vec3d first  = widen(positions[corners[(slot + 1u) % 3u]]) - origin;
    const vn::math::Vec3d second = widen(positions[corners[(slot + 2u) % 3u]]) - origin;
    const double          first2 = first.length2();
    const double          second2 = second.length2();
    if (!(first2 > 0.0) || !(second2 > 0.0)) {
        return 0.0;
    }
    const double cosine = std::clamp(first.dot(second) / std::sqrt(first2 * second2), -1.0, 1.0);
    return std::acos(cosine);
}

/// @return How much one face contributes to the smooth normal of @p slot's vertex.
inline vn::math::Vec3d cornerWeight(const std::span<const vn::math::Vec3f> positions, const Corners& corners,
                                    const std::size_t slot, const vn::math::Vec3d& area,
                                    const vn::math::Vec3d& unit, const NormalWeighting weighting)
{
    switch (weighting) {
        case NormalWeighting::Area: return area;
        case NormalWeighting::Angle: return unit * cornerAngle(positions, corners, slot);
        case NormalWeighting::Uniform: return unit;
    }
    return area;
}

/// Computes the smooth normal channel without writing it back, so a run can stage or cancel atomically.
inline vn::models::Vec3fArray computeSmoothNormals(const vn::models::Mesh& mesh, const NormalWeighting weighting,
                                                   WorkMeter* meter = nullptr, bool* cancelled = nullptr)
{
    const auto        positions = mesh.positions();
    const std::size_t vertices  = mesh.vertexCount();
    // Keyed by geometric position, not vertex index: the loader keeps per-corner vertices, and smoothing must join
    // corners that meet at one point exactly as it joins shared vertices of an indexed mesh.
    std::unordered_map<PositionKey, vn::math::Vec3d, PositionKeyHash> accumulated;
    accumulated.reserve(vertices);

    const std::size_t triangles = mesh.triangleCount();
    for (std::size_t triangle = 0; triangle < triangles; ++triangle) {
        if (!advanceNormalStage(meter, cancelled)) {
            return {};
        }
        const auto corners = mesh.triangleAt(triangle);
        if (!corners) {
            continue;
        }
        const vn::math::Vec3d area = areaVector(positions, *corners);
        const vn::math::Vec3d unit = unitAreaNormal(area);
        for (std::size_t slot = 0; slot < 3u; ++slot) {
            accumulated[positionKey(positions[(*corners)[slot]])] +=
              cornerWeight(positions, *corners, slot, area, unit, weighting);
        }
    }

    vn::models::Vec3fArray normals;
    normals.reserve(vertices);
    for (const vn::math::Vec3f& position : positions) {
        const auto found = accumulated.find(positionKey(position));
        normals.push_back(found != accumulated.end() ? unitNormal(found->second) : unitNormal(vn::math::Vec3d{}));
    }
    return normals;
}

/// @return True when two Vec3 spans hold identical bytes.
inline bool sameVec3(const std::span<const vn::math::Vec3f> left, const std::span<const vn::math::Vec3f> right)
{
    if (left.size() != right.size()) {
        return false;
    }
    for (std::size_t index = 0; index < left.size(); ++index) {
        if (left[index].x != right[index].x || left[index].y != right[index].y || left[index].z != right[index].z) {
            return false;
        }
    }
    return true;
}

/// @return True when two Vec2 spans hold identical values.
inline bool sameVec2(const std::span<const vn::math::Vec2f> left, const std::span<const vn::math::Vec2f> right)
{
    if (left.size() != right.size()) {
        return false;
    }
    for (std::size_t index = 0; index < left.size(); ++index) {
        if (left[index].x != right[index].x || left[index].y != right[index].y) {
            return false;
        }
    }
    return true;
}

/// @return True when two Vec4 spans hold identical values.
inline bool sameVec4(const std::span<const vn::math::Vec4f> left, const std::span<const vn::math::Vec4f> right)
{
    if (left.size() != right.size()) {
        return false;
    }
    for (std::size_t index = 0; index < left.size(); ++index) {
        if (left[index].x != right[index].x || left[index].y != right[index].y || left[index].z != right[index].z ||
            left[index].w != right[index].w) {
            return false;
        }
    }
    return true;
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
inline vn::sptr<vn::models::TriangleMesh> flatNormalMesh(const vn::models::Mesh& mesh, WorkMeter* meter = nullptr,
                                                         bool* cancelled = nullptr)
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
        if (!advanceNormalStage(meter, cancelled)) {
            return {};
        }
        const auto corners = mesh.triangleAt(triangle);
        if (!corners) {
            continue;
        }
        const vn::math::Vec3f normal = unitNormal(areaVector(positions, *corners));
        for (const std::uint32_t corner : *corners) {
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

    auto result = vn::make_shared<vn::models::TriangleMesh>();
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

/// One face as the auto-smooth pass sees it: its corners, geometric positions, area vector and unit normal.
struct AutoFace {
    Corners                    corners{};
    std::array<PositionKey, 3> points{};
    vn::math::Vec3d            area{};
    vn::math::Vec3d            unit{};
    bool                       has_corners{ false };
    bool                       valid{ false };
};

/// Faces incident to one geometric edge.
using AutoEdgeMap = std::unordered_map<EdgeKey, std::vector<std::uint32_t>, EdgeKeyHash>;

/// A key naming one (geometric position, smoothing group) pair.
struct PositionGroupKey {
    PositionKey   position{};
    std::uint32_t group{ 0 };

    friend bool operator==(const PositionGroupKey&, const PositionGroupKey&) = default;
};

struct PositionGroupHash {
    std::size_t operator()(const PositionGroupKey& key) const noexcept
    {
        const PositionKeyHash position_hash;
        std::size_t           hash = position_hash(key.position);
        hash ^= key.group + 0x9e3779b97f4a7c15ull + (hash << 6u) + (hash >> 2u);
        return hash;
    }
};

using AutoNormalMap = std::unordered_map<PositionGroupKey, vn::math::Vec3d, PositionGroupHash>;

/// The emission key of one auto-smooth output vertex: geometry, group and the split attributes stay together.
struct AutoVertexKey {
    PositionKey                  position{};
    std::uint32_t                group{ 0 };
    std::array<std::uint32_t, 2> uv{};
    std::array<std::uint32_t, 4> color{};

    friend bool operator==(const AutoVertexKey&, const AutoVertexKey&) = default;
};

struct AutoVertexKeyHash {
    std::size_t operator()(const AutoVertexKey& key) const noexcept
    {
        const PositionKeyHash position_hash;
        std::size_t           hash = position_hash(key.position);
        const auto            mix  = [&hash](const std::uint32_t value) {
            hash ^= value + 0x9e3779b97f4a7c15ull + (hash << 6u) + (hash >> 2u);
        };
        mix(key.group);
        for (const std::uint32_t value : key.uv) {
            mix(value);
        }
        for (const std::uint32_t value : key.color) {
            mix(value);
        }
        return hash;
    }
};

/// Disjoint sets over face indices; merging into the smaller root keeps the numbering deterministic.
class FaceGroups {
  public:
    explicit FaceGroups(const std::size_t count)
      : parent_(count)
    {
        std::iota(parent_.begin(), parent_.end(), std::uint32_t{ 0 });
    }

    std::uint32_t find(std::uint32_t item)
    {
        while (parent_[item] != item) {
            parent_[item] = parent_[parent_[item]];
            item          = parent_[item];
        }
        return item;
    }

    void unite(std::uint32_t first, std::uint32_t second)
    {
        first  = find(first);
        second = find(second);
        if (first == second) {
            return;
        }
        if (first < second) {
            parent_[second] = first;
        }
        else {
            parent_[first] = second;
        }
    }

  private:
    std::vector<std::uint32_t> parent_;
};

/**
 * @brief Reads every triangle's geometric positions, face normal and incident geometric edges.
 *
 * @return false when the meter stopped the pass, true once every triangle was read.
 */
inline bool buildAutoFaces(const vn::models::Mesh& mesh, std::vector<AutoFace>& faces, AutoEdgeMap& edge_faces,
                           WorkMeter* meter, bool* cancelled)
{
    const auto        positions = mesh.positions();
    const std::size_t triangles = mesh.triangleCount();
    faces.resize(triangles);
    edge_faces.reserve(triangles * 3u);
    for (std::size_t triangle = 0; triangle < triangles; ++triangle) {
        if (!advanceNormalStage(meter, cancelled)) {
            return false;
        }
        AutoFace&  face    = faces[triangle];
        const auto corners = mesh.triangleAt(triangle);
        if (!corners) {
            continue;
        }
        face.corners     = *corners;
        face.has_corners = true;
        for (std::size_t slot = 0; slot < 3u; ++slot) {
            face.points[slot] = positionKey(positions[face.corners[slot]]);
        }
        face.area  = areaVector(positions, *corners);
        face.unit  = unitAreaNormal(face.area);
        face.valid = face.unit.length2() > 0.0;
        if (!face.valid) {
            continue;
        }
        for (std::size_t edge = 0; edge < 3u; ++edge) {
            const PositionKey first  = face.points[edge];
            const PositionKey second = face.points[(edge + 1u) % 3u];
            if (first == second) {
                continue;
            }
            edge_faces[edgeKey(first, second)].push_back(static_cast<std::uint32_t>(triangle));
        }
    }
    return true;
}

/**
 * @brief Groups faces connected across shared geometric edges whose normals fit the crease angle.
 */
inline FaceGroups connectAutoFaces(const std::vector<AutoFace>& faces, const AutoEdgeMap& edge_faces,
                                   const double crease_angle_degrees)
{
    FaceGroups   groups(faces.size());
    const double threshold_radians = std::clamp(crease_angle_degrees, kMinimumCreaseAngleDegrees,
                                                kMaximumCreaseAngleDegrees) * vn::math::PI / 180.0;
    const bool   smooth_all        = crease_angle_degrees >= kMaximumCreaseAngleDegrees - 1.0e-12;
    const double cos_threshold     = std::cos(threshold_radians);
    for (const auto& [key, bucket] : edge_faces) {
        (void)key;
        if (smooth_all) {
            for (std::size_t index = 1; index < bucket.size(); ++index) {
                groups.unite(bucket.front(), bucket[index]);
            }
        }
        else {
            for (std::size_t first = 0; first < bucket.size(); ++first) {
                for (std::size_t second = first + 1u; second < bucket.size(); ++second) {
                    const double dot = std::clamp(faces[bucket[first]].unit.dot(faces[bucket[second]].unit), -1.0, 1.0);
                    if (dot >= cos_threshold - 1.0e-12) {
                        groups.unite(bucket[first], bucket[second]);
                    }
                }
            }
        }
    }
    return groups;
}

/**
 * @brief Sums each (geometric vertex, smoothing group)'s weighted face normals.
 *
 * @return false when the meter stopped the pass, true once every valid face was accumulated.
 */
inline bool accumulateAutoNormals(const vn::models::Mesh& mesh, const std::vector<AutoFace>& faces, FaceGroups& groups,
                                  const NormalWeighting weighting, AutoNormalMap& accumulated, WorkMeter* meter,
                                  bool* cancelled)
{
    const auto positions  = mesh.positions();
    const std::size_t triangles = faces.size();
    accumulated.reserve(triangles * 3u);
    for (std::size_t triangle = 0; triangle < triangles; ++triangle) {
        if (!advanceNormalStage(meter, cancelled)) {
            return false;
        }
        const AutoFace& face = faces[triangle];
        if (!face.valid) {
            continue;
        }
        const std::uint32_t group = groups.find(static_cast<std::uint32_t>(triangle));
        for (std::size_t slot = 0; slot < 3u; ++slot) {
            const PositionGroupKey key{ face.points[slot], group };
            accumulated[key] += cornerWeight(positions, face.corners, slot, face.area, face.unit, weighting);
        }
    }
    return true;
}

/**
 * @brief Emits the indexed triangle mesh whose vertices are deduplicated by (position, group, UV, colour).
 *
 * @return The staged mesh, or null when the meter stopped the pass.
 */
inline vn::sptr<vn::models::TriangleMesh> emitAutoMesh(const vn::models::Mesh& mesh, const std::vector<AutoFace>& faces,
                                                       FaceGroups& groups, const AutoNormalMap& accumulated,
                                                       WorkMeter* meter, bool* cancelled)
{
    const auto        positions = mesh.positions();
    const auto        texcoords = mesh.texcoords();
    const auto        colors    = mesh.colors();
    const bool        carry_texcoords = texcoords.size() == positions.size();
    const bool        carry_colors    = colors.size() == positions.size();
    const std::size_t triangles       = faces.size();

    vn::models::Vec3fArray     new_positions;
    vn::models::Vec3fArray     new_normals;
    vn::models::Vec2fArray     new_texcoords;
    vn::models::Vec4fArray     new_colors;
    vn::models::UInt32Array    indices;
    std::unordered_map<AutoVertexKey, std::uint32_t, AutoVertexKeyHash> output_index;
    new_positions.reserve(triangles * 3u);
    new_normals.reserve(triangles * 3u);
    if (carry_texcoords) {
        new_texcoords.reserve(triangles * 3u);
    }
    if (carry_colors) {
        new_colors.reserve(triangles * 3u);
    }
    indices.reserve(triangles * 3u);

    const auto outputVertex = [&](const AutoVertexKey& key, const std::uint32_t source_vertex) {
        if (const auto found = output_index.find(key); found != output_index.end()) {
            return found->second;
        }
        const std::uint32_t index = static_cast<std::uint32_t>(new_positions.size());
        output_index.emplace(key, index);
        new_positions.push_back(positions[source_vertex]);
        if (const auto normal = accumulated.find(PositionGroupKey{ key.position, key.group });
            normal != accumulated.end()) {
            new_normals.push_back(unitNormal(normal->second));
        }
        else {
            new_normals.push_back(unitNormal(vn::math::Vec3d{}));
        }
        if (carry_texcoords) {
            new_texcoords.push_back(texcoords[source_vertex]);
        }
        if (carry_colors) {
            new_colors.push_back(colors[source_vertex]);
        }
        return index;
    };

    for (std::size_t triangle = 0; triangle < triangles; ++triangle) {
        if (!advanceNormalStage(meter, cancelled)) {
            return {};
        }
        const AutoFace& face = faces[triangle];
        if (!face.has_corners) {
            continue;
        }
        const std::uint32_t group = groups.find(static_cast<std::uint32_t>(triangle));
        for (std::size_t slot = 0; slot < 3u; ++slot) {
            const std::uint32_t source = face.corners[slot];
            AutoVertexKey       key;
            key.position = face.points[slot];
            key.group    = group;
            if (carry_texcoords) {
                key.uv = { floatBits(texcoords[source].x), floatBits(texcoords[source].y) };
            }
            if (carry_colors) {
                key.color = { floatBits(colors[source].x), floatBits(colors[source].y), floatBits(colors[source].z),
                              floatBits(colors[source].w) };
            }
            indices.push_back(outputVertex(key, source));
        }
    }

    auto result = vn::make_shared<vn::models::TriangleMesh>();
    result->setPositions(std::move(new_positions));
    result->setNormals(std::move(new_normals));
    if (carry_texcoords) {
        result->setTexcoords(std::move(new_texcoords));
    }
    if (carry_colors) {
        result->setColors(std::move(new_colors));
    }
    result->setIndices(std::move(indices));
    result->setName(mesh.name());
    return result;
}

/**
 * @brief Builds the auto-smooth result: corners share a normal only where connected faces fit the crease angle.
 *
 * @details
 * - Faces are connected across shared geometric edges (position-keyed, so per-corner loader output joins like indexed
 *   meshes) when their unit normals differ by at most the crease angle. Each connected group accumulates its own
 *   weighted normal at every geometric vertex, and output vertices are shared only within one (position, group,
 *   attribute) key. A sharp edge therefore splits its vertices while a smooth region keeps one normal per geometric
 *   vertex, and UV/colour seams remain split because their attributes differ in the emission key.
 * - A face with zero area contributes nothing to the accumulation; its corners still receive the +Z fallback normal.
 *
 * @param mesh                 Mesh to author.
 * @param crease_angle_degrees Maximum angle between connected face normals that still shades smoothly.
 * @param weighting            How each face contributes to its group's vertex normal.
 * @return The staged indexed triangle mesh, or null when cancelled.
 */
inline vn::sptr<vn::models::TriangleMesh> autoNormalMesh(const vn::models::Mesh& mesh, const double crease_angle_degrees,
                                                         const NormalWeighting weighting, WorkMeter* meter = nullptr,
                                                         bool* cancelled = nullptr)
{
    std::vector<AutoFace> faces;
    AutoEdgeMap           edge_faces;
    if (!buildAutoFaces(mesh, faces, edge_faces, meter, cancelled)) {
        return {};
    }
    FaceGroups groups = connectAutoFaces(faces, edge_faces, crease_angle_degrees);
    AutoNormalMap accumulated;
    if (!accumulateAutoNormals(mesh, faces, groups, weighting, accumulated, meter, cancelled)) {
        return {};
    }
    return emitAutoMesh(mesh, faces, groups, accumulated, meter, cancelled);
}

/**
 * @brief Copies @p source's mesh object around a staged normal channel.
 *
 * @details
 * - Smooth normals must not write through a mesh an older snapshot may share (`MeshDocument` keeps shallow undo
 *   snapshots), so the edit replaces the entry's mesh with a new object that adopts the source's immutable channels
 *   and installs the computed normals. The concrete face layout and every other channel are preserved.
 *
 * @param source  Mesh to copy from; borrowed.
 * @param normals The smooth normal channel to install.
 * @return The replacement mesh, or null for a face-less base mesh (never called for one).
 */
inline vn::sptr<vn::models::Mesh> meshWithNormals(const vn::models::Mesh& source, vn::models::Vec3fArray normals)
{
    const auto fill = [&](vn::models::Mesh& mesh) {
        mesh.setName(source.name());
        (void)mesh.setPositionsBuffer(source.positionsBuffer());
        mesh.setNormals(std::move(normals));
        (void)mesh.setTexcoordsBuffer(source.texcoordsBuffer());
        (void)mesh.setColorsBuffer(source.colorsBuffer());
    };

    if (dynamic_cast<const vn::models::TriangleMesh*>(&source) != nullptr) {
        auto mesh = vn::make_shared<vn::models::TriangleMesh>();
        fill(*mesh);
        if (source.hasIndices()) {
            const auto indices = source.indices();
            mesh->setIndices({ indices.begin(), indices.end() });
        }
        return mesh;
    }
    if (dynamic_cast<const vn::models::QuadMesh*>(&source) != nullptr) {
        auto mesh = vn::make_shared<vn::models::QuadMesh>();
        fill(*mesh);
        if (source.hasIndices()) {
            const auto indices = source.indices();
            mesh->setIndices({ indices.begin(), indices.end() });
        }
        return mesh;
    }
    if (const auto* mixed_source = dynamic_cast<const vn::models::MixedMesh*>(&source); mixed_source != nullptr) {
        auto mesh = vn::make_shared<vn::models::MixedMesh>();
        fill(*mesh);
        if (source.hasIndices()) {
            const auto indices = source.indices();
            mesh->setIndices({ indices.begin(), indices.end() });
        }
        mesh->setFaceOffsets(mixed_source->faceOffsetsBuffer());
        return mesh;
    }
    return {};
}

/// @return True when the flat-normal rebuild stores the same channels as @p source (so the edit is a no-op).
inline bool sameFlatMesh(const vn::models::Mesh& source, const vn::models::TriangleMesh& candidate)
{
    // Flat mode always normalizes to a non-indexed TriangleMesh; any other source layout is a real change.
    if (dynamic_cast<const vn::models::TriangleMesh*>(&source) == nullptr || source.hasIndices()) {
        return false;
    }
    return sameVec3(source.positions(), candidate.positions()) && sameVec3(source.normals(), candidate.normals()) &&
           sameVec2(source.texcoords(), candidate.texcoords()) && sameVec4(source.colors(), candidate.colors());
}

/// @return True when @p candidate reproduces the indexed triangle mesh @p source channel for channel.
inline bool sameIndexedMesh(const vn::models::Mesh& source, const vn::models::TriangleMesh& candidate)
{
    if (dynamic_cast<const vn::models::TriangleMesh*>(&source) == nullptr || !source.hasIndices()) {
        return false;
    }
    const auto source_indices = source.indices();
    const auto candidate_indices = candidate.indices();
    if (source_indices.size() != candidate_indices.size()) {
        return false;
    }
    for (std::size_t index = 0; index < source_indices.size(); ++index) {
        if (source_indices[index] != candidate_indices[index]) {
            return false;
        }
    }
    return sameVec3(source.positions(), candidate.positions()) && sameVec3(source.normals(), candidate.normals()) &&
           sameVec2(source.texcoords(), candidate.texcoords()) && sameVec4(source.colors(), candidate.colors());
}

/// @return True when @p shading names one defined mode.
inline bool validShading(const NormalShading shading) noexcept
{
    return shading == NormalShading::Smooth || shading == NormalShading::Auto || shading == NormalShading::Flat;
}

/// @return True when @p weighting names one defined weighting.
inline bool validWeighting(const NormalWeighting weighting) noexcept
{
    return weighting == NormalWeighting::Area || weighting == NormalWeighting::Angle ||
           weighting == NormalWeighting::Uniform;
}

} // namespace detail

void smoothNormals(vn::models::Mesh& mesh)
{
    mesh.setNormals(detail::computeSmoothNormals(mesh, NormalWeighting::Area));
}

OperationResult generateNormals(vn::models::Model& model, const GenerateNormalsOptions& options,
                                vn::progress::ProgressRange progress)
{
    OperationResult result;
    if (!detail::validShading(options.shading)) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"the normal shading mode is not supported");
        return result;
    }
    if (!detail::validWeighting(options.weighting)) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"the normal weighting mode is not supported");
        return result;
    }
    if (!std::isfinite(options.crease_angle_degrees) || options.crease_angle_degrees < kMinimumCreaseAngleDegrees ||
        options.crease_angle_degrees > kMaximumCreaseAngleDegrees) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"the crease angle must be in [0, 180] degrees");
        return result;
    }
    if (model.meshes().empty()) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"the model holds no mesh to give normals to");
        return result;
    }

    std::vector<vn::models::Model::Entry> entries(model.meshes().begin(), model.meshes().end());

    // The run's work is the triangle total of the meshes that have faces; auto-smooth walks each mesh a few times to
    // build adjacency and stage split vertices, so its unit count is multiplied accordingly.
    const std::size_t work_multiplier = options.shading == NormalShading::Auto ? 4u : 1u;
    std::size_t       total_work      = 0;
    for (const vn::models::Model::Entry& entry : entries) {
        const auto* mesh = vn::obj_cast<vn::models::Mesh>(entry.mesh.get());
        if (mesh != nullptr) {
            total_work += mesh->triangleCount() * work_multiplier;
        }
    }
    if (total_work == 0u) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"the model holds no mesh with faces to give normals to");
        return result;
    }

    detail::WorkMeter meter(std::move(progress), total_work);

    // Every mode replaces entries wholesale with new mesh objects: a smooth edit copies the mesh around the staged
    // normal channel instead of mutating the object an older undo snapshot may share. The staged entry list is
    // installed only after a complete, unstopped run, so cancellation stays atomic.
    bool changed   = false;
    bool cancelled = false;

    for (std::size_t index = 0; index < entries.size(); ++index) {
        auto* mesh = vn::obj_cast<vn::models::Mesh>(entries[index].mesh.get());
        if (mesh == nullptr || mesh->triangleCount() == 0u) {
            continue; // A point cloud, or a mesh without faces, has no normal to author.
        }
        if (meter.isCancelled()) {
            cancelled = true;
            break;
        }
        if (options.shading == NormalShading::Smooth) {
            vn::models::Vec3fArray normals = detail::computeSmoothNormals(*mesh, options.weighting, &meter, &cancelled);
            if (cancelled) {
                break;
            }
            if (!detail::sameVec3(mesh->normals(), normals)) {
                entries[index].mesh = detail::meshWithNormals(*mesh, std::move(normals));
                changed             = true;
            }
        }
        else if (options.shading == NormalShading::Auto) {
            vn::sptr<vn::models::TriangleMesh> candidate = detail::autoNormalMesh(
              *mesh, options.crease_angle_degrees, options.weighting, &meter, &cancelled);
            if (cancelled) {
                break;
            }
            if (!detail::sameIndexedMesh(*mesh, *candidate)) {
                entries[index].mesh = std::move(candidate);
                changed             = true;
            }
        }
        else {
            vn::sptr<vn::models::TriangleMesh> flat = detail::flatNormalMesh(*mesh, &meter, &cancelled);
            if (cancelled) {
                break;
            }
            if (!detail::sameFlatMesh(*mesh, *flat)) {
                entries[index].mesh = std::move(flat);
                changed             = true;
            }
        }
    }
    if (!cancelled && !meter.finish()) {
        cancelled = true; // A stop requested on the last report still cancels the whole run.
    }
    if (cancelled) {
        return detail::cancelledResult();
    }

    if (changed) {
        model.setMeshes(std::move(entries));
    }
    result.ok      = true;
    result.changed = changed;
    if (!result.changed) {
        result.message = vn::String(u8"the normals already match the model");
    }
    return result;
}

OperationResult generateNormals(vn::models::Model& model, const GenerateNormalsOptions& options)
{
    return generateNormals(model, options, vn::progress::ProgressRange{});
}

} // namespace meshstudio::kit
