#include <meshstudio/kit/Operations.hpp>

#include <cstddef>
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

} // namespace detail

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

OperationResult generateNormals(vn::models::Model& model, const NormalsOptions& options, vn::progress::ProgressRange progress)
{
    OperationResult result;
    if (model.meshes().empty()) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"the model holds no mesh to give normals to");
        return result;
    }

    std::vector<vn::models::Model::Entry> entries(model.meshes().begin(), model.meshes().end());

    // The run's work is one item per mesh that has faces, so the fraction weights a big mesh more than a small one and
    // a cancellation is observed between meshes rather than only at the end.
    std::size_t items = 0;
    for (const vn::models::Model::Entry& entry : entries) {
        const auto* mesh = vn::obj_cast<vn::models::Mesh>(entry.mesh.get());
        if (mesh != nullptr && mesh->triangleCount() > 0u) {
            ++items;
        }
    }

    // One stage, one step per mesh with faces; the local length is that count, so no fraction is computed by hand.
    vn::progress::ProgressScope scope(std::move(progress), {}, items > 0u ? static_cast<double>(items) : 1.0);

    std::size_t authored  = 0;
    bool        cancelled = false;
    for (vn::models::Model::Entry& entry : entries) {
        auto* mesh = vn::obj_cast<vn::models::Mesh>(entry.mesh.get());
        if (mesh == nullptr || mesh->triangleCount() == 0u) {
            continue; // A point cloud, or a mesh without faces, has no normal to author.
        }
        if (scope.isCancelled()) {
            cancelled = true;
            break;
        }
        if (options.smooth) {
            smoothNormals(*mesh);
        }
        else {
            entry.mesh = detail::flatNormalMesh(*mesh);
        }
        ++authored;
        scope.next(1.0);
    }

    // Flat mode replaced the entries, so what was authored has to be written back even when the run stopped early -
    // the meshes that were not reached keep the source object, which is still what the model holds.
    if (!options.smooth) {
        model.setMeshes(std::move(entries));
    }
    if (cancelled) {
        result.ok      = true;
        result.changed = authored > 0;
        result.message = vn::String(u8"the operation was cancelled");
        return result;
    }

    if (authored == 0) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"the model holds no mesh with faces to give normals to");
        return result;
    }
    result.ok = true;
    return result;
}

OperationResult generateNormals(vn::models::Model& model, const NormalsOptions& options)
{
    return generateNormals(model, options, vn::progress::ProgressRange{});
}

} // namespace meshstudio::kit
