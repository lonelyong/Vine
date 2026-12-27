#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <vine/Colorf.hpp>
#include <vine/Ptr.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/MaterialBinding.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/SceneBuild.hpp>
#include <vine/models/Model.hpp>

namespace meshstudio
{

/**
 * @brief One displayed geometry leaf and the model reference it draws.
 *
 * @details
 * - `geometry` is the placement identity; `node`/`entry` name the model node and entry the leaf draws. It is built
 *   from `graphics::SceneBuild::leaf_entries` in creation order, so picking can turn a geometry hit back into the
 *   model's own `(node, entry)` address without a scene-pointer selection.
 */
struct ModelPlacement {
    vn::sptr<vn::graphics::Geometry> geometry; ///< Drawn geometry leaf.
    std::uint32_t                    node{ 0 }; ///< Model node that placed the entry.
    std::uint32_t                    entry{ 0 }; ///< Model entry index the leaf draws.
};

/**
 * @brief One model's built display scene: root, model-node table, placements and leaf-to-placement lookup.
 *
 * @details
 * - `build()` converts the model through `graphics::sceneFromModel()`, applies the view's neutral material to leaves
 *   that carry none, and records `SceneBuild::nodes` by model node index. MeshStudio is a mesh product: the scene
 *   has one opaque root, no B-rep face/edge partition and no topology-map sidecar.
 * - `placements` map every built `Geometry` leaf back to the `(node, entry)` row it draws; the view reads the table
 *   for triangle selection and node picking. No scene pointer is stored in the document or selection.
 * - The scene owns only scene construction and node/placement tables; installing the root into the render view,
 *   lighting and highlight stay with the view.
 */
class ModelScene {
  public:
    ModelScene() = default;

    /**
     * @brief Builds the scene root, node table and placements for @p model.
     *
     * @details
     * - Replaces any previous scene tables. When the model produces no drawable root, `hasRoots()` is false and the
     *   tables are empty.
     *
     * @param model Model to convert; borrowed and not modified.
     */
    void build(const vn::models::Model& model);

    /// Drops the root, node table and placements; the shared default material is kept for reuse.
    void clear();

    /// @return True when a scene root was built.
    [[nodiscard]] bool hasRoots() const noexcept
    {
        return root_ != nullptr;
    }

    /// @return The scene root installed as the view's main scene.
    [[nodiscard]] const vn::sptr<vn::graphics::Node>& mainRoot() const noexcept
    {
        return root_;
    }

    /// @return Model node index -> scene node.
    [[nodiscard]] std::span<const vn::sptr<vn::graphics::Node>> nodes() const noexcept
    {
        return nodes_;
    }

    /**
     * @brief Returns one model node's scene node.
     *
     * @param index Model node index.
     * @return Scene node, or an empty handle when the index is absent or skipped.
     */
    [[nodiscard]] const vn::sptr<vn::graphics::Node>& nodeAt(std::uint32_t index) const noexcept;

    /// @return Scene nodes of every model node, keyed by raw pointer for leaf-ownership tests.
    [[nodiscard]] const std::unordered_set<const vn::graphics::Node*>& modelNodes() const noexcept
    {
        return model_nodes_;
    }

    /// @return One placement per built geometry leaf, in creation order.
    [[nodiscard]] std::span<const ModelPlacement> placements() const noexcept
    {
        return placements_;
    }

    /**
     * @brief Resolves a geometry leaf to its model placement.
     *
     * @param geometry Hit geometry leaf; may be null.
     * @return The placement, or null when @p geometry is not a leaf of this scene.
     */
    [[nodiscard]] const ModelPlacement* placementOf(const vn::graphics::Geometry* geometry) const noexcept;

    /// @return Number of model node slots in the scene table.
    [[nodiscard]] std::size_t nodeCount() const noexcept
    {
        return nodes_.size();
    }

    /**
     * @brief Answers whether @p index has a scene node.
     *
     * @param index Model node index.
     * @return true when the node is present and reachable from the root.
     */
    [[nodiscard]] bool hasNode(std::uint32_t index) const noexcept;

    /**
     * @brief Applies one node's visibility to its scene node.
     *
     * @param index   Model node index.
     * @param visible false hides the node's subtree.
     */
    void setNodeVisible(std::uint32_t index, bool visible);

    /**
     * @brief Returns the scene node the camera should frame for @p index.
     *
     * @param index Model node index.
     * @return The scene node, or empty when the node is absent.
     */
    [[nodiscard]] vn::sptr<vn::graphics::Node> nodeForFrame(std::uint32_t index) const;

  private:
    /// Ensures the shared default material exists.
    void ensureMaterial();

    /// Applies @p shared to every material-less geometry leaf under @p node.
    static void applyDefaultMaterials(vn::graphics::Node& node, const vn::sptr<vn::graphics::Material>& shared);

    /// Collects the geometry leaves under @p node in creation order.
    static void collectLeaves(const vn::sptr<vn::graphics::Node>& node,
                              std::vector<vn::sptr<vn::graphics::Geometry>>& out);

    vn::sptr<vn::graphics::Node>                  root_;
    std::vector<vn::sptr<vn::graphics::Node>>     nodes_;
    std::unordered_set<const vn::graphics::Node*> model_nodes_;
    std::vector<ModelPlacement>                   placements_;
    std::unordered_map<const vn::graphics::Geometry*, std::size_t> placement_index_;
    vn::sptr<vn::graphics::Material>              default_material_;
};

inline void ModelScene::ensureMaterial()
{
    if (default_material_ == nullptr) {
        default_material_ = vn::make_shared<vn::graphics::Material>();
        default_material_->setBaseColor(vn::Colorf(0.72f, 0.74f, 0.78f, 1.0f));
        default_material_->setRoughness(0.2f);
    }
}

inline void ModelScene::applyDefaultMaterials(vn::graphics::Node& node, const vn::sptr<vn::graphics::Material>& shared)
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

inline void ModelScene::collectLeaves(const vn::sptr<vn::graphics::Node>& node,
                                      std::vector<vn::sptr<vn::graphics::Geometry>>& out)
{
    if (node == nullptr) {
        return;
    }
    if (const auto geometry = vn::dynamic_pointer_cast<vn::graphics::Geometry>(node); geometry != nullptr) {
        out.push_back(geometry);
        return;
    }
    if (const auto* group = dynamic_cast<const vn::graphics::Group*>(node.get())) {
        for (const auto& child : group->children()) {
            if (child != nullptr) {
                collectLeaves(child, out);
            }
        }
    }
}

inline void ModelScene::clear()
{
    root_.reset();
    nodes_.clear();
    model_nodes_.clear();
    placements_.clear();
    placement_index_.clear();
}

inline void ModelScene::build(const vn::models::Model& model)
{
    clear();

    vn::graphics::SceneBuild build = vn::graphics::sceneFromModel(model);
    nodes_                          = std::move(build.nodes);
    for (const auto& node : nodes_) {
        if (node != nullptr) {
            model_nodes_.insert(node.get());
        }
    }
    if (build.root == nullptr) {
        return;
    }

    ensureMaterial();
    applyDefaultMaterials(*build.root, default_material_);

    std::vector<vn::sptr<vn::graphics::Geometry>> leaves;
    collectLeaves(build.root, leaves);
    const std::size_t row_count = std::min(leaves.size(), build.leaf_entries.size());
    placements_.reserve(row_count);
    placement_index_.reserve(row_count);
    for (std::size_t row = 0u; row < row_count; ++row) {
        const vn::graphics::SceneBuild::LeafEntry& leaf = build.leaf_entries[row];
        ModelPlacement placement;
        placement.geometry = std::move(leaves[row]);
        placement.node     = leaf.node;
        placement.entry    = leaf.entry;
        placement_index_.emplace(placement.geometry.get(), placements_.size());
        placements_.push_back(std::move(placement));
    }
    root_ = std::move(build.root);
}

inline const vn::sptr<vn::graphics::Node>& ModelScene::nodeAt(const std::uint32_t index) const noexcept
{
    static const vn::sptr<vn::graphics::Node> empty;
    return index < nodes_.size() ? nodes_[index] : empty;
}

inline const ModelPlacement* ModelScene::placementOf(const vn::graphics::Geometry* geometry) const noexcept
{
    if (geometry == nullptr) {
        return nullptr;
    }
    const auto found = placement_index_.find(geometry);
    return found != placement_index_.end() ? &placements_[found->second] : nullptr;
}

inline bool ModelScene::hasNode(const std::uint32_t index) const noexcept
{
    return index < nodes_.size() && nodes_[index] != nullptr;
}

inline void ModelScene::setNodeVisible(const std::uint32_t index, const bool visible)
{
    if (hasNode(index)) {
        nodes_[index]->setVisible(visible);
    }
}

inline vn::sptr<vn::graphics::Node> ModelScene::nodeForFrame(const std::uint32_t index) const
{
    return hasNode(index) ? nodes_[index] : vn::sptr<vn::graphics::Node>{};
}

} // namespace meshstudio
