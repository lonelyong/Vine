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

#include <vine/Ptr.hpp>
#include <vine/brep/Edit.hpp>
#include <vine/brep/Source.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/brep/TopologyMap.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/Scene.hpp>

namespace brepstudio
{

/// Which B-rep element table an address names.
enum class ElementKind : std::uint8_t
{
    Face,
    Edge,
};

/// Active pick kind; one click or command consumes only the kind it names.
enum class PickKind : std::uint8_t
{
    Part,
    Face,
    Edge,
};

/// @return True when @p kind names a B-rep face or edge element.
constexpr bool isElementPick(PickKind kind) noexcept
{
    return kind == PickKind::Face || kind == PickKind::Edge;
}

/// @return The element table @p kind addresses, or no value for the node/part domain.
constexpr std::optional<ElementKind> elementKindOf(PickKind kind) noexcept
{
    switch (kind) {
    case PickKind::Face:
        return ElementKind::Face;
    case PickKind::Edge:
        return ElementKind::Edge;
    case PickKind::Part:
        break;
    }
    return std::nullopt;
}

/**
 * @brief One selected element address: stable product occurrence plus stable source element identity.
 *
 * @details
 * - `occurrence` is the source occurrence path from the assembly snapshot root to the placed part instance;
 *   `part`/`body` are stable definition ids and `element` is the stable source `ElementId` inside that body.
 * - The address never stores a display ordinal or model-node index: ordinal-to-element resolution belongs to
 *   `BrepDisplayMap` and is revision-local, while occurrence paths and source ids survive edits and projection
 *   rebuilds.
 */
struct BrepElementAddress {
    vn::brep::OccurrencePath occurrence;                 ///< Occurrence path of the placed part instance.
    vn::brep::PartId         part;                       ///< Stable source part definition id.
    vn::brep::BodyId         body;                       ///< Stable source body definition id inside @ref part.
    ElementKind              kind{ ElementKind::Face };  ///< Face or edge table.
    vn::brep::ElementId      element;                    ///< Stable source element id inside the body.

    friend bool operator==(const BrepElementAddress&, const BrepElementAddress&) = default;
};

/// Hash of `BrepElementAddress` for the selection set.
struct BrepElementAddressHash {
    /**
     * @brief Hashes one address.
     *
     * @param address Address to hash.
     * @return Combined hash value.
     */
    std::size_t operator()(const BrepElementAddress& address) const noexcept
    {
        std::size_t hash = vn::brep::OccurrencePathHash{}(address.occurrence);
        hash ^= static_cast<std::size_t>(address.part.value()) + 0x9e3779b97f4a7c15ULL + (hash << 6u) + (hash >> 2u);
        hash ^= static_cast<std::size_t>(address.body.value()) + 0x9e3779b97f4a7c15ULL + (hash << 6u) + (hash >> 2u);
        hash ^= static_cast<std::size_t>(address.kind) + 0x9e3779b97f4a7c15ULL + (hash << 6u) + (hash >> 2u);
        hash ^= static_cast<std::size_t>(address.element.value()) + 0x9e3779b97f4a7c15ULL + (hash << 6u) + (hash >> 2u);
        return hash;
    }
};

/**
 * @brief One displayed geometry leaf and the model reference it draws.
 *
 * @details
 * - `geometry` is the placement identity; `node`/`entry` name the model node and entry the leaf draws; `kind` selects
 *   the face or edge topology table of the body placed at that node/entry.
 */
struct BrepDisplayPlacement {
    vn::sptr<vn::graphics::Geometry> geometry; ///< Drawn geometry leaf.
    std::uint32_t                    node{ 0 }; ///< Model node that placed the entry.
    std::uint32_t                    entry{ 0 }; ///< Model entry index the leaf draws.
    ElementKind                      kind{ ElementKind::Face };
};

/// One tessellated element's triangle/segment span inside one placement's entry stream.
struct BrepDisplayRange {
    std::uint32_t        first_ordinal{ 0 };
    std::uint32_t        count{ 0 };
    BrepElementAddress   address{};
};

/**
 * @brief Product-owned bidirectional lookup between draw hits and source element addresses.
 *
 * @details
 * - Built from the current source assembly, its `AssemblyTopology`, and the scene placements; derived, never stored
 *   in the model, topology map or geometry. It maps `(geometry, primitive, triangle/segment ordinal)` to an
 *   occurrence-path-qualified `BrepElementAddress` and answers which placements display an address.
 * - A shared part definition reused by two occurrence paths has two placements with different source paths; their
 *   element addresses therefore remain distinct even though both draw the same shared chunk entry and mesh buffer.
 * - Chunk entries carry primitive 0 only. An element record without an `ElementSpan` has no placement and never maps.
 */
class BrepDisplayMap {
  public:
    BrepDisplayMap() = default;

    /**
     * @brief Builds the display map for one assembly revision and one scene's placements.
     *
     * @param assembly   Source assembly snapshot paired with @p topology.
     * @param topology   `AssemblyTopology` of the current projection.
     * @param placements Displayed placements in deterministic scene order.
     */
    void build(vn::sptr<const vn::brep::Assembly>            assembly,
               vn::sptr<const vn::brep::AssemblyTopology>        topology,
               std::vector<BrepDisplayPlacement>                 placements);

    /**
     * @brief Resolves a hit on a known placement to its element address.
     *
     * @param placement_index Index into placements().
     * @param primitive_index Hit primitive; only primitive 0 maps.
     * @param ordinal         Triangle ordinal (face) or line-segment ordinal (edge) inside the entry stream.
     * @return The element address, or no value when the placement/primitive/ordinal has no tessellated record.
     */
    std::optional<BrepElementAddress> resolve(std::uint32_t placement_index, std::uint32_t primitive_index,
                                              std::size_t ordinal) const;

    /**
     * @brief Resolves a hit on a geometry leaf to its element address.
     *
     * @param geometry        Hit geometry leaf.
     * @param primitive_index Hit primitive.
     * @param ordinal         Triangle or segment ordinal.
     * @return The element address, or no value when the leaf is not a mapped placement or the hit has no record.
     */
    std::optional<BrepElementAddress> resolve(const vn::graphics::Geometry* geometry, std::uint32_t primitive_index,
                                              std::size_t ordinal) const;

    /**
     * @brief Returns every placement that displays @p address.
     *
     * @param address Address to look up.
     * @return Placement indices in placement order; empty when the address is unknown or untessellated.
     */
    [[nodiscard]] std::vector<std::uint32_t> placementsOf(const BrepElementAddress& address) const;

    /**
     * @brief Returns the placement that draws @p geometry.
     *
     * @param geometry Geometry leaf; may be null.
     * @return Borrowed placement, or null when @p geometry is not a placement of this map.
     */
    [[nodiscard]] const BrepDisplayPlacement* placementOf(const vn::graphics::Geometry* geometry) const noexcept;

    /**
     * @brief Returns the element ranges displayed by one placement.
     *
     * @param placement_index Index into placements().
     * @return Borrowed ranges sorted by first ordinal; empty for an invalid placement or no element spans.
     */
    [[nodiscard]] std::span<const BrepDisplayRange> placementRanges(std::uint32_t placement_index) const;

    /// @return Paint placements in deterministic scene order.
    [[nodiscard]] std::span<const BrepDisplayPlacement> placements() const noexcept
    {
        return placements_;
    }

    /// @return Source assembly paired with this map, or null for an empty map.
    [[nodiscard]] vn::rptr<const vn::brep::Assembly> assembly() const noexcept
    {
        return assembly_.get();
    }

    /// @return Projection sidecar paired with this map, or null for an empty map.
    [[nodiscard]] vn::rptr<const vn::brep::AssemblyTopology> topology() const noexcept
    {
        return topology_.get();
    }

    /// @return True when the map has no source assembly or no placements.
    [[nodiscard]] bool empty() const noexcept
    {
        return assembly_ == nullptr || topology_ == nullptr || placements_.empty();
    }

  private:
    vn::sptr<const vn::brep::Assembly>             assembly_;
    vn::sptr<const vn::brep::AssemblyTopology>         topology_;
    std::vector<BrepDisplayPlacement>                  placements_;
    std::vector<std::vector<BrepDisplayRange>>         ranges_;
    std::unordered_map<const vn::graphics::Geometry*, std::uint32_t> placement_by_geometry_;
};

/**
 * @brief What one selection operation changed.
 */
struct SelectionChange {
    bool active_kind{ false };
    bool node{ false };
    bool elements{ false };

    /// @return True when any selection fact changed.
    [[nodiscard]] bool any() const noexcept
    {
        return active_kind || node || elements;
    }

    SelectionChange& operator|=(const SelectionChange& other) noexcept
    {
        active_kind = active_kind || other.active_kind;
        node        = node || other.node;
        elements    = elements || other.elements;
        return *this;
    }
};

inline SelectionChange operator|(SelectionChange lhs, const SelectionChange& rhs)
{
    lhs |= rhs;
    return lhs;
}

/**
 * @brief Headless selection state for a B-rep document view: active kind, selected node and source element addresses.
 *
 * @details
 * - The complete view selection lives here: a node selection (source occurrence path) and a set of occurrence-qualified
 *   source element addresses. Point and element domains are exclusive; switching Face<->Edge keeps the other kind's
 *   selected addresses, while selecting a node clears element selection and makes Part active. `clearAll()` clears
 *   both domains and keeps the active pick kind.
 * - Every mutating method reports which public facts changed; the view maps that to signals and highlight refresh.
 *   Selection never enters the document, the source assembly or the generic model.
 */
class BrepSelection {
  public:
    BrepSelection() = default;

    /// @return Active pick kind.
    [[nodiscard]] PickKind activeKind() const noexcept
    {
        return active_kind_;
    }

    /// @return Selected source occurrence path, or no value when no node is selected.
    [[nodiscard]] const std::optional<vn::brep::OccurrencePath>& selectedNode() const noexcept
    {
        return selected_node_;
    }

    /// @return True when @p address is selected.
    [[nodiscard]] bool contains(const BrepElementAddress& address) const noexcept
    {
        return elements_.contains(address);
    }

    /// @return Number of selected elements of @p kind.
    [[nodiscard]] std::size_t count(ElementKind kind) const noexcept
    {
        return static_cast<std::size_t>(std::count_if(elements_.begin(), elements_.end(),
                                                      [kind](const BrepElementAddress& address) { return address.kind == kind; }));
    }

    /// @return True when neither face nor edge element is selected.
    [[nodiscard]] bool elementsEmpty() const noexcept
    {
        return elements_.empty();
    }

    /**
     * @brief Returns the selected element addresses of @p kind.
     *
     * @param kind Face or edge table.
     * @return Selected addresses in unspecified order.
     */
    [[nodiscard]] std::vector<BrepElementAddress> selectedElements(ElementKind kind) const
    {
        std::vector<BrepElementAddress> result;
        result.reserve(elements_.size());
        for (const BrepElementAddress& address : elements_) {
            if (address.kind == kind) {
                result.push_back(address);
            }
        }
        return result;
    }

    /**
     * @brief Switches the active pick kind and applies the point/element domain rules.
     *
     * @param kind New active pick kind.
     * @return What changed.
     */
    SelectionChange setActiveKind(PickKind kind);

    /**
     * @brief Selects one source occurrence, or clears node selection with an empty optional.
     *
     * @details
     * - Selecting a node clears element selection and makes Part the active kind; clearing the node selection keeps
     *   the active kind. The empty path names the root assembly node; `std::nullopt` clears the selection.
     *
     * @param path Occurrence path, or no value to clear.
     * @return What changed.
     */
    SelectionChange selectNode(std::optional<vn::brep::OccurrencePath> path);

    /**
     * @brief Clears the selected model node only.
     *
     * @return What changed.
     */
    SelectionChange clearNodeSelection();

    /**
     * @brief Selects or toggles one element address.
     *
     * @details
     * - Clears the node selection. `additive == false` replaces the addressed kind's set with this address;
     *   `additive == true` toggles it in the current set. The active pick kind is unchanged.
     *
     * @param address  Element address to select.
     * @param additive true to toggle, false to replace the kind's set.
     * @return What changed.
     */
    SelectionChange selectElement(const BrepElementAddress& address, bool additive);

    /**
     * @brief Clears both face and edge element selection.
     *
     * @return What changed.
     */
    SelectionChange clearElementSelection();

    /**
     * @brief Clears one element kind's selection.
     *
     * @param kind Face or edge table to clear.
     * @return What changed.
     */
    SelectionChange clearElementSelection(ElementKind kind);

    /**
     * @brief Clears node and element selection; the active pick kind is kept.
     *
     * @return What changed.
     */
    SelectionChange clearAll();

    /**
     * @brief Clears node selection and selects every visible element of @p kind.
     *
     * @param kind    Element kind to fill.
     * @param map     Current scene display map.
     * @param visible Predicate answering whether a placement id is visible.
     * @return What changed.
     */
    SelectionChange selectAllVisible(ElementKind kind, const BrepDisplayMap& map,
                                     const std::function<bool(std::uint32_t)>& visible);

    /**
     * @brief Removes selected elements that have no visible placement left.
     *
     * @param map     Current scene display map.
     * @param visible Predicate answering whether a placement id is visible.
     * @return What changed.
     */
    SelectionChange pruneHidden(const BrepDisplayMap& map, const std::function<bool(std::uint32_t)>& visible);

    /**
     * @brief Applies one edit's element map and drops addresses no longer valid/visible in the new revision.
     *
     * @details
     * - Addresses in the edited @p part/@p body are transformed through @p map (kept ids follow old->new; deleted ids
     *   drop); addresses of other bodies keep their ids. @p alive then resolves the address against the new source
     *   and scene visibility. A null @p map reconciles by source id alone (undo/redo/reload).
     *
     * @param map     Element transition of the edit, or null when reconciling without one.
     * @param part    Stable id of the edited part definition the map belongs to.
     * @param body    Stable id of the edited body definition the map belongs to.
     * @param alive   Predicate answering whether the resulting address exists and is selectable.
     * @return What changed.
     */
    SelectionChange retarget(const vn::brep::ElementMap* map, vn::brep::PartId part, vn::brep::BodyId body,
                             const std::function<bool(const BrepElementAddress&)>& alive);

  private:
    PickKind                                                       active_kind_{ PickKind::Part };
    std::optional<vn::brep::OccurrencePath>                        selected_node_;
    std::unordered_set<BrepElementAddress, BrepElementAddressHash> elements_;
};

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
 * @param selection Current element selection.
 * @param map       Display map of the current scene.
 * @param visible   Predicate answering whether a placement id is visible.
 * @return One plan entry per affected visible placement, in placement order.
 */
[[nodiscard]] inline std::vector<PlacementHighlight>
planBrepPlacementHighlights(const BrepSelection& selection, const BrepDisplayMap& map,
                            const std::function<bool(std::uint32_t)>& visible)
{
    std::vector<PlacementHighlight> plan;
    const std::span<const BrepDisplayPlacement> placements = map.placements();
    for (std::uint32_t placement = 0u; placement < placements.size(); ++placement) {
        if (!visible(placement)) {
            continue;
        }
        const std::span<const BrepDisplayRange> ranges = map.placementRanges(placement);
        if (ranges.empty()) {
            continue;
        }
        PlacementHighlight highlight;
        highlight.placement = placement;
        std::size_t selected = 0u;
        for (const BrepDisplayRange& range : ranges) {
            if (!selection.contains(range.address)) {
                continue;
            }
            ++selected;
            if (!highlight.spans.empty() &&
                highlight.spans.back().first_ordinal + highlight.spans.back().count == range.first_ordinal) {
                highlight.spans.back().count += range.count;
            }
            else {
                highlight.spans.push_back(HighlightSpan{ range.first_ordinal, range.count });
            }
        }
        if (selected == 0u) {
            continue;
        }
        if (selected == ranges.size()) {
            highlight.state = HighlightState::All;
            highlight.spans.clear();
        }
        else {
            highlight.state = HighlightState::Partial;
        }
        plan.push_back(std::move(highlight));
    }
    return plan;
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
    if (leaf == nullptr || !scene.isVisible() || scene.root() == nullptr) {
        return false;
    }
    const vn::graphics::Node* root    = scene.root().get();
    const vn::graphics::Node* current = leaf;
    while (current != nullptr) {
        if (!current->isVisible()) {
            return false;
        }
        if (current == root) {
            return true;
        }
        current = current->parent();
    }
    return false;
}

inline void BrepDisplayMap::build(vn::sptr<const vn::brep::Assembly> assembly,
                                  vn::sptr<const vn::brep::AssemblyTopology> topology,
                                  std::vector<BrepDisplayPlacement> placements)
{
    assembly_               = std::move(assembly);
    topology_               = std::move(topology);
    placements_             = std::move(placements);
    ranges_.assign(placements_.size(), {});
    placement_by_geometry_.clear();
    placement_by_geometry_.reserve(placements_.size());

    for (std::uint32_t index = 0u; index < placements_.size(); ++index) {
        const BrepDisplayPlacement& placement = placements_[index];
        if (placement.geometry != nullptr) {
            placement_by_geometry_[placement.geometry.get()] = index;
        }
        if (assembly_ == nullptr || topology_ == nullptr) {
            continue;
        }
        const std::span<const vn::brep::AssemblyNodeRecord> node_records = topology_->nodeRecords();
        if (placement.node >= node_records.size()) {
            continue;
        }
        const vn::brep::AssemblyNodeRecord& node_record = node_records[placement.node];
        if (!node_record.part.isValid()) {
            continue;
        }
        const vn::rptr<const vn::brep::AssemblyBodyRecord> body_record =
          topology_->bodyForNodeEntry(placement.node, placement.entry);
        if (body_record == nullptr || body_record->topology_map == nullptr) {
            continue;
        }
        const vn::rptr<const vn::brep::Part> part = assembly_->part(body_record->part);
        if (part == nullptr) {
            continue;
        }
        const vn::rptr<const vn::brep::Body> body = part->body(body_record->body);
        if (body == nullptr) {
            continue;
        }
        const vn::brep::TopologyMap& topology_map = *body_record->topology_map;
        const vn::brep::Topology& source_topology = body->topology();
        std::vector<BrepDisplayRange>& ranges = ranges_[index];

        if (placement.kind == ElementKind::Face) {
            const std::size_t limit = std::min(topology_map.faceCount(), source_topology.faceCount());
            for (std::size_t ordinal = 0u; ordinal < limit; ++ordinal) {
                const vn::brep::ElementRecord& record = topology_map.face(static_cast<std::uint32_t>(ordinal));
                if (!record.span.has_value() || record.span->count == 0u ||
                    record.span->entry != placement.entry) {
                    continue;
                }
                BrepDisplayRange range;
                range.first_ordinal = record.span->first_ordinal;
                range.count         = record.span->count;
                range.address = BrepElementAddress{ node_record.path, body_record->part, body_record->body,
                                                    ElementKind::Face,
                                                    source_topology.face(static_cast<std::uint32_t>(ordinal)) };
                ranges.push_back(range);
            }
        }
        else {
            const std::size_t limit = std::min(topology_map.edgeCount(), source_topology.edgeCount());
            for (std::size_t ordinal = 0u; ordinal < limit; ++ordinal) {
                const vn::brep::ElementRecord& record = topology_map.edge(static_cast<std::uint32_t>(ordinal));
                if (!record.span.has_value() || record.span->count == 0u ||
                    record.span->entry != placement.entry) {
                    continue;
                }
                BrepDisplayRange range;
                range.first_ordinal = record.span->first_ordinal;
                range.count         = record.span->count;
                range.address = BrepElementAddress{ node_record.path, body_record->part, body_record->body,
                                                    ElementKind::Edge,
                                                    source_topology.edge(static_cast<std::uint32_t>(ordinal)) };
                ranges.push_back(range);
            }
        }
        std::sort(ranges.begin(), ranges.end(), [](const BrepDisplayRange& left, const BrepDisplayRange& right) {
            return left.first_ordinal < right.first_ordinal;
        });
    }
}

inline std::optional<BrepElementAddress> BrepDisplayMap::resolve(const std::uint32_t placement_index,
                                                                 const std::uint32_t primitive_index,
                                                                 const std::size_t   ordinal) const
{
    if (placement_index >= ranges_.size() || primitive_index != 0u ||
        ordinal > static_cast<std::size_t>(0xFFFFFFFFu)) {
        return std::nullopt;
    }
    const std::vector<BrepDisplayRange>& ranges = ranges_[placement_index];
    const auto upper = std::upper_bound(ranges.begin(), ranges.end(), static_cast<std::uint32_t>(ordinal),
                                        [](std::uint32_t value, const BrepDisplayRange& range) {
                                            return value < range.first_ordinal;
                                        });
    if (upper == ranges.begin()) {
        return std::nullopt;
    }
    const BrepDisplayRange& candidate = *(upper - 1);
    const auto            offset = static_cast<std::uint32_t>(ordinal) - candidate.first_ordinal;
    if (offset >= candidate.count) {
        return std::nullopt;
    }
    return candidate.address;
}

inline std::optional<BrepElementAddress> BrepDisplayMap::resolve(const vn::graphics::Geometry* geometry,
                                                                 const std::uint32_t primitive_index,
                                                                 const std::size_t   ordinal) const
{
    if (geometry == nullptr) {
        return std::nullopt;
    }
    const auto found = placement_by_geometry_.find(geometry);
    if (found == placement_by_geometry_.end()) {
        return std::nullopt;
    }
    return resolve(found->second, primitive_index, ordinal);
}

inline std::vector<std::uint32_t> BrepDisplayMap::placementsOf(const BrepElementAddress& address) const
{
    std::vector<std::uint32_t> result;
    if (assembly_ == nullptr || topology_ == nullptr) {
        return result;
    }
    const vn::rptr<const vn::brep::Part> part = assembly_->part(address.part);
    if (part == nullptr) {
        return result;
    }
    const vn::rptr<const vn::brep::Body> body = part->body(address.body);
    if (body == nullptr) {
        return result;
    }
    const std::optional<std::uint32_t> ordinal = address.kind == ElementKind::Face
                                                   ? body->topology().faceOrdinal(address.element)
                                                   : body->topology().edgeOrdinal(address.element);
    if (!ordinal.has_value()) {
        return result;
    }
    const vn::rptr<const vn::brep::AssemblyBodyRecord> record = topology_->body(address.part, address.body);
    if (record == nullptr || record->topology_map == nullptr) {
        return result;
    }
    std::uint32_t entry = 0xFFFFFFFFu;
    const vn::brep::ElementRecord* element = nullptr;
    if (address.kind == ElementKind::Face && *ordinal < record->topology_map->faceCount()) {
        element = &record->topology_map->face(*ordinal);
    }
    else if (address.kind == ElementKind::Edge && *ordinal < record->topology_map->edgeCount()) {
        element = &record->topology_map->edge(*ordinal);
    }
    if (element != nullptr && element->span.has_value() && element->span->count > 0u) {
        entry = element->span->entry;
    }
    if (entry == 0xFFFFFFFFu) {
        return result;
    }
    const std::optional<std::uint32_t> node_index = topology_->nodeIndex(address.occurrence);
    if (!node_index.has_value()) {
        return result;
    }
    const std::span<const vn::brep::AssemblyNodeRecord> node_records = topology_->nodeRecords();
    if (*node_index >= node_records.size() || node_records[*node_index].part != address.part) {
        return result;
    }
    for (std::uint32_t placement = 0u; placement < placements_.size(); ++placement) {
        const BrepDisplayPlacement& row = placements_[placement];
        if (row.node == *node_index && row.kind == address.kind && row.entry == entry) {
            result.push_back(placement);
        }
    }
    return result;
}

inline const BrepDisplayPlacement* BrepDisplayMap::placementOf(const vn::graphics::Geometry* geometry) const noexcept
{
    if (geometry == nullptr) {
        return nullptr;
    }
    const auto found = placement_by_geometry_.find(geometry);
    return found != placement_by_geometry_.end() ? &placements_[found->second] : nullptr;
}

inline std::span<const BrepDisplayRange> BrepDisplayMap::placementRanges(const std::uint32_t placement_index) const
{
    return placement_index < ranges_.size() ? std::span<const BrepDisplayRange>(ranges_[placement_index])
                                            : std::span<const BrepDisplayRange>{};
}

inline SelectionChange BrepSelection::setActiveKind(PickKind kind)
{
    SelectionChange change;
    if (active_kind_ == kind) {
        return change;
    }
    active_kind_     = kind;
    change.active_kind = true;
    if (!isElementPick(kind)) {
        if (!elements_.empty()) {
            elements_.clear();
            change.elements = true;
        }
        if (selected_node_.has_value()) {
            selected_node_.reset();
            change.node = true;
        }
    }
    else if (selected_node_.has_value()) {
        selected_node_.reset();
        change.node = true;
    }
    return change;
}

inline SelectionChange BrepSelection::selectNode(std::optional<vn::brep::OccurrencePath> path)
{
    SelectionChange change;
    if (!elements_.empty()) {
        elements_.clear();
        change.elements = true;
    }
    if (path.has_value() && active_kind_ != PickKind::Part) {
        active_kind_      = PickKind::Part;
        change.active_kind = true;
    }
    if (selected_node_ != path) {
        selected_node_ = std::move(path);
        change.node    = true;
    }
    return change;
}

inline SelectionChange BrepSelection::clearNodeSelection()
{
    SelectionChange change;
    if (selected_node_.has_value()) {
        selected_node_.reset();
        change.node = true;
    }
    return change;
}

inline SelectionChange BrepSelection::selectElement(const BrepElementAddress& address, bool additive)
{
    SelectionChange change;
    if (selected_node_.has_value()) {
        selected_node_.reset();
        change.node = true;
    }
    if (!additive) {
        std::erase_if(elements_, [&address](const BrepElementAddress& existing) {
            return existing.kind == address.kind && existing != address;
        });
    }
    if (additive) {
        const auto found = elements_.find(address);
        if (found != elements_.end()) {
            elements_.erase(found);
        }
        else {
            elements_.insert(address);
        }
    }
    else {
        elements_.insert(address);
    }
    change.elements = true;
    return change;
}

inline SelectionChange BrepSelection::clearElementSelection()
{
    SelectionChange change;
    if (!elements_.empty()) {
        elements_.clear();
        change.elements = true;
    }
    return change;
}

inline SelectionChange BrepSelection::clearElementSelection(ElementKind kind)
{
    SelectionChange change;
    const std::size_t removed = std::erase_if(elements_, [kind](const BrepElementAddress& address) {
        return address.kind == kind;
    });
    change.elements = removed > 0u;
    return change;
}

inline SelectionChange BrepSelection::clearAll()
{
    SelectionChange change;
    if (selected_node_.has_value()) {
        selected_node_.reset();
        change.node = true;
    }
    if (!elements_.empty()) {
        elements_.clear();
        change.elements = true;
    }
    return change;
}

inline SelectionChange BrepSelection::selectAllVisible(const ElementKind kind, const BrepDisplayMap& map,
                                                       const std::function<bool(std::uint32_t)>& visible)
{
    SelectionChange change;
    if (selected_node_.has_value()) {
        selected_node_.reset();
        change.node = true;
    }
    const bool had = std::any_of(elements_.begin(), elements_.end(),
                                 [kind](const BrepElementAddress& address) { return address.kind == kind; });
    std::erase_if(elements_, [kind](const BrepElementAddress& address) { return address.kind == kind; });
    const std::span<const BrepDisplayPlacement> placements = map.placements();
    bool inserted = false;
    for (std::uint32_t placement = 0u; placement < placements.size(); ++placement) {
        if (placements[placement].kind != kind || !visible(placement)) {
            continue;
        }
        for (const BrepDisplayRange& range : map.placementRanges(placement)) {
            if (range.address.kind == kind) {
                elements_.insert(range.address);
                inserted = true;
            }
        }
    }
    change.elements = had || inserted;
    return change;
}

inline SelectionChange BrepSelection::pruneHidden(const BrepDisplayMap& map,
                                                  const std::function<bool(std::uint32_t)>& visible)
{
    SelectionChange change;
    const auto removed = std::erase_if(elements_, [&](const BrepElementAddress& address) {
        const std::vector<std::uint32_t> placements = map.placementsOf(address);
        return std::none_of(placements.begin(), placements.end(), visible);
    });
    change.elements = removed > 0u;
    return change;
}

inline SelectionChange BrepSelection::retarget(const vn::brep::ElementMap* map, const vn::brep::PartId part,
                                               const vn::brep::BodyId body,
                                               const std::function<bool(const BrepElementAddress&)>& alive)
{
    SelectionChange change;
    std::unordered_set<BrepElementAddress, BrepElementAddressHash> kept;
    kept.reserve(elements_.size());
    for (BrepElementAddress address : elements_) {
        if (map != nullptr && address.part == part && address.body == body) {
            const std::optional<vn::brep::ElementId> mapped = map->mapped(address.element);
            if (!mapped.has_value()) {
                continue;
            }
            address.element = *mapped;
        }
        if (alive(address)) {
            kept.insert(address);
        }
    }
    if (kept != elements_) {
        elements_ = std::move(kept);
        change.elements = true;
    }
    return change;
}

} // namespace brepstudio
