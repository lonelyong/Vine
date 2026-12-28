#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <vine/Buffer.hpp>
#include <vine/Colorf.hpp>
#include <vine/Ptr.hpp>
#include <vine/brep/TopologyMap.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/MaterialBinding.hpp>
#include <vine/graphics/MaterialInstance.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/StateNode.hpp>

#include "BrepDisplayMap.hpp"
#include "BrepSelection.hpp"

namespace brepstudio
{

/// Three-state highlight decision for one visible placement.
enum class HighlightState : std::uint8_t
{
    None,
    All,
    Partial,
};

/// One selected element's triangle/segment span inside a placement's entry stream.
struct HighlightSpan {
    std::uint32_t first_ordinal{ 0 };
    std::uint32_t count{ 0 };
};

/// Highlight plan for one visible placement.
struct PlacementHighlight {
    std::uint32_t              placement{ 0 };
    HighlightState             state{ HighlightState::None };
    std::vector<HighlightSpan> spans; ///< Selected spans, filled only for Partial.
};

/**
 * @brief Plans per-placement three-state highlight from the current element selection.
 *
 * @details
 * - The walk starts from selected bodies/owners/elements and visits only their placements. A complete owner/kind
 *   selection is detected from its count and marks all its placements `All` without walking the elements.
 *
 * @note
 * - The count shortcut relies on the product invariant that every address held by @p selection names an element
 *   displayed by @p map; the view enforces that when it admits selection mutations. A free-form selection assembled
 *   against another map must be pruned against this one first.
 *
 * @param selection Current element selection.
 * @param map       Display map of the current scene.
 * @param visible   Predicate answering whether a placement id is visible.
 * @return One plan entry per affected visible placement, in placement order.
 */
[[nodiscard]] inline std::vector<PlacementHighlight>
planBrepPlacementHighlights(const BrepSelection& selection, const BrepDisplayMap& map,
                            const std::function<bool(std::uint32_t)>& visible)
{
    struct Entry {
        PlacementHighlight highlight;
        std::size_t        selected_ranges{ 0 };
    };

    // Visibility is a placement fact, not an element fact: one selection with many elements on the same placement
    // must not repeat the view's parent-chain visibility walk for every element.
    std::vector<std::optional<bool>> visibility(map.placements().size());
    const auto                        placement_visible = [&](const std::uint32_t placement) {
        if (placement >= visibility.size()) {
            return false;
        }
        std::optional<bool>& cached = visibility[placement];
        if (!cached.has_value()) {
            cached = visible(placement);
        }
        return *cached;
    };

    std::vector<Entry>                                 entries;
    std::unordered_map<std::uint32_t, std::size_t>     by_placement;
    const auto entry_for = [&](const std::uint32_t placement) -> Entry& {
        const auto found = by_placement.find(placement);
        if (found != by_placement.end()) {
            return entries[found->second];
        }
        Entry entry;
        entry.highlight.placement = placement;
        const std::size_t index = entries.size();
        entries.push_back(std::move(entry));
        by_placement.emplace(placement, index);
        return entries.back();
    };
    const auto mark_all = [&](const std::uint32_t placement) {
        if (!placement_visible(placement) || map.placementRanges(placement).empty()) {
            return;
        }
        Entry& entry = entry_for(placement);
        entry.highlight.state = HighlightState::All;
        entry.highlight.spans.clear();
    };

    for (const PlacedBody& body : selection.selectedBodies()) {
        for (const ElementKind kind : { ElementKind::Face, ElementKind::Edge }) {
            map.forEachBodyPlacement(body, kind, [&](const std::uint32_t placement, const BrepDisplayPlacement&) {
                mark_all(placement);
            });
        }
    }

    selection.forEachSelectedOwner([&](const PlacedBody& owner) {
        for (const ElementKind kind : { ElementKind::Face, ElementKind::Edge }) {
            const std::size_t selected_count = selection.count(owner, kind);
            if (selected_count == 0u) {
                continue;
            }
            if (selected_count == map.displayedElementCount(owner, kind)) {
                map.forEachBodyPlacement(owner, kind, [&](const std::uint32_t placement, const BrepDisplayPlacement&) {
                    mark_all(placement);
                });
                continue;
            }
            map.forEachElementPlacements(
              owner, kind, selection.selectedElementIds(owner, kind),
              [&](const std::uint32_t placement, const BrepDisplayRange& range) {
                  if (!placement_visible(placement) || map.placementRanges(placement).empty()) {
                      return;
                  }
                  Entry& entry = entry_for(placement);
                  if (entry.highlight.state == HighlightState::All) {
                      return;
                  }
                  entry.highlight.state = HighlightState::Partial;
                  entry.highlight.spans.push_back(HighlightSpan{ range.first_ordinal, range.count });
                  ++entry.selected_ranges;
              });
        }
    });

    std::vector<PlacementHighlight> plan;
    plan.reserve(entries.size());
    for (Entry& entry : entries) {
        if (entry.highlight.state != HighlightState::All) {
            const std::span<const BrepDisplayRange> ranges = map.placementRanges(entry.highlight.placement);
            if (entry.selected_ranges == 0u) {
                continue;
            }
            if (entry.selected_ranges >= ranges.size()) {
                entry.highlight.state = HighlightState::All;
                entry.highlight.spans.clear();
            }
            else {
                std::vector<HighlightSpan>& spans = entry.highlight.spans;
                std::sort(spans.begin(), spans.end(), [](const HighlightSpan& left, const HighlightSpan& right) {
                    return left.first_ordinal < right.first_ordinal;
                });
                std::size_t write = 0u;
                for (const HighlightSpan span : spans) {
                    if (write > 0u &&
                        spans[write - 1u].first_ordinal + spans[write - 1u].count == span.first_ordinal) {
                        spans[write - 1u].count += span.count;
                    }
                    else {
                        spans[write++] = span;
                    }
                }
                spans.resize(write);
                entry.highlight.state = HighlightState::Partial;
            }
        }
        plan.push_back(std::move(entry.highlight));
    }
    std::sort(plan.begin(), plan.end(), [](const PlacementHighlight& left, const PlacementHighlight& right) {
        return left.placement < right.placement;
    });
    return plan;
}


/**
 * @brief Everything the highlight pass reads: current selection, scene tables, display map and placement visibility.
 *
 * @details
 * - Pure scene transform of view state: writes only view-owned material bindings and overlay nodes; never enters the
 *   document, source or shared mesh buffers.
 */
struct BrepHighlightContext {
    const BrepSelection*                   selection{ nullptr };
    const BrepDisplayMap*                  display_map{ nullptr };
    std::span<const vn::sptr<vn::graphics::Node>> face_nodes;
    std::span<const vn::sptr<vn::graphics::Node>> edge_nodes;
    std::span<const std::uint32_t>         selected_node_indices;
    bool                                   edge_scene_active{ false };
    std::function<bool(std::uint32_t)>     placement_visible;
};

/**
 * @brief Applies node/element selection highlights to the scene and owns all highlight resources.
 *
 * @details
 * - A fully selected placement or a selected occurrence node switches the leaf's material binding to a cached
 *   `MaterialInstance` over its base material. A partially selected placement gets one overlay geometry sharing the
 *   leaf's position/normal channels with the selected triangle or segment indices. Overlays carry the dedicated
 *   overlay layer so the pick mask excludes them.
 * - The class mutates only view-owned presentation: original bindings are restored and overlays detached on clear.
 */
class BrepHighlight {
  public:
    /// Dedicated layer bit of selection highlight overlays; the pick mask excludes it.
    inline static constexpr std::uint32_t kOverlayLayer = 1u << 31;

    /// Polygon offset of a face highlight overlay in a split face/edge scene: between base face and edge.
    inline static constexpr vn::graphics::PolygonOffset kFaceOverlayDepthOffset{ -1.0F, -1.0F };

    /// Polygon offset of an overlay when no split face/edge scene pushes faces back.
    inline static constexpr vn::graphics::PolygonOffset kOverlayDepthOffset{ 1.0F, 1.0F };

    BrepHighlight() = default;

    /**
     * @brief Restores every leaf material, removes view overlays and forgets old-scene bindings.
     */
    void clearScene();

    /**
     * @brief Rebuilds highlights from @p context in one pass.
     *
     * @param context Current selection, display map, node tables and visibility predicate.
     */
    void apply(const BrepHighlightContext& context);

  private:
    bool addOverlay(const BrepHighlightContext& context, const vn::sptr<vn::graphics::Geometry>& leaf,
                    std::uint32_t node, std::vector<std::uint32_t> indices, vn::graphics::Topology topology,
                    vn::graphics::MaterialBinding material);

    void appendElementOverlays(const BrepHighlightContext& context, const std::vector<PlacementHighlight>& plan);

    void applyNodeHighlight(const BrepHighlightContext& context, std::uint32_t node);

    static void collectSubtreeLeaves(vn::graphics::Node& node,
                                     const std::unordered_set<const vn::graphics::Geometry*>& overlay_leaves,
                                     std::vector<vn::sptr<vn::graphics::Geometry>>& out);

    void removeHighlight();
    void removeOverlays();
    void setLeafHighlighted(const vn::sptr<vn::graphics::Geometry>& leaf, vn::graphics::MaterialBinding material);
    [[nodiscard]] vn::graphics::Group* overlayParent(const BrepHighlightContext& context,
                                                     const vn::graphics::Geometry* leaf, std::uint32_t node) const;
    vn::sptr<vn::graphics::Material> ensureHighlightMaterial();
    vn::graphics::MaterialBinding elementHighlightBinding(const vn::graphics::Geometry& leaf);

  private:
    std::vector<vn::sptr<vn::graphics::Node>> overlay_nodes_;
    std::unordered_set<const vn::graphics::Geometry*> overlay_leaves_;
    std::vector<std::pair<vn::sptr<vn::graphics::Geometry>, vn::graphics::MaterialBinding>> highlighted_;
    std::unordered_set<const vn::graphics::Geometry*> highlighted_leaves_;
    std::unordered_map<const vn::graphics::Geometry*, vn::graphics::MaterialBinding> element_highlight_bindings_;
    vn::sptr<vn::graphics::Material> highlight_;
};

inline void BrepHighlight::clearScene()
{
    removeHighlight();
    removeOverlays();
    element_highlight_bindings_.clear();
}

inline void BrepHighlight::apply(const BrepHighlightContext& context)
{
    removeHighlight();
    removeOverlays();
    if (context.selection == nullptr) {
        return;
    }
    if (context.display_map != nullptr && !context.display_map->empty()) {
        const std::vector<PlacementHighlight> plan =
          planBrepPlacementHighlights(*context.selection, *context.display_map, context.placement_visible);
        const std::span<const BrepDisplayPlacement> placements = context.display_map->placements();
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
    for (const std::uint32_t node : context.selected_node_indices) {
        applyNodeHighlight(context, node);
    }
}

inline void BrepHighlight::removeHighlight()
{
    for (auto& [geometry, original] : highlighted_) {
        if (geometry != nullptr) {
            geometry->setMaterial(std::move(original));
        }
    }
    highlighted_.clear();
    highlighted_leaves_.clear();
}

inline void BrepHighlight::removeOverlays()
{
    for (const auto& node : overlay_nodes_) {
        auto* group = node != nullptr ? vn::obj_cast<vn::graphics::Group>(node->parent()) : nullptr;
        if (group != nullptr) {
            group->removeChild(node.get());
        }
    }
    overlay_nodes_.clear();
    overlay_leaves_.clear();
}

inline void BrepHighlight::collectSubtreeLeaves(
  vn::graphics::Node& node, const std::unordered_set<const vn::graphics::Geometry*>& overlay_leaves,
  std::vector<vn::sptr<vn::graphics::Geometry>>& out)
{
    auto* group = vn::obj_cast<vn::graphics::Group>(&node);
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
        else {
            collectSubtreeLeaves(*child, overlay_leaves, out);
        }
    }
}

inline void BrepHighlight::applyNodeHighlight(const BrepHighlightContext& context, const std::uint32_t node)
{
    const bool has_face = node < context.face_nodes.size() && context.face_nodes[node] != nullptr;
    const bool has_edge = node < context.edge_nodes.size() && context.edge_nodes[node] != nullptr;
    if (!has_face && !has_edge) {
        return;
    }
    std::vector<vn::sptr<vn::graphics::Geometry>> leaves;
    if (has_face) {
        collectSubtreeLeaves(*context.face_nodes[node], overlay_leaves_, leaves);
    }
    if (has_edge) {
        collectSubtreeLeaves(*context.edge_nodes[node], overlay_leaves_, leaves);
    }
    for (const vn::sptr<vn::graphics::Geometry>& leaf : leaves) {
        if (leaf != nullptr) {
            setLeafHighlighted(leaf, elementHighlightBinding(*leaf));
        }
    }
}

inline void BrepHighlight::setLeafHighlighted(const vn::sptr<vn::graphics::Geometry>& leaf,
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

inline vn::sptr<vn::graphics::Material> BrepHighlight::ensureHighlightMaterial()
{
    if (highlight_ == nullptr) {
        highlight_ = vn::make_shared<vn::graphics::Material>();
        highlight_->setBaseColor(vn::Colorf(1.0f, 0.55f, 0.12f, 1.0f));
        highlight_->setRoughness(0.333f);
    }
    return highlight_;
}

inline vn::graphics::MaterialBinding BrepHighlight::elementHighlightBinding(const vn::graphics::Geometry& leaf)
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

inline vn::graphics::Group* BrepHighlight::overlayParent(const BrepHighlightContext& context,
                                                         const vn::graphics::Geometry* leaf,
                                                         const std::uint32_t node) const
{
    if (leaf == nullptr) {
        return nullptr;
    }
    if (auto* parent = vn::obj_cast<vn::graphics::Group>(leaf->parent()); parent != nullptr) {
        return parent;
    }
    if (node < context.face_nodes.size() && context.face_nodes[node] != nullptr) {
        return vn::obj_cast<vn::graphics::Group>(context.face_nodes[node].get());
    }
    if (node < context.edge_nodes.size() && context.edge_nodes[node] != nullptr) {
        return vn::obj_cast<vn::graphics::Group>(context.edge_nodes[node].get());
    }
    return nullptr;
}

inline bool BrepHighlight::addOverlay(const BrepHighlightContext& context,
                                      const vn::sptr<vn::graphics::Geometry>& leaf, const std::uint32_t node,
                                      std::vector<std::uint32_t> indices, const vn::graphics::Topology topology,
                                      vn::graphics::MaterialBinding material)
{
    if (leaf == nullptr || indices.empty()) {
        return false;
    }
    const auto* const positions =
      leaf->buffer(vn::graphics::attributeLocation(vn::graphics::VertexAttribute::Position));
    const auto* const normals =
      leaf->buffer(vn::graphics::attributeLocation(vn::graphics::VertexAttribute::Normal));
    if (positions == nullptr || positions->empty()) {
        return false;
    }
    auto* const parent = overlayParent(context, leaf.get(), node);
    if (parent == nullptr) {
        return false;
    }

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
    state->setLayers(kOverlayLayer);
    state->setPolygonOffset(context.edge_scene_active && topology == vn::graphics::Topology::Triangles
                              ? kFaceOverlayDepthOffset
                              : kOverlayDepthOffset);
    state->addChild(overlay);

    parent->addChild(state);
    overlay_nodes_.push_back(state);
    overlay_leaves_.insert(overlay.get());
    return true;
}

inline void BrepHighlight::appendElementOverlays(const BrepHighlightContext& context,
                                                 const std::vector<PlacementHighlight>& plan)
{
    if (context.display_map == nullptr) {
        return;
    }
    const std::span<const BrepDisplayPlacement> placements = context.display_map->placements();
    for (const PlacementHighlight& highlight : plan) {
        if (highlight.state != HighlightState::Partial || highlight.placement >= placements.size()) {
            continue;
        }
        const BrepDisplayPlacement&              placement = placements[highlight.placement];
        const vn::sptr<vn::graphics::Geometry>& leaf      = placement.geometry;
        if (leaf == nullptr) {
            continue;
        }
        const vn::graphics::Primitive* primitive = leaf->primitive(0u);
        if (primitive == nullptr) {
            continue;
        }
        const std::span<const std::uint32_t> source_indices = primitive->indices.span();
        const bool        indexed  = !source_indices.empty();
        const std::size_t stride   = placement.kind == ElementKind::Face ? 3u : 2u;

        std::size_t selected_count = 0u;
        for (const HighlightSpan& span : highlight.spans) {
            selected_count += static_cast<std::size_t>(span.count) * stride;
        }
        std::vector<std::uint32_t> indices;
        indices.reserve(selected_count);
        for (const HighlightSpan& span : highlight.spans) {
            const std::size_t begin = static_cast<std::size_t>(span.first_ordinal) * stride;
            const std::size_t count = static_cast<std::size_t>(span.count) * stride;
            if (indexed) {
                const std::size_t end = std::min(source_indices.size(), begin + count);
                if (begin < end) {
                    indices.insert(indices.end(), source_indices.begin() + static_cast<std::ptrdiff_t>(begin),
                                   source_indices.begin() + static_cast<std::ptrdiff_t>(end));
                }
            }
            else {
                const std::size_t end = std::min(leaf->vertexCount(), begin + count);
                for (std::size_t slot = begin; slot < end; ++slot) {
                    indices.push_back(static_cast<std::uint32_t>(slot));
                }
            }
        }
        if (indices.empty()) {
            continue;
        }
        const vn::graphics::Topology topology = placement.kind == ElementKind::Face
                                                  ? vn::graphics::Topology::Triangles
                                                  : vn::graphics::Topology::Lines;
        (void)addOverlay(context, leaf, placement.node, std::move(indices), topology, elementHighlightBinding(*leaf));
    }
}

} // namespace brepstudio
