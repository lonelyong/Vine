#pragma once

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/SceneBuild.hpp>
#include <vine/models/Model.hpp>

#include "ModelElements.hpp"

namespace meshstudio
{

/**
 * @brief The two scenes one model document displays, plus the placement rows that address their leaves.
 *
 * @details
 * - `faces` holds every triangle-bearing entry of the model; `edges` holds every `LineMesh` entry. Both are built by
 *   `graphics::sceneFromModel()` from a filtered model value sharing the source nodes' transforms and the source
 *   entries' mesh buffers, so the two scenes share bytes and keep the one conversion rule.
 * - A product puts `faces.root` in its opaque content scene and `edges.root` in the forward-only transparent scene
 *   so face placements cast shadows and edge placements do not. Placements record the original `(node, entry)` row and
 *   the element kind for each geometry leaf, in face-then-edge leaf order.
 */
struct ModelDisplay {
    /// Scene tree of the face entries (opaque content scene).
    vn::graphics::SceneBuild faces;
    /// Scene tree of the line/edge entries (forward-only transparent scene); empty when the model has no line entries.
    vn::graphics::SceneBuild edges;
    /// One placement per built geometry leaf, face placements first then edge placements.
    std::vector<ElementPlacement> placements;

    /// @return True when the model produced at least one edge placement.
    [[nodiscard]] bool hasEdges() const noexcept
    {
        return !edges.leaf_entries.empty();
    }
};

/**
 * @brief Partitions a model's entries into the opaque face scene and the forward-only edge scene.
 *
 * @details
 * - The model stays untouched: each scene is converted from a light model value with the same node table (entry
 *   references filtered and remapped) and the same shared `sptr<Mesh>`/`sptr<Material>` entries. No vertex or index
 *   buffer is copied, and `sceneFromModel()` remains the one model-to-scene conversion.
 * - `SceneBuild::leaf_entries` rows are matched to the built leaves by creation order; each row's sub-entry index is
 *   mapped back to the original model entry, so a placement carries the model's own `(node, entry)` address.
 * - A model with no line entries produces an empty `edges` build and leaves the face scene identical to
 *   `sceneFromModel(model)`.
 *
 * @param model Model to convert; borrowed and not modified.
 * @return The face and edge scene builds plus the placement rows.
 */
inline ModelDisplay buildModelDisplay(const vn::models::Model& model)
{
    ModelDisplay display;
    if (model.nodes().empty() || model.root() >= model.nodes().size()) {
        return display;
    }

    const auto build_partition = [&](bool want_edges) -> std::pair<vn::models::Model, std::vector<std::uint32_t>> {
        vn::models::Model           subset;
        std::vector<std::uint32_t>  subentry_to_original;

        std::vector<std::uint32_t> original_to_sub(model.meshes().size(), 0xFFFFFFFFu);
        std::vector<vn::models::Model::Entry> entries;
        entries.reserve(model.meshes().size());
        for (std::size_t entry_index = 0u; entry_index < model.meshes().size(); ++entry_index) {
            const vn::models::Model::Entry& entry = model.meshes()[entry_index];
            if (entry.mesh == nullptr) {
                continue;
            }
            const bool is_line = entry.mesh->shapeType() == vn::models::ShapeType::LineMesh;
            if (is_line != want_edges) {
                continue;
            }
            original_to_sub[entry_index] = static_cast<std::uint32_t>(entries.size());
            subentry_to_original.push_back(static_cast<std::uint32_t>(entry_index));
            entries.push_back(entry);
        }

        std::vector<vn::models::Model::Node> nodes = model.nodes();
        for (vn::models::Model::Node& node : nodes) {
            std::vector<std::uint32_t> filtered;
            filtered.reserve(node.meshes.size());
            for (const std::uint32_t entry_index : node.meshes) {
                if (entry_index < original_to_sub.size() && original_to_sub[entry_index] != 0xFFFFFFFFu) {
                    filtered.push_back(original_to_sub[entry_index]);
                }
            }
            node.meshes = std::move(filtered);
        }
        subset.setRoot(model.root());
        subset.setNodes(std::move(nodes));
        subset.setMeshes(std::move(entries));
        return { std::move(subset), std::move(subentry_to_original) };
    };

    const auto append_partition = [&](bool want_edges, vn::graphics::SceneBuild& scene, ElementKind kind) {
        auto [subset, mapping] = build_partition(want_edges);
        if (mapping.empty()) {
            return;
        }
        scene = vn::graphics::sceneFromModel(subset);
        if (scene.root == nullptr) {
            return;
        }

        std::vector<vn::sptr<vn::graphics::Geometry>> leaves;
        const auto collect_owned = [&](auto&& self, const vn::sptr<vn::graphics::Node>& node) -> void {
            if (const auto geometry = vn::dynamic_pointer_cast<vn::graphics::Geometry>(node); geometry != nullptr) {
                leaves.push_back(geometry);
                return;
            }
            if (const auto* group = dynamic_cast<const vn::graphics::Group*>(node.get())) {
                for (const auto& child : group->children()) {
                    if (child != nullptr) {
                        self(self, child);
                    }
                }
            }
        };
        collect_owned(collect_owned, scene.root);

        const std::size_t row_count = std::min(leaves.size(), scene.leaf_entries.size());
        for (std::size_t row = 0u; row < row_count; ++row) {
            const vn::graphics::SceneBuild::LeafEntry& leaf_row = scene.leaf_entries[row];
            if (leaf_row.entry >= mapping.size()) {
                continue;
            }
            ElementPlacement placement;
            placement.geometry = leaves[row];
            placement.node     = leaf_row.node;
            placement.entry    = mapping[leaf_row.entry];
            placement.kind     = kind;
            display.placements.push_back(std::move(placement));
        }
    };

    append_partition(false, display.faces, ElementKind::Face);
    append_partition(true, display.edges, ElementKind::Edge);
    return display;
}

} // namespace meshstudio
