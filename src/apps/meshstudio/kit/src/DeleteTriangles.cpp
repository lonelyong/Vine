#include <meshstudio/kit/Operations.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <vine/models/TriangleMesh.hpp>

#include "OperationDetail.hpp"
#include "OperationProgress.hpp"

namespace meshstudio::kit
{

namespace detail
{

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
 * @param mesh      Mesh to read; borrowed for the call.
 * @param removed   Triangle ordinals to drop.
 * @param meter     Progress/cancellation meter of the run.
 * @param cancelled Set to true when the meter observed a stop request.
 * @return The new mesh, or null when nothing survives, nothing was removed or the run was cancelled.
 */
inline vn::sptr<vn::models::TriangleMesh> meshWithoutTriangles(const vn::models::Mesh& mesh,
                                                               const std::unordered_set<std::size_t>& removed,
                                                               WorkMeter& meter, bool& cancelled)
{
    const std::size_t triangles = mesh.triangleCount();
    if (triangles == 0u || removed.empty()) {
        return {};
    }

    vn::models::UInt32Array indices;
    indices.reserve(triangles * 3u);
    std::size_t kept = 0;
    if (const auto* triangle_mesh = dynamic_cast<const vn::models::TriangleMesh*>(&mesh); triangle_mesh != nullptr) {
        // A triangle mesh needs no virtual triangleAt() per face: its corners are the index triplets, or three
        // consecutive vertices. An out-of-range corner still drops that triangle, matching triangleAt().
        const std::size_t vertices = mesh.vertexCount();
        if (mesh.hasIndices()) {
            const auto source_indices = mesh.indices();
            for (std::size_t triangle = 0; triangle < triangles; ++triangle) {
                if (!meter.tick()) {
                    cancelled = true;
                    return {};
                }
                if (removed.contains(triangle)) {
                    continue;
                }
                const std::size_t first = triangle * 3u;
                const std::uint32_t a   = source_indices[first];
                const std::uint32_t b   = source_indices[first + 1u];
                const std::uint32_t c   = source_indices[first + 2u];
                if (a >= vertices || b >= vertices || c >= vertices) {
                    continue;
                }
                indices.push_back(a);
                indices.push_back(b);
                indices.push_back(c);
                ++kept;
            }
        }
        else {
            for (std::size_t triangle = 0; triangle < triangles; ++triangle) {
                if (!meter.tick()) {
                    cancelled = true;
                    return {};
                }
                if (removed.contains(triangle)) {
                    continue;
                }
                const auto first = static_cast<std::uint32_t>(triangle * 3u);
                indices.push_back(first);
                indices.push_back(first + 1u);
                indices.push_back(first + 2u);
                ++kept;
            }
        }
    }
    else {
        for (std::size_t triangle = 0; triangle < triangles; ++triangle) {
            if (!meter.tick()) {
                cancelled = true;
                return {};
            }
            if (removed.contains(triangle)) {
                continue;
            }
            const auto corners = mesh.triangleAt(triangle);
            if (!corners) {
                continue;
            }
            indices.push_back((*corners)[0]);
            indices.push_back((*corners)[1]);
            indices.push_back((*corners)[2]);
            ++kept;
        }
    }
    if (kept == 0u || kept == triangles) {
        return {}; // every triangle went (the caller prunes), or nothing did
    }

    auto result = vn::make_shared<vn::models::TriangleMesh>();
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

} // namespace detail

OperationResult deleteTriangles(vn::models::Model& model, std::span<const TriangleRef> triangles,
                                vn::progress::ProgressRange progress)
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
    std::vector<std::uint32_t>            affected;
    affected.reserve(by_entry.size());
    std::size_t total_work = 0u;
    for (const auto& [entry_index, selected] : by_entry) {
        affected.push_back(entry_index);
        const auto* mesh = vn::obj_cast<vn::models::Mesh>(entries[entry_index].mesh.get());
        if (mesh != nullptr) {
            total_work += mesh->triangleCount();
        }
    }
    std::sort(affected.begin(), affected.end());

    detail::WorkMeter meter(std::move(progress), total_work);
    std::vector<bool> removed_entry(entries.size(), false);
    bool              changed = false;

    for (const std::uint32_t entry_index : affected) {
        if (meter.isCancelled()) {
            return detail::cancelledResult();
        }
        const auto&               selected = by_entry[entry_index];
        vn::models::Model::Entry& entry    = entries[entry_index];
        auto* const               mesh     = vn::obj_cast<vn::models::Mesh>(entry.mesh.get());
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
            if (!meter.tick(triangles_in_mesh)) {
                return detail::cancelledResult();
            }
            removed_entry[entry_index] = true; // its last triangle goes: prune the entry (C5)
            changed                    = true;
            continue;
        }
        bool        cancelled = false;
        auto        edited    = detail::meshWithoutTriangles(*mesh, selected, meter, cancelled);
        if (cancelled) {
            return detail::cancelledResult();
        }
        if (edited == nullptr) {
            continue;
        }
        entry.mesh = std::move(edited);
        changed    = true;
    }

    if (!meter.finish()) {
        return detail::cancelledResult();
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
    result.ok      = true;
    result.changed = true;
    return result;
}

OperationResult deleteTriangles(vn::models::Model& model, std::span<const TriangleRef> triangles)
{
    return deleteTriangles(model, triangles, vn::progress::ProgressRange{});
}

} // namespace meshstudio::kit
