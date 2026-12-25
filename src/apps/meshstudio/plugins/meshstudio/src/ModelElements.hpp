#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/brep/TopologyMap.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/Scene.hpp>

namespace meshstudio
{

/**
 * @brief Which kind of B-rep element an address names.
 */
enum class ElementKind : std::uint8_t
{
    Face,
    Edge,
};

/**
 * @brief One B-rep element address: a kind plus its revision-local topology-map ordinal.
 *
 * @details
 * - The address is data identity, independent of scene nodes, placements and geometry pointers. An element address is
 *   valid only against the topology map it came from; replacing or invalidating that map clears element selection.
 */
struct ElementAddress {
    ElementKind kind{ ElementKind::Face }; ///< Face or edge table.
    std::uint32_t ordinal{ 0 };             ///< Ordinal in that table.

    friend bool operator==(const ElementAddress&, const ElementAddress&) = default;
};

/**
 * @brief One displayed placement: a `Geometry` leaf drawing one model node's reference to one chunk entry.
 *
 * @details
 * - The leaf is the placement identity; the `(node, entry)` pair names the model reference it draws and may repeat
 *   when two nodes share one entry. Different placements of a shared entry share the entry's buffers.
 * - `kind` says which topology-map table maps back to the placement's primitive stream.
 */
struct ElementPlacement {
    vn::sptr<vn::graphics::Geometry> geometry; ///< Drawn leaf (placement identity).
    std::uint32_t                    node{ 0 }; ///< Model node that placed the entry.
    std::uint32_t                    entry{ 0 }; ///< Model entry (chunk) index the leaf draws.
    ElementKind                      kind{ ElementKind::Face };
};

/**
 * @brief One tessellated element's location inside one entry's element stream.
 *
 * @details
 * - `first_ordinal` and `count` are triangle ordinals for a face range or line-segment ordinals for an edge range;
 *   `address` is the element record's kind and ordinal.
 */
struct ElementRange {
    std::uint32_t first_ordinal{ 0 };
    std::uint32_t count{ 0 };
    ElementAddress address{};
};

/**
 * @brief Product-owned bidirectional lookup between draw hits and B-rep element addresses.
 *
 * @details
 * - Built from one paired `brep::TopologyMap` plus the placements of the scene; derived, never stored in the model,
 *   topology map or geometry. It maps `(placement, primitive, triangle/segment ordinal)` to an element address and
 *   answers which placements display a given element address.
 * - Chunk entries carry one primitive (primitive 0), so a hit on another primitive does not resolve; an element
 *   whose record has no `ElementSpan` has no geometry and is therefore never mapped.
 * - Placements are kept in a vector; a placement id is that vector's index and is stable for the scene built from this
 *   map. The map is rebuilt with the scene.
 */
class ElementDisplayMap {
  public:
    ElementDisplayMap() = default;

    /**
     * @brief Builds the display map for one topology map and one scene's placements.
     *
     * @param topology  Topology map paired with the model; may be null, yielding an empty map.
     * @param placements Displayed placements in deterministic scene order.
     */
    void build(vn::sptr<const vn::brep::TopologyMap> topology, std::vector<ElementPlacement> placements);

    /**
     * @brief Resolves a draw hit on a known placement to its element address.
     *
     * @param placement_index Index into placements().
     * @param primitive_index Hit primitive; only primitive 0 of a chunk placement maps.
     * @param ordinal Triangle ordinal (face) or line-segment ordinal (edge) inside the placement's entry stream.
     * @return The element address, or nullopt when the placement/primitive/ordinal has no tessellated record.
     */
    std::optional<ElementAddress> resolve(std::uint32_t placement_index,
                                          std::uint32_t primitive_index,
                                          std::size_t   ordinal) const;

    /**
     * @brief Resolves a draw hit on a geometry leaf to its element address.
     *
     * @param geometry        Hit geometry leaf.
     * @param primitive_index Hit primitive.
     * @param ordinal         Triangle or segment ordinal.
     * @return The element address, or nullopt when the leaf is not a mapped placement or the ordinal has no record.
     */
    std::optional<ElementAddress> resolve(const vn::graphics::Geometry* geometry,
                                          std::uint32_t                primitive_index,
                                          std::size_t                  ordinal) const;

    /**
     * @brief Returns every placement that displays @p address.
     *
     * @param address Element address to look up.
     * @return Borrowed placement ids in placement order; empty when the address points past the map, is
     *         untessellated, or has no placement.
     */
    [[nodiscard]] std::span<const std::uint32_t> placementsOf(ElementAddress address) const;

    /**
     * @brief Returns the placement that draws @p geometry.
     *
     * @param geometry Geometry leaf; may be null.
     * @return Borrowed placement, or null when @p geometry is not a placement of this map.
     */
    [[nodiscard]] const ElementPlacement* placementOf(const vn::graphics::Geometry* geometry) const noexcept;

    /**
     * @brief Returns the element ranges displayed by one placement.
     *
     * @param placement_index Index into placements().
     * @return Borrowed ranges in element order; empty for an invalid placement or an entry without spans.
     */
    [[nodiscard]] std::span<const ElementRange> placementRanges(std::uint32_t placement_index) const;

    /// @return The placements in placement order.
    [[nodiscard]] std::span<const ElementPlacement> placements() const noexcept
    {
        return placements_;
    }

    /// @return The paired topology map, or null for an empty map.
    [[nodiscard]] vn::rptr<const vn::brep::TopologyMap> topology() const noexcept
    {
        return topology_.get();
    }

    /// @return True when the map has no paired topology map or no placements.
    [[nodiscard]] bool empty() const noexcept
    {
        return topology_ == nullptr || placements_.empty();
    }

  private:
    /// Key of one (kind, entry) range table.
    static std::uint64_t rangeKey(ElementKind kind, std::uint32_t entry) noexcept;
    /// Finds the element range holding @p ordinal in the entry's stream, or null.
    const ElementRange* findRange(ElementKind kind, std::uint32_t entry, std::uint32_t ordinal) const;

    vn::sptr<const vn::brep::TopologyMap> topology_;
    std::vector<ElementPlacement>         placements_;
    std::unordered_map<std::uint64_t, std::vector<ElementRange>> ranges_;
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> placements_by_entry_;
    std::unordered_map<const vn::graphics::Geometry*, std::uint32_t> placement_by_geometry_;
};

/**
 * @brief Compact bit set over densely numbered element ordinals.
 *
 * @details
 * - One bit per ordinal; a 200,000-face table costs about 25 KiB. The tail bits beyond size() are kept clear so
 *   count() and enumeration never read a phantom ordinal.
 */
class ElementBitset {
  public:
    ElementBitset() = default;

    /**
     * @brief Sizes the bit set to @p bit_count bits and clears every bit.
     *
     * @param bit_count Number of element ordinals.
     */
    void resize(std::size_t bit_count);

    /// Resets every bit to clear.
    void clear() noexcept;

    /**
     * @brief Sets or clears one bit.
     *
     * @param bit   Ordinal; values past size() are ignored.
     * @param value true to select, false to clear.
     */
    void set(std::size_t bit, bool value = true) noexcept;

    /**
     * @brief Toggles one bit.
     *
     * @param bit Ordinal; values past size() are ignored.
     */
    void toggle(std::size_t bit) noexcept;

    /**
     * @brief Reads one bit.
     *
     * @param bit Ordinal.
     * @return true when the bit is set; false when past size().
     */
    [[nodiscard]] bool test(std::size_t bit) const noexcept;

    /// Sets every bit inside size() and leaves tail bits clear.
    void setAll() noexcept;

    /// @return Number of bits currently set.
    [[nodiscard]] std::size_t count() const noexcept;

    /// @return Number of addressable ordinals.
    [[nodiscard]] std::size_t size() const noexcept
    {
        return size_;
    }

    /// @return True when no bit is set.
    [[nodiscard]] bool empty() const noexcept
    {
        return count() == 0u;
    }

    /**
     * @brief Calls @p visitor for every set bit in ascending order.
     *
     * @tparam Visitor Callable accepting `std::size_t`.
     * @param visitor Visitor invoked once per selected ordinal.
     */
    template <typename Visitor>
    void forEachSet(Visitor&& visitor) const
    {
        for (std::size_t word_index = 0u; word_index < words_.size(); ++word_index) {
            std::uint64_t word = words_[word_index];
            while (word != 0u) {
                const unsigned bit = static_cast<unsigned>(std::countr_zero(word));
                visitor(word_index * 64u + bit);
                word &= word - 1u;
            }
        }
    }

  private:
    void trimTail() noexcept;

    std::vector<std::uint64_t> words_;
    std::size_t                size_{ 0 };
};

/// Active pick kind; one command/chord modifies only the kind it names.
enum class PickKind : std::uint8_t
{
    Part,
    Face,
    Edge,
    Triangle,
};

/**
 * @brief Headless view selection state over face/edge ordinals and the active pick kind.
 *
 * @details
 * - Face and edge bitsets may both retain selections while the active kind switches; a pick or select-all reads the
 *   active kind only. The existing node and triangle selections live in the view beside this value.
 * - Element selection is paired with the topology map instance; the view resizes/clears it when that map is
 *   replaced or invalidated.
 */
class ElementSelection {
  public:
    ElementSelection() = default;

    /**
     * @brief Sizes both element sets for a topology map and clears all bits.
     *
     * @param face_count Number of face ordinals.
     * @param edge_count Number of edge ordinals.
     */
    void resize(std::size_t face_count, std::size_t edge_count);

    /// Clears both element bit sets (active kind is kept).
    void clear();

    /// @return True when neither the face nor the edge bit set holds a selected ordinal.
    [[nodiscard]] bool empty() const noexcept
    {
        return faces_.empty() && edges_.empty();
    }

    /**
     * @brief Clears one element kind's bit set.
     *
     * @param kind Face or edge table to clear.
     */
    void clear(ElementKind kind);

    /// @return Face selection bit set.
    [[nodiscard]] const ElementBitset& faces() const noexcept
    {
        return faces_;
    }

    /// @return Edge selection bit set.
    [[nodiscard]] const ElementBitset& edges() const noexcept
    {
        return edges_;
    }

    /// @return Active pick kind.
    [[nodiscard]] PickKind activeKind() const noexcept
    {
        return active_kind_;
    }

    /**
     * @brief States the active pick kind.
     *
     * @param kind New active kind; only picks and commands that name this kind modify its set.
     */
    void setActiveKind(PickKind kind) noexcept
    {
        active_kind_ = kind;
    }

    /**
     * @brief Reads whether an element address is selected.
     *
     * @param address Element address.
     * @return true when its kind's bit is set.
     */
    [[nodiscard]] bool isSelected(ElementAddress address) const noexcept;

    /**
     * @brief Sets or clears one element address.
     *
     * @param address  Element address.
     * @param selected true to select, false to clear.
     */
    void setSelected(ElementAddress address, bool selected = true) noexcept;

    /**
     * @brief Toggles one element address.
     *
     * @param address Element address.
     */
    void toggleSelected(ElementAddress address) noexcept;

    /**
     * @brief Selects every visible element of @p kind and clears hidden elements of that kind.
     *
     * @details
     * - Only @p kind's bitset changes; the other element kind's retained selection is untouched. Iterates visible
     *   placements, so cost is proportional to the element count plus placements, not a per-element placement scan.
     *
     * @param kind      Element kind to fill (face or edge).
     * @param map       Display map of the current scene.
     * @param placement_visible Predicate answering whether a placement id is visible.
     */
    void selectAllVisible(ElementKind kind,
                          const ElementDisplayMap& map,
                          const std::function<bool(std::uint32_t)>& placement_visible);

    /**
     * @brief Clears selected elements that have no visible placement left.
     *
     * @details
     * - An element remains selected when at least one of its placements is visible (a shared entry with one hidden
     *   placement and one visible placement keeps the element selected).
     *
     * @param map               Display map of the current scene.
     * @param placement_visible Predicate answering whether a placement id is visible.
     */
    void pruneHidden(const ElementDisplayMap& map,
                     const std::function<bool(std::uint32_t)>& placement_visible);

  private:
    ElementBitset& bitsetOf(ElementKind kind) noexcept;
    const ElementBitset& bitsetOf(ElementKind kind) const noexcept;

    ElementBitset faces_;
    ElementBitset edges_;
    PickKind      active_kind_{ PickKind::Part };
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
 * @details
 * - Iterates visible placements of both kinds. A placement with no selected element is omitted; a placement whose
 *   every element is selected answers `All` (material switch, no overlay); a partially selected placement answers
 *   `Partial` with the selected elements' entry-local triangle/segment spans for one overlay.
 *
 * @param selection         Current element selection.
 * @param map               Display map of the current scene.
 * @param placement_visible Predicate answering whether a placement id is visible.
 * @return One plan entry per affected placement, in placement order.
 */
[[nodiscard]] std::vector<PlacementHighlight>
planPlacementHighlights(const ElementSelection& selection,
                        const ElementDisplayMap& map,
                        const std::function<bool(std::uint32_t)>& placement_visible);

/**
 * @brief Reports whether @p leaf is effectively visible in @p scene.
 *
 * @details
 * - Walks the parent chain to the scene root, requiring the scene, the root and every node on the path to be visible
 *   and the leaf to be attached to the scene's root. A detached leaf or one under a hidden ancestor is not visible.
 *
 * @param leaf  Geometry leaf (placement).
 * @param scene Scene the leaf is drawn in.
 * @return true when the scene's visibility gate lets the leaf draw and pick.
 */
[[nodiscard]] bool placementVisible(const vn::graphics::Geometry* leaf, const vn::graphics::Scene& scene);


inline std::uint64_t ElementDisplayMap::rangeKey(ElementKind kind, std::uint32_t entry) noexcept
{
    return (static_cast<std::uint64_t>(kind) << 32u) | entry;
}

inline void ElementDisplayMap::build(vn::sptr<const vn::brep::TopologyMap> topology, std::vector<ElementPlacement> placements)
{
    topology_ = std::move(topology);
    placements_ = std::move(placements);
    ranges_.clear();
    placements_by_entry_.clear();
    placement_by_geometry_.clear();
    ranges_.reserve(placements_.size());
    placements_by_entry_.reserve(placements_.size());
    placement_by_geometry_.reserve(placements_.size());

    if (topology_ != nullptr) {
        for (std::uint32_t ordinal = 0u; ordinal < topology_->faceCount(); ++ordinal) {
            const vn::brep::ElementRecord& record = topology_->face(ordinal);
            if (!record.span.has_value() || record.span->count == 0u) {
                continue;
            }
            ranges_[rangeKey(ElementKind::Face, record.span->entry)].push_back(
              ElementRange{ record.span->first_ordinal, record.span->count, ElementAddress{ ElementKind::Face, ordinal } });
        }
        for (std::uint32_t ordinal = 0u; ordinal < topology_->edgeCount(); ++ordinal) {
            const vn::brep::ElementRecord& record = topology_->edge(ordinal);
            if (!record.span.has_value() || record.span->count == 0u) {
                continue;
            }
            ranges_[rangeKey(ElementKind::Edge, record.span->entry)].push_back(
              ElementRange{ record.span->first_ordinal, record.span->count, ElementAddress{ ElementKind::Edge, ordinal } });
        }
        for (auto& [key, ranges] : ranges_) {
            std::sort(ranges.begin(), ranges.end(), [](const ElementRange& lhs, const ElementRange& rhs) {
                return lhs.first_ordinal < rhs.first_ordinal;
            });
        }
    }

    for (std::uint32_t placement = 0u; placement < placements_.size(); ++placement) {
        const ElementPlacement& row = placements_[placement];
        placements_by_entry_[rangeKey(row.kind, row.entry)].push_back(placement);
        if (row.geometry != nullptr) {
            placement_by_geometry_[row.geometry.get()] = placement;
        }
    }
}

inline const ElementRange* ElementDisplayMap::findRange(ElementKind kind, std::uint32_t entry, std::uint32_t ordinal) const
{
    const auto found = ranges_.find(rangeKey(kind, entry));
    if (found == ranges_.end()) {
        return nullptr;
    }
    const std::vector<ElementRange>& ranges = found->second;
    const auto upper = std::upper_bound(ranges.begin(), ranges.end(), ordinal, [](std::uint32_t value, const ElementRange& range) {
        return value < range.first_ordinal;
    });
    if (upper == ranges.begin()) {
        return nullptr;
    }
    const ElementRange& candidate = *(upper - 1);
    if (ordinal < candidate.first_ordinal || ordinal - candidate.first_ordinal >= candidate.count) {
        return nullptr;
    }
    return &candidate;
}

inline std::optional<ElementAddress> ElementDisplayMap::resolve(std::uint32_t placement_index,
                                                                 std::uint32_t primitive_index,
                                                                 std::size_t   ordinal) const
{
    if (placement_index >= placements_.size() || primitive_index != 0u ||
        ordinal > static_cast<std::size_t>(0xFFFFFFFFu)) {
        return std::nullopt;
    }
    const ElementPlacement& placement = placements_[placement_index];
    const ElementRange* const range = findRange(placement.kind, placement.entry, static_cast<std::uint32_t>(ordinal));
    if (range == nullptr) {
        return std::nullopt;
    }
    return range->address;
}

inline std::optional<ElementAddress> ElementDisplayMap::resolve(const vn::graphics::Geometry* geometry,
                                                                 std::uint32_t                primitive_index,
                                                                 std::size_t                  ordinal) const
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

inline std::span<const std::uint32_t> ElementDisplayMap::placementsOf(ElementAddress address) const
{
    if (topology_ == nullptr) {
        return {};
    }
    std::uint32_t entry = 0u;
    if (address.kind == ElementKind::Face) {
        if (address.ordinal >= topology_->faceCount()) {
            return {};
        }
        const vn::brep::ElementRecord& record = topology_->face(address.ordinal);
        if (!record.span.has_value() || record.span->count == 0u) {
            return {};
        }
        entry = record.span->entry;
    }
    else {
        if (address.ordinal >= topology_->edgeCount()) {
            return {};
        }
        const vn::brep::ElementRecord& record = topology_->edge(address.ordinal);
        if (!record.span.has_value() || record.span->count == 0u) {
            return {};
        }
        entry = record.span->entry;
    }
    const auto found = placements_by_entry_.find(rangeKey(address.kind, entry));
    return found != placements_by_entry_.end() ? std::span<const std::uint32_t>(found->second)
                                               : std::span<const std::uint32_t>{};
}

inline const ElementPlacement* ElementDisplayMap::placementOf(const vn::graphics::Geometry* geometry) const noexcept
{
    if (geometry == nullptr) {
        return nullptr;
    }
    const auto found = placement_by_geometry_.find(geometry);
    return found != placement_by_geometry_.end() ? &placements_[found->second] : nullptr;
}

inline std::span<const ElementRange> ElementDisplayMap::placementRanges(std::uint32_t placement_index) const
{
    if (placement_index >= placements_.size() || topology_ == nullptr) {
        return {};
    }
    const ElementPlacement& placement = placements_[placement_index];
    const auto found = ranges_.find(rangeKey(placement.kind, placement.entry));
    return found != ranges_.end() ? std::span<const ElementRange>(found->second) : std::span<const ElementRange>{};
}

inline void ElementBitset::resize(std::size_t bit_count)
{
    size_ = bit_count;
    words_.assign((bit_count + 63u) / 64u, 0u);
}

inline void ElementBitset::clear() noexcept
{
    std::fill(words_.begin(), words_.end(), 0u);
}

inline void ElementBitset::set(std::size_t bit, bool value) noexcept
{
    if (bit >= size_) {
        return;
    }
    const std::size_t word_index = bit / 64u;
    const std::uint64_t mask     = std::uint64_t{ 1u } << (bit % 64u);
    if (value) {
        words_[word_index] |= mask;
    }
    else {
        words_[word_index] &= ~mask;
    }
}

inline void ElementBitset::toggle(std::size_t bit) noexcept
{
    if (bit >= size_) {
        return;
    }
    words_[bit / 64u] ^= std::uint64_t{ 1u } << (bit % 64u);
}

inline bool ElementBitset::test(std::size_t bit) const noexcept
{
    if (bit >= size_) {
        return false;
    }
    return (words_[bit / 64u] & (std::uint64_t{ 1u } << (bit % 64u))) != 0u;
}

inline void ElementBitset::trimTail() noexcept
{
    if (words_.empty() || size_ % 64u == 0u) {
        return;
    }
    words_.back() &= (std::uint64_t{ 1u } << (size_ % 64u)) - 1u;
}

inline void ElementBitset::setAll() noexcept
{
    std::fill(words_.begin(), words_.end(), ~std::uint64_t{ 0u });
    trimTail();
}

inline std::size_t ElementBitset::count() const noexcept
{
    std::size_t total = 0u;
    for (const std::uint64_t word : words_) {
        total += static_cast<std::size_t>(std::popcount(word));
    }
    return total;
}

inline void ElementSelection::resize(std::size_t face_count, std::size_t edge_count)
{
    faces_.resize(face_count);
    edges_.resize(edge_count);
}

inline void ElementSelection::clear()
{
    faces_.clear();
    edges_.clear();
}

inline void ElementSelection::clear(ElementKind kind)
{
    bitsetOf(kind).clear();
}

inline ElementBitset& ElementSelection::bitsetOf(ElementKind kind) noexcept
{
    return kind == ElementKind::Face ? faces_ : edges_;
}

inline const ElementBitset& ElementSelection::bitsetOf(ElementKind kind) const noexcept
{
    return kind == ElementKind::Face ? faces_ : edges_;
}

inline bool ElementSelection::isSelected(ElementAddress address) const noexcept
{
    return bitsetOf(address.kind).test(address.ordinal);
}

inline void ElementSelection::setSelected(ElementAddress address, bool selected) noexcept
{
    bitsetOf(address.kind).set(address.ordinal, selected);
}

inline void ElementSelection::toggleSelected(ElementAddress address) noexcept
{
    bitsetOf(address.kind).toggle(address.ordinal);
}

inline void ElementSelection::selectAllVisible(ElementKind kind,
                                               const ElementDisplayMap& map,
                                               const std::function<bool(std::uint32_t)>& placement_visible)
{
    ElementBitset& bits = bitsetOf(kind);
    bits.clear();
    const std::span<const ElementPlacement> placements = map.placements();
    for (std::uint32_t placement = 0u; placement < placements.size(); ++placement) {
        if (placements[placement].kind != kind || !placement_visible(placement)) {
            continue;
        }
        for (const ElementRange& range : map.placementRanges(placement)) {
            bits.set(range.address.ordinal);
        }
    }
}

inline void ElementSelection::pruneHidden(const ElementDisplayMap& map,
                                          const std::function<bool(std::uint32_t)>& placement_visible)
{
    // Resolve placement visibility once: selected elements of one chunk share the same placement rows, so walking
    // the scene parent chain per selected element would repeat the same answer 200,000 times.
    const std::span<const ElementPlacement> placements = map.placements();
    std::vector<bool>                       visible(placements.size(), false);
    for (std::uint32_t placement = 0u; placement < placements.size(); ++placement) {
        visible[placement] = placement_visible(placement);
    }

    for (const ElementKind kind : { ElementKind::Face, ElementKind::Edge }) {
        ElementBitset& bits = bitsetOf(kind);
        bits.forEachSet([&](const std::size_t ordinal) {
            const std::span<const std::uint32_t> ids =
              map.placementsOf(ElementAddress{ kind, static_cast<std::uint32_t>(ordinal) });
            const bool any_visible =
              std::any_of(ids.begin(), ids.end(), [&](const std::uint32_t placement) { return visible[placement]; });
            if (!any_visible) {
                bits.set(ordinal, false);
            }
        });
    }
}

inline std::vector<PlacementHighlight>
planPlacementHighlights(const ElementSelection& selection,
                        const ElementDisplayMap& map,
                        const std::function<bool(std::uint32_t)>& placement_visible)
{
    std::vector<PlacementHighlight> plan;
    const std::span<const ElementPlacement> placements = map.placements();
    for (std::uint32_t placement = 0u; placement < placements.size(); ++placement) {
        if (!placement_visible(placement)) {
            continue;
        }
        const ElementKind kind = placements[placement].kind;
        const ElementBitset& bits = kind == ElementKind::Face ? selection.faces() : selection.edges();
        const std::span<const ElementRange> ranges = map.placementRanges(placement);
        if (ranges.empty()) {
            continue;
        }

        PlacementHighlight highlight;
        highlight.placement = placement;
        std::size_t selected = 0u;
        for (const ElementRange& range : ranges) {
            if (!bits.test(range.address.ordinal)) {
                continue;
            }
            ++selected;
            // Coalesce adjacent selected element ranges so a partial placement with one hole is two spans instead of
            // one span per face/edge; the overlay then copies each selected corner once with no gap in the vector.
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

inline bool placementVisible(const vn::graphics::Geometry* leaf, const vn::graphics::Scene& scene)
{
    if (leaf == nullptr || !scene.isVisible() || scene.root() == nullptr) {
        return false;
    }
    const vn::graphics::Node* root   = scene.root().get();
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

} // namespace meshstudio
