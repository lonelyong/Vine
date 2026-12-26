#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_set>
#include <utility>
#include <vector>

#include <vine/Colorf.hpp>
#include <vine/Ptr.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/StateNode.hpp>
#include <vine/models/Model.hpp>

#include "ModelDisplay.hpp"
#include "ModelElements.hpp"

namespace meshstudio
{

/**
 * @brief One model's built display scenes: face/edge roots, model-node tables, placements and display map.
 *
 * @details
 * - `build()` partitions the model into face and edge placements (`buildModelDisplay`), applies the view's neutral
 *   face/edge base materials, wraps the split roots with the depth/line state that makes visible edges draw over
 *   coincident faces without exposing hidden edges, and builds the placement/address map.
 * - A model with both face and edge entries is split into two scenes: opaque face root and forward-only edge root.
 *   A face-only or edge-only model puts its single wrapped root in the main scene, keeping the previous draw policy.
 * - `face_nodes`/`edge_nodes` mirror `SceneBuild::nodes` by model node index; `model_nodes` records both so node
 *   highlight/leaf collection stops at another model node. The view reads these tables for selection, visibility and
 *   framing; no scene pointer is stored in the document or selection.
 * - The scene owns only scene construction: installing roots into the render view/scenes and lighting stay with the
 *   view, and the selection/highlight modules read the resulting tables.
 */
class ModelScene {
  public:
    /// Polygon offset pushing faces away from the viewer (reverse-Z: negative) so B-rep edges win coincident depth.
    inline static constexpr vn::graphics::PolygonOffset kFaceDepthOffset{ -1.0F, -2.0F };
    /// Edge depth policy in the split scene: test against faces, never write depth, accept equal depth.
    inline static constexpr vn::graphics::DepthState kEdgeDepthState{ true, false, vn::graphics::CompareOp::LessEqual };
    /// Width of the B-rep edge lines in the transparent edge scene, in framebuffer pixels (device-clamped).
    inline static constexpr float kEdgeLineWidth = 1.5F;

    ModelScene() = default;

    /**
     * @brief Builds the scene tables and roots for @p model paired with @p topology.
     *
     * @details
     * - Replaces any previous scene tables. When the model produces no drawable root, the display map is still built
     *   (empty placements) and `hasRoots()` is false.
     *
     * @param model    Model to convert; borrowed and not modified.
     * @param topology Topology map paired with the model; may be null.
     */
    void build(const vn::models::Model& model, vn::sptr<const vn::brep::TopologyMap> topology);

    /// Drops roots, node tables, placements and the display map; base materials are kept for reuse.
    void clear();

    /// @return True when at least one scene root was built.
    [[nodiscard]] bool hasRoots() const noexcept
    {
        return main_root_ != nullptr || edge_root_ != nullptr;
    }

    /// @return True when face and edge entries exist in separate scenes.
    [[nodiscard]] bool splitEdgeScene() const noexcept
    {
        return split_edge_scene_;
    }

    /// @return Main scene root (wrapped opaque faces, or the only root when a model has one kind).
    [[nodiscard]] const vn::sptr<vn::graphics::Node>& mainRoot() const noexcept
    {
        return main_root_;
    }

    /// @return Forward-only edge scene root when @ref splitEdgeScene() is true; otherwise null or the main edge root.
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

    /// @return Scene nodes of every model node (face and edge trees), keyed by raw pointer for leaf ownership tests.
    [[nodiscard]] const std::unordered_set<const vn::graphics::Node*>& modelNodes() const noexcept
    {
        return model_nodes_;
    }

    /// @return Derived placement/address map of the current scene.
    [[nodiscard]] const ElementDisplayMap& displayMap() const noexcept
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
     * @param visible false hides the node's subtree.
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
    /// Ensures the shared face and edge base materials exist.
    void ensureMaterials();
    /// Applies @p shared to every material-less geometry leaf under @p node.
    static void applyDefaultMaterials(vn::graphics::Node& node, const vn::sptr<vn::graphics::Material>& shared);

    vn::sptr<vn::graphics::Node> main_root_;
    vn::sptr<vn::graphics::Node> edge_root_;
    bool                         split_edge_scene_{ false };
    std::vector<vn::sptr<vn::graphics::Node>> face_nodes_;
    std::vector<vn::sptr<vn::graphics::Node>> edge_nodes_;
    std::unordered_set<const vn::graphics::Node*> model_nodes_;
    ElementDisplayMap            display_map_;
    vn::sptr<vn::graphics::Material> face_material_;
    vn::sptr<vn::graphics::Material> edge_material_;
};

inline void ModelScene::ensureMaterials()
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

inline void ModelScene::applyDefaultMaterials(vn::graphics::Node& node, const vn::sptr<vn::graphics::Material>& shared)
{
    if (auto* geometry = dynamic_cast<vn::graphics::Geometry*>(&node)) {
        if (geometry->material().empty()) {
            geometry->setMaterial(shared);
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

inline void ModelScene::clear()
{
    main_root_.reset();
    edge_root_.reset();
    split_edge_scene_ = false;
    face_nodes_.clear();
    edge_nodes_.clear();
    model_nodes_.clear();
    display_map_ = ElementDisplayMap{};
}

inline void ModelScene::build(const vn::models::Model& model, vn::sptr<const vn::brep::TopologyMap> topology)
{
    clear();

    ModelDisplay display = buildModelDisplay(model);
    display_map_.build(std::move(topology), std::move(display.placements));

    if (display.faces.root == nullptr && display.edges.root == nullptr) {
        return;
    }

    ensureMaterials();
    if (display.faces.root != nullptr) {
        applyDefaultMaterials(*display.faces.root, face_material_);
    }
    if (display.edges.root != nullptr) {
        applyDefaultMaterials(*display.edges.root, edge_material_);
    }

    face_nodes_.assign(model.nodes().size(), vn::sptr<vn::graphics::Node>{});
    for (std::size_t index = 0u; index < display.faces.nodes.size() && index < face_nodes_.size(); ++index) {
        face_nodes_[index] = display.faces.nodes[index];
    }
    edge_nodes_.assign(model.nodes().size(), vn::sptr<vn::graphics::Node>{});
    for (std::size_t index = 0u; index < display.edges.nodes.size() && index < edge_nodes_.size(); ++index) {
        edge_nodes_[index] = display.edges.nodes[index];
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

    // The opaque face scene is the view's main scene. When both face and edge leaves exist, the edge scene is the
    // product-owned forward-only transparent scene so edges do not cast shadows; an edge-only model draws its line
    // leaves in the main scene instead. Faces are pushed back by a small polygon offset (reverse-Z: negative moves
    // away) while edges test LessEqual without writing depth, so an edge on a face boundary wins the depth test
    // instead of z-fighting with the coincident face, while an edge genuinely behind a face stays hidden.
    const bool split = display.faces.root != nullptr && display.edges.root != nullptr;
    vn::sptr<vn::graphics::Node> edge_root = display.edges.root;
    if (display.edges.root != nullptr) {
        auto edge_state = vn::make_shared<vn::graphics::StateNode>();
        if (split) {
            edge_state->setDepth(kEdgeDepthState);
        }
        edge_state->setLineWidth(kEdgeLineWidth);
        edge_state->addChild(display.edges.root);
        edge_root = edge_state;
    }
    vn::sptr<vn::graphics::Node> main_root = display.faces.root;
    if (split) {
        auto face_state = vn::make_shared<vn::graphics::StateNode>();
        face_state->setPolygonOffset(kFaceDepthOffset);
        face_state->addChild(display.faces.root);
        main_root = face_state;
    }
    else if (main_root == nullptr) {
        main_root = edge_root;
    }

    split_edge_scene_ = split;
    edge_root_        = std::move(edge_root);
    main_root_        = std::move(main_root);
}

inline bool ModelScene::hasNode(std::uint32_t index) const noexcept
{
    return (index < face_nodes_.size() && face_nodes_[index] != nullptr) ||
           (index < edge_nodes_.size() && edge_nodes_[index] != nullptr);
}

inline void ModelScene::setNodeVisible(std::uint32_t index, bool visible)
{
    if (index < face_nodes_.size() && face_nodes_[index] != nullptr) {
        face_nodes_[index]->setVisible(visible);
    }
    if (index < edge_nodes_.size() && edge_nodes_[index] != nullptr) {
        edge_nodes_[index]->setVisible(visible);
    }
}

inline vn::sptr<vn::graphics::Node> ModelScene::nodeForFrame(std::uint32_t index) const
{
    if (index < face_nodes_.size() && face_nodes_[index] != nullptr) {
        return face_nodes_[index];
    }
    if (index < edge_nodes_.size()) {
        return edge_nodes_[index];
    }
    return {};
}

} // namespace meshstudio
