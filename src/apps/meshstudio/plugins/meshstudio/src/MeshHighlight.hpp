#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <vine/Buffer.hpp>
#include <vine/Colorf.hpp>
#include <vine/Ptr.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/MaterialBinding.hpp>
#include <vine/graphics/MaterialInstance.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/StateNode.hpp>
#include <vine/models/Model.hpp>

#include "MeshPickTool.hpp"
#include "MeshScene.hpp"
#include "MeshSelection.hpp"

namespace meshstudio
{

/**
 * @brief Everything the highlight pass needs to read: the current model, scene and selection.
 *
 * @details
 * - The highlight pass is a pure scene transform of this view state: it reads the selection and the scene's node and
 *   placement tables and writes only view-owned materials and overlay nodes. Overlays and bindings never enter the
 *   document or shared mesh buffers.
 */
struct MeshHighlightContext {
    const vn::models::Model* model{ nullptr };
    const MeshScene*        scene{ nullptr };
    const MeshSelection*    selection{ nullptr };
};

/**
 * @brief Applies the current node and triangle selection to the scene and owns all highlight scene resources.
 *
 * @details
 * - One display rule for node and triangle selection: every selected node switches each of its geometry leaves
 *   across every scene-node occurrence of that model node to a cached `MaterialInstance` over its base material
 *   (preserving culling and alpha); selected triangles get one overlay `Geometry` per placement sharing the leaf's
 *   vertex channels.
 * - The class owns every scene mutation the highlight needs: base-binding restoration, overlay nodes, the per-leaf
 *   binding cache and the shared highlight material. The view only supplies the scene facts and calls `apply()`;
 *   on content replacement it calls `clearScene()` before dropping the old root.
 * - Overlays carry only the position channel, plus normals when the leaf has them, so meshes without normals still
 *   highlight correctly. Triangle selection overlays use the same wrapper, layer bit and depth policy.
 */
class MeshHighlight {
  public:
    MeshHighlight() = default;

    /**
     * @brief Restores every leaf material, removes all view overlays and forgets bindings tied to the old scene.
     */
    void clearScene();

    /**
     * @brief Rebuilds every highlight from @p context in one pass.
     *
     * @param context Current model, scene, selection and node tables; borrowed.
     */
    void apply(const MeshHighlightContext& context);

  private:
    /**
     * @brief Adds one view-owned overlay drawing @p indices with @p leaf's own vertex channels.
     *
     * @param context  Current scene facts.
     * @param leaf     Leaf whose channels and parent the overlay shares; borrowed.
     * @param node     Model node owning the leaf (fallback when the leaf has no group parent).
     * @param indices  Corners the overlay draws.
     * @param topology Primitive topology for @p indices.
     * @param material View-owned highlight material/binding.
     * @return true when the overlay was created and attached.
     */
    bool addOverlay(const MeshHighlightContext& context,
                    const vn::sptr<vn::graphics::Geometry>& leaf,
                    std::uint32_t node,
                    std::vector<std::uint32_t> indices,
                    vn::graphics::Topology topology,
                    vn::graphics::MaterialBinding material);

    /// Appends triangle-selection overlays: one index buffer per placement, sharing the leaf channels.
    void appendTriangleOverlays(const MeshHighlightContext& context);

    /// Highlights every leaf owned by one model node through the shared binding path.
    void applyHighlight(const MeshHighlightContext& context, std::uint32_t node);

    /// Collects this model node's own leaves (stopping at another model node's scene node).
    static void collectOwnLeaves(const vn::graphics::Node& node,
                                 const MeshScene* scene,
                                 const std::unordered_set<const vn::graphics::Geometry*>& overlay_leaves,
                                 std::vector<vn::sptr<vn::graphics::Geometry>>& out);

    /// Restores each highlighted leaf's original material and clears the record.
    void removeHighlight();

    /// Removes every overlay node this view added and forgets its leaves.
    void removeOverlays();

    /// Highlights a leaf through a view-owned material binding, remembering its base binding once.
    void setLeafHighlighted(const vn::sptr<vn::graphics::Geometry>& leaf, vn::graphics::MaterialBinding material);

    /// Returns the parent group an overlay for @p leaf should attach to.
    vn::graphics::Group* overlayParent(const MeshHighlightContext& context,
                                       const vn::graphics::Geometry* leaf,
                                       std::uint32_t node) const;

    /// Returns the shared highlight material, creating it once.
    vn::sptr<vn::graphics::Material> ensureHighlightMaterial();

    /// Builds or returns the cached highlight binding over one leaf's base material.
    vn::graphics::MaterialBinding highlightBinding(const vn::graphics::Geometry& leaf);

  public:
    /// Polygon offset of an overlay drawing over the base geometry.
    inline static constexpr vn::graphics::PolygonOffset kOverlayDepthOffset{ 1.0F, 1.0F };

    /// Base colour of the highlight surface (warm orange so it reads against the neutral grey mesh material).
    inline static constexpr vn::Colorf kHighlightColor{ 1.0f, 0.55f, 0.12f, 1.0f };

    /// Roughness of the highlight surface: the shininess 16 this replaced mapped through sqrt(2 / (n + 2)).
    inline static constexpr float kHighlightRoughness{ 0.333f };

  private:
    /// Overlay wrapper nodes created by this view; removal detaches them from their parents.
    std::vector<vn::sptr<vn::graphics::Node>> overlay_nodes_;
    /// Overlay geometry leaves, excluded from node-leaf collection and picking.
    std::unordered_set<const vn::graphics::Geometry*> overlay_leaves_;
    /// Selected leaves switched to a highlight binding, plus the base binding to restore.
    std::vector<std::pair<vn::sptr<vn::graphics::Geometry>, vn::graphics::MaterialBinding>> highlighted_;
    /// Leaves currently recorded in highlighted_ (so several highlight passes cannot record one base twice).
    std::unordered_set<const vn::graphics::Geometry*> highlighted_leaves_;
    /// Per-leaf highlight bindings reused across picks; cleared with the scene whose leaves they name.
    std::unordered_map<const vn::graphics::Geometry*, vn::graphics::MaterialBinding> highlight_bindings_;
    /// Shared highlight material (created on first use).
    vn::sptr<vn::graphics::Material> highlight_;
};

inline void MeshHighlight::clearScene()
{
    removeHighlight();
    removeOverlays();
    highlight_bindings_.clear();
}

inline void MeshHighlight::apply(const MeshHighlightContext& context)
{
    removeHighlight();
    removeOverlays();
    if (context.selection == nullptr || context.scene == nullptr) {
        return;
    }

    appendTriangleOverlays(context);

    for (const std::uint32_t node : context.selection->selectedNodes()) {
        applyHighlight(context, node);
    }
}

inline void MeshHighlight::removeHighlight()
{
    // Put the original binding back instead of rebuilding an equal one: material is content, the view only swaps it.
    for (auto& [geometry, original] : highlighted_) {
        if (geometry != nullptr) {
            geometry->setMaterial(std::move(original));
        }
    }
    highlighted_.clear();
    highlighted_leaves_.clear();
}

inline void MeshHighlight::removeOverlays()
{
    for (const auto& node : overlay_nodes_) {
        auto* group = node != nullptr ? dynamic_cast<vn::graphics::Group*>(node->parent()) : nullptr;
        if (group != nullptr) {
            group->removeChild(node.get());
        }
    }
    overlay_nodes_.clear();
    overlay_leaves_.clear();
}

inline void MeshHighlight::collectOwnLeaves(const vn::graphics::Node& node,
                                             const MeshScene* scene,
                                             const std::unordered_set<const vn::graphics::Geometry*>& overlay_leaves,
                                             std::vector<vn::sptr<vn::graphics::Geometry>>& out)
{
    const auto* group = dynamic_cast<const vn::graphics::Group*>(&node);
    if (group == nullptr) {
        return;
    }
    for (const auto& child : group->children()) {
        if (child == nullptr) {
            continue;
        }
        if (const auto geometry = vn::dynamic_pointer_cast<vn::graphics::Geometry>(child); geometry != nullptr) {
            if (!overlay_leaves.contains(geometry.get())) {
                out.push_back(geometry);
            }
        }
        else if (scene == nullptr || !scene->isModelNode(child.get())) {
            // A StateNode (or any non-model wrapper) belongs to THIS node; another model node's scene node is a
            // different model node and stops the walk.
            collectOwnLeaves(*child, scene, overlay_leaves, out);
        }
    }
}

inline void MeshHighlight::applyHighlight(const MeshHighlightContext& context, const std::uint32_t node)
{
    std::vector<vn::sptr<vn::graphics::Geometry>> leaves;
    for (const vn::graphics::Node* occurrence : context.scene->nodeOccurrences(node)) {
        if (occurrence == nullptr) {
            continue;
        }
        leaves.clear();
        collectOwnLeaves(*occurrence, context.scene, overlay_leaves_, leaves);
        // One highlight rule for node and triangle selection: a per-leaf instance preserves the base material's
        // culling and alpha instead of replacing them with a bare highlight asset.
        for (const vn::sptr<vn::graphics::Geometry>& leaf : leaves) {
            setLeafHighlighted(leaf, highlightBinding(*leaf));
        }
    }
}

inline void MeshHighlight::setLeafHighlighted(const vn::sptr<vn::graphics::Geometry>& leaf,
                                               vn::graphics::MaterialBinding material)
{
    if (leaf == nullptr) {
        return;
    }
    if (!highlighted_leaves_.contains(leaf.get())) {
        highlighted_.emplace_back(leaf, leaf->material());
        highlighted_leaves_.insert(leaf.get());
    }
    leaf->setMaterial(std::move(material));
}

inline vn::sptr<vn::graphics::Material> MeshHighlight::ensureHighlightMaterial()
{
    if (highlight_ == nullptr) {
        highlight_ = vn::make_shared<vn::graphics::Material>();
        highlight_->setBaseColor(kHighlightColor);
        highlight_->setRoughness(kHighlightRoughness);
    }
    return highlight_;
}

inline vn::graphics::MaterialBinding MeshHighlight::highlightBinding(const vn::graphics::Geometry& leaf)
{
    if (const auto cached = highlight_bindings_.find(&leaf); cached != highlight_bindings_.end()) {
        return cached->second;
    }
    const vn::graphics::MaterialBinding original = leaf.material();
    vn::graphics::MaterialBinding        binding;
    if (const auto asset = original.asset(); asset != nullptr) {
        auto instance = vn::make_shared<vn::graphics::MaterialInstance>(asset);
        instance->setBaseColor(kHighlightColor);
        instance->setRoughness(kHighlightRoughness);
        binding = vn::graphics::MaterialBinding(std::move(instance));
    }
    else {
        binding = vn::graphics::MaterialBinding(ensureHighlightMaterial());
    }
    highlight_bindings_.emplace(&leaf, binding);
    return binding;
}

inline vn::graphics::Group* MeshHighlight::overlayParent(const MeshHighlightContext& context,
                                                          const vn::graphics::Geometry* leaf,
                                                          const std::uint32_t node) const
{
    if (leaf == nullptr) {
        return nullptr;
    }
    if (auto* parent = dynamic_cast<vn::graphics::Group*>(leaf->parent()); parent != nullptr) {
        return parent;
    }
    const vn::sptr<vn::graphics::Node>& scene_node = context.scene != nullptr ? context.scene->nodeAt(node)
                                                                              : vn::sptr<vn::graphics::Node>{};
    return scene_node != nullptr ? dynamic_cast<vn::graphics::Group*>(scene_node.get()) : nullptr;
}

inline bool MeshHighlight::addOverlay(const MeshHighlightContext& context,
                                       const vn::sptr<vn::graphics::Geometry>& leaf,
                                       const std::uint32_t node,
                                       std::vector<std::uint32_t> indices,
                                       const vn::graphics::Topology topology,
                                       vn::graphics::MaterialBinding material)
{
    if (leaf == nullptr || indices.empty()) {
        return false;
    }
    const auto* const positions = leaf->buffer(vn::graphics::attributeLocation(vn::graphics::VertexAttribute::Position));
    const auto* const normals   = leaf->buffer(vn::graphics::attributeLocation(vn::graphics::VertexAttribute::Normal));
    if (positions == nullptr || positions->empty()) {
        return false;
    }
    auto* const parent = overlayParent(context, leaf.get(), node);
    if (parent == nullptr) {
        return false;
    }

    // The overlay copies only the channels the leaf actually draws with: a geometry without normals must still get
    // its triangle highlight overlay.
    auto overlay = vn::make_shared<vn::graphics::Geometry>();
    overlay->addBuffer(vn::graphics::attributeLocation(vn::graphics::VertexAttribute::Position),
                       vn::graphics::AttributeChannel::fromSlice(positions->scalarSlice(), positions->components));
    if (normals != nullptr && !normals->empty()) {
        overlay->addBuffer(vn::graphics::attributeLocation(vn::graphics::VertexAttribute::Normal),
                           vn::graphics::AttributeChannel::fromSlice(normals->scalarSlice(), normals->components));
    }
    auto index_buffer = vn::make_shared<vn::Buffer<std::uint32_t>>(std::move(indices));
    vn::graphics::Primitive primitive;
    primitive.topology = topology;
    primitive.indices  = vn::graphics::Primitive::IndexSpan::whole(index_buffer);
    overlay->setPrimitive(0u, std::move(primitive));
    overlay->setMaterial(std::move(material));

    auto state = vn::make_shared<vn::graphics::StateNode>();
    state->setLayers(MeshPickTool::kOverlayLayer);
    state->setPolygonOffset(kOverlayDepthOffset);
    state->addChild(overlay);

    parent->addChild(state);
    overlay_nodes_.push_back(state);
    overlay_leaves_.insert(overlay.get());
    return true;
}

inline void MeshHighlight::appendTriangleOverlays(const MeshHighlightContext& context)
{
    const std::span<const kit::TriangleRef> selected = context.selection->selectedTriangles();
    if (selected.empty() || context.model == nullptr || context.scene == nullptr) {
        return;
    }

    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> by_entry;
    for (const kit::TriangleRef& ref : selected) {
        by_entry[ref.entry].push_back(ref.triangle);
    }

    for (const MeshPlacement& placement : context.scene->placements()) {
        const auto found = by_entry.find(placement.entry);
        if (found == by_entry.end() || placement.entry >= context.model->meshes().size()) {
            continue;
        }
        const vn::models::Model::Entry& entry = context.model->meshes()[placement.entry];
        const auto* const               mesh  = vn::obj_cast<vn::models::Mesh>(entry.mesh.get());
        if (mesh == nullptr || placement.geometry == nullptr) {
            continue;
        }

        // The overlay reads the LEAF's channels, not the mesh's: a quad or mixed source was triangulated at the
        // graphics boundary, and the picture the user selected is the triangulated one.
        std::vector<std::uint32_t> indices;
        indices.reserve(found->second.size() * 3u);
        for (const std::uint32_t triangle : found->second) {
            const auto corners = mesh->triangleAt(triangle);
            if (corners) {
                indices.push_back((*corners)[0]);
                indices.push_back((*corners)[1]);
                indices.push_back((*corners)[2]);
            }
        }
        if (indices.empty()) {
            continue;
        }

        // Attach beside the leaf so the overlay inherits the leaf's transform AND a wrapping StateNode's state
        // (a double-sided source's cull mode); the model node is the fallback when the leaf has no group parent.
        (void)addOverlay(context, placement.geometry, placement.node, std::move(indices),
                         vn::graphics::Topology::Triangles,
                         vn::graphics::MaterialBinding(ensureHighlightMaterial()));
    }
}

} // namespace meshstudio
