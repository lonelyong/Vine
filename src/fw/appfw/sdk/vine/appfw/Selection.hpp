#pragma once

#include "appfw_global.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <utility>
#include <vector>

#include <vine/windowing/InputEvent.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief What one selection action does to the addressed item.
 *
 * @details
 * - `Replace`, `Add`, `Toggle` and `Remove` are the complete set-algebra verbs of a selection action; a product maps
 *   its pointer/keyboard modifiers onto one value and passes it down unchanged.
 * - `Remove` is a pure deletion from the addressed domain: it never switches the active domain and never clears
 *   another domain. The other modes address a domain and may change the active domain under the product's domain
 *   layout.
 * - The underlying type is fixed because a `SelectionMode` travels in public view and command values.
 */
enum class SelectionMode : std::uint8_t
{
    Replace = 0,
    Add     = 1,
    Remove  = 2,
    Toggle  = 3,
};

/**
 * @brief Maps the standard pointer-modifier chord onto one selection mode.
 *
 * @details
 * - The chord vocabulary is framework-wide: no modifier is `Replace`, Shift is `Add`, Control is `Toggle`, and
 *   Control+Shift is `Remove`.
 *
 * @param control Whether Control is held.
 * @param shift   Whether Shift is held.
 * @return The selection mode for that chord.
 */
constexpr SelectionMode selectionModeFor(const bool control, const bool shift) noexcept
{
    if (control && shift) {
        return SelectionMode::Remove;
    }
    if (control) {
        return SelectionMode::Toggle;
    }
    if (shift) {
        return SelectionMode::Add;
    }
    return SelectionMode::Replace;
}

/**
 * @brief Maps windowing modifier flags onto one selection mode.
 *
 * @param modifiers Modifier flags from the current pointer event.
 * @return The selection mode for the Control/Shift chord.
 */
constexpr SelectionMode selectionModeFor(const windowing::ModifierKey modifiers) noexcept
{
    return selectionModeFor(vn::testFlag(modifiers, windowing::ModifierKey::Control),
                            vn::testFlag(modifiers, windowing::ModifierKey::Shift));
}

/**
 * @brief What one selection operation changed: the active domain and/or individual domain contents.
 *
 * @details
 * - A domain is an enumerator of the product's domain enum; `DomainCount` is that enum's number of values and the
 *   enum values must be dense from zero. Every domain has one changed bit, so a product view can map the value to
 *   its public signals and a panel or command can tell selection content from an active-domain switch.
 * - `operator|=` and `operator|` accumulate partial transitions; a default-constructed value says nothing changed.
 *
 * @tparam Domain      Product domain enum.
 * @tparam DomainCount Number of values in @p Domain.
 */
template <typename Domain, std::size_t DomainCount>
class SelectionChange {
  public:
    /**
     * @brief Reports whether the active domain changed.
     *
     * @return true when the active domain was switched.
     */
    [[nodiscard]] constexpr bool activeDomainChanged() const noexcept
    {
        return active_changed_;
    }

    /**
     * @brief Reports whether one domain's selection content changed.
     *
     * @param domain Domain to test; must be one of the dense enum values.
     * @return true when that domain was cleared, filled, or had an item added/removed.
     */
    [[nodiscard]] constexpr bool domainChanged(const Domain domain) const noexcept
    {
        return changed_domains_[static_cast<std::size_t>(domain)];
    }

    /**
     * @brief Reports whether any domain's selection content changed.
     *
     * @return true when at least one domain bit is set.
     */
    [[nodiscard]] constexpr bool anyDomainChanged() const noexcept
    {
        for (const bool changed : changed_domains_) {
            if (changed) {
                return true;
            }
        }
        return false;
    }

    /**
     * @brief Reports whether any selection fact changed.
     *
     * @return true when the active domain or any domain's content changed.
     */
    [[nodiscard]] constexpr bool any() const noexcept
    {
        return active_changed_ || anyDomainChanged();
    }

    /**
     * @brief Marks the active domain as changed.
     */
    constexpr void markActiveDomainChanged() noexcept
    {
        active_changed_ = true;
    }

    /**
     * @brief Marks one domain's selection content as changed.
     *
     * @param domain Domain whose content changed; must be one of the dense enum values.
     */
    constexpr void markDomainChanged(const Domain domain) noexcept
    {
        changed_domains_[static_cast<std::size_t>(domain)] = true;
    }

    /**
     * @brief Merges another change into this one.
     *
     * @param other Change to merge.
     * @return Reference to this value.
     */
    constexpr SelectionChange& operator|=(const SelectionChange& other) noexcept
    {
        active_changed_ = active_changed_ || other.active_changed_;
        for (std::size_t index = 0u; index < DomainCount; ++index) {
            changed_domains_[index] = changed_domains_[index] || other.changed_domains_[index];
        }
        return *this;
    }

    /**
     * @brief Returns the union of two changes.
     *
     * @param lhs Left change.
     * @param rhs Right change.
     * @return A change carrying both.
     */
    friend constexpr SelectionChange operator|(SelectionChange lhs, const SelectionChange& rhs) noexcept
    {
        lhs |= rhs;
        return lhs;
    }

  private:
    std::array<bool, DomainCount> changed_domains_{};
    bool                          active_changed_{ false };
};

/**
 * @brief Maps each product selection domain to its retention group.
 *
 * @details
 * - A selection group is a set of domains whose selections coexist while the active domain moves inside the group:
 *   switching between domains of one group retains every set. Domains in different groups are mutually exclusive:
 *   switching the active domain to another group or selecting an item there clears every other group first.
 * - `Domain` values must be dense from zero and `DomainCount` must equal the number of enumerators. The layout is a
 *   constexpr value defined once per product, not a runtime policy table.
 *
 * @tparam Domain      Product domain enum.
 * @tparam Group       Product group enum.
 * @tparam DomainCount Number of values in @p Domain.
 */
template <typename Domain, typename Group, std::size_t DomainCount>
class SelectionDomainLayout {
  public:
    /**
     * @brief Constructs a layout from one group per domain, indexed by the domain's enum value.
     *
     * @param groups Group of each domain, in domain enum order.
     */
    constexpr explicit SelectionDomainLayout(const std::array<Group, DomainCount> groups) noexcept
      : groups_(groups)
    {}

    /**
     * @brief Returns the group of one domain.
     *
     * @param domain Domain to look up; must be one of the dense enum values.
     * @return The domain's group.
     */
    [[nodiscard]] constexpr Group groupOf(const Domain domain) const noexcept
    {
        return groups_[static_cast<std::size_t>(domain)];
    }

    /**
     * @brief Reports whether two domains belong to the same retention group.
     *
     * @param left  First domain.
     * @param right Second domain.
     * @return true when both domains share one group.
     */
    [[nodiscard]] constexpr bool sameGroup(const Domain left, const Domain right) const noexcept
    {
        return groupOf(left) == groupOf(right);
    }

  private:
    std::array<Group, DomainCount> groups_;
};

/**
 * @brief Product-owned active selection domain with the shared retention-group transition rule.
 *
 * @details
 * - Holds only the active domain and the domain layout; each product owns the per-domain containers and clear
 *   callbacks. `activate()` clears every domain outside the target's group and records the transition in one
 *   `SelectionChange`; `prepareSelection()` uses the same rule for `Replace`/`Add`/`Toggle` and does nothing for
 *   `Remove`, which is a pure deletion.
 * - The clear callback receives a domain to clear and returns true when that domain had selection content that
 *   actually changed. That keeps storage policy and performance in the product while the domain rule stays here.
 *
 * @tparam Domain      Product domain enum.
 * @tparam Group       Product group enum.
 * @tparam DomainCount Number of values in @p Domain.
 */
template <typename Domain, typename Group, std::size_t DomainCount>
class SelectionDomainState {
  public:
    /**
     * @brief Constructs a state with the initial active domain.
     *
     * @param layout Product domain-group layout; copied.
     * @param active Initial active domain.
     */
    constexpr SelectionDomainState(const SelectionDomainLayout<Domain, Group, DomainCount> layout,
                                   const Domain                                         active) noexcept
      : layout_(layout)
      , active_(active)
    {}

    /// @return The active domain.
    [[nodiscard]] constexpr Domain activeDomain() const noexcept
    {
        return active_;
    }

    /// @return The domain-group layout this state was built with.
    [[nodiscard]] constexpr const SelectionDomainLayout<Domain, Group, DomainCount>& layout() const noexcept
    {
        return layout_;
    }

    /**
     * @brief Switches the active domain and clears every domain outside the target's group.
     *
     * @details
     * - Switching to the already-active domain is a no-op. Switching to another domain of the same group retains
     *   every domain set and only marks the active domain changed; switching to another group invokes
     *   @p clear_domain for every domain in the other groups before marking the active domain changed.
     *
     * @tparam ClearDomain Callable accepting `Domain` and returning whether that domain's content changed.
     * @param  target       New active domain.
     * @param  clear_domain Clear callback for domains outside the target's group.
     * @return The change: the domain bits cleared by @p clear_domain plus the active-domain switch.
     */
    template <typename ClearDomain>
    SelectionChange<Domain, DomainCount> activate(const Domain target, ClearDomain&& clear_domain)
    {
        if (target == active_) {
            return {};
        }
        SelectionChange<Domain, DomainCount> change  = clearOutsideGroup(target, clear_domain);
        active_                                       = target;
        change.markActiveDomainChanged();
        return change;
    }

    /**
     * @brief Applies the domain transition required before one item is modified by @p mode.
     *
     * @details
     * - `Replace`, `Add` and `Toggle` address @p target, so they use `activate()`: the target domain becomes active
     *   and other groups are cleared. `Remove` does not switch domains or clear other groups; it returns an empty
     *   change and the caller removes the item from its own domain.
     *
     * @tparam ClearDomain Callable accepting `Domain` and returning whether that domain's content changed.
     * @param  target       Domain of the item being modified.
     * @param  mode         Action being applied to the item.
     * @param  clear_domain Clear callback for domains outside the target's group.
     * @return The active-domain/group change; empty for `Remove`.
     */
    template <typename ClearDomain>
    SelectionChange<Domain, DomainCount> prepareSelection(const Domain        target,
                                                          const SelectionMode mode,
                                                          ClearDomain&&        clear_domain)
    {
        if (mode == SelectionMode::Remove) {
            return {};
        }
        SelectionChange<Domain, DomainCount> change = clearOutsideGroup(target, clear_domain);
        if (target != active_) {
            active_ = target;
            change.markActiveDomainChanged();
        }
        return change;
    }

  private:
    template <typename ClearDomain>
    SelectionChange<Domain, DomainCount> clearOutsideGroup(const Domain target, ClearDomain&& clear_domain)
    {
        SelectionChange<Domain, DomainCount> change;
        const Group                          target_group = layout_.groupOf(target);
        for (std::size_t index = 0u; index < DomainCount; ++index) {
            const Domain domain = static_cast<Domain>(index);
            if (layout_.groupOf(domain) == target_group) {
                continue;
            }
            if (clear_domain(domain)) {
                change.markDomainChanged(domain);
            }
        }
        return change;
    }

    SelectionDomainLayout<Domain, Group, DomainCount> layout_;
    Domain                                            active_;
};

/**
 * @brief Deterministic ordered set of product selection keys with the shared mode algebra.
 *
 * @details
 * - Values are kept sorted and unique by @p Compare, so enumeration, equality and assignment are deterministic and
 *   independent of click order. This is the sparse selection container for keys that are not dense ordinals; a
 *   dense ordinal domain uses `OrdinalSelectionSet`.
 * - `apply()` implements `SelectionMode` for one key and reports whether the set actually changed. `Replace`
 *   collapses the set to that key; `Add`, `Remove` and `Toggle` insert/erase/toggle it.
 *
 * @tparam Key     Selectable key; copyable, equality-comparable and orderable by @p Compare.
 * @tparam Compare Strict weak ordering on @p Key.
 */
template <typename Key, typename Compare = std::less<Key>>
class SelectionSet {
  public:
    /// The stored key type.
    using value_type = Key;

    /**
     * @brief Reports whether @p key is selected.
     *
     * @param key Key to test.
     * @return true when the key is in the set.
     */
    [[nodiscard]] bool contains(const Key& key) const
    {
        const auto found = find(key);
        return found != values_.end() && *found == key;
    }

    /**
     * @brief Applies one selection mode to @p key.
     *
     * @param mode Selection mode to apply.
     * @param key  Key to modify.
     * @return true when the set changed.
     */
    bool apply(const SelectionMode mode, const Key& key)
    {
        switch (mode) {
        case SelectionMode::Replace:
            if (values_.size() == 1u && values_.front() == key) {
                return false;
            }
            values_.assign(1u, key);
            return true;
        case SelectionMode::Add:
            return insert(key);
        case SelectionMode::Remove:
            return erase(key);
        case SelectionMode::Toggle:
            return erase(key) || insert(key);
        }
        return false;
    }

    /**
     * @brief Inserts one key when absent.
     *
     * @param key Key to insert.
     * @return true when @p key was absent and was inserted.
     */
    bool insert(const Key& key)
    {
        const auto found = find(key);
        if (found != values_.end() && *found == key) {
            return false;
        }
        values_.insert(found, key);
        return true;
    }

    /**
     * @brief Removes one key when present.
     *
     * @param key Key to remove.
     * @return true when @p key was present and was erased.
     */
    bool erase(const Key& key)
    {
        const auto found = find(key);
        if (found == values_.end() || *found != key) {
            return false;
        }
        values_.erase(found);
        return true;
    }

    /**
     * @brief Replaces the contents with the sorted unique keys of @p keys.
     *
     * @param keys Keys to install; duplicates and input order are normalized.
     * @return true when the resulting set differs from the previous content.
     */
    bool assign(std::vector<Key> keys)
    {
        std::sort(keys.begin(), keys.end(), Compare{});
        keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
        if (keys == values_) {
            return false;
        }
        values_ = std::move(keys);
        return true;
    }

    /**
     * @brief Clears the set.
     *
     * @return true when the set was non-empty.
     */
    bool clear()
    {
        if (values_.empty()) {
            return false;
        }
        values_.clear();
        return true;
    }

    /// @return Number of selected keys.
    [[nodiscard]] std::size_t size() const noexcept
    {
        return values_.size();
    }

    /// @return true when the set holds no key.
    [[nodiscard]] bool empty() const noexcept
    {
        return values_.empty();
    }

    /// @return Borrowed keys in ascending @p Compare order.
    [[nodiscard]] std::span<const Key> values() const noexcept
    {
        return values_;
    }

  private:
    [[nodiscard]] auto find(const Key& key) const
    {
        return std::lower_bound(values_.begin(), values_.end(), key, Compare{});
    }

    [[nodiscard]] auto find(const Key& key)
    {
        return std::lower_bound(values_.begin(), values_.end(), key, Compare{});
    }

    std::vector<Key> values_;
};

/**
 * @brief Compact dense selection set over contiguous ordinals with the shared mode algebra.
 *
 * @details
 * - One bit per ordinal; a 200,000-element table costs about 25 KiB. Tail bits beyond `size()` stay clear so
 *   `count()` and enumeration never read a phantom ordinal. This is the dense counterpart of `SelectionSet`, used by
 *   element domains whose addresses are table ordinals.
 * - Out-of-range ordinals are ignored by every mutator and answer false from `test()`.
 */
class OrdinalSelectionSet {
  public:
    /**
     * @brief Sizes the set to @p bit_count ordinals and clears it.
     *
     * @param bit_count Number of addressable ordinals.
     */
    void resize(const std::size_t bit_count)
    {
        size_ = bit_count;
        words_.assign((bit_count + 63u) / 64u, 0u);
    }

    /**
     * @brief Clears every bit.
     *
     * @return true when at least one bit was set.
     */
    bool clear() noexcept
    {
        const bool was_empty = count() == 0u;
        std::fill(words_.begin(), words_.end(), 0u);
        return !was_empty;
    }

    /**
     * @brief Sets or clears one ordinal's bit.
     *
     * @param bit   Ordinal; values past size() are ignored.
     * @param value true to select, false to clear.
     * @return true when the bit changed.
     */
    bool set(const std::size_t bit, const bool value = true) noexcept
    {
        if (bit >= size_) {
            return false;
        }
        const std::size_t word_index = bit / 64u;
        const std::uint64_t mask     = std::uint64_t{ 1u } << (bit % 64u);
        const bool          previous = (words_[word_index] & mask) != 0u;
        if (value) {
            words_[word_index] |= mask;
        }
        else {
            words_[word_index] &= ~mask;
        }
        return previous != value;
    }

    /**
     * @brief Toggles one ordinal's bit.
     *
     * @param bit Ordinal; values past size() are ignored.
     * @return true when the bit changed.
     */
    bool toggle(const std::size_t bit) noexcept
    {
        if (bit >= size_) {
            return false;
        }
        words_[bit / 64u] ^= std::uint64_t{ 1u } << (bit % 64u);
        return true;
    }

    /**
     * @brief Applies one selection mode to @p bit.
     *
     * @param mode Selection mode to apply.
     * @param bit  Ordinal; values past size() are ignored.
     * @return true when the set changed.
     */
    bool apply(const SelectionMode mode, const std::size_t bit) noexcept
    {
        if (bit >= size_) {
            return false;
        }
        switch (mode) {
        case SelectionMode::Replace:
            if (count() == 1u && test(bit)) {
                return false;
            }
            {
                const bool cleared = clear();
                const bool added   = set(bit, true);
                return cleared || added;
            }
        case SelectionMode::Add:
            return set(bit, true);
        case SelectionMode::Remove:
            return set(bit, false);
        case SelectionMode::Toggle:
            return toggle(bit);
        }
        return false;
    }

    /**
     * @brief Reads one ordinal's bit.
     *
     * @param bit Ordinal.
     * @return true when the bit is set; false when past size().
     */
    [[nodiscard]] bool test(const std::size_t bit) const noexcept
    {
        if (bit >= size_) {
            return false;
        }
        return (words_[bit / 64u] & (std::uint64_t{ 1u } << (bit % 64u))) != 0u;
    }

    /**
     * @brief Sets every bit inside size() and leaves tail bits clear.
     */
    void setAll() noexcept
    {
        std::fill(words_.begin(), words_.end(), ~std::uint64_t{ 0u });
        trimTail();
    }

    /// @return Number of bits currently set.
    [[nodiscard]] std::size_t count() const noexcept
    {
        std::size_t total = 0u;
        for (const std::uint64_t word : words_) {
            total += static_cast<std::size_t>(std::popcount(word));
        }
        return total;
    }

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
    void trimTail() noexcept
    {
        if (words_.empty() || size_ % 64u == 0u) {
            return;
        }
        words_.back() &= (std::uint64_t{ 1u } << (size_ % 64u)) - 1u;
    }

    std::vector<std::uint64_t> words_;
    std::size_t                size_{ 0 };
};

VN_APPFW_NS_END
