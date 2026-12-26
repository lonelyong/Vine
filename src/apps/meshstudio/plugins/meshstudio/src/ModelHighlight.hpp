#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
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
#include <vine/graphics/MaterialInstance.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/StateNode.hpp>
#include <vine/models/Model.hpp>

#include "ModelElements.hpp"
#include "ModelPickTool.hpp"
#include "ModelSelection.hpp"

namespace meshstudio
{

/**
 * @brief Everything the highlight pass needs to read: the current model, scene map, selection and placement visibility.
 *
 * @details
 * - The highlight pass is a pure scene transform of this view state: it reads the selection and the display map and
 *   writes only view-owned materials and overlay nodes. Overlays and bindings never enter the document or shared
 *   mesh buffers.
 */
struct ModelHighlightContext {
    const vn::models::Model* model{ nullptr };
    const ElementDisplayMap* display_map{ nullptr };
    const ModelSelection*    selection{ nullptr };
    std::span<const vn::sptr<vn::graphics::Node>> face_nodes;
    std::span<const vn::sptr<vn::graphics::Node>> edge_nodes;
    const std::unordered_set<const vn::graphics::Node*>* model_nodes{ nullptr };
    bool                                                 edge_scene_active{ false };
    std::function<bool(std::uint32_t)>                   placement_visible;
};

/**
 * @brief Applies the current point/element selection to the scene and owns all highlight scene resources.
 *
 * @details
 * - One display rule for node and element selection: a fully selected placement or a selected node switches the
 *   leaf's material binding to a cached `MaterialInstance` over its base material (preserving culling and alpha);
 *   a partially selected placement gets one overlay `Geometry` per placement sharing the leaf's vertex channels.
 * - The class owns every scene mutation the highlight needs: base-binding restoration, overlay nodes, the per-leaf
 *   binding cache and the shared highlight material. The view only supplies the scene facts and calls `apply()`;
 *   on content replacement it calls `clearScene()` before dropping the old roots.
 * - Overlays carry only the position channel, plus normals when the leaf has them, so chunks tessellated without
 *   normals still highlight correctly. Triangle selection overlays use the same wrapper, layer bit and depth policy.
 */
class ModelHighlight {
  public:
    ModelHighlight() = default;

    /**
     * @brief Restores every leaf material, removes all view overlays and forgets bindings tied to the old scene.
     */
    void clearScene();

    /**
     * @brief Rebuilds every highlight from @p context in one pass.
     *
     * @param context Current model, display map, selection, node tables and visibility predicate; borrowed.
     */
    void apply(const ModelHighlightContext& context);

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
    bool addOverlay(const ModelHighlightContext& context,
                    const vn::sptr<vn::graphics::Geometry>& leaf,
                    std::uint32_t node,
                    std::vector<std::uint32_t> indices,
                    vn::graphics::Topology topology,
                    vn::graphics::MaterialBinding material);

    /// Appends one overlay per Partial highlight plan entry, sharing the placement's vertex channels.
    void appendElementOverlays(const ModelHighlightContext& context, const std::vector<PlacementHighlight>& plan);

    /// Appends triangle-selection overlays: one index buffer per selected entry, sharing the leaf channels.
    void appendTriangleOverlays(const ModelHighlightContext& context);

    /// Highlights every leaf owned by one model node through the shared element binding path.
    void applyHighlight(const ModelHighlightContext& context, std::uint32_t node);

    /// Collects this model node's own leaves (stopping at another model node's scene node).
    static void collectOwnLeaves(vn::graphics::Node& node,
                                 const std::unordered_set<const vn::graphics::Node*>* model_nodes,
                                 const std::unordered_set<const vn::graphics::Geometry*>& overlay_leaves,
                                 std::vector<vn::sptr<vn::graphics::Geometry>>& out);

    /// Restores each highlighted leaf's original material and clears the record.
    void removeHighlight();

    /// Removes every overlay node this view added and forgets its leaves.
    void removeOverlays();

    /// Highlights a leaf through a view-owned material binding, remembering its base binding once.
    void setLeafHighlighted(const vn::sptr<vn::graphics::Geometry>& leaf, vn::graphics::MaterialBinding material);

    /// Returns the parent group an overlay for @p leaf should attach to.
    [[nodiscard]] vn::graphics::Group* overlayParent(const ModelHighlightContext& context,
                                                     const vn::graphics::Geometry* leaf,
                                                     std::uint32_t node) const;

    /// Returns the shared highlight material, creating it once.
    vn::sptr<vn::graphics::Material> ensureHighlightMaterial();

    /// Builds or returns the cached highlight binding over one leaf's base material.
    vn::graphics::MaterialBinding elementHighlightBinding(const vn::graphics::Geometry& leaf);

  public:
    /// Polygon offset of a face highlight overlay in a split face/edge scene: between base face and edge.
    inline static constexpr vn::graphics::PolygonOffset kFaceOverlayDepthOffset{ -1.0F, -1.0F };

    /// Polygon offset of an overlay when no split face/edge scene pushes faces back.
    inline static constexpr vn::graphics::PolygonOffset kOverlayDepthOffset{ 1.0F, 1.0F };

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
    std::unordered_map<const vn::graphics::Geometry*, vn::graphics::MaterialBinding> element_highlight_bindings_;
    /// Shared highlight material (created on first use).
    vn::sptr<vn::graphics::Material> highlight_;
};

inline void ModelHighlight::clearScene()
{
    removeHighlight();
    removeOverlays();
    element_highlight_bindings_.clear();
}

inline void ModelHighlight::apply(const ModelHighlightContext& context)
{
    removeHighlight();
    removeOverlays();
    if (context.selection == nullptr) {
        return;
    }

    appendTriangleOverlays(context);

    if (context.display_map != nullptr && context.display_map->topology() != nullptr) {
        const std::vector<PlacementHighlight> plan =
          planPlacementHighlights(context.selection->elements(), *context.display_map, context.placement_visible);
        const std::span<const ElementPlacement> placements = context.display_map->placements();
        for (const PlacementHighlight& highlight : plan) {
            if (highlight.state != HighlightState::All || highlight.placement >= placements.size()) {
                continue;
            }
            const vn::sptr<vn::graphics::Geometry>& leaf = placements[highlight.placement].geometry;
            if (leaf != nullptr) {
                setLeafHighlighted(leaf, elementHighlightBinding(*leaf));
            }
        }
        appendElementOverlays(context, plan);
    }

    if (const auto node = context.selection->selectedNode(); node.has_value()) {
        applyHighlight(context, *node);
    }
}

inline void ModelHighlight::removeHighlight()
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

inline void ModelHighlight::removeOverlays()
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

inline void ModelHighlight::collectOwnLeaves(vn::graphics::Node& node,
                                             const std::unordered_set<const vn::graphics::Node*>* model_nodes,
                                             const std::unordered_set<const vn::graphics::Geometry*>& overlay_leaves,
                                             std::vector<vn::sptr<vn::graphics::Geometry>>& out)
{
    auto* group = dynamic_cast<vn::graphics::Group*>(&node);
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
        else if (model_nodes == nullptr || !model_nodes->contains(child.get())) {
            // A StateNode (or any non-model wrapper) belongs to THIS node; another model node's scene node is a
            // different part and stops the walk.
            collectOwnLeaves(*child, model_nodes, overlay_leaves, out);
        }
    }
}

inline void ModelHighlight::applyHighlight(const ModelHighlightContext& context, std::uint32_t node)
{
    const bool has_face_node = node < context.face_nodes.size() && context.face_nodes[node] != nullptr;
    const bool has_edge_node = node < context.edge_nodes.size() && context.edge_nodes[node] != nullptr;
    if (!has_face_node && !has_edge_node) {
        return;
    }

    std::vector<vn::sptr<vn::graphics::Geometry>> leaves;
    if (has_face_node) {
        collectOwnLeaves(*context.face_nodes[node], context.model_nodes, overlay_leaves_, leaves);
    }
    if (has_edge_node) {
        collectOwnLeaves(*context.edge_nodes[node], context.model_nodes, overlay_leaves_, leaves);
    }
    // One highlight rule for node and element selection: a per-leaf instance preserves the base material's culling
    // and alpha instead of replacing them with a bare highlight asset.
    for (const vn::sptr<vn::graphics::Geometry>& leaf : leaves) {
        setLeafHighlighted(leaf, elementHighlightBinding(*leaf));
    }
}

inline void ModelHighlight::setLeafHighlighted(const vn::sptr<vn::graphics::Geometry>& leaf,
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

inline vn::sptr<vn::graphics::Material> ModelHighlight::ensureHighlightMaterial()
{
    if (highlight_ == nullptr) {
        highlight_ = vn::make_shared<vn::graphics::Material>();
        // Roughness from the shininess this highlight used to state (16), by sqrt(2 / (n + 2)).
        highlight_->setBaseColor(vn::Colorf(1.0f, 0.55f, 0.12f, 1.0f));
        highlight_->setRoughness(0.333f);
    }
    return highlight_;
}

inline vn::graphics::MaterialBinding ModelHighlight::elementHighlightBinding(const vn::graphics::Geometry& leaf)
{
    if (const auto cached = element_highlight_bindings_.find(&leaf); cached != element_highlight_bindings_.end()) {
        return cached->second;
    }
    const vn::graphics::MaterialBinding original = leaf.material();
    vn::graphics::MaterialBinding        binding;
    if (const auto asset = original.asset(); asset != nullptr) {
        auto instance = vn::make_shared<vn::graphics::MaterialInstance>(asset);
        instance->setBaseColor(vn::Colorf(1.0f, 0.55f, 0.12f, 1.0f));
        instance->setRoughness(0.333f);
        binding = vn::graphics::MaterialBinding(std::move(instance));
    }
    else {
        binding = vn::graphics::MaterialBinding(ensureHighlightMaterial());
    }
    element_highlight_bindings_.emplace(&leaf, binding);
    return binding;
}

inline vn::graphics::Group* ModelHighlight::overlayParent(const ModelHighlightContext& context,
                                                          const vn::graphics::Geometry* leaf,
                                                          std::uint32_t node) const
{
    if (leaf == nullptr) {
        return nullptr;
    }
    if (auto* parent = dynamic_cast<vn::graphics::Group*>(leaf->parent()); parent != nullptr) {
        return parent;
    }
    if (node < context.face_nodes.size() && context.face_nodes[node] != nullptr) {
        return dynamic_cast<vn::graphics::Group*>(context.face_nodes[node].get());
    }
    if (node < context.edge_nodes.size() && context.edge_nodes[node] != nullptr) {
        return dynamic_cast<vn::graphics::Group*>(context.edge_nodes[node].get());
    }
    return nullptr;
}

inline bool ModelHighlight::addOverlay(const ModelHighlightContext& context,
                                       const vn::sptr<vn::graphics::Geometry>& leaf,
                                       std::uint32_t node,
                                       std::vector<std::uint32_t> indices,
                                       vn::graphics::Topology topology,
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

    // The overlay copies only the channels the leaf actually draws with: a geometry without normals (for example a
    // face or edge chunk tessellated without normals) must still get its partial-selection overlay.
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
    state->setLayers(ModelPickTool::kOverlayLayer);
    // In a split face/edge scene the base faces sit at the scene's negative offset and the edges at zero: a face
    // overlay uses the intermediate offset so it stays in front of its base face yet behind the edge line drawn over
    // the boundary. Without an edge scene the usual positive offset lifts the overlay over a face at zero offset.
    state->setPolygonOffset(context.edge_scene_active && topology == vn::graphics::Topology::Triangles
                              ? kFaceOverlayDepthOffset
                              : kOverlayDepthOffset);
    state->addChild(overlay);

    parent->addChild(state);
    overlay_nodes_.push_back(state);
    overlay_leaves_.insert(overlay.get());
    return true;
}

inline void ModelHighlight::appendElementOverlays(const ModelHighlightContext& context,
                                                  const std::vector<PlacementHighlight>& plan)
{
    if (context.display_map == nullptr) {
        return;
    }
    const std::span<const ElementPlacement> placements = context.display_map->placements();
    for (const PlacementHighlight& highlight : plan) {
        if (highlight.state != HighlightState::Partial || highlight.placement >= placements.size()) {
            continue;
        }
        const ElementPlacement&                  placement = placements[highlight.placement];
        const vn::sptr<vn::graphics::Geometry>& leaf      = placement.geometry;
        if (leaf == nullptr) {
            continue;
        }
        const vn::graphics::Primitive* primitive = leaf->primitive(0u);
        if (primitive == nullptr) {
            continue;
        }
        const std::span<const std::uint32_t> source_indices = primitive->indices.span();
        const bool indexed   = !source_indices.empty();
        const std::size_t stride = placement.kind == ElementKind::Face ? 3u : 2u;

        std::size_t selected_count = 0u;
        for (const HighlightSpan& span : highlight.spans) {
            selected_count += static_cast<std::size_t>(span.count) * stride;
        }
        std::vector<std::uint32_t> indices;
        indices.reserve(selected_count);
        for (const HighlightSpan& span : highlight.spans) {
            for (std::uint32_t element = 0u; element < span.count; ++element) {
                const std::size_t ordinal = static_cast<std::size_t>(span.first_ordinal) + element;
                for (std::size_t corner = 0u; corner < stride; ++corner) {
                    const std::size_t slot = ordinal * stride + corner;
                    if (indexed) {
                        if (slot < source_indices.size()) {
                            indices.push_back(source_indices[slot]);
                        }
                    }
                    else if (slot < leaf->vertexCount()) {
                        indices.push_back(static_cast<std::uint32_t>(slot));
                    }
                }
            }
        }
        if (indices.empty()) {
            continue;
        }
        const vn::graphics::Topology topology =
          placement.kind == ElementKind::Face ? vn::graphics::Topology::Triangles : vn::graphics::Topology::Lines;
        (void)addOverlay(context, leaf, placement.node, std::move(indices), topology, elementHighlightBinding(*leaf));
    }
}

inline void ModelHighlight::appendTriangleOverlays(const ModelHighlightContext& context)
{
    const std::span<const kit::TriangleRef> selected = context.selection->selectedTriangles();
    if (selected.empty() || context.model == nullptr || context.display_map == nullptr) {
        return;
    }

    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> by_entry;
    for (const kit::TriangleRef& ref : selected) {
        by_entry[ref.entry].push_back(ref.triangle);
    }

    for (const ElementPlacement& placement : context.display_map->placements()) {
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
