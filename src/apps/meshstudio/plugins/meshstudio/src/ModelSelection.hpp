#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/appfw/Selection.hpp>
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

/// One selection action's intent; the framework vocabulary shared by every product.
using vn::appfw::SelectionMode;

/**
 * @brief Which selection set a click or selection action targets.
 *
 * @details
 * - `Part` is the model-node placement domain (a single selected node in this product), `Triangle` is the
 *   triangle-address domain, and `Face`/`Edge` address the paired topology map's element tables.
 * - The value names the domain a plain click or command acts on; it is not a geometry type and never replaces
 *   `ElementKind`.
 */
enum class SelectionDomain : std::uint8_t
{
    Part     = 0,
    Face     = 1,
    Edge     = 2,
    Triangle = 3,
};

/// Retention group of one selection domain: domains in one group retain their selections when the active domain moves.
enum class SelectionGroup : std::uint8_t
{
    Part     = 0,
    Element  = 1,
    Triangle = 2,
};

/// Number of values of @ref SelectionDomain; the domain enum is dense from zero.
inline constexpr std::size_t kSelectionDomainCount = 4u;

/// Selection change facts over the product's domains.
using SelectionChange = vn::appfw::SelectionChange<SelectionDomain, kSelectionDomainCount>;

/// Domain layout: Part and Triangle are each exclusive; Face and Edge retain each other's selection.
inline constexpr vn::appfw::SelectionDomainLayout<SelectionDomain, SelectionGroup, kSelectionDomainCount>
  kModelSelectionDomainLayout{
      std::array{ SelectionGroup::Part, SelectionGroup::Element, SelectionGroup::Element, SelectionGroup::Triangle }
  };

/// @return True when @p domain selects a B-rep element (face or edge).
constexpr bool isElementDomain(const SelectionDomain domain) noexcept
{
    return domain == SelectionDomain::Face || domain == SelectionDomain::Edge;
}

/// @return True when @p domain selects a point-domain item (a node/part or a triangle).
constexpr bool isPointDomain(const SelectionDomain domain) noexcept
{
    return !isElementDomain(domain);
}

/// @return The element table @p domain addresses, or no value for a point-domain kind.
constexpr std::optional<ElementKind> elementKindOf(const SelectionDomain domain) noexcept
{
    switch (domain) {
    case SelectionDomain::Face:
        return ElementKind::Face;
    case SelectionDomain::Edge:
        return ElementKind::Edge;
    case SelectionDomain::Part:
    case SelectionDomain::Triangle:
        break;
    }
    return std::nullopt;
}

/// @return The selection domain that addresses @p kind.
constexpr SelectionDomain selectionDomainOf(const ElementKind kind) noexcept
{
    return kind == ElementKind::Face ? SelectionDomain::Face : SelectionDomain::Edge;
}

/// @return True when @p change touched the node/part domain.
inline constexpr bool hasNodeSelectionChange(const SelectionChange& change) noexcept
{
    return change.domainChanged(SelectionDomain::Part);
}

/// @return True when @p change touched the triangle domain.
inline constexpr bool hasTriangleSelectionChange(const SelectionChange& change) noexcept
{
    return change.domainChanged(SelectionDomain::Triangle);
}

/// @return True when @p change touched either face or edge element domain.
inline constexpr bool hasElementSelectionChange(const SelectionChange& change) noexcept
{
    return change.domainChanged(SelectionDomain::Face) || change.domainChanged(SelectionDomain::Edge);
}

/// @return True when @p change touched either point-domain selection set (node or triangle).
inline constexpr bool hasPointSelectionChange(const SelectionChange& change) noexcept
{
    return hasNodeSelectionChange(change) || hasTriangleSelectionChange(change);
}

/**
 * @brief Element-domain selection state: two face/edge bit sets paired with one topology map.
 *
 * @details
 * - Face and edge bitsets may both retain selections while the active domain moves between them; a pick or
 *   select-all reads only the domain it names. The complete selection state (active domain, node, triangle set and
 *   these bitsets) lives in `ModelSelection`, which applies the domain-group rules.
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
    void resize(std::size_t face_count, std::size_t edge_count)
    {
        faces_.resize(face_count);
        edges_.resize(edge_count);
    }

    /// Clears both element bit sets.
    void clear()
    {
        (void)faces_.clear();
        (void)edges_.clear();
    }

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
    void clear(ElementKind kind)
    {
        (void)bitsetOf(kind).clear();
    }

    /// @return Face selection bit set.
    [[nodiscard]] const vn::appfw::OrdinalSelectionSet& faces() const noexcept
    {
        return faces_;
    }

    /// @return Edge selection bit set.
    [[nodiscard]] const vn::appfw::OrdinalSelectionSet& edges() const noexcept
    {
        return edges_;
    }

    /**
     * @brief Reads whether an element address is selected.
     *
     * @param address Element address.
     * @return true when its kind's bit is set.
     */
    [[nodiscard]] bool isSelected(ElementAddress address) const noexcept
    {
        return bitsetOf(address.kind).test(address.ordinal);
    }

    /**
     * @brief Sets or clears one element address.
     *
     * @param address  Element address.
     * @param selected true to select, false to clear.
     */
    void setSelected(ElementAddress address, bool selected = true) noexcept
    {
        (void)bitsetOf(address.kind).set(address.ordinal, selected);
    }

    /**
     * @brief Toggles one element address.
     *
     * @param address Element address.
     */
    void toggleSelected(ElementAddress address) noexcept
    {
        (void)bitsetOf(address.kind).toggle(address.ordinal);
    }

    /**
     * @brief Applies one selection mode to one element address.
     *
     * @param address Element address.
     * @param mode    Selection mode to apply.
     * @return true when the addressed kind's bit set changed.
     */
    bool apply(ElementAddress address, SelectionMode mode) noexcept
    {
        return bitsetOf(address.kind).apply(mode, address.ordinal);
    }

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
        vn::appfw::OrdinalSelectionSet& bits = bitsetOf(kind);
        (void)bits.clear();
        const auto placements = map.placements();
        for (std::uint32_t placement = 0u; placement < placements.size(); ++placement) {
            if (placements[placement].kind != kind || !placement_visible(placement)) {
                continue;
            }
            for (const auto& range : map.placementRanges(placement)) {
                (void)bits.set(range.address.ordinal, true);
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
     * @return Per-kind changed flags: `{face_changed, edge_changed}`.
     */
    template <typename Map, typename Visible>
    std::array<bool, 2u> pruneHidden(const Map& map, Visible&& placement_visible)
    {
        // Resolve placement visibility once: selected elements of one chunk share placement rows, so walking the
        // scene parent chain per selected element would repeat the same answer 200,000 times.
        const auto                     placements = map.placements();
        std::vector<bool>              visible(placements.size(), false);
        for (std::uint32_t placement = 0u; placement < placements.size(); ++placement) {
            visible[placement] = placement_visible(placement);
        }

        std::array<bool, 2u> changed{ false, false };
        const auto           prune_kind = [&](const ElementKind kind, const std::size_t changed_index) {
            vn::appfw::OrdinalSelectionSet& bits = bitsetOf(kind);
            bits.forEachSet([&](const std::size_t ordinal) {
                const auto ids = map.placementsOf(ElementAddress{ kind, static_cast<std::uint32_t>(ordinal) });
                const bool any_visible =
                  std::any_of(ids.begin(), ids.end(), [&](const std::uint32_t placement) { return visible[placement]; });
                if (!any_visible) {
                    (void)bits.set(ordinal, false);
                    changed[changed_index] = true;
                }
            });
        };
        prune_kind(ElementKind::Face, 0u);
        prune_kind(ElementKind::Edge, 1u);
        return changed;
    }

  private:
    vn::appfw::OrdinalSelectionSet&       bitsetOf(ElementKind kind) noexcept
    {
        return kind == ElementKind::Face ? faces_ : edges_;
    }

    const vn::appfw::OrdinalSelectionSet& bitsetOf(ElementKind kind) const noexcept
    {
        return kind == ElementKind::Face ? faces_ : edges_;
    }

    vn::appfw::OrdinalSelectionSet faces_;
    vn::appfw::OrdinalSelectionSet edges_;
};

/**
 * @brief The view's complete headless selection state: domain sets, active domain and topology pairing.
 *
 * @details
 * - One owner for everything a click, chord, structure-panel row or selection command changes. The framework
 *   `SelectionDomainState` applies the product layout once: `Face` and `Edge` retain each other's selection while
 *   the active domain moves between them; `Part` and `Triangle` are exclusive groups, so selecting or activating a
 *   domain in one group clears every other group.
 * - `Replace`/`Add`/`Toggle` address a domain and clear the other groups; `Remove` is a pure deletion from its
 *   domain and never switches the active domain. The `Part`-mode triangle chord (`selectTriangleChord`) is a
 *   product shortcut: it clears every non-triangle domain but deliberately keeps the active domain unchanged so a
 *   following plain click still selects a part.
 * - The element bitsets are paired with one `brep::TopologyMap` instance. `syncTopology()` resizes/clears them when
 *   the map instance changes, chooses the opening Face domain for a first topology-backed model and returns
 *   Face/Edge to Part when the map disappears.
 * - Every mutating method returns a `SelectionChange` whose domain bits name exactly which sets changed; the view
 *   maps that value to its public signals, highlight refresh and frame request. Nothing else writes the state.
 */
class ModelSelection {
  public:
    ModelSelection() = default;

    /// @return The element-domain bit sets.
    [[nodiscard]] const ElementSelection& elements() const noexcept
    {
        return elements_;
    }

    /// @return The active selection domain.
    [[nodiscard]] SelectionDomain activeDomain() const noexcept
    {
        return domains_.activeDomain();
    }

    /// @return The selected model node index, or null when no node is selected.
    [[nodiscard]] std::optional<std::uint32_t> selectedNode() const noexcept
    {
        return selected_node_;
    }

    /// @return The selected triangles in ascending `(entry, triangle)` order.
    [[nodiscard]] std::span<const kit::TriangleRef> selectedTriangles() const noexcept
    {
        return selected_triangles_.values();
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
     * - A different map instance resizes (and clears) both element bitsets; the same instance is a no-op, so a
     *   `Preserve` edit or scene rebuild keeps the element selection. The map change reports both element domains.
     * - The first non-null map opens a Part-kind view in Face domain (a solid is one model node, so a click must
     *   address an individual face), clearing any point-domain selection through the normal group rule. Losing the
     *   map returns an element domain to Part; a later non-null map after a loss applies the opening choice again.
     * - `change` reports the element domains and any active-domain transition caused by the opening/loss rule.
     *
     * @param topology New paired topology-map handle; may be empty.
     * @return What changed.
     */
    SelectionChange syncTopology(vn::sptr<const vn::brep::TopologyMap> topology)
    {
        SelectionChange change;
        if (topology == topology_) {
            return change;
        }
        topology_ = std::move(topology);
        elements_.resize(topology_ != nullptr ? topology_->faceCount() : 0u,
                         topology_ != nullptr ? topology_->edgeCount() : 0u);
        change.markDomainChanged(SelectionDomain::Face);
        change.markDomainChanged(SelectionDomain::Edge);

        if (topology_ != nullptr && !opening_domain_applied_) {
            opening_domain_applied_ = true;
            if (domains_.activeDomain() == SelectionDomain::Part) {
                change |= domains_.activate(SelectionDomain::Face, [this](const SelectionDomain other) {
                    return clearDomainStorage(other);
                });
            }
        }
        else if (topology_ == nullptr) {
            opening_domain_applied_ = false;
            if (isElementDomain(domains_.activeDomain())) {
                change |= domains_.activate(SelectionDomain::Part, [this](const SelectionDomain other) {
                    return clearDomainStorage(other);
                });
            }
        }
        return change;
    }

    /**
     * @brief Switches the active selection domain and applies the group-exclusivity rule.
     *
     * @param domain New active domain.
     * @return What changed.
     */
    SelectionChange setActiveDomain(SelectionDomain domain)
    {
        return domains_.activate(domain, [this](const SelectionDomain other) { return clearDomainStorage(other); });
    }

    /**
     * @brief Selects one model node, or clears the node selection with an empty optional.
     *
     * @details
     * - A node selection is a `Part`-domain act: it clears element and triangle selections and makes `Part` active.
     *
     * @param index Model node index, or null to clear.
     * @return What changed.
     */
    SelectionChange selectNode(std::optional<std::uint32_t> index)
    {
        SelectionChange change = domains_.prepareSelection(
          SelectionDomain::Part, SelectionMode::Replace, [this](const SelectionDomain other) {
              return clearDomainStorage(other);
          });
        if (selected_node_ != index) {
            selected_node_ = index;
            change.markDomainChanged(SelectionDomain::Part);
        }
        return change;
    }

    /// Clears the node selection only.
    SelectionChange clearNodeSelection()
    {
        SelectionChange change;
        if (selected_node_.has_value()) {
            selected_node_.reset();
            change.markDomainChanged(SelectionDomain::Part);
        }
        return change;
    }

    /**
     * @brief Selects, adds, toggles or removes one triangle.
     *
     * @details
     * - `Replace`/`Add`/`Toggle` address the `Triangle` domain: they clear every other group and make `Triangle`
     *   active. `Remove` only removes the triangle from its set and leaves the active domain untouched.
     *
     * @param entry    Entry index into the model's meshes.
     * @param triangle Triangle ordinal inside that entry.
     * @param mode     Selection mode; defaults to replacing the triangle set.
     * @return What changed.
     */
    SelectionChange selectTriangle(std::uint32_t entry, std::uint32_t triangle, SelectionMode mode = SelectionMode::Replace)
    {
        SelectionChange change = domains_.prepareSelection(
          SelectionDomain::Triangle, mode, [this](const SelectionDomain other) { return clearDomainStorage(other); });
        if (selected_triangles_.apply(mode, kit::TriangleRef{ entry, triangle })) {
            change.markDomainChanged(SelectionDomain::Triangle);
        }
        return change;
    }

    /**
     * @brief Applies one selection mode to the triangle chord while keeping the active domain unchanged.
     *
     * @details
     * - This is the product's `Part`-mode Control-click shortcut: the triangle set is edited and every non-triangle
     *   domain is cleared, but the active domain stays whatever the user had selected. A following plain click
     *   therefore still selects a part. Switching the active domain later clears the chord selection through the
     *   normal group rule; `Remove` on the chord does not clear other domains.
     *
     * @param entry    Entry index into the model's meshes.
     * @param triangle Triangle ordinal inside that entry.
     * @param mode     Selection mode; defaults to toggling the triangle.
     * @return What changed.
     */
    SelectionChange selectTriangleChord(std::uint32_t entry, std::uint32_t triangle,
                                        SelectionMode mode = SelectionMode::Toggle)
    {
        SelectionChange change;
        if (mode != SelectionMode::Remove) {
            if (clearDomainStorage(SelectionDomain::Part)) {
                change.markDomainChanged(SelectionDomain::Part);
            }
            if (clearDomainStorage(SelectionDomain::Face)) {
                change.markDomainChanged(SelectionDomain::Face);
            }
            if (clearDomainStorage(SelectionDomain::Edge)) {
                change.markDomainChanged(SelectionDomain::Edge);
            }
        }
        if (selected_triangles_.apply(mode, kit::TriangleRef{ entry, triangle })) {
            change.markDomainChanged(SelectionDomain::Triangle);
        }
        return change;
    }

    /// Clears the triangle selection.
    SelectionChange clearTriangleSelection()
    {
        SelectionChange change;
        if (clearDomainStorage(SelectionDomain::Triangle)) {
            change.markDomainChanged(SelectionDomain::Triangle);
        }
        return change;
    }

    /**
     * @brief Applies one selection mode to one element address.
     *
     * @details
     * - `Replace`/`Add`/`Toggle` address the element's domain: they clear the point groups and make the element
     *   domain active, retaining the other element kind. `Remove` only removes the address from its kind's set.
     *   The caller has already checked that the address is tessellated and visible.
     *
     * @param address Element address to modify.
     * @param mode    Selection mode; defaults to replacing that kind's set.
     * @return What changed.
     */
    SelectionChange selectElement(ElementAddress address, SelectionMode mode = SelectionMode::Replace)
    {
        const SelectionDomain domain = selectionDomainOf(address.kind);
        SelectionChange       change = domains_.prepareSelection(
          domain, mode, [this](const SelectionDomain other) { return clearDomainStorage(other); });
        if (elements_.apply(address, mode)) {
            change.markDomainChanged(domain);
        }
        return change;
    }

    /// Clears both face and edge element bitsets.
    SelectionChange clearElementSelection()
    {
        SelectionChange change;
        if (clearDomainStorage(SelectionDomain::Face)) {
            change.markDomainChanged(SelectionDomain::Face);
        }
        if (clearDomainStorage(SelectionDomain::Edge)) {
            change.markDomainChanged(SelectionDomain::Edge);
        }
        return change;
    }

    /// Clears one element domain's bitset.
    SelectionChange clearElementSelection(ElementKind kind)
    {
        const SelectionDomain domain = selectionDomainOf(kind);
        SelectionChange       change;
        if (clearDomainStorage(domain)) {
            change.markDomainChanged(domain);
        }
        return change;
    }

    /// Clears the point domains: node and triangle selections.
    SelectionChange clearPointSelection()
    {
        SelectionChange change;
        if (clearDomainStorage(SelectionDomain::Part)) {
            change.markDomainChanged(SelectionDomain::Part);
        }
        if (clearDomainStorage(SelectionDomain::Triangle)) {
            change.markDomainChanged(SelectionDomain::Triangle);
        }
        return change;
    }

    /// Clears every selection fact (node, triangles, elements); the active domain is kept.
    SelectionChange clearAll()
    {
        SelectionChange change;
        change |= clearPointSelection();
        change |= clearElementSelection();
        return change;
    }

    /**
     * @brief Clears the point domain and selects every visible element of @p kind.
     *
     * @tparam Map Display map answering placements() and placementRanges().
     * @tparam Visible Predicate answering whether a placement id is visible.
     * @param kind              Element kind to fill.
     * @param map               Display map of the current scene.
     * @param placement_visible Visibility predicate.
     * @return What changed.
     */
    template <typename Map, typename Visible>
    SelectionChange selectAllVisibleElements(ElementKind kind, const Map& map, Visible&& placement_visible)
    {
        const SelectionDomain domain = selectionDomainOf(kind);
        SelectionChange       change = domains_.prepareSelection(
          domain, SelectionMode::Replace, [this](const SelectionDomain other) { return clearDomainStorage(other); });
        const std::size_t old_count = kind == ElementKind::Face ? elements_.faces().count() : elements_.edges().count();
        elements_.selectAllVisible(kind, map, std::forward<Visible>(placement_visible));
        const std::size_t new_count = kind == ElementKind::Face ? elements_.faces().count() : elements_.edges().count();
        if (old_count > 0u || new_count > 0u) {
            change.markDomainChanged(domain);
        }
        return change;
    }

    /**
     * @brief Removes selected elements whose placements are all hidden.
     *
     * @tparam Map Display map answering placements(), placementRanges() and placementsOf().
     * @tparam Visible Predicate answering whether a placement id is visible.
     * @param map               Display map of the current scene.
     * @param placement_visible Visibility predicate.
     * @return Domain bits for any face/edge selection that changed.
     */
    template <typename Map, typename Visible>
    SelectionChange pruneHiddenElements(const Map& map, Visible&& placement_visible)
    {
        SelectionChange change;
        const std::array<bool, 2u> changed =
          elements_.pruneHidden(map, std::forward<Visible>(placement_visible));
        if (changed[0]) {
            change.markDomainChanged(SelectionDomain::Face);
        }
        if (changed[1]) {
            change.markDomainChanged(SelectionDomain::Edge);
        }
        return change;
    }

  private:
    bool clearDomainStorage(SelectionDomain domain)
    {
        switch (domain) {
        case SelectionDomain::Part:
            if (!selected_node_.has_value()) {
                return false;
            }
            selected_node_.reset();
            return true;
        case SelectionDomain::Face:
            if (elements_.faces().empty()) {
                return false;
            }
            elements_.clear(ElementKind::Face);
            return true;
        case SelectionDomain::Edge:
            if (elements_.edges().empty()) {
                return false;
            }
            elements_.clear(ElementKind::Edge);
            return true;
        case SelectionDomain::Triangle:
            return selected_triangles_.clear();
        }
        return false;
    }

    ElementSelection       elements_;
    std::optional<std::uint32_t> selected_node_;
    vn::appfw::SelectionSet<kit::TriangleRef> selected_triangles_;
    vn::sptr<const vn::brep::TopologyMap>     topology_;
    vn::appfw::SelectionDomainState<SelectionDomain, SelectionGroup, kSelectionDomainCount> domains_{
        kModelSelectionDomainLayout, SelectionDomain::Part
    };
    bool opening_domain_applied_{ false };
};

} // namespace meshstudio
