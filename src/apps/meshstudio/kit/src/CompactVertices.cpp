#include <meshstudio/kit/Operations.hpp>

#include <cstdint>
#include <utility>
#include <vector>

#include "MeshEdit.hpp"
#include "OperationDetail.hpp"
#include "OperationProgress.hpp"

namespace meshstudio::kit
{

OperationResult compactVertices(vn::models::Model& model, vn::progress::ProgressRange progress)
{
    std::vector<vn::models::Model::Entry> entries(model.meshes().begin(), model.meshes().end());
    std::size_t                           total_work = 0u;
    for (const vn::models::Model::Entry& entry : entries) {
        const auto* mesh = vn::obj_cast<vn::models::Mesh>(entry.mesh.get());
        if (mesh == nullptr || !mesh->hasIndices() || !detail::faceLayoutOf(*mesh).has_value()) {
            continue;
        }
        const std::size_t corners = mesh->indices().size();
        total_work += corners + 2u * mesh->vertexCount();
    }

    detail::WorkMeter meter(std::move(progress), total_work);
    bool              changed = false;
    for (vn::models::Model::Entry& entry : entries) {
        if (meter.isCancelled()) {
            return detail::cancelledResult();
        }
        auto* mesh = vn::obj_cast<vn::models::Mesh>(entry.mesh.get());
        if (mesh == nullptr || !mesh->hasIndices()) {
            continue;
        }
        const auto layout = detail::faceLayoutOf(*mesh);
        if (!layout.has_value()) {
            continue;
        }
        detail::FaceTopology topology;
        if (!detail::extractFaces(*mesh, *layout, topology)) {
            continue;
        }
        const std::size_t vertices = mesh->vertexCount();
        std::vector<bool>  used(vertices, false);
        std::size_t        used_count = 0u;
        for (const std::uint32_t corner : topology.corners) {
            if (!meter.tick()) {
                return detail::cancelledResult();
            }
            if (!used[corner]) {
                used[corner] = true;
                ++used_count;
            }
        }
        if (used_count >= vertices) {
            continue;
        }

        std::vector<std::uint32_t> remap(vertices, 0u);
        std::uint32_t              next = 0u;
        for (std::size_t vertex = 0; vertex < vertices; ++vertex) {
            if (!meter.tick()) {
                return detail::cancelledResult();
            }
            if (used[vertex]) {
                remap[vertex] = next++;
            }
        }
        const auto positions = mesh->positions();
        const auto normals   = mesh->normals();
        const auto texcoords = mesh->texcoords();
        const auto colors    = mesh->colors();
        const bool has_normals = normals.size() == positions.size();
        const bool has_uv      = texcoords.size() == positions.size();
        const bool has_color   = colors.size() == positions.size();
        vn::models::Vec3fArray new_positions;
        vn::models::Vec3fArray new_normals;
        vn::models::Vec2fArray new_texcoords;
        vn::models::Vec4fArray new_colors;
        new_positions.reserve(used_count);
        if (has_normals) {
            new_normals.reserve(used_count);
        }
        if (has_uv) {
            new_texcoords.reserve(used_count);
        }
        if (has_color) {
            new_colors.reserve(used_count);
        }
        for (std::size_t vertex = 0; vertex < vertices; ++vertex) {
            if (!meter.tick()) {
                return detail::cancelledResult();
            }
            if (!used[vertex]) {
                continue;
            }
            new_positions.push_back(positions[vertex]);
            if (has_normals) {
                new_normals.push_back(normals[vertex]);
            }
            if (has_uv) {
                new_texcoords.push_back(texcoords[vertex]);
            }
            if (has_color) {
                new_colors.push_back(colors[vertex]);
            }
        }
        vn::models::UInt32Array indices;
        indices.reserve(topology.corners.size());
        for (const std::uint32_t corner : topology.corners) {
            indices.push_back(remap[corner]);
        }
        vn::models::UInt32Array offsets;
        if (*layout == detail::FaceLayout::Mixed) {
            offsets = std::move(topology.offsets);
        }
        entry.mesh = detail::buildIndexedMesh(*layout, std::move(new_positions), std::move(new_normals),
                                              std::move(new_texcoords), std::move(new_colors), std::move(indices),
                                              std::move(offsets), mesh->name());
        changed = true;
    }
    if (!meter.finish()) {
        return detail::cancelledResult();
    }
    OperationResult result;
    result.ok = true;
    if (!changed) {
        result.changed = false;
        result.message = vn::String(u8"the model has no unused vertices");
        return result;
    }
    model.setMeshes(std::move(entries));
    result.changed = true;
    return result;
}

OperationResult compactVertices(vn::models::Model& model)
{
    return compactVertices(model, vn::progress::ProgressRange{});
}

} // namespace meshstudio::kit
