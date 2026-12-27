#pragma once

#include <algorithm>
#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/appfw/Selection.hpp>
#include <vine/brep/Address.hpp>
#include <vine/brep/Assembly.hpp>
#include <vine/brep/Body.hpp>
#include <vine/brep/Edit.hpp>
#include <vine/brep/Part.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/brep/Topology.hpp>
#include <vine/brep/TopologyMap.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/Scene.hpp>

namespace brepstudio
{

/// Source topology element domain shared with `vn::brep`; display addresses use its Face and Edge tables.
using vn::brep::ElementKind;

/// Occurrence-qualified source element address shared with `vn::brep`.
using vn::brep::ElementAddress;

/// Placed body identity shared with `vn::brep`: occurrence path plus stable part/body ids.
using vn::brep::PlacedBody;

/// Which selection set a click or selection action targets: a product occurrence or a source element kind.
enum class SelectionDomain : std::uint8_t
{
    Occurrence = 0,
    Vertex     = 1,
    Edge       = 2,
    Face       = 3,
    Shell      = 4,
    Body       = 5,
};

/// What one selection action does to the target set; the framework vocabulary shared by every product.
using vn::appfw::SelectionMode;

/// Retention group of one selection domain: domains in one group retain their selections when the active domain moves.
enum class SelectionGroup : std::uint8_t
{
    Placement = 0,
    Element   = 1,
    Body      = 2,
};

/// Number of values of @ref SelectionDomain; the domain enum is dense from zero.
inline constexpr std::size_t kSelectionDomainCount = 6u;

/// Selection change facts over the product's domains.
using SelectionChange = vn::appfw::SelectionChange<SelectionDomain, kSelectionDomainCount>;

/// Domain layout: occurrence, body and the four element kinds are three exclusive groups; elements retain each other.
inline constexpr vn::appfw::SelectionDomainLayout<SelectionDomain, SelectionGroup, kSelectionDomainCount>
  kBrepSelectionDomainLayout{
      std::array{ SelectionGroup::Placement, SelectionGroup::Element, SelectionGroup::Element,
                  SelectionGroup::Element, SelectionGroup::Element, SelectionGroup::Body }
  };

/// @return True when @p change touched the occurrence selection domain.
inline constexpr bool occurrenceSelectionChanged(const SelectionChange& change) noexcept
{
    return change.domainChanged(SelectionDomain::Occurrence);
}

/// @return True when @p change touched the placed-body selection domain.
inline constexpr bool bodySelectionChanged(const SelectionChange& change) noexcept
{
    return change.domainChanged(SelectionDomain::Body);
}

/// @return True when @p change touched any element selection domain.
inline constexpr bool elementSelectionChanged(const SelectionChange& change) noexcept
{
    return change.domainChanged(SelectionDomain::Vertex) || change.domainChanged(SelectionDomain::Edge) ||
           change.domainChanged(SelectionDomain::Face) || change.domainChanged(SelectionDomain::Shell);
}

/// @return True when @p domain names a source topology element rather than a placement target.
constexpr bool isElementDomain(SelectionDomain domain) noexcept
{
    return domain == SelectionDomain::Vertex || domain == SelectionDomain::Edge || domain == SelectionDomain::Face ||
           domain == SelectionDomain::Shell;
}

/// @return The source element table @p domain addresses, or no value for the occurrence domain.
constexpr std::optional<ElementKind> elementKindOf(SelectionDomain domain) noexcept
{
    switch (domain) {
    case SelectionDomain::Occurrence:
    case SelectionDomain::Body:
        break;
    case SelectionDomain::Vertex:
        return ElementKind::Vertex;
    case SelectionDomain::Edge:
        return ElementKind::Edge;
    case SelectionDomain::Face:
        return ElementKind::Face;
    case SelectionDomain::Shell:
        return ElementKind::Shell;
    }
    return std::nullopt;
}

/// @return The selection domain that addresses @p kind.
constexpr SelectionDomain selectionDomainOf(ElementKind kind) noexcept
{
    switch (kind) {
    case ElementKind::Vertex:
        return SelectionDomain::Vertex;
    case ElementKind::Edge:
        return SelectionDomain::Edge;
    case ElementKind::Face:
        return SelectionDomain::Face;
    case ElementKind::Shell:
        return SelectionDomain::Shell;
    }
    return SelectionDomain::Occurrence;
}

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
    ElementKind                      kind{ ElementKind::Face }; ///< Display table the leaf draws (Face or Edge).
    PlacedBody                 owner{};    ///< Placed body that owns the displayed element; resolved by `BrepDisplayMap::build()`.
};

/// One tessellated element's triangle/segment span inside one placement's entry stream.
struct BrepDisplayRange {
    std::uint32_t          first_ordinal{ 0 };
    std::uint32_t          count{ 0 };
    vn::brep::ElementId    element; ///< Stable source element id inside the placement's owner/kind table.
};

/**
 * @brief Product-owned bidirectional lookup between draw hits and source element addresses.
 *
 * @details
 * - Built from the current source assembly, its `AssemblyTopology`, and the scene placements; derived, never stored
 *   in the model, topology map or geometry. It maps `(geometry, primitive, triangle/segment ordinal)` to an
 *   occurrence-path-qualified `ElementAddress` and answers which placements display an address.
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
    std::optional<ElementAddress> resolve(std::uint32_t placement_index, std::uint32_t primitive_index,
                                              std::size_t ordinal) const;

    /**
     * @brief Resolves a hit on a geometry leaf to its element address.
     *
     * @param geometry        Hit geometry leaf.
     * @param primitive_index Hit primitive.
     * @param ordinal         Triangle or segment ordinal.
     * @return The element address, or no value when the leaf is not a mapped placement or the hit has no record.
     */
    std::optional<ElementAddress> resolve(const vn::graphics::Geometry* geometry, std::uint32_t primitive_index,
                                              std::size_t ordinal) const;

    /**
     * @brief Returns every placement that displays @p address.
     *
     * @param address Address to look up.
     * @return Placement indices in ascending placement order; empty when the address is unknown or untessellated.
     */
    [[nodiscard]] std::vector<std::uint32_t> placementsOf(const ElementAddress& address) const;

    /**
     * @brief Reports whether any placement displaying @p address satisfies @p predicate.
     *
     * @tparam Predicate Callable accepting a placement index and returning bool.
     * @param address   Address to look up.
     * @param predicate Placement predicate.
     * @return true when @p address is displayed by at least one placement accepted by @p predicate.
     */
    template <typename Predicate>
    [[nodiscard]] bool anyPlacement(const ElementAddress& address, Predicate&& predicate) const
    {
        return anyPlacement(address.owner.occurrence, address.owner.part, address.owner.body, address.kind,
                            address.element, std::forward<Predicate>(predicate));
    }

    /**
     * @brief Reports whether any placement displaying an expanded address satisfies @p predicate.
     *
     * @tparam Predicate Callable accepting a placement index and returning bool.
     * @param occurrence  Occurrence path of the placed part instance.
     * @param part        Stable part definition id.
     * @param body        Stable body definition id inside @p part.
     * @param kind        Element kind.
     * @param element     Stable source element id inside @p body.
     * @param predicate   Placement predicate.
     * @return true when the address is displayed by at least one placement accepted by @p predicate.
     */
    template <typename Predicate>
    [[nodiscard]] bool anyPlacement(const vn::brep::OccurrencePath& occurrence, vn::brep::PartId part,
                                    vn::brep::BodyId body, ElementKind kind, vn::brep::ElementId element,
                                    Predicate&& predicate) const
    {
        bool matched = false;
        (void)visitElementPlacements(
          occurrence, part, body, kind, element,
          [&](const std::uint32_t placement, const BrepDisplayRange&) {
              if (predicate(placement)) {
                  matched = true;
                  return true;
              }
              return false;
          });
        return matched;
    }

    /**
     * @brief Visits every placement that displays one source element, allocation-free.
     *
     * @details
     * - The source occurrence resolves to one projected model node; the node's own placement list is filtered by
     *   part/body and the element's `ElementSpan` entry. No per-element placement scan or address index exists, so a
     *   shared part definition's placements cost one node lookup plus its chunk placements, independent of the
     *   number of occurrences or elements.
     *
     * @tparam Visitor Callable accepting `(std::uint32_t placement, const BrepDisplayRange& range)`.
     * @param owner   Placed body that owns the element.
     * @param kind    Element kind.
     * @param element Stable source element id inside @p owner.
     * @param visitor Callback invoked once per placement displaying the element.
     */
    template <typename Visitor>
    void forEachElementPlacement(const PlacedBody& owner, ElementKind kind, vn::brep::ElementId element,
                                 Visitor&& visitor) const
    {
        (void)visitElementPlacements(owner.occurrence, owner.part, owner.body, kind, element,
                                     [&](const std::uint32_t placement, const BrepDisplayRange& range) {
                                         visitor(placement, range);
                                         return false;
                                     });
    }

    /**
     * @brief Visits every placement of one placed body and element kind, allocation-free.
     *
     * @tparam Visitor Callable accepting `(std::uint32_t placement, const BrepDisplayPlacement& row)`.
     * @param owner   Placed body to visit.
     * @param kind    Element kind (Face or Edge); other kinds have no display placements.
     * @param visitor Callback invoked once per matching placement in placement order.
     */
    template <typename Visitor>
    void forEachBodyPlacement(const PlacedBody& owner, ElementKind kind, Visitor&& visitor) const
    {
        if (topology_ == nullptr || !owner.part.isValid() || !owner.body.isValid() ||
            (kind != ElementKind::Face && kind != ElementKind::Edge)) {
            return;
        }
        const std::optional<std::uint32_t> node = topology_->nodeIndex(owner.occurrence);
        if (!node.has_value() || *node >= placements_by_node_.size()) {
            return;
        }
        for (const std::uint32_t placement_index : placements_by_node_[*node]) {
            const BrepDisplayPlacement& placement = placements_[placement_index];
            if (placement.kind == kind && placement.owner.part == owner.part && placement.owner.body == owner.body) {
                visitor(placement_index, placement);
            }
        }
    }

    /**
     * @brief Returns how many tessellated elements of one kind the placed body has in this display revision.
     *
     * @details
     * - Counts the shared body range table once per body, independent of how many occurrences place it. Used by the
     *   highlight planner to detect a complete selection for one placed body without walking every selected element.
     *
     * @param owner Placed body to measure.
     * @param kind  Element kind (Face or Edge).
     * @return Element count displayed for @p owner/kind; zero for an invalid/unknown owner or other kinds.
     */
    [[nodiscard]] std::size_t displayedElementCount(const PlacedBody& owner, ElementKind kind) const noexcept;

    /**
     * @brief Builds the source element address for one displayed range of a placement.
     *
     * @param placement_index Index into placements().
     * @param range_index     Index into placementRanges(placement_index).
     * @return Address built from the placement's owner/kind and the range's stable element id; null when invalid or
     *         the placement has no resolved source owner.
     */
    [[nodiscard]] std::optional<ElementAddress> addressAt(std::uint32_t placement_index,
                                                              std::uint32_t range_index) const;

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
    /// One body entry's element ranges shared by every placement of that body entry.
    struct EntryTable {
        ElementKind                  kind{ ElementKind::Face };
        std::uint32_t                entry{ 0 };
        std::vector<BrepDisplayRange> ranges;
    };

    /// One body definition's shared range tables and tessellated element counts.
    struct BodyTable {
        std::vector<std::uint32_t> face_tables; ///< Entry indices into `entry_tables_`.
        std::vector<std::uint32_t> edge_tables; ///< Entry indices into `entry_tables_`.
        std::size_t                face_elements{ 0 };
        std::size_t                edge_elements{ 0 };
    };

    static constexpr std::uint32_t kNoTable = 0xFFFFFFFFu;

    /// Visits placement/range pairs for one expanded element address; stops when @p visitor returns true.
    template <typename Visitor>
    bool visitElementPlacements(const vn::brep::OccurrencePath& occurrence, vn::brep::PartId part,
                                vn::brep::BodyId body, ElementKind kind, vn::brep::ElementId element,
                                Visitor&& visitor) const;

    /// Finds the shared table for one body entry/kind; returns kNoTable when absent.
    [[nodiscard]] std::uint32_t findEntryTable(const BodyTable& body_table, ElementKind kind,
                                               std::uint32_t entry) const noexcept;

    vn::sptr<const vn::brep::Assembly>         assembly_;
    vn::sptr<const vn::brep::AssemblyTopology> topology_;
    std::vector<BrepDisplayPlacement>          placements_;
    std::vector<EntryTable>                    entry_tables_;
    std::vector<BodyTable>                     body_tables_;
    std::unordered_map<const vn::brep::AssemblyBodyRecord*, std::uint32_t> body_table_by_record_;
    std::vector<std::uint32_t>                 placement_tables_;
    std::vector<std::vector<std::uint32_t>>    placements_by_node_;
    std::unordered_map<const vn::graphics::Geometry*, std::uint32_t> placement_by_geometry_;
};

/**
 * @brief Headless selection state for a B-rep view: active domain, placement sets and per-kind element sets.
 *
 * @details
 * - The selection is split into three mutually exclusive groups through the shared domain layout: occurrence
 *   placements (a sorted set of selected `OccurrencePath`s), placed bodies (a sorted set of selected `PlacedBody`s)
 *   and element sets grouped by `ElementKind`. Each element set stores occurrence-qualified source addresses grouped
 *   by placed-body owner context and sorted by stable `ElementId`, so counts are O(1), enumeration is deterministic
 *   and repeated owner context is stored once per group.
 * - The shared `appfw::SelectionDomainState` applies the group layout: `Occurrence`, `Body` and the four element
 *   domains are three exclusive groups, with the element domains retaining each other. `Replace`/`Add`/`Toggle`
 *   clear other groups and make the target domain active; `Remove` is a pure deletion from its domain and leaves the
 *   active domain and other groups alone. `clearAll()` clears every set and keeps the active domain.
 * - Every mutation takes an explicit `appfw::SelectionMode` (`Replace`, `Add`, `Remove`, `Toggle`) and returns
 *   `appfw::SelectionChange<SelectionDomain, 6>` naming the active-domain and/or per-domain content changes. The
 *   view maps the change to one `selectionChanged` notification, highlight refresh and frame request. Selection
 *   never enters the document, source assembly or generic model.
 */
class BrepSelection {
  public:
    BrepSelection() = default;

    /// @return Active selection domain (the target a click/action resolves).
    [[nodiscard]] SelectionDomain activeDomain() const noexcept
    {
        return domains_.activeDomain();
    }

    /// @return Selected occurrence paths in ascending path order.
    [[nodiscard]] std::span<const vn::brep::OccurrencePath> selectedOccurrences() const noexcept
    {
        return occurrences_.values();
    }

    /// @return Number of selected occurrence paths.
    [[nodiscard]] std::size_t occurrenceCount() const noexcept
    {
        return occurrences_.size();
    }

    /**
     * @brief Reports whether one occurrence path is selected.
     *
     * @param path Occurrence path to look up.
     * @return true when @p path is in the occurrence selection set.
     */
    [[nodiscard]] bool containsOccurrence(const vn::brep::OccurrencePath& path) const noexcept;

    /// @return Selected placed bodies in ascending owner order.
    [[nodiscard]] std::span<const PlacedBody> selectedBodies() const noexcept
    {
        return bodies_.values();
    }

    /// @return Number of selected placed bodies.
    [[nodiscard]] std::size_t bodyCount() const noexcept
    {
        return bodies_.size();
    }

    /**
     * @brief Reports whether one placed body is selected.
     *
     * @param body Occurrence/part/body owner context to look up.
     * @return true when @p body is in the body selection set.
     */
    [[nodiscard]] bool containsBody(const PlacedBody& body) const noexcept;

    /**
     * @brief Reports whether one element address is selected.
     *
     * @param address Address to look up.
     * @return true when @p address is in its kind's element selection set.
     */
    [[nodiscard]] bool contains(const ElementAddress& address) const noexcept;

    /**
     * @brief Reports whether one expanded element address is selected without constructing an address value.
     *
     * @param owner   Owner context (occurrence/part/body).
     * @param kind    Element kind.
     * @param element Stable source element id.
     * @return true when the element is selected in @p kind.
     */
    [[nodiscard]] bool contains(const PlacedBody& owner, ElementKind kind,
                                vn::brep::ElementId element) const noexcept;

    /**
     * @brief Returns the number of selected elements of one kind.
     *
     * @param kind Element table to count.
     * @return Selected element count in @p kind.
     */
    [[nodiscard]] std::size_t count(ElementKind kind) const noexcept
    {
        return element_counts_[kindIndex(kind)];
    }

    /**
     * @brief Returns how many selected elements of one kind belong to one placed body.
     *
     * @param owner Placed body owner context.
     * @param kind  Element kind to count.
     * @return Number of selected `ElementId`s stored for @p owner/kind.
     */
    [[nodiscard]] std::size_t count(const PlacedBody& owner, ElementKind kind) const noexcept
    {
        const auto found = findOwner(owner);
        return found != elements_.end() ? found->second.elements[kindIndex(kind)].size() : 0u;
    }

    /**
     * @brief Visits the selected element ids of one placed body and kind.
     *
     * @tparam Visitor Callable accepting `vn::brep::ElementId`.
     * @param owner   Placed body owner context.
     * @param kind    Element kind to visit.
     * @param visitor Callback invoked once per selected element id in ascending order.
     */
    template <typename Visitor>
    void forEachSelectedElement(const PlacedBody& owner, const ElementKind kind, Visitor&& visitor) const
    {
        const auto found = findOwner(owner);
        if (found == elements_.end()) {
            return;
        }
        for (const vn::brep::ElementId id : found->second.elements[kindIndex(kind)]) {
            visitor(id);
        }
    }

    /// @return True when no element of any kind is selected.
    [[nodiscard]] bool elementsEmpty() const noexcept
    {
        return elements_.empty();
    }

    /// @return True when no occurrence, body or element is selected.
    [[nodiscard]] bool empty() const noexcept
    {
        return occurrences_.empty() && bodies_.empty() && elements_.empty();
    }

    /**
     * @brief Returns the selected element addresses of @p kind in deterministic order.
     *
     * @param kind Element table to enumerate.
     * @return Selected addresses ordered by owner context and ascending `ElementId`.
     */
    [[nodiscard]] std::vector<ElementAddress> selectedElements(ElementKind kind) const;

    /**
     * @brief Visits every selected element of @p kind grouped by owner context.
     *
     * @details
     * - The callback receives the stored owner reference, kind and element id without constructing or copying an
     *   address per element. Order is deterministic: owner order, then ascending element id.
     *
     * @tparam Visitor Callable accepting `(const PlacedBody&, ElementKind, vn::brep::ElementId)`.
     * @param kind    Element table to visit.
     * @param visitor Callback invoked once per selected element.
     */
    template <typename Visitor>
    void forEachSelectedElement(const ElementKind kind, Visitor&& visitor) const
    {
        const std::size_t index = kindIndex(kind);
        for (const auto& entry : elements_) {
            for (const vn::brep::ElementId id : entry.second.elements[index]) {
                visitor(entry.first, kind, id);
            }
        }
    }

    /**
     * @brief Visits each owner context that has at least one selected element.
     *
     * @tparam Visitor Callable accepting `const PlacedBody&`.
     * @param visitor Callback invoked once per non-empty owner group in deterministic owner order.
     */
    template <typename Visitor>
    void forEachSelectedOwner(Visitor&& visitor) const
    {
        for (const auto& entry : elements_) {
            if (!ownerEmpty(entry.second)) {
                visitor(entry.first);
            }
        }
    }

    /**
     * @brief Switches the active selection domain and applies domain-exclusivity rules.
     *
     * @details
     * - Switching to `Occurrence`, `Body` or an element domain clears both other groups (occurrence, placed bodies and
     *   all element sets) and keeps the target group.
     * - Switching between two element domains keeps both element sets (a retained selection of the other kind stays
     *   selectable for commands until cleared).
     *
     * @param domain New active selection domain.
     * @return What changed.
     */
    SelectionChange setActiveDomain(SelectionDomain domain);

    /**
     * @brief Selects an occurrence path with one selection mode.
     *
     * @details
     * - `Replace`, `Add` and `Toggle` belong to the occurrence domain: they clear body and element selection and make
     *   `Occurrence` active when the occurrence remains selected. `Remove` only removes @p path from the occurrence
     *   set and leaves the active domain and other groups untouched when @p path was absent.
     *
     * @param path Occurrence path to select.
     * @param mode Selection mode; defaults to replacing the occurrence set.
     * @return What changed.
     */
    SelectionChange selectOccurrence(const vn::brep::OccurrencePath& path,
                                     SelectionMode mode = SelectionMode::Replace);

    /**
     * @brief Clears the occurrence selection set only; the active domain is kept.
     *
     * @return What changed.
     */
    SelectionChange clearOccurrenceSelection();

    /**
     * @brief Selects or modifies one placed body with one selection mode.
     *
     * @details
     * - `Replace`, `Add` and `Toggle` address the body group: they clear occurrence and element selection and make
     *   `Body` active. `Remove` only removes @p body from the body set and leaves the active domain and other groups
     *   alone.
     *
     * @param body Placed body to select.
     * @param mode Selection mode; defaults to replacing the body set.
     * @return What changed.
     */
    SelectionChange selectBody(const PlacedBody& body, SelectionMode mode = SelectionMode::Replace);

    /**
     * @brief Clears the body selection set only; the active domain is kept.
     *
     * @return What changed.
     */
    SelectionChange clearBodySelection();

    /**
     * @brief Selects or modifies one element address with an explicit selection mode.
     *
     * @details
     * - `Replace`/`Add`/`Toggle` clear occurrence and placed-body selection and make the addressed element domain
     *   active, while retaining the other element kinds' sets. `Remove` only removes the address from its kind's set
     *   and never switches the active domain or clears another domain.
     *
     * @param address Element address to select.
     * @param mode    Selection mode; defaults to replacing that kind's set.
     * @return What changed.
     */
    SelectionChange selectElement(const ElementAddress& address,
                                  SelectionMode mode = SelectionMode::Replace);

    /**
     * @brief Clears every element selection set (all kinds).
     *
     * @return What changed.
     */
    SelectionChange clearElementSelection();

    /**
     * @brief Clears one element kind's selection set.
     *
     * @param kind Element table to clear.
     * @return What changed.
     */
    SelectionChange clearElementSelection(ElementKind kind);

    /**
     * @brief Clears the active domain's selection only (occurrence, placed-body or one element-domain set).
     *
     * @return What changed.
     */
    SelectionChange clearActiveDomainSelection();

    /**
     * @brief Clears occurrence, placed-body and element selection; the active domain is kept.
     *
     * @return What changed.
     */
    SelectionChange clearAll();

    /**
     * @brief Replaces one element kind's selection with every visible element of that kind.
     *
     * @details
     * - Clears occurrence and placed-body selection, makes the addressed element domain active and retains other
     *   element kinds. Cost is proportional to visible placement ranges, not to a per-element placement scan.
     *
     * @param kind    Element kind to fill.
     * @param map     Current scene display map.
     * @param visible Predicate answering whether a placement id is visible.
     * @return What changed.
     */
    SelectionChange selectAllVisible(ElementKind kind, const BrepDisplayMap& map,
                                     const std::function<bool(std::uint32_t)>& visible);

    /**
     * @brief Replaces occurrence selection with every visible part-instance occurrence in @p map.
     *
     * @details
     * - Clears body and element selection and makes `Occurrence` active. Only projected nodes carrying a valid part
     *   id are selected; assembly nodes without geometry and hidden/absent occurrences are excluded.
     *
     * @param map                Current scene display map.
     * @param occurrence_visible Predicate answering whether an occurrence path is visible.
     * @return What changed.
     */
    SelectionChange selectAllVisibleOccurrences(
      const BrepDisplayMap& map, const std::function<bool(const vn::brep::OccurrencePath&)>& occurrence_visible);

    /**
     * @brief Replaces body selection with every visible placed body in @p map.
     *
     * @details
     * - Clears occurrence and element selection and makes `Body` active. Only visible placements with a resolved
     *   placed body contribute; each placed body is selected once.
     *
     * @param map               Current scene display map.
     * @param placement_visible Predicate answering whether a placement id is visible.
     * @return What changed.
     */
    SelectionChange selectAllVisibleBodies(const BrepDisplayMap& map,
                                           const std::function<bool(std::uint32_t)>& placement_visible);

    /**
     * @brief Removes selected occurrences, bodies and elements that no longer have a visible placement.
     *
     * @param map                 Current scene display map.
     * @param placement_visible   Predicate answering whether a placement id is visible.
     * @param occurrence_visible  Predicate answering whether an occurrence path is visible in the scene.
     * @return What changed.
     */
    SelectionChange pruneHidden(const BrepDisplayMap& map,
                                const std::function<bool(std::uint32_t)>& placement_visible,
                                const std::function<bool(const vn::brep::OccurrencePath&)>& occurrence_visible);

    /**
     * @brief Applies one edit's element map and drops addresses no longer valid/visible in the new revision.
     *
     * @details
     * - Addresses in the edited @p part/@p body are transformed through @p map (kept ids follow old->new; deleted ids
     *   drop); addresses of other bodies keep their ids. @p alive resolves the address against the new source and
     *   scene visibility. A null @p map reconciles by source id alone (undo/redo/reload).
     *
     * @param map   Element transition of the edit, or null when reconciling without one.
     * @param part  Stable id of the edited part definition the map belongs to.
     * @param body  Stable id of the edited body definition the map belongs to.
     * @param alive Predicate answering whether the resulting address exists and is selectable.
     * @return What changed.
     */
    SelectionChange retarget(const vn::brep::ElementMap* map, vn::brep::PartId part, vn::brep::BodyId body,
                             const std::function<bool(const ElementAddress&)>& alive);

  private:
    struct PlacedBodyRef {
        std::span<const vn::brep::OccurrenceId> occurrence;
        vn::brep::PartId                        part;
        vn::brep::BodyId                        body;
    };

    struct PlacedBodyLess {
        using is_transparent = void;

        static bool less(std::span<const vn::brep::OccurrenceId> left_occurrence, vn::brep::PartId left_part,
                         vn::brep::BodyId left_body, std::span<const vn::brep::OccurrenceId> right_occurrence,
                         vn::brep::PartId right_part, vn::brep::BodyId right_body) noexcept
        {
            if (std::lexicographical_compare(left_occurrence.begin(), left_occurrence.end(),
                                             right_occurrence.begin(), right_occurrence.end())) {
                return true;
            }
            if (std::lexicographical_compare(right_occurrence.begin(), right_occurrence.end(),
                                             left_occurrence.begin(), left_occurrence.end())) {
                return false;
            }
            if (left_part != right_part) {
                return left_part < right_part;
            }
            return left_body < right_body;
        }

        bool operator()(const PlacedBody& left, const PlacedBody& right) const noexcept
        {
            return less(left.occurrence.ids(), left.part, left.body, right.occurrence.ids(), right.part, right.body);
        }

        bool operator()(const PlacedBody& left, const PlacedBodyRef& right) const noexcept
        {
            return less(left.occurrence.ids(), left.part, left.body, right.occurrence, right.part, right.body);
        }

        bool operator()(const PlacedBodyRef& left, const PlacedBody& right) const noexcept
        {
            return less(left.occurrence, left.part, left.body, right.occurrence.ids(), right.part, right.body);
        }

        bool operator()(const PlacedBodyRef& left, const PlacedBodyRef& right) const noexcept
        {
            return less(left.occurrence, left.part, left.body, right.occurrence, right.part, right.body);
        }
    };

    struct OwnerElements {
        std::array<std::vector<vn::brep::ElementId>, vn::brep::kElementKinds.size()> elements;
    };

    using PlacedBodyMap = std::map<PlacedBody, OwnerElements, PlacedBodyLess>;

    static constexpr std::size_t kindIndex(ElementKind kind) noexcept
    {
        return static_cast<std::size_t>(kind);
    }

    static PlacedBodyRef ownerRef(const PlacedBody& owner) noexcept
    {
        return PlacedBodyRef{ owner.occurrence.ids(), owner.part, owner.body };
    }

    static bool ownerEmpty(const OwnerElements& elements) noexcept;

    PlacedBodyMap::iterator findOwner(const PlacedBody& owner);
    PlacedBodyMap::const_iterator findOwner(const PlacedBody& owner) const;
    bool insertElement(const PlacedBody& owner, ElementKind kind, vn::brep::ElementId element);
    bool insertElement(const ElementAddress& address);
    bool eraseElement(const ElementAddress& address);
    bool clearKindStorage(ElementKind kind);
    bool clearDomainStorage(SelectionDomain domain);

    vn::appfw::SelectionDomainState<SelectionDomain, SelectionGroup, kSelectionDomainCount> domains_{
        kBrepSelectionDomainLayout, SelectionDomain::Occurrence
    };
    vn::appfw::SelectionSet<vn::brep::OccurrencePath>            occurrences_;
    vn::appfw::SelectionSet<PlacedBody>                     bodies_;
    PlacedBodyMap                                              elements_;
    std::array<std::size_t, vn::brep::kElementKinds.size()>     element_counts_{};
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
    struct Entry {
        PlacementHighlight highlight;
        std::size_t        selected_ranges{ 0 };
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
        if (!visible(placement) || map.placementRanges(placement).empty()) {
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
            selection.forEachSelectedElement(owner, kind, [&](const vn::brep::ElementId element) {
                map.forEachElementPlacement(owner, kind, element, [&](const std::uint32_t placement,
                                                                       const BrepDisplayRange& range) {
                    if (!visible(placement) || map.placementRanges(placement).empty()) {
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
    entry_tables_.clear();
    body_tables_.clear();
    body_table_by_record_.clear();
    placement_tables_.assign(placements_.size(), kNoTable);
    placements_by_node_.assign(topology_ != nullptr ? topology_->nodeRecords().size() : 0u, {});
    placement_by_geometry_.clear();
    placement_by_geometry_.reserve(placements_.size());

    for (std::uint32_t index = 0u; index < placements_.size(); ++index) {
        if (placements_[index].geometry != nullptr) {
            placement_by_geometry_[placements_[index].geometry.get()] = index;
        }
    }
    if (assembly_ == nullptr || topology_ == nullptr) {
        return;
    }

    std::unordered_map<std::uint32_t, const vn::brep::AssemblyBodyRecord*> body_by_entry;
    std::size_t entry_count = 0u;
    for (const vn::brep::AssemblyBodyRecord& body : topology_->bodies()) {
        entry_count += body.entries.size();
    }
    body_by_entry.reserve(entry_count);
    for (const vn::brep::AssemblyBodyRecord& body : topology_->bodies()) {
        for (const std::uint32_t entry : body.entries) {
            (void)body_by_entry.emplace(entry, &body);
        }
    }

    const auto appendKind = [&](BodyTable& table, const ElementKind kind,
                                const vn::brep::AssemblyBodyRecord& record,
                                const vn::brep::Topology& source_topology) {
        const vn::brep::TopologyMap* topology_map = record.topology_map.get();
        if (topology_map == nullptr) {
            return;
        }
        const std::span<const vn::brep::ElementId> source_ids = source_topology.elements(kind);
        const std::size_t limit = std::min(kind == ElementKind::Face ? topology_map->faceCount() : topology_map->edgeCount(),
                                            source_ids.size());
        struct Row {
            std::uint32_t     entry{ 0 };
            BrepDisplayRange range{};
        };
        std::vector<Row> rows;
        rows.reserve(limit);
        for (std::size_t ordinal = 0u; ordinal < limit; ++ordinal) {
            const vn::brep::ElementRecord& record_row =
              kind == ElementKind::Face ? topology_map->face(static_cast<std::uint32_t>(ordinal))
                                        : topology_map->edge(static_cast<std::uint32_t>(ordinal));
            if (!record_row.span.has_value() || record_row.span->count == 0u) {
                continue;
            }
            rows.push_back(Row{ record_row.span->entry,
                                BrepDisplayRange{ record_row.span->first_ordinal, record_row.span->count,
                                                  source_ids[ordinal] } });
        }
        std::sort(rows.begin(), rows.end(), [](const Row& left, const Row& right) {
            if (left.entry != right.entry) {
                return left.entry < right.entry;
            }
            return left.range.first_ordinal < right.range.first_ordinal;
        });

        std::vector<std::uint32_t>& tables =
          kind == ElementKind::Face ? table.face_tables : table.edge_tables;
        std::size_t& element_count =
          kind == ElementKind::Face ? table.face_elements : table.edge_elements;
        for (std::size_t begin = 0u; begin < rows.size();) {
            std::size_t end = begin + 1u;
            while (end < rows.size() && rows[end].entry == rows[begin].entry) {
                ++end;
            }
            EntryTable entry_table;
            entry_table.kind  = kind;
            entry_table.entry = rows[begin].entry;
            entry_table.ranges.reserve(end - begin);
            for (std::size_t row = begin; row < end; ++row) {
                entry_table.ranges.push_back(rows[row].range);
            }
            tables.push_back(static_cast<std::uint32_t>(entry_tables_.size()));
            entry_tables_.push_back(std::move(entry_table));
            element_count += end - begin;
            begin = end;
        }
    };

    const auto bodyTableIndex = [&](const vn::brep::AssemblyBodyRecord& record) -> std::uint32_t {
        const auto found = body_table_by_record_.find(&record);
        if (found != body_table_by_record_.end()) {
            return found->second;
        }
        std::uint32_t result = kNoTable;
        const vn::rptr<const vn::brep::Part> source_part = assembly_->part(record.part);
        const vn::rptr<const vn::brep::Body> source_body =
          source_part != nullptr ? source_part->body(record.body) : vn::rptr<const vn::brep::Body>{};
        if (record.topology_map != nullptr && source_body != nullptr) {
            BodyTable table;
            appendKind(table, ElementKind::Face, record, source_body->topology());
            appendKind(table, ElementKind::Edge, record, source_body->topology());
            result = static_cast<std::uint32_t>(body_tables_.size());
            body_tables_.push_back(std::move(table));
        }
        body_table_by_record_.emplace(&record, result);
        return result;
    };

    for (std::uint32_t index = 0u; index < placements_.size(); ++index) {
        BrepDisplayPlacement& placement = placements_[index];
        const std::span<const vn::brep::AssemblyNodeRecord> node_records = topology_->nodeRecords();
        if (placement.node >= node_records.size()) {
            continue;
        }
        const vn::brep::AssemblyNodeRecord& node_record = node_records[placement.node];
        if (!node_record.part.isValid()) {
            continue;
        }
        const auto owner_it = body_by_entry.find(placement.entry);
        if (owner_it == body_by_entry.end() || owner_it->second == nullptr) {
            continue;
        }
        const vn::brep::AssemblyBodyRecord& record = *owner_it->second;
        if (record.part != node_record.part) {
            continue;
        }
        const std::uint32_t body_index = bodyTableIndex(record);
        if (body_index == kNoTable || body_index >= body_tables_.size()) {
            continue;
        }
        placement.owner = PlacedBody{ node_record.path, record.part, record.body };
        placements_by_node_[placement.node].push_back(index);
        const std::uint32_t table_index = findEntryTable(body_tables_[body_index], placement.kind, placement.entry);
        if (table_index != kNoTable) {
            placement_tables_[index] = table_index;
        }
    }
}

inline std::uint32_t BrepDisplayMap::findEntryTable(const BodyTable& body_table, const ElementKind kind,
                                                    const std::uint32_t entry) const noexcept
{
    if (kind != ElementKind::Face && kind != ElementKind::Edge) {
        return kNoTable;
    }
    const std::vector<std::uint32_t>& tables =
      kind == ElementKind::Face ? body_table.face_tables : body_table.edge_tables;
    const auto found = std::lower_bound(tables.begin(), tables.end(), entry,
                                        [this](const std::uint32_t table_index, const std::uint32_t entry_index) {
                                            return table_index < entry_tables_.size() &&
                                                   entry_tables_[table_index].entry < entry_index;
                                        });
    if (found == tables.end() || *found >= entry_tables_.size() ||
        entry_tables_[*found].entry != entry) {
        return kNoTable;
    }
    return *found;
}

template <typename Visitor>
bool BrepDisplayMap::visitElementPlacements(const vn::brep::OccurrencePath& occurrence, const vn::brep::PartId part,
                                            const vn::brep::BodyId body, const ElementKind kind,
                                            const vn::brep::ElementId element, Visitor&& visitor) const
{
    if (assembly_ == nullptr || topology_ == nullptr || !part.isValid() || !body.isValid() ||
        (kind != ElementKind::Face && kind != ElementKind::Edge)) {
        return false;
    }
    const std::optional<std::uint32_t> node = topology_->nodeIndex(occurrence);
    if (!node.has_value() || *node >= placements_by_node_.size()) {
        return false;
    }
    const vn::rptr<const vn::brep::AssemblyBodyRecord> record = topology_->body(part, body);
    if (record == nullptr || record->topology_map == nullptr) {
        return false;
    }
    const vn::rptr<const vn::brep::Part> source_part = assembly_->part(part);
    const vn::rptr<const vn::brep::Body> source_body =
      source_part != nullptr ? source_part->body(body) : vn::rptr<const vn::brep::Body>{};
    if (source_body == nullptr) {
        return false;
    }
    const std::optional<std::uint32_t> ordinal = source_body->topology().ordinalOf(kind, element);
    if (!ordinal.has_value()) {
        return false;
    }
    const vn::brep::TopologyMap& topology_map = *record->topology_map;
    const std::size_t limit = kind == ElementKind::Face ? topology_map.faceCount() : topology_map.edgeCount();
    if (*ordinal >= limit) {
        return false;
    }
    const vn::brep::ElementRecord& element_record =
      kind == ElementKind::Face ? topology_map.face(*ordinal) : topology_map.edge(*ordinal);
    if (!element_record.span.has_value() || element_record.span->count == 0u) {
        return false;
    }
    const vn::brep::ElementSpan& span = *element_record.span;
    const BrepDisplayRange range{ span.first_ordinal, span.count, element };
    for (const std::uint32_t placement_index : placements_by_node_[*node]) {
        const BrepDisplayPlacement& placement = placements_[placement_index];
        if (placement.kind != kind || placement.entry != span.entry || placement.owner.part != part ||
            placement.owner.body != body) {
            continue;
        }
        if (visitor(placement_index, range)) {
            return true;
        }
    }
    return false;
}

inline std::size_t BrepDisplayMap::displayedElementCount(const PlacedBody& owner, const ElementKind kind) const noexcept
{
    if (assembly_ == nullptr || topology_ == nullptr || !owner.part.isValid() || !owner.body.isValid() ||
        (kind != ElementKind::Face && kind != ElementKind::Edge)) {
        return 0u;
    }
    const std::optional<std::uint32_t> node = topology_->nodeIndex(owner.occurrence);
    if (!node.has_value() || *node >= topology_->nodeRecords().size()) {
        return 0u;
    }
    if (topology_->nodeRecords()[*node].part != owner.part) {
        return 0u;
    }
    const vn::rptr<const vn::brep::AssemblyBodyRecord> record = topology_->body(owner.part, owner.body);
    if (record == nullptr) {
        return 0u;
    }
    const auto found = body_table_by_record_.find(record);
    if (found == body_table_by_record_.end() || found->second >= body_tables_.size()) {
        return 0u;
    }
    const BodyTable& table = body_tables_[found->second];
    return kind == ElementKind::Face ? table.face_elements : table.edge_elements;
}

inline std::optional<ElementAddress> BrepDisplayMap::resolve(const std::uint32_t placement_index,
                                                                 const std::uint32_t primitive_index,
                                                                 const std::size_t   ordinal) const
{
    if (placement_index >= placements_.size() || primitive_index != 0u ||
        ordinal > static_cast<std::size_t>(0xFFFFFFFFu)) {
        return std::nullopt;
    }
    const std::uint32_t table_index = placement_tables_[placement_index];
    if (table_index >= entry_tables_.size()) {
        return std::nullopt;
    }
    const std::vector<BrepDisplayRange>& ranges = entry_tables_[table_index].ranges;
    const auto upper = std::upper_bound(ranges.begin(), ranges.end(), static_cast<std::uint32_t>(ordinal),
                                        [](std::uint32_t value, const BrepDisplayRange& range) {
                                            return value < range.first_ordinal;
                                        });
    if (upper == ranges.begin()) {
        return std::nullopt;
    }
    const BrepDisplayRange& candidate = *(upper - 1);
    const auto              offset = static_cast<std::uint32_t>(ordinal) - candidate.first_ordinal;
    if (offset >= candidate.count) {
        return std::nullopt;
    }
    const BrepDisplayPlacement& placement = placements_[placement_index];
    if (!placement.owner.part.isValid() || !placement.owner.body.isValid()) {
        return std::nullopt;
    }
    return ElementAddress{ placement.owner, placement.kind, candidate.element };
}

inline std::optional<ElementAddress> BrepDisplayMap::resolve(const vn::graphics::Geometry* geometry,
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

inline std::optional<ElementAddress> BrepDisplayMap::addressAt(const std::uint32_t placement_index,
                                                                    const std::uint32_t range_index) const
{
    if (placement_index >= placements_.size()) {
        return std::nullopt;
    }
    const std::uint32_t table_index = placement_tables_[placement_index];
    if (table_index >= entry_tables_.size() || range_index >= entry_tables_[table_index].ranges.size()) {
        return std::nullopt;
    }
    const BrepDisplayPlacement& placement = placements_[placement_index];
    if (!placement.owner.part.isValid() || !placement.owner.body.isValid()) {
        return std::nullopt;
    }
    return ElementAddress{ placement.owner, placement.kind, entry_tables_[table_index].ranges[range_index].element };
}

inline std::vector<std::uint32_t> BrepDisplayMap::placementsOf(const ElementAddress& address) const
{
    std::vector<std::uint32_t> result;
    (void)visitElementPlacements(
      address.owner.occurrence, address.owner.part, address.owner.body, address.kind, address.element,
      [&](const std::uint32_t placement, const BrepDisplayRange&) {
          result.push_back(placement);
          return false;
      });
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
    if (placement_index >= placements_.size()) {
        return std::span<const BrepDisplayRange>{};
    }
    const std::uint32_t table_index = placement_tables_[placement_index];
    if (table_index >= entry_tables_.size()) {
        return std::span<const BrepDisplayRange>{};
    }
    return std::span<const BrepDisplayRange>(entry_tables_[table_index].ranges);
}

inline bool BrepSelection::containsOccurrence(const vn::brep::OccurrencePath& path) const noexcept
{
    return occurrences_.contains(path);
}

inline bool BrepSelection::containsBody(const PlacedBody& body) const noexcept
{
    return bodies_.contains(body);
}

inline bool BrepSelection::contains(const ElementAddress& address) const noexcept
{
    return contains(address.owner, address.kind, address.element);
}

inline bool BrepSelection::contains(const PlacedBody& owner, const ElementKind kind,
                                    const vn::brep::ElementId element) const noexcept
{
    const auto found = findOwner(owner);
    if (found == elements_.end()) {
        return false;
    }
    const std::vector<vn::brep::ElementId>& ids = found->second.elements[kindIndex(kind)];
    return std::binary_search(ids.begin(), ids.end(), element);
}

inline std::vector<ElementAddress> BrepSelection::selectedElements(const ElementKind kind) const
{
    std::vector<ElementAddress> result;
    result.reserve(count(kind));
    const std::size_t index = kindIndex(kind);
    for (const auto& entry : elements_) {
        for (const vn::brep::ElementId id : entry.second.elements[index]) {
            result.push_back(ElementAddress{ entry.first, kind, id });
        }
    }
    return result;
}

inline bool BrepSelection::ownerEmpty(const OwnerElements& elements) noexcept
{
    for (const std::vector<vn::brep::ElementId>& ids : elements.elements) {
        if (!ids.empty()) {
            return false;
        }
    }
    return true;
}

inline BrepSelection::PlacedBodyMap::iterator BrepSelection::findOwner(const PlacedBody& owner)
{
    return elements_.find(ownerRef(owner));
}

inline BrepSelection::PlacedBodyMap::const_iterator BrepSelection::findOwner(const PlacedBody& owner) const
{
    return elements_.find(ownerRef(owner));
}

inline bool BrepSelection::insertElement(const PlacedBody& owner, const ElementKind kind,
                                         const vn::brep::ElementId element)
{
    const std::size_t index = kindIndex(kind);
    auto              found_owner = elements_.find(ownerRef(owner));
    if (found_owner == elements_.end()) {
        found_owner = elements_.emplace(owner, OwnerElements{}).first;
    }
    std::vector<vn::brep::ElementId>& ids = found_owner->second.elements[index];
    const auto found = std::lower_bound(ids.begin(), ids.end(), element);
    if (found != ids.end() && *found == element) {
        return false;
    }
    ids.insert(found, element);
    ++element_counts_[index];
    return true;
}

inline bool BrepSelection::insertElement(const ElementAddress& address)
{
    return insertElement(address.owner, address.kind, address.element);
}

inline bool BrepSelection::eraseElement(const ElementAddress& address)
{
    const auto owner = findOwner(address.owner);
    if (owner == elements_.end()) {
        return false;
    }
    const std::size_t index = kindIndex(address.kind);
    std::vector<vn::brep::ElementId>& ids = owner->second.elements[index];
    const auto found = std::lower_bound(ids.begin(), ids.end(), address.element);
    if (found == ids.end() || *found != address.element) {
        return false;
    }
    ids.erase(found);
    --element_counts_[index];
    if (ownerEmpty(owner->second)) {
        elements_.erase(owner);
    }
    return true;
}

inline bool BrepSelection::clearKindStorage(const ElementKind kind)
{
    const std::size_t index = kindIndex(kind);
    if (element_counts_[index] == 0u) {
        return false;
    }
    for (auto it = elements_.begin(); it != elements_.end();) {
        it->second.elements[index].clear();
        if (ownerEmpty(it->second)) {
            it = elements_.erase(it);
        }
        else {
            ++it;
        }
    }
    element_counts_[index] = 0u;
    return true;
}

inline bool BrepSelection::clearDomainStorage(const SelectionDomain domain)
{
    if (domain == SelectionDomain::Occurrence) {
        return occurrences_.clear();
    }
    if (domain == SelectionDomain::Body) {
        return bodies_.clear();
    }
    const std::optional<ElementKind> kind = elementKindOf(domain);
    return kind.has_value() && clearKindStorage(*kind);
}

inline SelectionChange BrepSelection::setActiveDomain(const SelectionDomain domain)
{
    return domains_.activate(domain, [this](const SelectionDomain other) { return clearDomainStorage(other); });
}

inline SelectionChange BrepSelection::selectOccurrence(const vn::brep::OccurrencePath& path,
                                                       const SelectionMode mode)
{
    SelectionChange change;
    if (mode == SelectionMode::Remove) {
        if (occurrences_.erase(path)) {
            change.markDomainChanged(SelectionDomain::Occurrence);
        }
        return change;
    }

    change |= domains_.prepareSelection(
      SelectionDomain::Occurrence, mode, [this](const SelectionDomain other) { return clearDomainStorage(other); });
    if (occurrences_.apply(mode, path)) {
        change.markDomainChanged(SelectionDomain::Occurrence);
    }
    return change;
}

inline SelectionChange BrepSelection::clearOccurrenceSelection()
{
    SelectionChange change;
    if (occurrences_.clear()) {
        change.markDomainChanged(SelectionDomain::Occurrence);
    }
    return change;
}

inline SelectionChange BrepSelection::selectBody(const PlacedBody& body, const SelectionMode mode)
{
    SelectionChange change;
    if (mode == SelectionMode::Remove) {
        if (bodies_.erase(body)) {
            change.markDomainChanged(SelectionDomain::Body);
        }
        return change;
    }

    change |= domains_.prepareSelection(
      SelectionDomain::Body, mode, [this](const SelectionDomain other) { return clearDomainStorage(other); });
    if (bodies_.apply(mode, body)) {
        change.markDomainChanged(SelectionDomain::Body);
    }
    return change;
}

inline SelectionChange BrepSelection::clearBodySelection()
{
    SelectionChange change;
    if (bodies_.clear()) {
        change.markDomainChanged(SelectionDomain::Body);
    }
    return change;
}

inline SelectionChange BrepSelection::selectElement(const ElementAddress& address, const SelectionMode mode)
{
    const SelectionDomain domain = selectionDomainOf(address.kind);
    SelectionChange       change = domains_.prepareSelection(
      domain, mode, [this](const SelectionDomain other) { return clearDomainStorage(other); });

    const std::size_t index = kindIndex(address.kind);
    switch (mode) {
    case SelectionMode::Replace:
        if (!(element_counts_[index] == 1u && contains(address))) {
            (void)clearKindStorage(address.kind);
            (void)insertElement(address);
            change.markDomainChanged(domain);
        }
        break;
    case SelectionMode::Add:
        if (insertElement(address)) {
            change.markDomainChanged(domain);
        }
        break;
    case SelectionMode::Remove:
        if (eraseElement(address)) {
            change.markDomainChanged(domain);
        }
        break;
    case SelectionMode::Toggle:
        if (contains(address)) {
            (void)eraseElement(address);
        }
        else {
            (void)insertElement(address);
        }
        change.markDomainChanged(domain);
        break;
    }
    return change;
}

inline SelectionChange BrepSelection::clearElementSelection()
{
    SelectionChange change;
    for (const ElementKind kind : vn::brep::kElementKinds) {
        if (clearKindStorage(kind)) {
            change.markDomainChanged(selectionDomainOf(kind));
        }
    }
    return change;
}

inline SelectionChange BrepSelection::clearElementSelection(const ElementKind kind)
{
    SelectionChange change;
    if (clearKindStorage(kind)) {
        change.markDomainChanged(selectionDomainOf(kind));
    }
    return change;
}

inline SelectionChange BrepSelection::clearActiveDomainSelection()
{
    const SelectionDomain domain = domains_.activeDomain();
    SelectionChange       change;
    if (clearDomainStorage(domain)) {
        change.markDomainChanged(domain);
    }
    return change;
}

inline SelectionChange BrepSelection::clearAll()
{
    SelectionChange change;
    if (clearDomainStorage(SelectionDomain::Occurrence)) {
        change.markDomainChanged(SelectionDomain::Occurrence);
    }
    if (clearDomainStorage(SelectionDomain::Body)) {
        change.markDomainChanged(SelectionDomain::Body);
    }
    for (const ElementKind kind : vn::brep::kElementKinds) {
        if (clearKindStorage(kind)) {
            change.markDomainChanged(selectionDomainOf(kind));
        }
    }
    return change;
}

inline SelectionChange BrepSelection::selectAllVisible(const ElementKind kind, const BrepDisplayMap& map,
                                                       const std::function<bool(std::uint32_t)>& visible)
{
    const SelectionDomain domain = selectionDomainOf(kind);
    SelectionChange       change = domains_.activate(domain, [this](const SelectionDomain other) {
        return clearDomainStorage(other);
    });

    const std::size_t old_count = count(kind);
    (void)clearKindStorage(kind);
    std::map<PlacedBody, std::vector<vn::brep::ElementId>, PlacedBodyLess> gathered;
    const std::span<const BrepDisplayPlacement> placements = map.placements();
    for (std::uint32_t placement = 0u; placement < placements.size(); ++placement) {
        const BrepDisplayPlacement& row = placements[placement];
        if (row.kind != kind || !visible(placement) || !row.owner.part.isValid() || !row.owner.body.isValid()) {
            continue;
        }
        std::vector<vn::brep::ElementId>& ids = gathered[row.owner];
        for (const BrepDisplayRange& range : map.placementRanges(placement)) {
            ids.push_back(range.element);
        }
    }
    const std::size_t kind_index = kindIndex(kind);
    std::size_t       inserted = 0u;
    for (auto& [owner, ids] : gathered) {
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        if (ids.empty()) {
            continue;
        }
        inserted += ids.size();
        const auto found = elements_.find(ownerRef(owner));
        if (found == elements_.end()) {
            OwnerElements holder;
            holder.elements[kind_index] = std::move(ids);
            elements_.emplace(owner, std::move(holder));
        }
        else {
            found->second.elements[kind_index] = std::move(ids);
        }
    }
    element_counts_[kind_index] = inserted;
    if (old_count > 0u || inserted > 0u) {
        change.markDomainChanged(domain);
    }
    return change;
}

inline SelectionChange BrepSelection::selectAllVisibleOccurrences(
  const BrepDisplayMap& map, const std::function<bool(const vn::brep::OccurrencePath&)>& occurrence_visible)
{
    SelectionChange change = domains_.activate(SelectionDomain::Occurrence, [this](const SelectionDomain other) {
        return clearDomainStorage(other);
    });
    std::vector<vn::brep::OccurrencePath> next;
    if (const vn::rptr<const vn::brep::AssemblyTopology> topology = map.topology(); topology != nullptr) {
        for (const vn::brep::AssemblyNodeRecord& node : topology->nodeRecords()) {
            if (node.part.isValid() && occurrence_visible(node.path)) {
                next.push_back(node.path);
            }
        }
    }
    if (occurrences_.assign(std::move(next))) {
        change.markDomainChanged(SelectionDomain::Occurrence);
    }
    return change;
}

inline SelectionChange BrepSelection::selectAllVisibleBodies(
  const BrepDisplayMap& map, const std::function<bool(std::uint32_t)>& placement_visible)
{
    SelectionChange change = domains_.activate(SelectionDomain::Body, [this](const SelectionDomain other) {
        return clearDomainStorage(other);
    });
    std::vector<PlacedBody> next;
    const std::span<const BrepDisplayPlacement> placements = map.placements();
    for (std::uint32_t placement = 0u; placement < placements.size(); ++placement) {
        if (!placement_visible(placement)) {
            continue;
        }
        const PlacedBody& owner = placements[placement].owner;
        if (owner.part.isValid() && owner.body.isValid()) {
            next.push_back(owner);
        }
    }
    if (bodies_.assign(std::move(next))) {
        change.markDomainChanged(SelectionDomain::Body);
    }
    return change;
}

inline SelectionChange BrepSelection::pruneHidden(
  const BrepDisplayMap& map, const std::function<bool(std::uint32_t)>& placement_visible,
  const std::function<bool(const vn::brep::OccurrencePath&)>& occurrence_visible)
{
    SelectionChange change;
    if (!occurrences_.empty()) {
        std::vector<vn::brep::OccurrencePath> kept;
        kept.reserve(occurrences_.size());
        for (const vn::brep::OccurrencePath& path : occurrences_.values()) {
            if (occurrence_visible(path)) {
                kept.push_back(path);
            }
        }
        if (occurrences_.assign(std::move(kept))) {
            change.markDomainChanged(SelectionDomain::Occurrence);
        }
    }

    if (!elements_.empty()) {
        const std::span<const BrepDisplayPlacement> placements = map.placements();
        std::vector<bool> visible(placements.size(), false);
        for (std::uint32_t placement = 0u; placement < placements.size(); ++placement) {
            visible[placement] = placement_visible(placement);
        }
        for (auto it = elements_.begin(); it != elements_.end();) {
            for (const ElementKind kind : vn::brep::kElementKinds) {
                const std::size_t index = kindIndex(kind);
                std::vector<vn::brep::ElementId>& ids = it->second.elements[index];
                if (ids.empty()) {
                    continue;
                }
                const std::size_t before = ids.size();
                const vn::brep::OccurrencePath& occurrence = it->first.occurrence;
                const vn::brep::PartId         part       = it->first.part;
                const vn::brep::BodyId         body       = it->first.body;
                std::erase_if(ids, [&](const vn::brep::ElementId id) {
                    return !map.anyPlacement(occurrence, part, body, kind, id, [&](const std::uint32_t placement) {
                        return placement < visible.size() && visible[placement];
                    });
                });
                if (ids.size() != before) {
                    element_counts_[index] -= before - ids.size();
                    change.markDomainChanged(selectionDomainOf(kind));
                }
            }
            if (ownerEmpty(it->second)) {
                it = elements_.erase(it);
            }
            else {
                ++it;
            }
        }
    }

    if (!bodies_.empty()) {
        std::vector<PlacedBody> visible_owners;
        const std::span<const BrepDisplayPlacement> placements = map.placements();
        visible_owners.reserve(placements.size());
        for (std::uint32_t placement = 0u; placement < placements.size(); ++placement) {
            if (!placement_visible(placement)) {
                continue;
            }
            const PlacedBody& owner = placements[placement].owner;
            if (owner.part.isValid() && owner.body.isValid()) {
                visible_owners.push_back(owner);
            }
        }
        std::sort(visible_owners.begin(), visible_owners.end());
        visible_owners.erase(std::unique(visible_owners.begin(), visible_owners.end()), visible_owners.end());
        std::vector<PlacedBody> kept;
        kept.reserve(bodies_.size());
        for (const PlacedBody& body : bodies_.values()) {
            if (std::binary_search(visible_owners.begin(), visible_owners.end(), body)) {
                kept.push_back(body);
            }
        }
        if (bodies_.assign(std::move(kept))) {
            change.markDomainChanged(SelectionDomain::Body);
        }
    }
    return change;
}

inline SelectionChange BrepSelection::retarget(const vn::brep::ElementMap* map, const vn::brep::PartId part,
                                               const vn::brep::BodyId body,
                                               const std::function<bool(const ElementAddress&)>& alive)
{
    SelectionChange change;
    for (auto it = elements_.begin(); it != elements_.end();) {
        const bool edited = map != nullptr && it->first.part == part && it->first.body == body;
        ElementAddress address{ it->first, ElementKind::Face, {} };
        for (const ElementKind kind : vn::brep::kElementKinds) {
            const std::size_t index = kindIndex(kind);
            std::vector<vn::brep::ElementId>& ids = it->second.elements[index];
            if (ids.empty()) {
                continue;
            }
            std::vector<vn::brep::ElementId> candidates;
            const std::vector<vn::brep::ElementId>* source = &ids;
            if (edited) {
                candidates.reserve(ids.size());
                for (const vn::brep::ElementId id : ids) {
                    if (const std::optional<vn::brep::ElementId> mapped = map->mapped(id); mapped.has_value()) {
                        candidates.push_back(*mapped);
                    }
                }
                std::sort(candidates.begin(), candidates.end());
                candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
                source = &candidates;
            }
            std::vector<vn::brep::ElementId> kept;
            kept.reserve(source->size());
            address.kind = kind;
            for (const vn::brep::ElementId id : *source) {
                address.element = id;
                if (alive(address)) {
                    kept.push_back(id);
                }
            }
            if (kept != ids) {
                element_counts_[index] = element_counts_[index] - ids.size() + kept.size();
                ids = std::move(kept);
                change.markDomainChanged(selectionDomainOf(kind));
            }
        }
        if (ownerEmpty(it->second)) {
            it = elements_.erase(it);
        }
        else {
            ++it;
        }
    }
    return change;
}

} // namespace brepstudio
