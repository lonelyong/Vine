#include "BrepScenePartition.hpp"

#include <algorithm>
#include <unordered_map>
#include <utility>
#include <vector>

#include <vine/Colorf.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/MaterialBinding.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/SceneBuild.hpp>
#include <vine/models/Model.hpp>

namespace brepstudio
{

void BrepScenePartition::setNodeVisible(const std::uint32_t index, const bool visible)
{
    if (index < nodes_.size() && nodes_[index] != nullptr) {
        nodes_[index]->setVisible(visible);
    }
}

vn::sptr<vn::graphics::Node> BrepScenePartition::nodeForFrame(const std::uint32_t index) const
{
    if (!isVisible() || index >= nodes_.size()) {
        return {};
    }
    return nodes_[index];
}

void BrepScenePartition::ensureBaseMaterial(const vn::Colorf& color, const float roughness)
{
    if (base_material_ != nullptr) {
        return;
    }
    base_material_ = vn::make_shared<vn::graphics::Material>();
    base_material_->setBaseColor(color);
    base_material_->setRoughness(roughness);
}

void BrepScenePartition::clearScene()
{
    root_.reset();
    has_entries_ = false;
    nodes_.clear();
    leaves_.clear();
}

void BrepScenePartition::applyDefaultMaterial(const std::span<const vn::sptr<vn::graphics::Geometry>> leaves) const
{
    for (const vn::sptr<vn::graphics::Geometry>& geometry : leaves) {
        if (geometry != nullptr && geometry->material().empty()) {
            geometry->setMaterial(vn::graphics::MaterialBinding(base_material_));
        }
    }
}

ElementKind BrepScenePartition::entryKind(const vn::models::Model::Entry& entry) noexcept
{
    return entry.mesh->shapeType() == vn::models::ShapeType::LineMesh ? ElementKind::Edge : ElementKind::Face;
}

bool BrepScenePartition::adoptBuild(const vn::models::Model& model, const vn::graphics::SceneBuild& build, const bool has_entries)
{
    has_entries_ = has_entries;
    nodes_.assign(model.nodes().size(), vn::sptr<vn::graphics::Node>{});
    for (std::size_t index = 0u; index < build.nodes.size() && index < nodes_.size(); ++index) {
        nodes_[index] = build.nodes[index];
    }
    leaves_.assign(model.nodes().size(), {});
    if (build.root == nullptr) {
        return false;
    }

    bool                                            has_source_materials = false;
    const std::span<const vn::models::Model::Entry> entries              = model.meshes();
    const std::size_t                               row_count            = std::min(build.leaves.size(), build.leaf_entries.size());
    for (std::size_t row = 0u; row < row_count; ++row) {
        const vn::graphics::SceneBuild::LeafEntry& leaf = build.leaf_entries[row];
        if (leaf.node >= leaves_.size() || leaf.entry >= entries.size()) {
            continue;
        }
        const vn::models::Model::Entry& entry = entries[leaf.entry];
        has_source_materials                  = has_source_materials || entry.material != nullptr;
        leaves_[leaf.node].push_back(NodeLeaf{ entry.mesh, entry.material, leaf.entry, build.leaves[row] });
    }
    return has_source_materials;
}

const std::vector<BrepScenePartition::NodeLeaf>& BrepScenePartition::plannedRow(const std::size_t node, const Plan& plan) const noexcept
{
    return plan.reused[node] != 0u ? leaves_[node] : plan.leaves[node];
}

bool BrepScenePartition::plan(const vn::models::Model& model, Plan& plan) const
{
    if (leaves_.size() != model.nodes().size()) {
        return false;
    }
    plan.leaves.assign(model.nodes().size(), {});
    plan.reused.assign(model.nodes().size(), 0u);
    plan.missing.clear();
    for (std::size_t node_index = 0u; node_index < model.nodes().size(); ++node_index) {
        const vn::models::Model::Node& node               = model.nodes()[node_index];
        const std::vector<NodeLeaf>&   old_node           = leaves_[node_index];
        bool                           same_source_order  = true;
        bool                           same_entry_indices = true;
        std::size_t                    old_cursor         = 0u;
        for (const std::uint32_t entry_index : node.meshes) {
            if (entry_index >= model.meshes().size()) {
                return false;
            }
            const vn::models::Model::Entry& entry = model.meshes()[entry_index];
            if (entry.mesh == nullptr || entryKind(entry) != kind_) {
                continue;
            }
            // THE ENTRY INDEX IS PART OF THE RETAINED ROW, not just an identity detail: inserting or removing chunks
            // in an earlier body shifts every later body's absolute model entry indices while its chunk mesh pointers
            // stay identical (`TessellationCache` reuses unchanged bodies). A source-identity-only match would keep
            // the old index here, and `BrepDisplayMap` would then resolve the placement against the wrong entry (or
            // no body at all).
            if (old_cursor >= old_node.size() || old_node[old_cursor].mesh.get() != entry.mesh.get() ||
                old_node[old_cursor].material.get() != entry.material.get() ||
                old_node[old_cursor].geometry == nullptr)
            {
                same_source_order = false;
                break;
            }
            if (old_node[old_cursor].entry != entry_index) {
                same_entry_indices = false;
            }
            ++old_cursor;
        }
        if (same_source_order && old_cursor == old_node.size()) {
            if (same_entry_indices) {
                plan.reused[node_index] = 1u;
                continue;
            }
            // Reindex-only change: every source identity and its order still match, so retain every Geometry leaf
            // and copy its row with the current entry index. This avoids the hash-indexed changed-node path and its
            // per-node allocations when an earlier body's chunk change shifts many later occurrences.
            std::vector<NodeLeaf>& target = plan.leaves[node_index];
            target.reserve(old_node.size());
            std::size_t cursor = 0u;
            for (const std::uint32_t entry_index : node.meshes) {
                const vn::models::Model::Entry& entry = model.meshes()[entry_index];
                if (entry.mesh == nullptr || entryKind(entry) != kind_) {
                    continue;
                }
                NodeLeaf leaf = old_node[cursor++];
                leaf.entry    = entry_index;
                target.push_back(std::move(leaf));
            }
            continue;
        }

        // Index the old row by source identity once so a multi-chunk node reconciles in O(old + new) instead of
        // scanning the whole old row for every new chunk. The chains keep the old order for repeated placements.
        const std::size_t                                                             no_old = old_node.size();
        std::vector<std::size_t>                                                      next_old(old_node.size(), no_old);
        std::unordered_map<NodeLeaf::SourceKey, std::size_t, NodeLeaf::SourceKeyHash> heads;
        if (!old_node.empty()) {
            heads.reserve(old_node.size());
            for (std::size_t reverse = old_node.size(); reverse > 0u; --reverse) {
                const std::size_t old_index = reverse - 1u;
                const NodeLeaf&   leaf      = old_node[old_index];
                if (leaf.geometry == nullptr || leaf.mesh == nullptr) {
                    continue;
                }
                const auto [found, inserted] = heads.emplace(leaf.sourceKey(), old_index);
                if (!inserted) {
                    next_old[old_index] = found->second;
                    found->second       = old_index;
                }
            }
        }
        std::vector<NodeLeaf>& target = plan.leaves[node_index];
        target.reserve(node.meshes.size());
        for (const std::uint32_t entry_index : node.meshes) {
            if (entry_index >= model.meshes().size()) {
                return false;
            }
            const vn::models::Model::Entry& entry = model.meshes()[entry_index];
            if (entry.mesh == nullptr || entryKind(entry) != kind_) {
                continue;
            }
            vn::sptr<vn::graphics::Geometry> reused;
            const auto                       found = heads.find(NodeLeaf::SourceKey{ entry.mesh.get(), entry.material.get() });
            if (found != heads.end()) {
                const std::size_t old_index = found->second;
                reused                      = old_node[old_index].geometry;
                if (next_old[old_index] < no_old) {
                    found->second = next_old[old_index];
                }
                else {
                    heads.erase(found);
                }
            }
            NodeLeaf leaf;
            leaf.mesh     = entry.mesh;
            leaf.material = entry.material;
            leaf.entry    = entry_index;
            leaf.geometry = reused;
            if (reused == nullptr) {
                plan.missing.push_back(MissingPlacement{ static_cast<std::uint32_t>(node_index), target.size(), entry_index });
            }
            target.push_back(std::move(leaf));
        }
    }
    return true;
}

bool BrepScenePartition::missingHasSourceMaterial(const vn::models::Model& model, const Plan& plan) const noexcept
{
    for (const MissingPlacement& slot : plan.missing) {
        if (model.meshes()[slot.entry].material != nullptr) {
            return true;
        }
    }
    return false;
}

BrepScenePartition::MaterialBindings BrepScenePartition::collectMaterialBindings() const
{
    MaterialBindings bindings;
    for (const std::vector<NodeLeaf>& row : leaves_) {
        for (const NodeLeaf& leaf : row) {
            if (leaf.material == nullptr || leaf.geometry == nullptr) {
                continue;
            }
            vn::graphics::MaterialBinding binding = leaf.geometry->material();
            if (!binding.empty()) {
                bindings.emplace(leaf.material.get(), std::move(binding));
            }
        }
    }
    return bindings;
}

bool BrepScenePartition::convertMissing(const vn::models::Model& model, Plan& plan, const MaterialBindings& bindings)
{
    if (plan.missing.empty()) {
        return true;
    }
    vn::models::Model                                synthetic;
    std::vector<vn::models::Model::Node>             nodes(1u);
    std::vector<vn::models::Model::Entry>            entries;
    std::unordered_map<std::uint32_t, std::uint32_t> local_by_entry;
    local_by_entry.reserve(plan.missing.size());
    entries.reserve(plan.missing.size());
    nodes.front().meshes.reserve(plan.missing.size());
    for (const MissingPlacement& slot : plan.missing) {
        const auto [found, inserted] = local_by_entry.emplace(slot.entry, static_cast<std::uint32_t>(entries.size()));
        if (inserted) {
            vn::models::Model::Entry entry = model.meshes()[slot.entry];
            if (entry.material != nullptr && bindings.contains(entry.material.get())) {
                // The retained binding is applied below; suppress a throwaway conversion of the same source material.
                entry.material.reset();
            }
            entries.push_back(std::move(entry));
        }
        nodes.front().meshes.push_back(found->second);
    }
    synthetic.setRoot(0u);
    synthetic.setNodes(std::move(nodes));
    synthetic.setMeshes(std::move(entries));

    const vn::graphics::SceneBuild converted = vn::graphics::sceneFromModel(synthetic);
    if (converted.leaves.size() != plan.missing.size()) {
        return false;
    }
    for (std::size_t index = 0u; index < plan.missing.size(); ++index) {
        const MissingPlacement&          slot = plan.missing[index];
        vn::sptr<vn::graphics::Geometry> leaf = converted.leaves[index];
        if (leaf == nullptr) {
            return false;
        }
        const vn::models::Model::Entry& entry = model.meshes()[slot.entry];
        if (entry.material != nullptr) {
            const auto found = bindings.find(entry.material.get());
            if (found != bindings.end()) {
                leaf->setMaterial(found->second);
            }
        }
        if (leaf->material().empty()) {
            leaf->setMaterial(vn::graphics::MaterialBinding(base_material_));
        }
        plan.leaves[slot.node][slot.leaf_index].geometry = std::move(leaf);
    }
    return true;
}

bool BrepScenePartition::validate(const vn::models::Model& model, const Plan& plan) const
{
    if (plan.reused.size() != model.nodes().size() || plan.leaves.size() != model.nodes().size() || nodes_.size() != model.nodes().size()) {
        return false;
    }
    for (std::size_t node_index = 0u; node_index < model.nodes().size(); ++node_index) {
        const vn::models::Model::Node&      node       = model.nodes()[node_index];
        const std::vector<NodeLeaf>&        leaves     = plannedRow(node_index, plan);
        const vn::sptr<vn::graphics::Node>& scene_node = nodes_[node_index];
        if (scene_node == nullptr) {
            if (!leaves.empty()) {
                return false;
            }
            continue;
        }
        if (vn::obj_cast<vn::graphics::Group>(scene_node.get()) == nullptr) {
            return false;
        }
        for (const NodeLeaf& leaf : leaves) {
            if (leaf.geometry == nullptr || leaf.mesh == nullptr || leaf.entry >= model.meshes().size()) {
                return false;
            }
            const vn::models::Model::Entry& entry = model.meshes()[leaf.entry];
            if (entry.mesh.get() != leaf.mesh.get() || entry.material.get() != leaf.material.get()) {
                return false;
            }
        }
        for (const std::uint32_t child : node.children) {
            if (child >= nodes_.size() || nodes_[child] == nullptr) {
                return false;
            }
        }
    }
    return true;
}

void BrepScenePartition::apply(const vn::models::Model& model, const Plan& plan)
{
    for (std::size_t node_index = 0u; node_index < model.nodes().size(); ++node_index) {
        auto* group = vn::obj_cast<vn::graphics::Group>(nodes_[node_index].get());
        if (group == nullptr) {
            continue;
        }
        const vn::models::Model::Node& node      = model.nodes()[node_index];
        const std::vector<NodeLeaf>&   leaves    = plannedRow(node_index, plan);
        bool                           unchanged = group->children().size() == leaves.size() + node.children.size();
        if (unchanged) {
            for (std::size_t index = 0u; index < leaves.size(); ++index) {
                if (group->children()[index].get() != leaves[index].geometry.get()) {
                    unchanged = false;
                    break;
                }
            }
            for (std::size_t index = 0u; unchanged && index < node.children.size(); ++index) {
                if (group->children()[leaves.size() + index].get() != nodes_[node.children[index]].get()) {
                    unchanged = false;
                }
            }
        }
        if (unchanged) {
            continue;
        }
        const std::vector<vn::sptr<vn::graphics::Node>> previous_children = group->children();
        for (const vn::sptr<vn::graphics::Node>& child : previous_children) {
            group->removeChild(child.get());
        }
        for (const NodeLeaf& leaf : leaves) {
            group->addChild(leaf.geometry);
        }
        for (const std::uint32_t child : node.children) {
            group->addChild(nodes_[child]);
        }
    }
}

void BrepScenePartition::adopt(Plan& plan)
{
    for (std::size_t node_index = 0u; node_index < plan.reused.size(); ++node_index) {
        if (plan.reused[node_index] == 0u) {
            leaves_[node_index] = std::move(plan.leaves[node_index]);
        }
    }
}

void BrepScenePartition::appendPlacements(const vn::models::Model& model, std::vector<BrepDisplayPlacement>& placements) const
{
    if (leaves_.size() != model.nodes().size()) {
        return;
    }
    std::size_t leaf_count = 0u;
    for (const std::vector<NodeLeaf>& row : leaves_) {
        leaf_count += row.size();
    }
    placements.reserve(placements.size() + leaf_count);

    std::vector<unsigned char> on_path(model.nodes().size(), 0u);
    const auto                 walk = [&](auto&& self, const std::uint32_t node_index) -> void {
        if (node_index >= model.nodes().size() || on_path[node_index] != 0u) {
            return;
        }
        on_path[node_index] = 1u;
        for (const NodeLeaf& leaf : leaves_[node_index]) {
            BrepDisplayPlacement placement;
            placement.geometry = leaf.geometry;
            placement.node     = node_index;
            placement.entry    = leaf.entry;
            placement.kind     = kind_;
            placements.push_back(std::move(placement));
        }
        for (const std::uint32_t child : model.nodes()[node_index].children) {
            self(self, child);
        }
        on_path[node_index] = 0u;
    };
    walk(walk, model.root());
}

} // namespace brepstudio
