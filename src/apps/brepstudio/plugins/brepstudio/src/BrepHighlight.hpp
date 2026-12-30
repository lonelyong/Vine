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
#include <vine/graphics/MaterialParameters.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/Scene.hpp>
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

/// One selected triangle/segment ordinal run inside a placement's entry stream; adjacent runs are coalesced.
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
    vn::graphics::Scene*                   face_scene{ nullptr };
    vn::graphics::Scene*                   edge_scene{ nullptr };
    std::function<bool(std::uint32_t)>     placement_visible;
};

/**
 * @brief Applies node/element selection highlights to the scene and owns all highlight resources.
 *
 * @details
 * - A fully selected placement or a selected occurrence node switches the leaf's material binding to one view-owned
 *   highlight binding: a `MaterialInstance` cached per complete base source material binding (asset/instance
 *   identity, revisions and override state), shared by every highlighted leaf of that base material in this view, or
 *   the view's fallback `Material` when the base binding is empty. The clone inherits or copies the base material's
 *   shading, culling and alpha state before applying highlight values. A partially selected placement gets one
 *   overlay geometry sharing the leaf's position/normal channels with the selected triangle or segment indices.
 *   Overlays carry the dedicated overlay layer so the pick mask excludes them.
 * - When @ref BrepHighlightContext carries the scenes it mutates, one edit batch brackets every material rebind and
 *   overlay node on both the face and split edge scenes, so one publication follows the whole selection change.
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
    /// Complete identity of one base source material binding used as the view's highlight cache key.
    struct BaseMaterialKey {
        enum class Kind : std::uint8_t {
            Empty,
            Asset,
            Instance,
        };

        Kind                   kind{ Kind::Empty };
        vn::graphics::MaterialId asset{};
        vn::graphics::MaterialId instance{};
        std::uint64_t          asset_revision{ 0 };
        std::uint64_t          instance_revision{ 0 };
        std::uint32_t          override_bits{ 0 };

        friend bool operator==(const BaseMaterialKey&, const BaseMaterialKey&) = default;
    };

    /// Hashes every field that distinguishes one base material binding from another.
    struct BaseMaterialKeyHash {
        std::size_t operator()(const BaseMaterialKey& key) const noexcept
        {
            std::size_t hash = std::hash<std::uint64_t>{}(key.asset.handle().bits());
            const auto  combine = [&hash](const std::uint64_t value) {
                hash ^= std::hash<std::uint64_t>{}(value) + static_cast<std::size_t>(0x9e3779b97f4a7c15ULL) +
                        (hash << 6u) + (hash >> 2u);
            };
            combine(key.instance.handle().bits());
            combine(static_cast<std::uint64_t>(key.kind));
            combine(key.asset_revision);
            combine(key.instance_revision);
            combine(key.override_bits);
            return hash;
        }
    };

    /**
     * @brief Attaches one view-owned overlay geometry for a partially selected placement.
     *
     * @details
     * - Shares the leaf's position/normal channels as slices, owns a new index buffer and one primitive, sets the
     *   dedicated overlay layer on a wrapping StateNode (excluded from picking) and applies the placement-appropriate
     *   polygon offset. The overlay is parented under the leaf's model-node group and remembered for removal.
     *
     * @param context  Current highlight context (scenes and split-edge state).
     * @param leaf     Placement geometry whose channels are shared.
     * @param node     Model node index owning the placement.
     * @param indices  Selected triangle or line indices copied into the overlay buffer.
     * @param topology Primitive topology (Triangles for face chunks, Lines for edge chunks).
     * @param material Highlight binding applied to the overlay.
     * @return true when the overlay was attached.
     */
    bool addOverlay(const BrepHighlightContext& context, const vn::sptr<vn::graphics::Geometry>& leaf,
                    std::uint32_t node, std::vector<std::uint32_t> indices, vn::graphics::Topology topology,
                    vn::graphics::MaterialBinding material);

    /**
     * @brief Builds one overlay per partially selected placement from the planned ordinal spans.
     *
     * @param context Current highlight context; borrowed.
     * @param plan    Placement highlight plan; only Partial rows with selected spans produce an overlay.
     */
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
    void pruneUnusedHighlightBindings();
    [[nodiscard]] static BaseMaterialKey baseMaterialKey(const vn::graphics::MaterialBinding& binding) noexcept;
    [[nodiscard]] static vn::graphics::MaterialBinding
    createHighlightBinding(const vn::graphics::MaterialBinding& base_binding);

  private:
    std::vector<vn::sptr<vn::graphics::Node>> overlay_nodes_;
    std::unordered_set<const vn::graphics::Geometry*> overlay_leaves_;
    std::vector<std::pair<vn::sptr<vn::graphics::Geometry>, vn::graphics::MaterialBinding>> highlighted_;
    std::unordered_set<const vn::graphics::Geometry*> highlighted_leaves_;
    std::unordered_map<BaseMaterialKey, vn::graphics::MaterialBinding, BaseMaterialKeyHash> element_highlight_bindings_;
    std::unordered_set<BaseMaterialKey, BaseMaterialKeyHash> applied_highlight_keys_;
    vn::sptr<vn::graphics::Material> highlight_;
};

inline void BrepHighlight::clearScene()
{
    removeHighlight();
    removeOverlays();
    element_highlight_bindings_.clear();
    applied_highlight_keys_.clear();
}

inline void BrepHighlight::apply(const BrepHighlightContext& context)
{
    std::optional<vn::graphics::Scene::Edit> face_batch;
    std::optional<vn::graphics::Scene::Edit> edge_batch;
    if (context.face_scene != nullptr) {
        face_batch.emplace(*context.face_scene);
    }
    if (context.edge_scene != nullptr && context.edge_scene != context.face_scene) {
        edge_batch.emplace(*context.edge_scene);
    }
    applied_highlight_keys_.clear();
    removeHighlight();
    removeOverlays();
    if (context.selection == nullptr) {
        pruneUnusedHighlightBindings();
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
            if (leaf != nullptr && !highlighted_leaves_.contains(leaf.get())) {
                setLeafHighlighted(leaf, elementHighlightBinding(*leaf));
            }
        }
        appendElementOverlays(context, plan);
    }
    for (const std::uint32_t node : context.selected_node_indices) {
        applyNodeHighlight(context, node);
    }
    pruneUnusedHighlightBindings();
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
        // A leaf can already be highlighted by an ancestor or overlapping selected occurrence in this same apply;
        // its material is then the view's highlight instance, not the base binding. Recomputing the cache key from
        // that instance would mint a second highlight binding for the same leaf (and split backend material identity).
        if (leaf != nullptr && !highlighted_leaves_.contains(leaf.get())) {
            setLeafHighlighted(leaf, elementHighlightBinding(*leaf));
        }
    }
}

inline void BrepHighlight::setLeafHighlighted(const vn::sptr<vn::graphics::Geometry>& leaf,
                                               vn::graphics::MaterialBinding material)
{
    if (leaf == nullptr || highlighted_leaves_.contains(leaf.get())) {
        return;
    }
    highlighted_.emplace_back(leaf, leaf->material());
    highlighted_leaves_.insert(leaf.get());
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

inline BrepHighlight::BaseMaterialKey BrepHighlight::baseMaterialKey(const vn::graphics::MaterialBinding& binding) noexcept
{
    BaseMaterialKey key;
    if (binding.empty()) {
        key.kind = BaseMaterialKey::Kind::Empty;
        return key;
    }
    const vn::sptr<vn::graphics::Material> asset = binding.asset();
    key.asset = asset != nullptr ? asset->id() : vn::graphics::MaterialId{};
    key.asset_revision = asset != nullptr ? asset->revision() : 0u;
    if (const vn::sptr<vn::graphics::MaterialInstance> instance = binding.instance(); instance != nullptr) {
        key.kind                = BaseMaterialKey::Kind::Instance;
        key.instance            = instance->id();
        key.instance_revision   = instance->revision();
        key.override_bits       = instance->overrideMask().bits();
    }
    else {
        key.kind = BaseMaterialKey::Kind::Asset;
    }
    return key;
}

inline vn::graphics::MaterialBinding
BrepHighlight::createHighlightBinding(const vn::graphics::MaterialBinding& base_binding)
{
    const vn::graphics::MaterialParameters& base = base_binding.resolved();
    const vn::sptr<vn::graphics::Material>  asset = base_binding.asset();
    const vn::sptr<vn::graphics::MaterialInstance> base_instance = base_binding.instance();
    auto instance = vn::make_shared<vn::graphics::MaterialInstance>(asset);
    if (base_instance != nullptr) {
        const vn::graphics::MaterialParameterMask mask = base_instance->overrideMask();
        if (mask.has(vn::graphics::MaterialParameterId::BaseColor)) {
            instance->setBaseColor(base.base_color);
        }
        if (mask.has(vn::graphics::MaterialParameterId::Emissive)) {
            instance->setEmissive(base.emissive);
        }
        if (mask.has(vn::graphics::MaterialParameterId::Metallic)) {
            instance->setMetallic(base.metallic);
        }
        if (mask.has(vn::graphics::MaterialParameterId::Roughness)) {
            instance->setRoughness(base.roughness);
        }
        if (mask.has(vn::graphics::MaterialParameterId::Occlusion)) {
            instance->setOcclusion(base.occlusion);
        }
        if (mask.has(vn::graphics::MaterialParameterId::NormalScale)) {
            instance->setNormalScale(base.normal_scale);
        }
        if (mask.has(vn::graphics::MaterialParameterId::OcclusionStrength)) {
            instance->setOcclusionStrength(base.occlusion_strength);
        }
        if (mask.has(vn::graphics::MaterialParameterId::AlphaMode)) {
            instance->setAlphaMode(base.alpha_mode);
        }
        if (mask.has(vn::graphics::MaterialParameterId::AlphaCutoff)) {
            instance->setAlphaCutoff(base.alpha_cutoff);
        }
        if (mask.has(vn::graphics::MaterialParameterId::DoubleSided) && base.double_sided.has_value()) {
            instance->setDoubleSided(*base.double_sided);
        }
        const auto copy_texture = [&instance, &base, &mask](const vn::graphics::TextureSlot slot) {
            const vn::graphics::MaterialParameterId item = vn::graphics::materialParameterIdOf(slot);
            if (!mask.has(item)) {
                return;
            }
            const vn::graphics::TextureSlotBinding& slot_binding =
              base.textures[static_cast<std::size_t>(slot)];
            instance->setTexture(slot, slot_binding.texture, slot_binding.sampler);
        };
        copy_texture(vn::graphics::TextureSlot::BaseColor);
        copy_texture(vn::graphics::TextureSlot::MetallicRoughness);
        copy_texture(vn::graphics::TextureSlot::Normal);
        copy_texture(vn::graphics::TextureSlot::Occlusion);
        copy_texture(vn::graphics::TextureSlot::Emissive);
    }
    instance->setBaseColor(vn::Colorf(1.0f, 0.55f, 0.12f, base.base_color.a));
    instance->setRoughness(0.333f);
    return vn::graphics::MaterialBinding(std::move(instance));
}

inline vn::graphics::MaterialBinding BrepHighlight::elementHighlightBinding(const vn::graphics::Geometry& leaf)
{
    const vn::graphics::MaterialBinding original = leaf.material();
    const BaseMaterialKey               key      = baseMaterialKey(original);
    applied_highlight_keys_.insert(key);
    if (const auto cached = element_highlight_bindings_.find(key); cached != element_highlight_bindings_.end()) {
        return cached->second;
    }
    vn::graphics::MaterialBinding binding;
    if (original.empty()) {
        binding = vn::graphics::MaterialBinding(ensureHighlightMaterial());
    }
    else {
        binding = createHighlightBinding(original);
    }
    element_highlight_bindings_.emplace(key, binding);
    return binding;
}

inline void BrepHighlight::pruneUnusedHighlightBindings()
{
    for (auto it = element_highlight_bindings_.begin(); it != element_highlight_bindings_.end();) {
        if (!applied_highlight_keys_.contains(it->first)) {
            it = element_highlight_bindings_.erase(it);
        }
        else {
            ++it;
        }
    }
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
