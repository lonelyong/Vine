#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_set>
#include <utility>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/brep/TopologyMap.hpp>
#include <meshstudio/kit/Operations.hpp>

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

/// @return True when @p kind selects a B-rep element (face or edge).
constexpr bool isElementPick(PickKind kind) noexcept
{
    return kind == PickKind::Face || kind == PickKind::Edge;
}

/// @return True when @p kind selects a point-domain item (a node/part or a triangle).
constexpr bool isPointPick(PickKind kind) noexcept
{
    return !isElementPick(kind);
}

/// @return The element table @p kind addresses, or empty for a point-domain kind.
constexpr std::optional<ElementKind> elementKindOf(PickKind kind) noexcept
{
    switch (kind) {
    case PickKind::Face:
        return ElementKind::Face;
    case PickKind::Edge:
        return ElementKind::Edge;
    case PickKind::Part:
    case PickKind::Triangle:
        break;
    }
    return std::nullopt;
}

/**
 * @brief Element-domain selection state: two face/edge bit sets and the active pick kind.
 *
 * @details
 * - Face and edge bitsets may both retain selections while the active kind switches; a pick or select-all reads the
 *   active kind only. The complete selection state (node, triangles, pick kind and these bit sets) lives in
 *   `ModelSelection`, which applies the point/element domain rules.
 * - Element selection is paired with the topology map instance; the owner resizes/clears it when that map is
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
     * @brief States the active pick kind without applying domain rules.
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
     * - The map is a template parameter so this headless state does not depend on the graphics display map type; the
     *   caller includes the display map header before instantiating.
     *
     * @tparam Map Display map answering placements() and placementRanges().
     * @tparam Visible Predicate answering whether a placement id is visible.
     * @param kind             Element kind to fill (face or edge).
     * @param map              Display map of the current scene.
     * @param placement_visible Visibility predicate.
     */
    template <typename Map, typename Visible>
    void selectAllVisible(ElementKind kind, const Map& map, Visible&& placement_visible)
    {
        ElementBitset& bits = bitsetOf(kind);
        bits.clear();
        const auto placements = map.placements();
        for (std::uint32_t placement = 0u; placement < placements.size(); ++placement) {
            if (placements[placement].kind != kind || !placement_visible(placement)) {
                continue;
            }
            for (const auto& range : map.placementRanges(placement)) {
                bits.set(range.address.ordinal);
            }
        }
    }

    /**
     * @brief Clears selected elements that have no visible placement left.
     *
     * @details
     * - An element remains selected when at least one of its placements is visible (a shared entry with one hidden
     *   placement and one visible placement keeps the element selected).
     *
     * @tparam Map Display map answering placements(), placementRanges() and placementsOf().
     * @tparam Visible Predicate answering whether a placement id is visible.
     * @param map               Display map of the current scene.
     * @param placement_visible Visibility predicate.
     * @return True when at least one selected element was removed.
     */
    template <typename Map, typename Visible>
    bool pruneHidden(const Map& map, Visible&& placement_visible)
    {
        // Resolve placement visibility once: selected elements of one chunk share placement rows, so walking the
        // scene parent chain per selected element would repeat the same answer 200,000 times.
        const auto                     placements = map.placements();
        std::vector<bool>              visible(placements.size(), false);
        for (std::uint32_t placement = 0u; placement < placements.size(); ++placement) {
            visible[placement] = placement_visible(placement);
        }

        bool removed = false;
        for (const ElementKind kind : { ElementKind::Face, ElementKind::Edge }) {
            ElementBitset& bits = bitsetOf(kind);
            bits.forEachSet([&](const std::size_t ordinal) {
                const auto ids = map.placementsOf(ElementAddress{ kind, static_cast<std::uint32_t>(ordinal) });
                const bool any_visible =
                  std::any_of(ids.begin(), ids.end(), [&](const std::uint32_t placement) { return visible[placement]; });
                if (!any_visible) {
                    bits.set(ordinal, false);
                    removed = true;
                }
            });
        }
        return removed;
    }

  private:
    ElementBitset&       bitsetOf(ElementKind kind) noexcept;
    const ElementBitset& bitsetOf(ElementKind kind) const noexcept;

    ElementBitset faces_;
    ElementBitset edges_;
    PickKind      active_kind_{ PickKind::Part };
};

/**
 * @brief What one selection operation changed; the view emits the matching signals once per operation.
 */
struct SelectionChange {
    bool active_kind{ false };
    bool node{ false };
    bool triangles{ false };
    bool elements{ false };

    /// @return True when any selection fact changed.
    [[nodiscard]] bool any() const noexcept
    {
        return active_kind || node || triangles || elements;
    }

    SelectionChange& operator|=(const SelectionChange& other) noexcept
    {
        active_kind = active_kind || other.active_kind;
        node        = node || other.node;
        triangles   = triangles || other.triangles;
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
 * @brief The view's complete headless selection state: point and element domains plus the active pick kind.
 *
 * @details
 * - One owner for everything a click, chord, structure-panel row or selection command changes. The state machine
 *   applies the two-domain rules in one place: `Part`/`Triangle` hold a node or a `TriangleRef` set, `Face`/`Edge`
 *   hold topology-map bitsets; selecting in one domain clears the other, while switching `Face`<->`Edge` keeps both
 *   element bitsets. It owns no scene, geometry or widget.
 * - The element bitsets are paired with one `brep::TopologyMap` instance. `syncTopology()` resizes/clears them when
 *   the map instance changes, chooses the opening Face kind for a first topology-backed model and returns Face/Edge
 *   to Part when the map disappears.
 * - Every mutating method returns a `SelectionChange` describing which public facts changed; the view maps that
 *   value to its signals, highlight refresh and frame request. Nothing else writes the state.
 */
class ModelSelection {
  public:
    ModelSelection() = default;

    /// @return The element-domain bit sets and active kind.
    [[nodiscard]] const ElementSelection& elements() const noexcept
    {
        return elements_;
    }

    /// @return The active pick kind.
    [[nodiscard]] PickKind activeKind() const noexcept
    {
        return elements_.activeKind();
    }

    /// @return The selected model node index, or null when no node is selected.
    [[nodiscard]] std::optional<std::uint32_t> selectedNode() const noexcept
    {
        return selected_node_;
    }

    /// @return The selected triangles in selection order.
    [[nodiscard]] std::span<const kit::TriangleRef> selectedTriangles() const noexcept
    {
        return selected_triangles_;
    }

    /// @return The topology map instance the element selection is paired with, or null.
    [[nodiscard]] vn::rptr<const vn::brep::TopologyMap> topology() const noexcept
    {
        return topology_.get();
    }

    /**
     * @brief Pairs the selection with one topology map instance.
     *
     * @details
     * - A different map instance resizes (and therefore clears) both element bitsets; the same instance is a no-op,
     *   so a `Preserve` edit or scene rebuild keeps the element selection.
     * - The first non-null map opens a Part-kind view in Face mode (a solid is one model node, so a click must
     *   address an individual face). Losing the map returns an element mode to Part. A later non-null map after a
     *   loss applies the opening choice again.
     * - `change.elements` is true whenever the map instance changed, matching the view's promise that
     *   `elementSelectionChanged` fires on scene mapping changes.
     *
     * @param topology New paired topology-map handle; may be empty.
     * @return What changed.
     */
    SelectionChange syncTopology(vn::sptr<const vn::brep::TopologyMap> topology);

    /**
     * @brief Switches the active pick kind and applies the point/element domain rules.
     *
     * @param kind New active kind.
     * @return What changed.
     */
    SelectionChange setActiveKind(PickKind kind);

    /**
     * @brief Selects one model node, or clears the node selection with an empty optional.
     *
     * @details
     * - Selecting a node is a point-domain act: it clears element selection, selects Part and clears triangles.
     *
     * @param index Model node index, or null to clear.
     * @return What changed.
     */
    SelectionChange selectNode(std::optional<std::uint32_t> index);

    /// Clears the node selection only.
    SelectionChange clearNodeSelection();

    /**
     * @brief Selects (or with @p additive toggles) one triangle.
     *
     * @details
     * - Clears the element selection and node selection (the domains are exclusive). @p additive false replaces the
     *   triangle set with this triangle; true toggles it in the current set. The active pick kind is unchanged, so
     *   Part mode's Ctrl+click chord and explicit Triangle mode share this one operation.
     *
     * @param entry    Entry index into the model's meshes.
     * @param triangle Triangle ordinal inside that entry.
     * @param additive true to toggle, false to replace.
     * @return What changed.
     */
    SelectionChange selectTriangle(std::uint32_t entry, std::uint32_t triangle, bool additive);

    /// Clears the triangle selection.
    SelectionChange clearTriangleSelection();

    /**
     * @brief Selects (or with @p additive toggles) one element in its kind's bitset.
     *
     * @details
     * - Clears the point-domain selection (node and triangles). @p additive false replaces that kind's set with this
     *   address; true toggles it. The caller has already checked that the address is tessellated and visible.
     *
     * @param address  Element address to select.
     * @param additive true to toggle, false to replace the kind's set.
     * @return What changed.
     */
    SelectionChange selectElement(ElementAddress address, bool additive);

    /// Clears both face and edge element bitsets.
    SelectionChange clearElementSelection();

    /// Clears one element kind's bitset.
    SelectionChange clearElementSelection(ElementKind kind);

    /// Clears the point domain: node and triangle selections.
    SelectionChange clearPointSelection();

    /// Clears every selection fact (node, triangles, elements); the active pick kind is kept.
    SelectionChange clearAll();

    /**
     * @brief Clears the point domain and selects every visible element of @p kind.
     *
     * @tparam Map Display map answering placements() and placementRanges().
     * @tparam Visible Predicate answering whether a placement id is visible.
     * @param kind               Element kind to fill.
     * @param map                Display map of the current scene.
     * @param placement_visible  Visibility predicate.
     * @return What changed.
     */
    template <typename Map, typename Visible>
    SelectionChange selectAllVisibleElements(ElementKind kind, const Map& map, Visible&& placement_visible)
    {
        SelectionChange change = clearPointSelection();
        elements_.selectAllVisible(kind, map, std::forward<Visible>(placement_visible));
        change.elements = true;
        return change;
    }

    /**
     * @brief Removes selected elements whose placements are all hidden.
     *
     * @tparam Map Display map answering placements(), placementRanges() and placementsOf().
     * @tparam Visible Predicate answering whether a placement id is visible.
     * @param map               Display map of the current scene.
     * @param placement_visible Visibility predicate.
     * @return `elements` set when any selected element was removed.
     */
    template <typename Map, typename Visible>
    SelectionChange pruneHiddenElements(const Map& map, Visible&& placement_visible)
    {
        SelectionChange change;
        change.elements = elements_.pruneHidden(map, std::forward<Visible>(placement_visible));
        return change;
    }

  private:
    ElementSelection             elements_;
    std::optional<std::uint32_t> selected_node_;
    std::vector<kit::TriangleRef> selected_triangles_;
    std::unordered_set<std::uint64_t> selected_triangle_keys_;
    vn::sptr<const vn::brep::TopologyMap> topology_;
    bool                         topology_pick_kind_default_applied_{ false };
};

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

inline SelectionChange ModelSelection::syncTopology(vn::sptr<const vn::brep::TopologyMap> topology)
{
    SelectionChange change;
    if (topology == topology_) {
        return change;
    }
    topology_ = std::move(topology);
    elements_.resize(topology_ != nullptr ? topology_->faceCount() : 0u,
                     topology_ != nullptr ? topology_->edgeCount() : 0u);
    change.elements = true;

    if (topology_ != nullptr && !topology_pick_kind_default_applied_) {
        topology_pick_kind_default_applied_ = true;
        if (elements_.activeKind() == PickKind::Part) {
            elements_.setActiveKind(PickKind::Face);
            change.active_kind = true;
        }
    }
    else if (topology_ == nullptr) {
        topology_pick_kind_default_applied_ = false;
        if (isElementPick(elements_.activeKind())) {
            elements_.setActiveKind(PickKind::Part);
            change.active_kind = true;
        }
    }
    return change;
}

inline SelectionChange ModelSelection::setActiveKind(PickKind kind)
{
    SelectionChange change;
    if (elements_.activeKind() == kind) {
        return change;
    }
    elements_.setActiveKind(kind);
    change.active_kind = true;
    if (isElementPick(kind)) {
        change |= clearPointSelection();
    }
    else {
        change |= clearElementSelection();
        if (kind == PickKind::Triangle) {
            change |= clearNodeSelection();
        }
        else if (kind == PickKind::Part) {
            change |= clearTriangleSelection();
        }
    }
    return change;
}

inline SelectionChange ModelSelection::selectNode(std::optional<std::uint32_t> index)
{
    SelectionChange change;
    change |= clearElementSelection();
    if (elements_.activeKind() != PickKind::Part) {
        elements_.setActiveKind(PickKind::Part);
        change.active_kind = true;
    }
    change |= clearTriangleSelection();
    if (selected_node_ != index) {
        selected_node_ = index;
        change.node    = true;
    }
    return change;
}

inline SelectionChange ModelSelection::clearNodeSelection()
{
    SelectionChange change;
    if (selected_node_.has_value()) {
        selected_node_.reset();
        change.node = true;
    }
    return change;
}

inline SelectionChange ModelSelection::selectTriangle(std::uint32_t entry, std::uint32_t triangle, bool additive)
{
    SelectionChange change;
    change |= clearElementSelection();
    change |= clearNodeSelection();

    const std::uint64_t key = (static_cast<std::uint64_t>(entry) << 32u) | triangle;
    if (!additive) {
        selected_triangles_.clear();
        selected_triangle_keys_.clear();
        selected_triangles_.push_back(kit::TriangleRef{ entry, triangle });
        selected_triangle_keys_.insert(key);
    }
    else if (selected_triangle_keys_.contains(key)) {
        selected_triangle_keys_.erase(key);
        selected_triangles_.erase(std::remove_if(selected_triangles_.begin(),
                                                 selected_triangles_.end(),
                                                 [entry, triangle](const kit::TriangleRef& ref) {
                                                     return ref.entry == entry && ref.triangle == triangle;
                                                 }),
                                  selected_triangles_.end());
    }
    else {
        selected_triangles_.push_back(kit::TriangleRef{ entry, triangle });
        selected_triangle_keys_.insert(key);
    }
    change.triangles = true;
    return change;
}

inline SelectionChange ModelSelection::clearTriangleSelection()
{
    SelectionChange change;
    if (selected_triangles_.empty()) {
        return change;
    }
    selected_triangles_.clear();
    selected_triangle_keys_.clear();
    change.triangles = true;
    return change;
}

inline SelectionChange ModelSelection::selectElement(ElementAddress address, bool additive)
{
    SelectionChange change;
    change |= clearPointSelection();
    if (additive) {
        elements_.toggleSelected(address);
    }
    else {
        elements_.clear(address.kind);
        elements_.setSelected(address, true);
    }
    change.elements = true;
    return change;
}

inline SelectionChange ModelSelection::clearElementSelection()
{
    SelectionChange change;
    if (elements_.empty()) {
        return change;
    }
    elements_.clear();
    change.elements = true;
    return change;
}

inline SelectionChange ModelSelection::clearElementSelection(ElementKind kind)
{
    SelectionChange change;
    const bool had = kind == ElementKind::Face ? !elements_.faces().empty() : !elements_.edges().empty();
    if (!had) {
        return change;
    }
    elements_.clear(kind);
    change.elements = true;
    return change;
}

inline SelectionChange ModelSelection::clearPointSelection()
{
    SelectionChange change;
    change |= clearNodeSelection();
    change |= clearTriangleSelection();
    return change;
}

inline SelectionChange ModelSelection::clearAll()
{
    SelectionChange change;
    change |= clearNodeSelection();
    change |= clearTriangleSelection();
    change |= clearElementSelection();
    return change;
}

} // namespace meshstudio
