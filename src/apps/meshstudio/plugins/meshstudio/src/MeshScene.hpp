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
#include <vine/geom/spatial/Aabb.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/MaterialBinding.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/Primitive.hpp>
#include <vine/graphics/SceneBuild.hpp>
#include <vine/graphics/Topology.hpp>
#include <vine/models/Model.hpp>

#include "MeshVisibility.hpp"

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
struct MeshPlacement {
    vn::sptr<vn::graphics::Geometry> geometry;   ///< Drawn geometry leaf.
    std::uint32_t                    node{ 0 };   ///< Model node that placed the entry.
    std::uint32_t                    entry{ 0 };  ///< Model entry index the leaf draws.
    vn::sptr<vn::graphics::Node>     scene_node;  ///< Model-node scene occurrence that owns the leaf.
};

/**
 * @brief One mesh model's built display scene: root, model-node table, placements and leaf-to-placement lookup.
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
class MeshScene {
  public:
    MeshScene() = default;

    /**
     * @brief Builds the scene root, node table and placements for @p model.
     *
     * @details
     * - Replaces any previous scene tables. When the model produces no drawable root, `hasRoot()` is false and the
     *   tables are empty.
     *
     * @param model Model to convert; borrowed and not modified.
     */
    void build(const vn::models::Model& model);

    /// Drops the root, node table and placements; the shared default material is kept for reuse.
    void clear();

    /// @return True when a scene root was built.
    bool hasRoot() const noexcept
    {
        return root_ != nullptr;
    }

    /// @return The scene root installed as the view's main scene.
    const vn::sptr<vn::graphics::Node>& root() const noexcept
    {
        return root_;
    }

    /// @return Model node index -> scene node.
    std::span<const vn::sptr<vn::graphics::Node>> nodes() const noexcept
    {
        return nodes_;
    }

    /**
     * @brief Returns one model node's first scene node.
     *
     * @details
     * - This is the table `SceneBuild::nodes` records (one scene node per model node index); a shared model node
     *   has further occurrences. Use @ref nodeOccurrences for its recorded occurrences or @ref nodeOccurrenceBounds
     *   to frame the whole node.
     *
     * @param index Model node index.
     * @return Scene node, or an empty handle when the index is absent or skipped.
     */
    const vn::sptr<vn::graphics::Node>& nodeAt(std::uint32_t index) const noexcept;

    /**
     * @brief Returns the scene-node occurrences of one model node that own or enclose a placement.
     *
     * @details
     * - A shared model node is built once per parent path; occurrences on a placement path are recorded, ordered by
     *   the placement table (build order), unique by pointer and borrowed from the scene. A structural model node
     *   with no placement below it has no occurrence to address.
     *
     * @param index Model node index.
     * @return Borrowed occurrence pointers, empty when the model node has no recorded occurrence.
     */
    std::span<const vn::rptr<vn::graphics::Node>> nodeOccurrences(std::uint32_t index) const noexcept;

    /// @return True when @p node is a recorded model-node scene node (a first table entry or a placement-path occurrence).
    bool isModelNode(const vn::graphics::Node* node) const noexcept
    {
        return node != nullptr && model_nodes_.contains(node);
    }

    /// @return One placement per built geometry leaf, in creation order.
    std::span<const MeshPlacement> placements() const noexcept
    {
        return placements_;
    }

    /**
     * @brief Resolves a geometry leaf to its model placement.
     *
     * @param geometry Hit geometry leaf; may be null.
     * @return The placement, or null when @p geometry is not a leaf of this scene.
     */
    const MeshPlacement* placementOf(const vn::graphics::Geometry* geometry) const noexcept;

    /// @return Number of model node slots in the scene table.
    std::size_t nodeCount() const noexcept
    {
        return nodes_.size();
    }

    /**
     * @brief Answers whether @p index has a scene node.
     *
     * @param index Model node index.
     * @return true when the node is present and reachable from the root.
     */
    bool hasNode(std::uint32_t index) const noexcept;

    /**
     * @brief Applies one node's visibility to every recorded scene-node occurrence of that model node.
     *
     * @param index   Model node index.
     * @param visible false hides the node's subtree.
     */
    void setNodeVisible(std::uint32_t index, bool visible);

    /**
     * @brief Reports whether one placement's scene leaf and every enclosing scene node are visible and non-zero
     *        opacity.
     *
     * @details
     * - Visibility is evaluated per placement, not from a model-node index: a shared model node has one scene-node
     *   occurrence per parent path, and hiding one parent hides only the placements under that occurrence.
     * - Every model-node index on this placement's occurrence path must also be visible in @p visibility, so a caller
     *   that has not mirrored the state into the scene tree still gets the same population.
     * - A folded opacity of zero is the same hard gate as an invisible node for the collection, ray pick and region
     *   query; the walk therefore multiplies the leaf and its ancestors' opacity and rejects a zero product. The
     *   owning `Scene`'s own visibility/opacity is outside this built-root table (MeshStudio's view keeps it at its
     *   defaults).
     *
     * @param placement  Placement from this scene's placement table.
     * @param visibility Model visibility state; borrowed and must outlive the call.
     * @return true when @p placement belongs to this scene and is effectively visible.
     */
    bool isPlacementVisible(const MeshPlacement& placement, const MeshVisibility& visibility) const noexcept;

    /**
     * @brief Reports whether @p placement's geometry draws at least one triangle.
     *
     * @details
     * - Line-only, point-only and face-less placements are outside the box-selectable population and never block a
     *   node's enclosed membership.
     *
     * @param placement Placement from this scene's placement table.
     * @return true when the placement owns a triangle primitive with at least one triangle.
     */
    bool placementHasTriangles(const MeshPlacement& placement) const noexcept;

    /**
     * @brief Reports whether @p placement has the single plain triangle-list primitive MeshStudio's triangle address
     *        assumes.
     *
     * @details
     * - MeshStudio's `SceneBuild` gives every placement one instance-free triangle-list primitive, so a hit's
     *   primitive-local triangle ordinal is the model mesh's triangle ordinal. A strip/fan primitive has its own
     *   ordinal and winding rule, and any extra primitive or instance stream breaks the single-address mapping, so a
     *   placement that violates that contract is outside the box-selectable population rather than reinterpreted.
     *
     * @param placement Placement from this scene's placement table.
     * @return true when the leaf has one triangle-list primitive without an instance stream.
     */
    bool placementMappingValid(const MeshPlacement& placement) const noexcept;

    /**
     * @brief Returns the world-space union of every scene-node occurrence of @p index.
     *
     * @details
     * - A shared model node can appear under several parents at different transforms; the union covers every
     *   occurrence the scene built for it, so framing and bounds do not silently choose the first path.
     *
     * @param index Model node index.
     * @return The union box, or an invalid box when the node is absent or has no bounds.
     */
    vn::geom::spatial::Aabbd nodeOccurrenceBounds(std::uint32_t index) const noexcept;

  private:
    /// Ensures the shared default material exists.
    void ensureMaterial();

    /// Applies @p shared to every material-less geometry leaf in @p leaves.
    static void applyDefaultMaterials(std::span<const vn::sptr<vn::graphics::Geometry>> leaves,
                                      const vn::sptr<vn::graphics::Material>& shared);

    vn::sptr<vn::graphics::Node>                  root_;
    std::vector<vn::sptr<vn::graphics::Node>>     nodes_;
    std::unordered_set<const vn::graphics::Node*> model_nodes_;
    std::vector<MeshPlacement>                    placements_;
    std::unordered_map<const vn::graphics::Geometry*, std::size_t> placement_index_;
    /// Model-node index path (root..placement node) for each placement, parallel to placements_.
    std::vector<std::vector<std::uint32_t>>       placement_paths_;
    /// Every scene-node occurrence of one model-node index (a shared node has one per parent path).
    std::unordered_map<std::uint32_t, std::vector<vn::rptr<vn::graphics::Node>>> node_occurrences_;
    vn::sptr<vn::graphics::Material>              default_material_;
};

inline void MeshScene::ensureMaterial()
{
    if (default_material_ == nullptr) {
        default_material_ = vn::make_shared<vn::graphics::Material>();
        default_material_->setBaseColor(vn::Colorf(0.72f, 0.74f, 0.78f, 1.0f));
        default_material_->setRoughness(0.2f);
    }
}

inline void MeshScene::applyDefaultMaterials(const std::span<const vn::sptr<vn::graphics::Geometry>> leaves,
                                             const vn::sptr<vn::graphics::Material>& shared)
{
    for (const vn::sptr<vn::graphics::Geometry>& geometry : leaves) {
        if (geometry != nullptr && geometry->material().empty()) {
            geometry->setMaterial(vn::graphics::MaterialBinding(shared));
        }
    }
}

inline void MeshScene::clear()
{
    node_occurrences_.clear();
    placement_paths_.clear();
    root_.reset();
    nodes_.clear();
    model_nodes_.clear();
    placements_.clear();
    placement_index_.clear();
}

inline void MeshScene::build(const vn::models::Model& model)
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
    applyDefaultMaterials(build.leaves, default_material_);

    const std::size_t row_count = std::min(build.leaves.size(), build.leaf_entries.size());
    placements_.reserve(row_count);
    placement_index_.reserve(row_count);
    for (std::size_t row = 0u; row < row_count; ++row) {
        const vn::graphics::SceneBuild::LeafEntry& leaf = build.leaf_entries[row];
        MeshPlacement placement;
        placement.geometry = build.leaves[row];
        placement.node     = leaf.node;
        placement.entry    = leaf.entry;
        placement_index_.emplace(placement.geometry.get(), placements_.size());
        placements_.push_back(std::move(placement));
    }

    // The model traversal emits leaf rows in the same order SceneBuild does; recording the occurrence path beside
    // each row lets visibility evaluate a shared model node per parent path rather than per model-node index.
    std::vector<std::vector<std::uint32_t>> placement_paths;
    placement_paths.reserve(row_count);
    if (!model.nodes().empty() && model.root() < model.nodes().size()) {
        std::vector<bool>          on_path(model.nodes().size(), false);
        std::vector<std::uint32_t> path;
        std::size_t                leaf_row = 0u;
        const auto                 visit = [&](auto&& self, const std::uint32_t index) -> void {
            if (index >= model.nodes().size() || on_path[index]) {
                return;
            }
            on_path[index] = true;
            path.push_back(index);
            const vn::models::Model::Node& node = model.nodes()[index];
            for (const std::uint32_t entry_index : node.meshes) {
                if (leaf_row < build.leaf_entries.size() && build.leaf_entries[leaf_row].node == index &&
                    build.leaf_entries[leaf_row].entry == entry_index) {
                    placement_paths.push_back(path);
                    ++leaf_row;
                }
            }
            for (const std::uint32_t child : node.children) {
                self(self, child);
            }
            path.pop_back();
            on_path[index] = false;
        };
        visit(visit, model.root());
    }
    placement_paths.resize(row_count);
    placement_paths_ = std::move(placement_paths);

    root_ = std::move(build.root);

    // The scene tree is the placement identity: find each leaf's immediate model-node occurrence, then pair that
    // occurrence with its model-node index and every enclosing occurrence along the occurrence path.
    std::unordered_map<const vn::graphics::Geometry*, vn::sptr<vn::graphics::Node>> placement_parents;
    const auto                     record_parents = [&](auto&& self, const vn::sptr<vn::graphics::Node>& node,
                                                       const vn::sptr<vn::graphics::Node>& parent) -> void {
        if (node == nullptr) {
            return;
        }
        if (const auto geometry = vn::dynamic_pointer_cast<vn::graphics::Geometry>(node); geometry != nullptr) {
            if (parent != nullptr) {
                placement_parents.emplace(geometry.get(), parent);
            }
            return;
        }
        const auto* group = dynamic_cast<const vn::graphics::Group*>(node.get());
        if (group == nullptr) {
            return;
        }
        for (const auto& child : group->children()) {
            self(self, child, node);
        }
    };
    record_parents(record_parents, root_, vn::sptr<vn::graphics::Node>{});
    for (std::size_t row = 0u; row < placements_.size(); ++row) {
        MeshPlacement& placement = placements_[row];
        if (const auto found = placement_parents.find(placement.geometry.get()); found != placement_parents.end()) {
            placement.scene_node = found->second;
        }
        if (placement.scene_node == nullptr || row >= placement_paths_.size()) {
            continue;
        }
        vn::rptr<vn::graphics::Node> occurrence = placement.scene_node.get();
        const std::vector<std::uint32_t>& row_path = placement_paths_[row];
        for (std::size_t depth = row_path.size(); depth > 0u && occurrence != nullptr; --depth) {
            const std::uint32_t node_index = row_path[depth - 1u];
            std::vector<vn::rptr<vn::graphics::Node>>& occurrences = node_occurrences_[node_index];
            if (std::find(occurrences.begin(), occurrences.end(), occurrence) == occurrences.end()) {
                occurrences.push_back(occurrence);
            }
            occurrence = occurrence->parent();
        }
    }
    // isModelNode() is the boundary walk's stop condition: every recorded occurrence on a placement path belongs to
    // the set, not only the first table entry, or a shared child's non-first occurrence would leak into its parent's
    // highlight.
    for (const auto& [node_index, occurrences] : node_occurrences_) {
        (void)node_index;
        for (const vn::rptr<vn::graphics::Node> occurrence : occurrences) {
            if (occurrence != nullptr) {
                model_nodes_.insert(occurrence);
            }
        }
    }
}

inline const vn::sptr<vn::graphics::Node>& MeshScene::nodeAt(const std::uint32_t index) const noexcept
{
    static const vn::sptr<vn::graphics::Node> empty;
    return index < nodes_.size() ? nodes_[index] : empty;
}

inline std::span<const vn::rptr<vn::graphics::Node>> MeshScene::nodeOccurrences(const std::uint32_t index) const noexcept
{
    const auto found = node_occurrences_.find(index);
    return found != node_occurrences_.end()
             ? std::span<const vn::rptr<vn::graphics::Node>>(found->second)
             : std::span<const vn::rptr<vn::graphics::Node>>{};
}

inline const MeshPlacement* MeshScene::placementOf(const vn::graphics::Geometry* geometry) const noexcept
{
    if (geometry == nullptr) {
        return nullptr;
    }
    const auto found = placement_index_.find(geometry);
    return found != placement_index_.end() ? &placements_[found->second] : nullptr;
}

inline bool MeshScene::hasNode(const std::uint32_t index) const noexcept
{
    return index < nodes_.size() && nodes_[index] != nullptr;
}

inline void MeshScene::setNodeVisible(const std::uint32_t index, const bool visible)
{
    if (!hasNode(index)) {
        return;
    }
    nodes_[index]->setVisible(visible);
    if (const auto found = node_occurrences_.find(index); found != node_occurrences_.end()) {
        for (const vn::rptr<vn::graphics::Node> occurrence : found->second) {
            if (occurrence != nodes_[index].get()) {
                occurrence->setVisible(visible);
            }
        }
    }
}

inline bool MeshScene::isPlacementVisible(const MeshPlacement& placement, const MeshVisibility& visibility) const noexcept
{
    if (root_ == nullptr || root_->parent() != nullptr || placement.geometry == nullptr) {
        return false;
    }
    const auto found = placement_index_.find(placement.geometry.get());
    if (found == placement_index_.end()) {
        return false;
    }
    const std::size_t    row    = found->second;
    const MeshPlacement& stored = placements_[row];
    const vn::graphics::Node* node = stored.geometry.get();
    bool                      reached_root = false;
    float                     opacity      = 1.0F;
    for (const vn::graphics::Node* current = node; current != nullptr; current = current->parent()) {
        if (!current->isVisible()) {
            return false;
        }
        opacity *= current->opacity();
        if (!(opacity > 0.0F)) {
            return false;
        }
        if (current == root_.get()) {
            reached_root = true;
            break;
        }
    }
    if (!reached_root) {
        return false;
    }
    if (row >= placement_paths_.size() || placement_paths_[row].empty()) {
        return false;
    }
    for (const std::uint32_t model_node : placement_paths_[row]) {
        if (!visibility.isVisible(model_node)) {
            return false;
        }
    }
    return true;
}

inline bool MeshScene::placementHasTriangles(const MeshPlacement& placement) const noexcept
{
    if (placement.geometry == nullptr) {
        return false;
    }
    const vn::sptr<vn::graphics::Geometry>& geometry = placement.geometry;
    for (std::size_t index = 0u; index < geometry->primitiveCount(); ++index) {
        const vn::rptr<const vn::graphics::Primitive> primitive = geometry->primitive(index);
        if (primitive != nullptr && vn::graphics::isTriangleTopology(primitive->topology) &&
            geometry->triangleCount(index) > 0u) {
            return true;
        }
    }
    return false;
}

inline bool MeshScene::placementMappingValid(const MeshPlacement& placement) const noexcept
{
    if (placement.geometry == nullptr || placement.geometry->primitiveCount() != 1u) {
        return false;
    }
    const vn::rptr<const vn::graphics::Primitive> primitive = placement.geometry->primitive(0u);
    return primitive != nullptr && primitive->topology == vn::graphics::Topology::Triangles &&
           !primitive->hasInstances();
}

inline vn::geom::spatial::Aabbd MeshScene::nodeOccurrenceBounds(const std::uint32_t index) const noexcept
{
    vn::geom::spatial::Aabbd box = vn::geom::spatial::Aabbd::empty();
    for (const vn::rptr<vn::graphics::Node> occurrence : nodeOccurrences(index)) {
        if (occurrence == nullptr) {
            continue;
        }
        const vn::geom::spatial::Aabbd occurrence_box = occurrence->boundingBox();
        if (occurrence_box.isValid()) {
            box.expandBy(occurrence_box);
        }
    }
    return box;
}

} // namespace meshstudio
