#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_set>
#include <utility>
#include <vector>

#include <vine/Colorf.hpp>
#include <vine/Ptr.hpp>
#include <vine/brep/Assembly.hpp>
#include <vine/brep/Body.hpp>
#include <vine/brep/Part.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/brep/Topology.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/MaterialBinding.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/SceneBuild.hpp>
#include <vine/graphics/StateNode.hpp>
#include <vine/models/Model.hpp>

#include "BrepElements.hpp"

namespace brepstudio
{

/**
 * @brief BrepStudio's scene construction for one tessellated assembly revision.
 *
 * @details
 * - Partitioning mirrors the generic face/edge display policy: face entries go to the opaque main scene and line
 *   entries go to the forward-only transparent edge scene, both converted by `graphics::sceneFromModel()` from
 *   filtered model values that share the source node table transforms and entry mesh buffers.
 * - Placements record `(node, entry, kind)` per built geometry leaf and feed `BrepDisplayMap`, which adds the source
 *   element addresses (occurrence path, `PartId`/`BodyId`, kind, `ElementId`) through the assembly topology sidecar.
 * - The class owns scene roots, node tables, placements and the display map only; installing roots into the view,
 *   lighting, selection/highlight and document state stay with `BrepRenderView`.
 */
class BrepScene {
  public:
    /// Polygon offset pushing faces away from the viewer (reverse-Z: negative) so B-rep edges win coincident depth.
    inline static constexpr vn::graphics::PolygonOffset kFaceDepthOffset{ -1.0F, -2.0F };
    /// Edge depth policy in the split scene: test against faces, never write depth, accept equal depth.
    inline static constexpr vn::graphics::DepthState kEdgeDepthState{ true, false, vn::graphics::CompareOp::LessEqual };
    /// Width of B-rep edge lines in the transparent edge scene, in framebuffer pixels (device-clamped).
    inline static constexpr float kEdgeLineWidth = 1.5F;

    BrepScene() = default;

    /**
     * @brief Builds the scene tables and roots for one source + projection pair.
     *
     * @param assembly Source assembly snapshot paired with @p display.
     * @param display  Tessellated assembly projection to draw.
     */
    void build(vn::sptr<const vn::brep::Assembly> assembly,
               vn::sptr<const vn::brep::TessellatedAssembly> display);

    /// Drops roots, tables, placements and display map; base materials are kept for reuse.
    void clear();

    /// @return True when at least one scene root was built.
    [[nodiscard]] bool hasRoots() const noexcept
    {
        return main_root_ != nullptr || edge_root_ != nullptr;
    }

    /// @return True when face and edge entries live in separate roots/scenes.
    [[nodiscard]] bool splitEdgeScene() const noexcept
    {
        return split_edge_scene_;
    }

    /// @return Main scene root (opaque faces, or the only root for a one-kind model).
    [[nodiscard]] const vn::sptr<vn::graphics::Node>& mainRoot() const noexcept
    {
        return main_root_;
    }

    /// @return Forward-only edge root when @ref splitEdgeScene() is true; otherwise the main edge root or null.
    [[nodiscard]] const vn::sptr<vn::graphics::Node>& edgeRoot() const noexcept
    {
        return edge_root_;
    }

    /// @return Model node index -> face scene node.
    [[nodiscard]] std::span<const vn::sptr<vn::graphics::Node>> faceNodes() const noexcept
    {
        return face_nodes_;
    }

    /// @return Model node index -> edge scene node.
    [[nodiscard]] std::span<const vn::sptr<vn::graphics::Node>> edgeNodes() const noexcept
    {
        return edge_nodes_;
    }

    /// @return Scene nodes of every model node keyed by raw pointer, used to stop node-leaf collection.
    [[nodiscard]] const std::unordered_set<const vn::graphics::Node*>& modelNodes() const noexcept
    {
        return model_nodes_;
    }

    /// @return Current display map (placements and source element addresses).
    [[nodiscard]] const BrepDisplayMap& displayMap() const noexcept
    {
        return display_map_;
    }

    /// @return Number of model node slots in the scene tables.
    [[nodiscard]] std::size_t nodeCount() const noexcept
    {
        return face_nodes_.size();
    }

    /**
     * @brief Answers whether @p index has at least one scene node.
     *
     * @param index Model node index.
     * @return true when the node draws faces or edges.
     */
    [[nodiscard]] bool hasNode(std::uint32_t index) const noexcept;

    /**
     * @brief Applies one node's visibility to both scene trees that hold it.
     *
     * @param index   Model node index.
     * @param visible false hides the node subtree.
     */
    void setNodeVisible(std::uint32_t index, bool visible);

    /**
     * @brief Returns the scene node the camera should frame for @p index.
     *
     * @param index Model node index.
     * @return Face scene node when present, else edge scene node, else empty.
     */
    [[nodiscard]] vn::sptr<vn::graphics::Node> nodeForFrame(std::uint32_t index) const;

  private:
    struct Partition {
        vn::graphics::SceneBuild    build;
        std::vector<std::uint32_t>  subentry_to_original;
    };

    /// Ensures the shared face and edge base materials exist.
    void ensureMaterials();

    /// Applies @p shared to every material-less geometry leaf under @p node.
    static void applyDefaultMaterials(vn::graphics::Node& node, const vn::sptr<vn::graphics::Material>& shared);

    /// Partitions the model's entries into face or edge entries and builds scene leaves.
    static Partition buildPartition(const vn::models::Model& model, bool want_edges);

    vn::sptr<vn::graphics::Node>              main_root_;
    vn::sptr<vn::graphics::Node>              edge_root_;
    bool                                      split_edge_scene_{ false };
    std::vector<vn::sptr<vn::graphics::Node>> face_nodes_;
    std::vector<vn::sptr<vn::graphics::Node>> edge_nodes_;
    std::unordered_set<const vn::graphics::Node*> model_nodes_;
    BrepDisplayMap                            display_map_;
    vn::sptr<vn::graphics::Material>          face_material_;
    vn::sptr<vn::graphics::Material>          edge_material_;
};

inline void BrepScene::ensureMaterials()
{
    if (face_material_ == nullptr) {
        face_material_ = vn::make_shared<vn::graphics::Material>();
        face_material_->setBaseColor(vn::Colorf(0.72f, 0.74f, 0.78f, 1.0f));
        face_material_->setRoughness(0.2f);
    }
    if (edge_material_ == nullptr) {
        edge_material_ = vn::make_shared<vn::graphics::Material>();
        edge_material_->setBaseColor(vn::Colorf(0.10f, 0.11f, 0.13f, 1.0f));
        edge_material_->setRoughness(0.5f);
    }
}

inline void BrepScene::applyDefaultMaterials(vn::graphics::Node& node, const vn::sptr<vn::graphics::Material>& shared)
{
    if (auto* geometry = dynamic_cast<vn::graphics::Geometry*>(&node)) {
        if (geometry->material().empty()) {
            geometry->setMaterial(vn::graphics::MaterialBinding(shared));
        }
        return;
    }
    if (auto* group = dynamic_cast<vn::graphics::Group*>(&node)) {
        for (const auto& child : group->children()) {
            if (child != nullptr) {
                applyDefaultMaterials(*child, shared);
            }
        }
    }
}

inline BrepScene::Partition BrepScene::buildPartition(const vn::models::Model& model, const bool want_edges)
{
    Partition partition;
    if (model.nodes().empty() || model.root() >= model.nodes().size()) {
        return partition;
    }

    vn::models::Model subset;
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
        partition.subentry_to_original.push_back(static_cast<std::uint32_t>(entry_index));
        entries.push_back(entry);
    }
    if (entries.empty()) {
        return partition;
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
    partition.build = vn::graphics::sceneFromModel(subset);
    return partition;
}

inline void BrepScene::clear()
{
    main_root_.reset();
    edge_root_.reset();
    split_edge_scene_ = false;
    face_nodes_.clear();
    edge_nodes_.clear();
    model_nodes_.clear();
    display_map_ = BrepDisplayMap{};
}

inline void BrepScene::build(vn::sptr<const vn::brep::Assembly> assembly,
                             vn::sptr<const vn::brep::TessellatedAssembly> display)
{
    clear();
    if (display == nullptr || display->model == nullptr || display->topology == nullptr) {
        return;
    }
    const vn::models::Model& model = *display->model;

    Partition faces = buildPartition(model, false);
    Partition edges = buildPartition(model, true);

    const vn::graphics::SceneBuild& face_build = faces.build;
    const vn::graphics::SceneBuild& edge_build = edges.build;
    std::vector<BrepDisplayPlacement> placements;
    const auto collect_placements = [&](const Partition& partition, const vn::graphics::SceneBuild& build,
                                        ElementKind kind) {
        if (build.root == nullptr) {
            return;
        }
        std::vector<vn::sptr<vn::graphics::Geometry>> leaves;
        const auto collect = [&](auto&& self, const vn::sptr<vn::graphics::Node>& node) -> void {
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
        collect(collect, build.root);
        const std::size_t row_count = std::min(leaves.size(), build.leaf_entries.size());
        for (std::size_t row = 0u; row < row_count; ++row) {
            const vn::graphics::SceneBuild::LeafEntry& leaf = build.leaf_entries[row];
            if (leaf.entry >= partition.subentry_to_original.size()) {
                continue;
            }
            BrepDisplayPlacement placement;
            placement.geometry = leaves[row];
            placement.node     = leaf.node;
            placement.entry    = partition.subentry_to_original[leaf.entry];
            placement.kind     = kind;
            placements.push_back(std::move(placement));
        }
    };
    collect_placements(faces, face_build, ElementKind::Face);
    collect_placements(edges, edge_build, ElementKind::Edge);

    display_map_.build(std::move(assembly), display->topology, std::move(placements));

    if (face_build.root == nullptr && edge_build.root == nullptr) {
        return;
    }
    ensureMaterials();
    if (face_build.root != nullptr) {
        applyDefaultMaterials(*face_build.root, face_material_);
    }
    if (edge_build.root != nullptr) {
        applyDefaultMaterials(*edge_build.root, edge_material_);
    }

    face_nodes_.assign(model.nodes().size(), vn::sptr<vn::graphics::Node>{});
    for (std::size_t index = 0u; index < face_build.nodes.size() && index < face_nodes_.size(); ++index) {
        face_nodes_[index] = face_build.nodes[index];
    }
    edge_nodes_.assign(model.nodes().size(), vn::sptr<vn::graphics::Node>{});
    for (std::size_t index = 0u; index < edge_build.nodes.size() && index < edge_nodes_.size(); ++index) {
        edge_nodes_[index] = edge_build.nodes[index];
    }
    for (const auto& node : face_nodes_) {
        if (node != nullptr) {
            model_nodes_.insert(node.get());
        }
    }
    for (const auto& node : edge_nodes_) {
        if (node != nullptr) {
            model_nodes_.insert(node.get());
        }
    }

    const bool split = face_build.root != nullptr && edge_build.root != nullptr;
    vn::sptr<vn::graphics::Node> edge_root = edge_build.root;
    if (edge_build.root != nullptr) {
        auto edge_state = vn::make_shared<vn::graphics::StateNode>();
        if (split) {
            edge_state->setDepth(kEdgeDepthState);
        }
        edge_state->setLineWidth(kEdgeLineWidth);
        edge_state->addChild(edge_build.root);
        edge_root = edge_state;
    }
    vn::sptr<vn::graphics::Node> main_root = face_build.root;
    if (split) {
        auto face_state = vn::make_shared<vn::graphics::StateNode>();
        face_state->setPolygonOffset(kFaceDepthOffset);
        face_state->addChild(face_build.root);
        main_root = face_state;
    }
    else if (main_root == nullptr) {
        main_root = edge_root;
    }

    split_edge_scene_ = split;
    edge_root_        = std::move(edge_root);
    main_root_        = std::move(main_root);
}

inline bool BrepScene::hasNode(const std::uint32_t index) const noexcept
{
    return (index < face_nodes_.size() && face_nodes_[index] != nullptr) ||
           (index < edge_nodes_.size() && edge_nodes_[index] != nullptr);
}

inline void BrepScene::setNodeVisible(const std::uint32_t index, const bool visible)
{
    if (index < face_nodes_.size() && face_nodes_[index] != nullptr) {
        face_nodes_[index]->setVisible(visible);
    }
    if (index < edge_nodes_.size() && edge_nodes_[index] != nullptr) {
        edge_nodes_[index]->setVisible(visible);
    }
}

inline vn::sptr<vn::graphics::Node> BrepScene::nodeForFrame(const std::uint32_t index) const
{
    if (index < face_nodes_.size() && face_nodes_[index] != nullptr) {
        return face_nodes_[index];
    }
    if (index < edge_nodes_.size()) {
        return edge_nodes_[index];
    }
    return {};
}

} // namespace brepstudio
