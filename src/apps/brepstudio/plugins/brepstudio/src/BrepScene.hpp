#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include <vine/Colorf.hpp>
#include <vine/Ptr.hpp>
#include <vine/brep/Assembly.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/brep/Topology.hpp>
#include <vine/geom/spatial/Aabb.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/SceneBuild.hpp>
#include <vine/graphics/StateNode.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/models/Model.hpp>

#include "BrepDisplayMap.hpp"
#include "BrepDisplayMode.hpp"
#include "BrepScenePartition.hpp"

namespace brepstudio
{

/**
 * @brief BrepStudio's retained scene construction for one tessellated assembly revision.
 *
 * @details
 * - Partitioning mirrors the generic face/edge display policy: face entries go to the opaque main scene and line
 *   entries go to the forward-only transparent edge scene, both converted by `graphics::sceneFromModel(model,
 *   included_entries)` over the one source model, sharing its node table transforms and entry mesh buffers without
 *   copying the model or cloning its node structure.
 * - Each displayed kind is a `BrepScenePartition` owning its scene node table, retained leaves, root and base
 *   material; this class owns scene-root installation policy, structure matching, display mode and the display map.
 *   Placements record `(node, entry, kind)` per built geometry leaf and feed `BrepDisplayMap`, which adds the source
 *   element addresses (occurrence path, `PartId`/`BodyId`, kind, `ElementId`) through the assembly topology sidecar.
 * - A content revision shares unchanged body revisions and chunk meshes with the previous projection. When the
 *   model's node structure is unchanged, `build()` reconciles the existing partitions in place: a placement whose
 *   entry mesh and source material are still the same keeps its `Geometry` leaf (and with it its local bounds, lazy
 *   pick tree and material binding) even when an earlier body's chunk change shifts its model entry index, while
 *   the retained placement row receives the new entry index; a changed entry is converted once and cloned for all of
 *   its placements, and only the affected node groups are relinked. A newly converted leaf reuses the converted
 *   binding a retained leaf already holds for the same source material and scene partition, so material identity
 *   stays one object across the revision. A structural change (open, reload, or a different product tree) rebuilds
 *   from `sceneFromModel()` as
 *   before. The view restores highlight material overrides before calling `build()` so retained leaves and newly
 *   converted leaves keep the conversion's base material binding.
 * - Installing roots into the view, lighting, selection/highlight and document state stay with `BrepRenderView`.
 *   `build()` takes the view's display mode and `setDisplayMode()` switches the visibility of the built face and edge
 *   roots without rebuilding either scene or changing the display map.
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
     * @brief Builds or reconciles the scene tables and roots for one source + projection pair in @p display_mode.
     *
     * @details
     * - When the projection's node structure matches the previous build, unchanged placement leaves and node groups
     *   are retained and only changed chunk entries are converted. Any structural mismatch falls back to one full
     *   `sceneFromModel()` conversion.
     *
     * @param assembly     Source assembly snapshot paired with @p display.
     * @param display      Tessellated assembly projection to draw.
     * @param display_mode View display mode applied to the built roots before returning.
     */
    void build(vn::sptr<const vn::brep::Assembly>            assembly,
               vn::sptr<const vn::brep::TessellatedAssembly> display,
               BrepDisplayMode                               display_mode = kBrepDefaultDisplayMode);

    /// Drops roots, tables, placements, retained leaves and display map; base materials are kept for reuse.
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
        return partitions_[kFacePartition].root() != nullptr || partitions_[kEdgePartition].root() != nullptr;
    }

    /// @return True when face and edge entries live in separate roots/scenes.
    [[nodiscard]] bool splitEdgeScene() const noexcept
    {
        return partitions_[kFacePartition].root() != nullptr && partitions_[kEdgePartition].root() != nullptr;
    }

    /// @return Main scene root (opaque faces, or the only root for a one-kind model).
    [[nodiscard]] const vn::sptr<vn::graphics::Node>& mainRoot() const noexcept
    {
        return partitions_[kFacePartition].root() != nullptr ? partitions_[kFacePartition].root() : partitions_[kEdgePartition].root();
    }

    /// @return Forward-only edge root when @ref splitEdgeScene() is true; otherwise the main edge root or null.
    [[nodiscard]] const vn::sptr<vn::graphics::Node>& edgeRoot() const noexcept
    {
        return partitions_[kEdgePartition].root();
    }

    /// @return Model node index -> face scene node.
    [[nodiscard]] std::span<const vn::sptr<vn::graphics::Node>> faceNodes() const noexcept
    {
        return partitions_[kFacePartition].nodes();
    }

    /// @return Model node index -> edge scene node.
    [[nodiscard]] std::span<const vn::sptr<vn::graphics::Node>> edgeNodes() const noexcept
    {
        return partitions_[kEdgePartition].nodes();
    }

    /// @return Current display map (placements and source element addresses).
    [[nodiscard]] const BrepDisplayMap& displayMap() const noexcept
    {
        return display_map_;
    }

    /// @return Number of model node slots in the scene tables.
    [[nodiscard]] std::size_t nodeCount() const noexcept
    {
        return partitions_[kFacePartition].nodes().size();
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
     * - Used by occurrence visibility/selection so a node with only hidden kinds, no tessellated geometry of its own,
     *   or only hidden descendants (for example an edge-less part in `Edge` mode, or an assembly whose children are
     *   all hidden) is treated like a hidden occurrence.
     *
     * @param index Model node index.
     * @return true when a visible placement exists at @p index or in its visible descendant subtree under a visible
     *         display-mode root.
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
     * @brief Returns the world bounds of visible geometry at or below @p index in the current display mode.
     *
     * @details
     * - Hidden ancestors and hidden descendants are excluded: `Node::boundingBox()` is a geometric query that does
     *   not fold visibility, so framing a partly hidden occurrence from a node box would include geometry the view
     *   does not draw. The traversal shares @ref hasVisibleNode()'s rule: only visible partition roots, visible node
     *   paths and visible leaf placements contribute.
     *
     * @param index Model node index.
     * @return World-space union of visible placements under @p index, or an empty box when none is visible.
     */
    [[nodiscard]] vn::geom::spatial::Aabbd visibleBounds(std::uint32_t index) const;

  private:
    /// Face partition slot: opaque main scene when both kinds are present.
    static constexpr std::size_t kFacePartition  = 0u;
    /// Edge partition slot: forward-only transparent edge scene when both kinds are present.
    static constexpr std::size_t kEdgePartition  = 1u;
    /// Number of displayed geometry kinds.
    static constexpr std::size_t kPartitionCount = 2u;

    /// One model node's structural facts compared across revisions before reusing its scene node.
    struct NodeSignature {
        vn::String                 name;
        vn::math::Mat4d            transform;
        std::vector<std::uint32_t> children;
        vn::brep::OccurrencePath   path;
        vn::brep::PartId           part;
    };

    /// @return Partition slot @p kind belongs to.
    [[nodiscard]] static constexpr std::size_t partitionIndex(const ElementKind kind) noexcept
    {
        return kind == ElementKind::Edge ? kEdgePartition : kFacePartition;
    }

    /// Ensures the shared face and edge base materials exist.
    void ensureMaterials();

    /// Answers whether @p model and @p topology keep the previous build's node hierarchy and source placement paths.
    [[nodiscard]] bool structureMatches(const vn::models::Model& model, const vn::brep::AssemblyTopology& topology) const noexcept;

    /// Answers whether @p partition has a present, visible scene-node path from its root to @p index.
    [[nodiscard]] bool partitionPathVisible(const BrepScenePartition& partition, std::uint32_t index) const noexcept;

    /// Visits visible leaf geometries at or below @p node in @p partition; @p visitor returns true to stop.
    template <typename Visitor>
    [[nodiscard]] bool visitVisibleGeometry(const BrepScenePartition& partition, std::uint32_t node,
                                            Visitor&& visitor) const;

    /// Answers whether @p index has a visible leaf in @p partition, including through visible descendant nodes.
    [[nodiscard]] bool partitionHasVisibleGeometry(const BrepScenePartition& partition, std::uint32_t index) const;

    /// Records the built model node hierarchy and source placement paths for the next reconciliation.
    void rememberStructure(const vn::models::Model& model, const vn::brep::AssemblyTopology& topology);

    /// Collects display placements from the retained partitions in deterministic scene order.
    [[nodiscard]] std::vector<BrepDisplayPlacement> collectPlacements(const vn::models::Model& model) const;

    /// Reconciles an existing scene with a structurally equal revision; false leaves it untouched for a full rebuild.
    [[nodiscard]] bool reconcile(const vn::sptr<const vn::brep::Assembly>&            assembly,
                                 const vn::sptr<const vn::brep::TessellatedAssembly>& display,
                                 const vn::models::Model&                             model,
                                 BrepDisplayMode                                      display_mode);

    /// Builds one scene from scratch through `sceneFromModel()`, after the caller cleared any previous build.
    void buildFull(vn::sptr<const vn::brep::Assembly>                   assembly,
                   const vn::sptr<const vn::brep::TessellatedAssembly>& display,
                   const vn::models::Model&                             model,
                   BrepDisplayMode                                      display_mode);

    /// One partition per displayed kind, in face-then-edge placement order.
    std::array<BrepScenePartition, kPartitionCount> partitions_{
        BrepScenePartition{ ElementKind::Face },
        BrepScenePartition{ ElementKind::Edge },
    };
    std::vector<NodeSignature> structure_;
    std::uint32_t              root_index_{ 0 };
    bool                       has_structure_{ false };
    bool                       has_source_materials_{ false };
    BrepDisplayMap             display_map_;
};

inline void BrepScene::ensureMaterials()
{
    partitions_[kFacePartition].ensureBaseMaterial(vn::Colorf(0.72f, 0.74f, 0.78f, 1.0f), 0.2f);
    partitions_[kEdgePartition].ensureBaseMaterial(vn::Colorf(0.10f, 0.11f, 0.13f, 1.0f), 0.5f);
}

inline void BrepScene::clear()
{
    for (BrepScenePartition& partition : partitions_) {
        partition.clearScene();
    }
    structure_.clear();
    root_index_           = 0;
    has_structure_        = false;
    has_source_materials_ = false;
    display_map_          = BrepDisplayMap{};
}

inline void BrepScene::setDisplayMode(const BrepDisplayMode mode)
{
    const BrepDisplayKinds kinds = brepDisplayKinds(mode);
    if (partitions_[kFacePartition].root() != nullptr) {
        partitions_[kFacePartition].root()->setVisible(kinds.faces);
    }
    if (partitions_[kEdgePartition].root() != nullptr) {
        partitions_[kEdgePartition].root()->setVisible(kinds.edges);
    }
}

inline bool BrepScene::structureMatches(const vn::models::Model& model, const vn::brep::AssemblyTopology& topology) const noexcept
{
    if (!has_structure_ || structure_.size() != model.nodes().size() || root_index_ != model.root()) {
        return false;
    }
    if (topology.nodeRecords().size() != structure_.size()) {
        return false;
    }
    const std::span<const vn::brep::AssemblyNodeRecord> node_records = topology.nodeRecords();
    for (std::size_t index = 0u; index < structure_.size(); ++index) {
        const vn::models::Model::Node& node      = model.nodes()[index];
        const NodeSignature&           signature = structure_[index];
        if (node.name != signature.name || !(node.transform == signature.transform) || node.children != signature.children) {
            return false;
        }
        const vn::brep::AssemblyNodeRecord& record = node_records[index];
        if (record.path != signature.path || record.part != signature.part) {
                return false;
        }
    }
    return true;
}

inline void BrepScene::rememberStructure(const vn::models::Model& model, const vn::brep::AssemblyTopology& topology)
{
    const std::span<const vn::brep::AssemblyNodeRecord> node_records = topology.nodeRecords();
    structure_.resize(model.nodes().size());
    for (std::size_t index = 0u; index < model.nodes().size(); ++index) {
        const vn::models::Model::Node& node      = model.nodes()[index];
        NodeSignature&                 signature = structure_[index];
        signature.name                           = node.name;
        signature.transform                      = node.transform;
        signature.children                       = node.children;
        if (index < node_records.size()) {
            signature.path = node_records[index].path;
            signature.part = node_records[index].part;
        }
        else {
            signature.path = vn::brep::OccurrencePath{};
            signature.part = vn::brep::PartId{};
        }
    }
    root_index_    = model.root();
    has_structure_ = true;
}

inline std::vector<BrepDisplayPlacement> BrepScene::collectPlacements(const vn::models::Model& model) const
{
    std::vector<BrepDisplayPlacement> placements;
    for (const BrepScenePartition& partition : partitions_) {
        partition.appendPlacements(model, placements);
    }
    return placements;
}

inline bool BrepScene::reconcile(const vn::sptr<const vn::brep::Assembly>&            assembly,
                                 const vn::sptr<const vn::brep::TessellatedAssembly>& display,
                                 const vn::models::Model&                             model,
                                 const BrepDisplayMode                                display_mode)
{
    if (display == nullptr || display->topology == nullptr) {
        return false;
    }
    std::array<bool, kPartitionCount> present{};
    for (const vn::models::Model::Entry& entry : model.meshes()) {
        if (entry.mesh != nullptr) {
            present[partitionIndex(BrepScenePartition::entryKind(entry))] = true;
        }
    }
    if (!structureMatches(model, *display->topology)) {
        return false;
    }
    for (std::size_t index = 0u; index < kPartitionCount; ++index) {
        const BrepScenePartition& partition = partitions_[index];
        if (present[index] != partition.hasEntries() || (partition.root() != nullptr) != present[index] || partition.nodes().size() != model.nodes().size()) {
            return false;
        }
    }

    std::array<BrepScenePartition::Plan, kPartitionCount> plans;
    for (std::size_t index = 0u; index < kPartitionCount; ++index) {
        if (!partitions_[index].plan(model, plans[index])) {
            return false;
        }
    }
    std::array<bool, kPartitionCount> missing_material{};
    bool                              any_missing = false;
    for (std::size_t index = 0u; index < kPartitionCount; ++index) {
        missing_material[index] = partitions_[index].missingHasSourceMaterial(model, plans[index]);
        any_missing             = any_missing || !plans[index].missing.empty();
    }
    if (any_missing) {
        ensureMaterials();
    }
    std::array<BrepScenePartition::RetainedMaterials, kPartitionCount> retained;
    for (std::size_t index = 0u; index < kPartitionCount; ++index) {
        if (has_source_materials_ && missing_material[index]) {
            retained[index] = partitions_[index].collectRetainedMaterials();
        }
        if (!partitions_[index].convertMissing(model, plans[index], retained[index])) {
            return false;
        }
    }
    for (std::size_t index = 0u; index < kPartitionCount; ++index) {
        if (!partitions_[index].validate(model, plans[index])) {
            return false;
        }
    }
    for (std::size_t index = 0u; index < kPartitionCount; ++index) {
        partitions_[index].apply(model, plans[index]);
    }
    for (std::size_t index = 0u; index < kPartitionCount; ++index) {
        partitions_[index].adopt(plans[index]);
    }
    has_source_materials_ = has_source_materials_ || missing_material[kFacePartition] || missing_material[kEdgePartition];

    display_map_.build(assembly, display->topology, collectPlacements(model));
    setDisplayMode(display_mode);
    return true;
}

inline void
BrepScene::build(vn::sptr<const vn::brep::Assembly> assembly, vn::sptr<const vn::brep::TessellatedAssembly> display, const BrepDisplayMode display_mode)
{
    if (display == nullptr || display->model == nullptr || display->topology == nullptr) {
        clear();
        return;
    }
    const vn::models::Model& model = *display->model;
    if (assembly != nullptr && reconcile(assembly, display, model, display_mode)) {
        return;
    }
    clear();
    buildFull(std::move(assembly), display, model, display_mode);
}

inline void BrepScene::buildFull(vn::sptr<const vn::brep::Assembly>                   assembly,
                                 const vn::sptr<const vn::brep::TessellatedAssembly>& display,
                                 const vn::models::Model&                             model,
                                 const BrepDisplayMode                                display_mode)
{
    std::array<std::vector<std::uint32_t>, kPartitionCount> entry_indices;
    for (std::size_t entry_index = 0u; entry_index < model.meshes().size(); ++entry_index) {
        const vn::models::Model::Entry& entry = model.meshes()[entry_index];
        if (entry.mesh != nullptr) {
            entry_indices[partitionIndex(BrepScenePartition::entryKind(entry))].push_back(static_cast<std::uint32_t>(entry_index));
        }
    }

    std::array<vn::graphics::SceneBuild, kPartitionCount> builds;
    for (std::size_t index = 0u; index < kPartitionCount; ++index) {
        if (!entry_indices[index].empty()) {
            builds[index] = vn::graphics::sceneFromModel(model, entry_indices[index]);
        }
    }
    has_source_materials_ = false;
    for (std::size_t index = 0u; index < kPartitionCount; ++index) {
        has_source_materials_ = partitions_[index].adoptBuild(model, builds[index], !entry_indices[index].empty()) || has_source_materials_;
    }

    display_map_.build(std::move(assembly), display->topology, collectPlacements(model));
    if (builds[kFacePartition].root == nullptr && builds[kEdgePartition].root == nullptr) {
        for (BrepScenePartition& partition : partitions_) {
            partition.clearScene();
        }
        has_source_materials_ = false;
        return;
    }

    ensureMaterials();
    partitions_[kFacePartition].applyDefaultMaterial(builds[kFacePartition].leaves);
    partitions_[kEdgePartition].applyDefaultMaterial(builds[kEdgePartition].leaves);

    const bool                   split     = builds[kFacePartition].root != nullptr && builds[kEdgePartition].root != nullptr;
    vn::sptr<vn::graphics::Node> edge_root = builds[kEdgePartition].root;
    if (builds[kEdgePartition].root != nullptr) {
        auto edge_state = vn::make_shared<vn::graphics::StateNode>();
        if (split) {
            edge_state->setDepth(kEdgeDepthState);
        }
        edge_state->setLineWidth(kEdgeLineWidth);
        edge_state->addChild(builds[kEdgePartition].root);
        edge_root = edge_state;
    }
    vn::sptr<vn::graphics::Node> face_root = builds[kFacePartition].root;
    if (builds[kFacePartition].root != nullptr) {
        // THE KIND ROOT IS ALWAYS A WRAPPER, even when the face scene is the only scene (no split): display-mode
        // visibility switches this wrapper, so it can never overwrite the model root node's own visibility flag
        // (hiding the root occurrence would otherwise be undone by the next display-mode change in a face-only
        // projection, where no wrapper existed and root_ was the model root group itself).
        auto face_state = vn::make_shared<vn::graphics::StateNode>();
        if (split) {
            face_state->setPolygonOffset(kFaceDepthOffset);
        }
        face_state->addChild(builds[kFacePartition].root);
        face_root = face_state;
    }
    partitions_[kFacePartition].installRoot(std::move(face_root));
    partitions_[kEdgePartition].installRoot(std::move(edge_root));

    rememberStructure(model, *display->topology);
    setDisplayMode(display_mode);
}

inline bool BrepScene::hasNode(const std::uint32_t index) const noexcept
{
    for (const BrepScenePartition& partition : partitions_) {
        if (partition.hasNode(index)) {
            return true;
        }
    }
    return false;
}

inline bool BrepScene::partitionPathVisible(const BrepScenePartition& partition,
                                            const std::uint32_t          index) const noexcept
{
    if (index >= structure_.size() || !partition.isVisible()) {
        return false;
    }
    const std::span<const vn::sptr<vn::graphics::Node>> nodes = partition.nodes();
    if (index >= nodes.size() || nodes[index] == nullptr) {
        return false;
    }
    // A hidden ancestor group hides this subtree even when this node's own flag is still true; walk to the
    // partition root so only nodes with a visible path from the root count.
    for (const vn::graphics::Node* node = nodes[index].get(); node != nullptr; node = node->parent()) {
        if (!node->isVisible()) {
            return false;
        }
    }
    return true;
}

template <typename Visitor>
bool BrepScene::visitVisibleGeometry(const BrepScenePartition& partition, const std::uint32_t node,
                                     Visitor&& visitor) const
{
    const std::span<const vn::sptr<vn::graphics::Node>> nodes = partition.nodes();
    if (node >= nodes.size() || nodes[node] == nullptr || !nodes[node]->isVisible()) {
        return false;
    }
    const std::span<const std::vector<BrepScenePartition::NodeLeaf>> leaves = partition.leaves();
    if (node < leaves.size()) {
        for (const BrepScenePartition::NodeLeaf& leaf : leaves[node]) {
            if (leaf.geometry != nullptr && leaf.geometry->isVisible() && visitor(*leaf.geometry)) {
                return true;
            }
        }
    }
    if (node < structure_.size()) {
        for (const std::uint32_t child : structure_[node].children) {
            if (visitVisibleGeometry(partition, child, visitor)) {
                return true;
            }
        }
    }
    return false;
}

inline bool BrepScene::partitionHasVisibleGeometry(const BrepScenePartition& partition,
                                                   const std::uint32_t          index) const
{
    if (!partitionPathVisible(partition, index)) {
        return false;
    }
    return visitVisibleGeometry(partition, index, [](const vn::graphics::Geometry&) { return true; });
}

inline bool BrepScene::hasVisibleNode(const std::uint32_t index) const noexcept
{
    for (const BrepScenePartition& partition : partitions_) {
        if (partitionHasVisibleGeometry(partition, index)) {
            return true;
        }
    }
    return false;
}

inline void BrepScene::setNodeVisible(const std::uint32_t index, const bool visible)
{
    for (BrepScenePartition& partition : partitions_) {
        partition.setNodeVisible(index, visible);
    }
}

inline vn::geom::spatial::Aabbd BrepScene::visibleBounds(const std::uint32_t index) const
{
    vn::geom::spatial::Aabbd bounds = vn::geom::spatial::Aabbd::empty();
    for (const BrepScenePartition& partition : partitions_) {
        if (!partitionPathVisible(partition, index)) {
            continue;
        }
        (void)visitVisibleGeometry(partition, index, [&bounds](const vn::graphics::Geometry& geometry) {
            bounds.expandBy(geometry.boundingBox());
            return false;
        });
    }
    return bounds;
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
