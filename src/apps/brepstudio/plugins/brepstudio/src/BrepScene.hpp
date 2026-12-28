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
#include <vine/graphics/Material.hpp>
#include <vine/graphics/MaterialBinding.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/SceneBuild.hpp>
#include <vine/graphics/StateNode.hpp>
#include <vine/models/Model.hpp>

#include "BrepDisplayMap.hpp"
#include "BrepDisplayMode.hpp"

namespace brepstudio
{

/**
 * @brief BrepStudio's scene construction for one tessellated assembly revision.
 *
 * @details
 * - Partitioning mirrors the generic face/edge display policy: face entries go to the opaque main scene and line
 *   entries go to the forward-only transparent edge scene, both converted by `graphics::sceneFromModel(model,
 *   included_entries)` over the one source model, sharing its node table transforms and entry mesh buffers without
 *   copying the model or cloning its node structure.
 * - Placements record `(node, entry, kind)` per built geometry leaf and feed `BrepDisplayMap`, which adds the source
 *   element addresses (occurrence path, `PartId`/`BodyId`, kind, `ElementId`) through the assembly topology sidecar.
 * - The class owns scene roots, node tables, placements and the display map only; installing roots into the view,
 *   lighting, selection/highlight and document state stay with `BrepRenderView`. `build()` takes the view's display
 *   mode and `setDisplayMode()` switches the visibility of the built face and edge roots without rebuilding either
 *   scene or changing the display map.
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
     * @brief Builds the scene tables and roots for one source + projection pair in @p display_mode.
     *
     * @param assembly     Source assembly snapshot paired with @p display.
     * @param display      Tessellated assembly projection to draw.
     * @param display_mode View display mode applied to the built roots before returning.
     */
    void build(vn::sptr<const vn::brep::Assembly> assembly,
               vn::sptr<const vn::brep::TessellatedAssembly> display,
               BrepDisplayMode display_mode = kBrepDefaultDisplayMode);

    /// Drops roots, tables, placements and display map; base materials are kept for reuse.
    void clear();

    /**
     * @brief Applies a view display mode to the built scene roots.
     *
     * @details
     * - `Edge` hides the face root, `Face` hides the edge root and `EdgeAndFace` shows both. The scene roots, meshes
     *   and display map are not rebuilt, so switching the mode only changes the visibility gate the renderer and
     *   picker already read.
     * - A projection without one kind leaves that root absent; hiding the only root leaves that mode empty.
     *
     * @param mode Display mode to apply.
     */
    void setDisplayMode(BrepDisplayMode mode);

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
     * @return true when the node draws faces or edges, regardless of current display mode or visibility flags.
     */
    [[nodiscard]] bool hasNode(std::uint32_t index) const noexcept;

    /**
     * @brief Answers whether @p index draws a geometry kind the current display mode shows.
     *
     * @details
     * - Used by occurrence visibility/selection so a node with only hidden kinds (for example an edge-less projection
     *   in `Edge` mode) is treated like a hidden occurrence.
     *
     * @param index Model node index.
     * @return true when a face or edge node exists under a visible display-mode root.
     */
    [[nodiscard]] bool hasVisibleNode(std::uint32_t index) const noexcept;

    /**
     * @brief Applies one node's visibility to both scene trees that hold it.
     *
     * @param index   Model node index.
     * @param visible false hides the node subtree.
     */
    void setNodeVisible(std::uint32_t index, bool visible);

    /**
     * @brief Returns the visible scene node the camera should frame for @p index.
     *
     * @param index Model node index.
     * @return A face or edge scene node shown by the current display mode, else empty.
     */
    [[nodiscard]] vn::sptr<vn::graphics::Node> nodeForFrame(std::uint32_t index) const;

  private:
    /// Ensures the shared face and edge base materials exist.
    void ensureMaterials();

    /// Applies @p shared to every material-less geometry leaf in @p leaves.
    static void applyDefaultMaterials(std::span<const vn::sptr<vn::graphics::Geometry>> leaves,
                                      const vn::sptr<vn::graphics::Material>& shared);

    /// Root installed as the view's content scene: the face root when present, otherwise the edge root.
    vn::sptr<vn::graphics::Node>              main_root_;
    /// Face-only root (polygon-offset state when split), or null when no face entries exist.
    vn::sptr<vn::graphics::Node>              face_root_;
    /// Edge root (line state, depth-tested when split), or null when no edge entries exist.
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

inline void BrepScene::applyDefaultMaterials(const std::span<const vn::sptr<vn::graphics::Geometry>> leaves,
                                             const vn::sptr<vn::graphics::Material>& shared)
{
    for (const vn::sptr<vn::graphics::Geometry>& geometry : leaves) {
        if (geometry != nullptr && geometry->material().empty()) {
            geometry->setMaterial(vn::graphics::MaterialBinding(shared));
        }
    }
}

inline void BrepScene::clear()
{
    main_root_.reset();
    face_root_.reset();
    edge_root_.reset();
    split_edge_scene_ = false;
    face_nodes_.clear();
    edge_nodes_.clear();
    model_nodes_.clear();
    display_map_ = BrepDisplayMap{};
}

inline void BrepScene::setDisplayMode(const BrepDisplayMode mode)
{
    const BrepDisplayKinds kinds = brepDisplayKinds(mode);
    if (face_root_ != nullptr) {
        face_root_->setVisible(kinds.faces);
    }
    if (edge_root_ != nullptr) {
        edge_root_->setVisible(kinds.edges);
    }
}

inline void BrepScene::build(vn::sptr<const vn::brep::Assembly> assembly,
                             vn::sptr<const vn::brep::TessellatedAssembly> display,
                             const BrepDisplayMode display_mode)
{
    clear();
    if (display == nullptr || display->model == nullptr || display->topology == nullptr) {
        return;
    }
    const vn::models::Model& model = *display->model;

    std::vector<std::uint32_t> face_entries;
    std::vector<std::uint32_t> edge_entries;
    face_entries.reserve(model.meshes().size());
    edge_entries.reserve(model.meshes().size());
    for (std::size_t entry_index = 0u; entry_index < model.meshes().size(); ++entry_index) {
        const vn::models::Model::Entry& entry = model.meshes()[entry_index];
        if (entry.mesh == nullptr) {
            continue;
        }
        if (entry.mesh->shapeType() == vn::models::ShapeType::LineMesh) {
            edge_entries.push_back(static_cast<std::uint32_t>(entry_index));
        }
        else {
            face_entries.push_back(static_cast<std::uint32_t>(entry_index));
        }
    }

    const vn::graphics::SceneBuild face_build =
      face_entries.empty() ? vn::graphics::SceneBuild{} : vn::graphics::sceneFromModel(model, face_entries);
    const vn::graphics::SceneBuild edge_build =
      edge_entries.empty() ? vn::graphics::SceneBuild{} : vn::graphics::sceneFromModel(model, edge_entries);

    std::vector<BrepDisplayPlacement> placements;
    const auto collect_placements = [&](const vn::graphics::SceneBuild& build, ElementKind kind) {
        if (build.root == nullptr) {
            return;
        }
        const std::size_t row_count = std::min(build.leaves.size(), build.leaf_entries.size());
        placements.reserve(placements.size() + row_count);
        for (std::size_t row = 0u; row < row_count; ++row) {
            const vn::graphics::SceneBuild::LeafEntry& leaf = build.leaf_entries[row];
            BrepDisplayPlacement                       placement;
            placement.geometry = build.leaves[row];
            placement.node     = leaf.node;
            placement.entry    = leaf.entry;
            placement.kind     = kind;
            placements.push_back(std::move(placement));
        }
    };
    collect_placements(face_build, ElementKind::Face);
    collect_placements(edge_build, ElementKind::Edge);

    display_map_.build(std::move(assembly), display->topology, std::move(placements));

    if (face_build.root == nullptr && edge_build.root == nullptr) {
        return;
    }
    ensureMaterials();
    applyDefaultMaterials(face_build.leaves, face_material_);
    applyDefaultMaterials(edge_build.leaves, edge_material_);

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
    vn::sptr<vn::graphics::Node> face_root = face_build.root;
    if (split) {
        auto face_state = vn::make_shared<vn::graphics::StateNode>();
        face_state->setPolygonOffset(kFaceDepthOffset);
        face_state->addChild(face_build.root);
        face_root = face_state;
    }
    vn::sptr<vn::graphics::Node> main_root = face_root;
    if (main_root == nullptr) {
        main_root = edge_root;
    }

    split_edge_scene_ = split;
    face_root_        = std::move(face_root);
    edge_root_        = std::move(edge_root);
    main_root_        = std::move(main_root);
    setDisplayMode(display_mode);
}

inline bool BrepScene::hasNode(const std::uint32_t index) const noexcept
{
    return (index < face_nodes_.size() && face_nodes_[index] != nullptr) ||
           (index < edge_nodes_.size() && edge_nodes_[index] != nullptr);
}

inline bool BrepScene::hasVisibleNode(const std::uint32_t index) const noexcept
{
    const bool show_faces = face_root_ != nullptr && face_root_->isVisible();
    const bool show_edges = edge_root_ != nullptr && edge_root_->isVisible();
    return (show_faces && index < face_nodes_.size() && face_nodes_[index] != nullptr) ||
           (show_edges && index < edge_nodes_.size() && edge_nodes_[index] != nullptr);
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
    if (face_root_ != nullptr && face_root_->isVisible() && index < face_nodes_.size() &&
        face_nodes_[index] != nullptr) {
        return face_nodes_[index];
    }
    if (edge_root_ != nullptr && edge_root_->isVisible() && index < edge_nodes_.size() &&
        edge_nodes_[index] != nullptr) {
        return edge_nodes_[index];
    }
    return {};
}

/**
 * @brief Reports whether @p leaf is effectively visible in @p scene.
 *
 * @param leaf  Geometry leaf.
 * @param scene Scene the leaf is drawn in.
 * @return true when the scene's root paths and visibility gates let the leaf draw and pick.
 */
[[nodiscard]] inline bool brepPlacementVisible(const vn::graphics::Geometry* leaf, const vn::graphics::Scene& scene)
{
    if (leaf == nullptr || !scene.isVisible()) {
        return false;
    }
    const vn::sptr<vn::graphics::Node> root = scene.root();
    if (root == nullptr || root->parent() != nullptr) {
        return false;
    }
    const vn::graphics::Node* current = leaf;
    while (current != nullptr) {
        if (!current->isVisible()) {
            return false;
        }
        if (current == root.get()) {
            return true;
        }
        current = current->parent();
    }
    return false;
}

} // namespace brepstudio
