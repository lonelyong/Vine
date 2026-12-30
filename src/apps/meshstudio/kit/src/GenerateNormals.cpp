#include <meshstudio/kit/Operations.hpp>

#include <cstddef>
#include <span>
#include <utility>
#include <vector>

#include <vine/models/MixedMesh.hpp>
#include <vine/models/QuadMesh.hpp>
#include <vine/models/TriangleMesh.hpp>
#include <vine/progress/ProgressScope.hpp>

#include "OperationDetail.hpp"

namespace meshstudio::kit
{

namespace detail
{

/// Computes the smooth normal channel without writing it back, so a run can stage or cancel atomically.
inline vn::models::Vec3fArray computeSmoothNormals(const vn::models::Mesh& mesh, WorkMeter* meter = nullptr, bool* cancelled = nullptr)
{
    const auto                   positions = mesh.positions();
    const std::size_t            vertices  = mesh.vertexCount();
    std::vector<vn::math::Vec3d> accumulated(vertices, vn::math::Vec3d{});

    const std::size_t triangles = mesh.triangleCount();
    for (std::size_t triangle = 0; triangle < triangles; ++triangle) {
        if (meter != nullptr && !meter->tick()) {
            if (cancelled != nullptr) {
                *cancelled = true;
            }
            return {};
        }
        const auto corners = mesh.triangleAt(triangle);
        if (!corners) {
            continue;
        }
        const vn::math::Vec3d area = areaVector(positions, *corners);
        for (const std::uint32_t corner : *corners) {
            accumulated[corner] += area;
        }
    }

    vn::models::Vec3fArray normals;
    normals.reserve(vertices);
    for (const vn::math::Vec3d& sum : accumulated) {
        normals.push_back(unitNormal(sum));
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
        if (meter != nullptr && !meter->tick()) {
            if (cancelled != nullptr) {
                *cancelled = true;
            }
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

} // namespace detail

void smoothNormals(vn::models::Mesh& mesh)
{
    mesh.setNormals(detail::computeSmoothNormals(mesh));
}

OperationResult generateNormals(vn::models::Model& model, const GenerateNormalsOptions& options, vn::progress::ProgressRange progress)
{
    OperationResult result;
    if (model.meshes().empty()) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"the model holds no mesh to give normals to");
        return result;
    }

    std::vector<vn::models::Model::Entry> entries(model.meshes().begin(), model.meshes().end());

    // The run's work is the triangle total of the meshes that have faces, so the fraction follows the actual cost (a
    // big mesh moves the bar more than a small one) and a cancellation is observed between meshes.
    std::size_t total_work = 0;
    for (const vn::models::Model::Entry& entry : entries) {
        const auto* mesh = vn::obj_cast<vn::models::Mesh>(entry.mesh.get());
        if (mesh != nullptr) {
            total_work += mesh->triangleCount();
        }
    }
    if (total_work == 0u) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"the model holds no mesh with faces to give normals to");
        return result;
    }

    detail::WorkMeter meter(std::move(progress), total_work);

    // BOTH modes replace entries wholesale with new mesh objects: a smooth edit copies the mesh around the staged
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
        if (options.smooth) {
            vn::models::Vec3fArray normals = detail::computeSmoothNormals(*mesh, &meter, &cancelled);
            if (cancelled) {
                break;
            }
            if (!detail::sameVec3(mesh->normals(), normals)) {
                entries[index].mesh = detail::meshWithNormals(*mesh, std::move(normals));
                changed             = true;
            }
        }
        else {
            auto flat = detail::flatNormalMesh(*mesh, &meter, &cancelled);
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
        result.ok      = true;
        result.changed = false;
        result.message = vn::String(u8"the operation was cancelled");
        return result;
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
