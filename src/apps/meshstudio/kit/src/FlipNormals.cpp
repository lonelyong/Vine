#include <meshstudio/kit/Operations.hpp>

#include <algorithm>
#include <utility>
#include <vector>

#include <vine/models/MixedMesh.hpp>
#include <vine/models/QuadMesh.hpp>
#include <vine/models/TriangleMesh.hpp>

#include "MeshEdit.hpp"
#include "OperationDetail.hpp"
#include "OperationProgress.hpp"

namespace meshstudio::kit
{

OperationResult flipNormals(vn::models::Model& model, vn::progress::ProgressRange progress)
{
    std::vector<vn::models::Model::Entry> entries(model.meshes().begin(), model.meshes().end());
    std::size_t                           total_work = 0u;
    for (const vn::models::Model::Entry& entry : entries) {
        const auto* mesh = vn::obj_cast<vn::models::Mesh>(entry.mesh.get());
        if (mesh == nullptr || !detail::faceLayoutOf(*mesh).has_value()) {
            continue;
        }
        const std::size_t corners = mesh->hasIndices() ? mesh->indices().size() : mesh->vertexCount();
        total_work += corners + mesh->vertexCount();
    }

    detail::WorkMeter meter(std::move(progress), total_work);
    bool              changed = false;
    for (vn::models::Model::Entry& entry : entries) {
        if (meter.isCancelled()) {
            return detail::cancelledResult();
        }
        auto* mesh = vn::obj_cast<vn::models::Mesh>(entry.mesh.get());
        if (mesh == nullptr) {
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
        const auto  sizes  = detail::faceSizes(*layout, topology);
        std::size_t cursor = 0u;
        for (const std::uint32_t size : sizes) {
            if (!meter.tick(size)) {
                return detail::cancelledResult();
            }
            std::reverse(topology.corners.begin() + static_cast<std::ptrdiff_t>(cursor),
                         topology.corners.begin() + static_cast<std::ptrdiff_t>(cursor + size));
            cursor += size;
        }
        const auto positions = mesh->positions();
        const bool has_uv    = mesh->texcoords().size() == positions.size();
        const bool has_color = mesh->colors().size() == positions.size();
        if (!meter.tick(positions.size())) {
            return detail::cancelledResult();
        }
        auto normals = detail::negatedNormals(*mesh);
        const auto fillChannels = [&](vn::models::Mesh& out) {
            out.setName(mesh->name());
            (void)out.setPositionsBuffer(mesh->positionsBuffer());
            if (!normals.empty()) {
                out.setNormals(std::move(normals));
            }
            if (has_uv) {
                (void)out.setTexcoordsBuffer(mesh->texcoordsBuffer());
            }
            if (has_color) {
                (void)out.setColorsBuffer(mesh->colorsBuffer());
            }
            out.setIndices(std::move(topology.corners));
        };
        switch (*layout) {
            case detail::FaceLayout::Triangles: {
                auto out = vn::make_shared<vn::models::TriangleMesh>();
                fillChannels(*out);
                entry.mesh = std::move(out);
                break;
            }
            case detail::FaceLayout::Quads: {
                auto out = vn::make_shared<vn::models::QuadMesh>();
                fillChannels(*out);
                entry.mesh = std::move(out);
                break;
            }
            case detail::FaceLayout::Mixed: {
                auto out = vn::make_shared<vn::models::MixedMesh>();
                fillChannels(*out);
                out->setFaceOffsets(std::move(topology.offsets));
                entry.mesh = std::move(out);
                break;
            }
        }
        changed = true;
    }
    if (!meter.finish()) {
        return detail::cancelledResult();
    }
    OperationResult result;
    if (!changed) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"the model holds no mesh with faces to flip");
        return result;
    }
    model.setMeshes(std::move(entries));
    result.ok      = true;
    result.changed = true;
    return result;
}

OperationResult flipNormals(vn::models::Model& model)
{
    return flipNormals(model, vn::progress::ProgressRange{});
}

} // namespace meshstudio::kit
