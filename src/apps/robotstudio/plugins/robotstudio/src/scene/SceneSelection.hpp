#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>

#include <vine/appfw/Selection.hpp>

namespace vn::robotics::workcell
{
class Device;
class SceneObject;
} // namespace vn::robotics::workcell

namespace robotstudio
{

/// One selection action's intent; the framework vocabulary shared by every product.
using vn::appfw::SelectionMode;

/**
 * @brief Which selection set a click or selection action targets.
 *
 * @details
 * - `Object` addresses a whole scene object (device, rigid object or coordinate); `Link` addresses one link inside a
 *   device. They are the two things a workspace surface selects, and they are mutually exclusive groups.
 * - The visual index a pick resolves is not a selection domain: no surface selects or reports a visual, so keeping a
 *   visual key would be state with no consumer.
 */
enum class SelectionDomain : std::uint8_t
{
    Object = 0,
    Link   = 1,
};

/// Retention group of one selection domain: domains in one group retain their selections when the active domain moves.
enum class SelectionGroup : std::uint8_t
{
    Object  = 0,
    Element = 1,
};

/// Number of values of @ref SelectionDomain; the domain enum is dense from zero.
inline constexpr std::size_t kSelectionDomainCount = 2u;

/// Selection change facts over the product's domains.
using SelectionChange = vn::appfw::SelectionChange<SelectionDomain, kSelectionDomainCount>;

/// Domain layout: a whole object and one of its links are exclusive groups, so selecting one clears the other.
inline constexpr vn::appfw::SelectionDomainLayout<SelectionDomain, SelectionGroup, kSelectionDomainCount>
  kSceneSelectionDomainLayout{
    std::array{ SelectionGroup::Object, SelectionGroup::Element }
  };

/// @return True when @p change touched the whole-object selection domain.
inline constexpr bool hasObjectSelectionChange(const SelectionChange& change) noexcept
{
    return change.domainChanged(SelectionDomain::Object);
}

/// @return True when @p change touched the link selection domain.
inline constexpr bool hasLinkSelectionChange(const SelectionChange& change) noexcept
{
    return change.domainChanged(SelectionDomain::Link);
}

/// The key of the whole-object domain: the scene object's identity.
using ObjectKey = const vn::robotics::workcell::SceneObject*;

/**
 * @brief The key of the link domain: one link of one device definition.
 *
 * @details
 * - The device pointer and index are the address the viewer, link list and builder commands already use
 *   (`Device::links()` order). The address is valid only against the current definition; `SceneSelection::prune()`
 *   drops a link whose device or index the rebuilt document no longer holds.
 * - A link address is opaque to the selection state: comparison names the key, nothing dereferences it.
 */
struct LinkAddress
{
    const vn::robotics::workcell::Device* device{ nullptr };
    std::uint32_t                         index{ 0 };

    friend bool operator==(const LinkAddress&, const LinkAddress&) = default;
};

/// Strict weak ordering of @ref LinkAddress: device pointer order, then link index.
struct LinkAddressLess
{
    bool operator()(const LinkAddress& left, const LinkAddress& right) const noexcept
    {
        const std::less<const vn::robotics::workcell::Device*> less;
        if (less(left.device, right.device)) {
            return true;
        }
        if (less(right.device, left.device)) {
            return false;
        }
        return left.index < right.index;
    }
};

/**
 * @brief The view's complete headless selection state: domain sets and the active domain.
 *
 * @details
 * - One owner for everything a pick, panel row, command or selection API changes. The framework
 *   `SelectionDomainState` applies the product layout once: `Object` and `Link` are exclusive groups, so selecting or
 *   activating a domain clears the other group.
 * - `Replace`/`Add`/`Toggle` address a domain and clear the other group; `Remove` is a pure deletion from its domain
 *   and never switches the active domain. Every mutation returns a `SelectionChange` whose bits name exactly which
 *   sets changed; the view maps that value to its highlight, signals and status abilities. Nothing else writes the
 *   state.
 * - Keys are typed product identities (`ObjectKey` and `LinkAddress`), never a type-erased handle: the selection stays
 *   headless and testable without a window or a render backend.
 */
class SceneSelection {
  public:
    SceneSelection() = default;

    /// @return The active selection domain.
    SelectionDomain activeDomain() const noexcept
    {
        return domains_.activeDomain();
    }

    /// @return Selected object identities in ascending pointer order.
    std::span<const ObjectKey> selectedObjects() const noexcept
    {
        return objects_.values();
    }

    /// @return Selected link addresses in ascending `(device, index)` order.
    std::span<const LinkAddress> selectedLinks() const noexcept
    {
        return links_.values();
    }

    /// @return Number of selected objects.
    std::size_t objectCount() const noexcept
    {
        return objects_.size();
    }

    /// @return Number of selected links.
    std::size_t linkCount() const noexcept
    {
        return links_.size();
    }

    /// @return true when neither domain holds a selection.
    bool empty() const noexcept
    {
        return objects_.empty() && links_.empty();
    }

    /**
     * @brief Reports whether one object identity is selected.
     *
     * @param object Object identity to test.
     * @return true when @p object is in the object selection set.
     */
    bool containsObject(ObjectKey object) const
    {
        return objects_.contains(object);
    }

    /**
     * @brief Reports whether one link address is selected.
     *
     * @param link Link address to test.
     * @return true when @p link is in the link selection set.
     */
    bool containsLink(const LinkAddress& link) const
    {
        return links_.contains(link);
    }

    /**
     * @brief Switches the active selection domain and applies the group-exclusivity rule.
     *
     * @param domain New active domain.
     * @return What changed.
     */
    SelectionChange setActiveDomain(SelectionDomain domain);

    /**
     * @brief Selects, adds, toggles or removes one object with an explicit selection mode.
     *
     * @details
     * - `Replace`/`Add`/`Toggle` address the `Object` domain: they clear the link selection and make `Object` active.
     * - `Remove` only removes @p object from the object set and leaves the active domain and other domains alone.
     *
     * @param object Non-null object identity from the current scene.
     * @param mode   Selection mode; defaults to replacing the object set.
     * @return What changed.
     */
    SelectionChange selectObject(ObjectKey object, SelectionMode mode = SelectionMode::Replace);

    /**
     * @brief Selects, adds, toggles or removes one link with an explicit selection mode.
     *
     * @details
     * - `Replace`/`Add`/`Toggle` address the `Link` domain: they clear the object selection and make `Link` active.
     * - `Remove` only removes @p link from the link set and leaves the active domain and other domains alone.
     *
     * @param link Link address in the current definition.
     * @param mode Selection mode; defaults to replacing the link set.
     * @return What changed.
     */
    SelectionChange selectLink(LinkAddress link, SelectionMode mode = SelectionMode::Replace);

    /// Clears every selection fact (objects and links); the active domain is kept.
    SelectionChange clearAll();

    /**
     * @brief Drops every selected key that is no longer valid in the rebuilt scene.
     *
     * @details
     * - The rebuild replaces the scene nodes and may replace a definition's links, so the product answers which keys
     *   still exist; the selection keeps its active domain even when its set ends up empty.
     *
     * @param keep_object Predicate answering whether an object identity still exists and is drawn.
     * @param keep_link   Predicate answering whether a link address still exists and is drawn.
     * @return What changed: one domain bit per set that lost at least one key.
     */
    SelectionChange prune(const std::function<bool(ObjectKey)>&          keep_object,
                          const std::function<bool(const LinkAddress&)>& keep_link);

  private:
    bool clearDomainStorage(SelectionDomain domain);

    vn::appfw::SelectionSet<ObjectKey>                    objects_;
    vn::appfw::SelectionSet<LinkAddress, LinkAddressLess> links_;
    vn::appfw::SelectionDomainState<SelectionDomain, SelectionGroup, kSelectionDomainCount> domains_{
      kSceneSelectionDomainLayout, SelectionDomain::Object
    };
};

} // namespace robotstudio
