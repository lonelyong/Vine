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

#include "BrepDisplayMap.hpp"

namespace brepstudio
{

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
        for (const vn::brep::ElementId id : selectedElementIds(owner, kind)) {
            visitor(id);
        }
    }

    /**
     * @brief Returns the stored element ids of one owner/kind without copying them.
     *
     * @details
     * - The ids are sorted ascending and the borrowed span stays valid until the selection mutates; it is the
     *   zero-copy input for bulk display-map queries.
     *
     * @param owner Placed body owner context.
     * @param kind  Element kind.
     * @return Borrowed element ids, empty when the owner/kind has no selection.
     */
    [[nodiscard]] std::span<const vn::brep::ElementId> selectedElementIds(const PlacedBody& owner,
                                                                          ElementKind kind) const noexcept
    {
        const auto found = findOwner(owner);
        return found != elements_.end() ? std::span<const vn::brep::ElementId>(found->second.elements[kindIndex(kind)])
                                        : std::span<const vn::brep::ElementId>{};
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
     * @details
     * - Placement visibility is sampled lazily once per placement referenced by the selected body or element state,
     *   so untouched placements of the display map are not queried.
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
    std::vector<const PlacedBody*> visible_owners;
    const std::span<const BrepDisplayPlacement> placements = map.placements();
    visible_owners.reserve(placements.size());
    for (std::uint32_t placement = 0u; placement < placements.size(); ++placement) {
        if (!placement_visible(placement)) {
            continue;
        }
        const PlacedBody& owner = placements[placement].owner;
        if (owner.part.isValid() && owner.body.isValid()) {
            visible_owners.push_back(&owner);
        }
    }
    std::sort(visible_owners.begin(), visible_owners.end(), [](const PlacedBody* left, const PlacedBody* right) {
        return *left < *right;
    });
    visible_owners.erase(std::unique(visible_owners.begin(), visible_owners.end(),
                                     [](const PlacedBody* left, const PlacedBody* right) { return *left == *right; }),
                         visible_owners.end());
    std::vector<PlacedBody> next;
    next.reserve(visible_owners.size());
    for (const PlacedBody* owner : visible_owners) {
        next.push_back(*owner);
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

    // Occurrence-only pruning never reads placement rows, so allocate the lazy cache only for placement-domain sets.
    const bool               needs_placements = !elements_.empty() || !bodies_.empty();
    PlacementVisibilityCache visibility(needs_placements ? map.placements().size() : 0u);
    const auto               placement_is_visible = [&](const std::uint32_t placement) {
        return visibility.visible(placement, placement_visible);
    };

    if (!elements_.empty()) {
        for (auto it = elements_.begin(); it != elements_.end();) {
            for (const ElementKind kind : vn::brep::kElementKinds) {
                const std::size_t index = kindIndex(kind);
                std::vector<vn::brep::ElementId>& ids = it->second.elements[index];
                if (ids.empty()) {
                    continue;
                }
                const std::size_t before = ids.size();
                std::vector<char> kept(ids.size(), 0);
                map.forEachElementPlacements(
                  it->first, kind, ids, [&](const std::uint32_t placement, const BrepDisplayRange& range) {
                      if (!placement_is_visible(placement)) {
                          return;
                      }
                      // ids is sorted, so the visitor's stable element id names its slot in the selection span.
                      const auto id = std::lower_bound(ids.begin(), ids.end(), range.element);
                      if (id != ids.end() && *id == range.element) {
                          kept[static_cast<std::size_t>(id - ids.begin())] = 1;
                      }
                  });
                std::size_t write = 0u;
                for (std::size_t read = 0u; read < ids.size(); ++read) {
                    if (kept[read] != 0) {
                        ids[write++] = ids[read];
                    }
                }
                ids.resize(write);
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
        std::vector<PlacedBody> kept;
        kept.reserve(bodies_.size());
        for (const PlacedBody& body : bodies_.values()) {
            bool visible = false;
            for (const ElementKind kind : { ElementKind::Face, ElementKind::Edge }) {
                map.forEachBodyPlacement(body, kind, [&](const std::uint32_t placement, const BrepDisplayPlacement&) {
                    if (!visible && placement_is_visible(placement)) {
                        visible = true;
                    }
                });
            }
            if (visible) {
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
