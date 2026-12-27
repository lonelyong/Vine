#pragma once

#include <cstdint>

#include <vine/String.hpp>

#include "Gui.hpp"

VN_APPFWGUI_NS_BEGIN

/**
 * @brief Where a status bar item is placed relative to its siblings on the same side.
 *
 * @details
 * - Append: a role-less item lands at the end of its side; a role-bearing item lands before the first same-side item
 *   whose non-None role value is strictly greater (or at the end when none is), so role-bearing items sort by role
 *   value while equal roles keep registration order. Role-less items are skipped and never moved.
 * - Before / After: next to the sibling named by `anchor_id` or by `anchor_role`. An id matches the same-side entry
 *   with that exact id; a role matches the first same-side entry with that role in current logical order.
 * - Exactly one anchor is used. Before/After with neither anchor, or with both, is rejected with
 *   `StatusBarPlaceStatus::InvalidAnchor`.
 * - Anchors resolve only against items already registered on the same side; a missing anchor falls back to the
 *   position `append()` would choose for this item and reports `PlacedByFallback`.
 */
struct StatusBarPlacement
{
    /// @brief The kind of placement (shared with the ribbon and Backstage placements).
    using Where = PlacementWhere;

    Where             where       = Where::Append;              ///< Placement kind.
    String            anchor_id;                                ///< Same-side sibling id to anchor on, or empty.
    StatusBarItemRole anchor_role = StatusBarItemRole::None;    ///< Same-side role to anchor on, or None.

    /**
     * @brief Creates an "append" placement.
     *
     * @return The placement value.
     */
    static StatusBarPlacement append()
    {
        return {};
    }

    /**
     * @brief Creates a "before the sibling with this id" placement on the same side.
     *
     * @param id Stable id of the sibling.
     * @return The placement value.
     */
    static StatusBarPlacement before(const String& id)
    {
        StatusBarPlacement placement;
        placement.where     = Where::Before;
        placement.anchor_id = id;
        return placement;
    }

    /**
     * @brief Creates an "after the sibling with this id" placement on the same side.
     *
     * @param id Stable id of the sibling.
     * @return The placement value.
     */
    static StatusBarPlacement after(const String& id)
    {
        StatusBarPlacement placement;
        placement.where     = Where::After;
        placement.anchor_id = id;
        return placement;
    }

    /**
     * @brief Creates a "before the first sibling with this role" placement on the same side.
     *
     * @param role Role to anchor on; `StatusBarItemRole::None` is not a usable anchor.
     * @return The placement value.
     */
    static StatusBarPlacement before(StatusBarItemRole role)
    {
        StatusBarPlacement placement;
        placement.where       = Where::Before;
        placement.anchor_role = role;
        return placement;
    }

    /**
     * @brief Creates an "after the first sibling with this role" placement on the same side.
     *
     * @param role Role to anchor on; `StatusBarItemRole::None` is not a usable anchor.
     * @return The placement value.
     */
    static StatusBarPlacement after(StatusBarItemRole role)
    {
        StatusBarPlacement placement;
        placement.where       = Where::After;
        placement.anchor_role = role;
        return placement;
    }
};

/**
 * @brief Outcome of a status bar item placement request.
 *
 * @details
 * - `Placed` and `PlacedByFallback` mean the item is in the bar; `AlreadyAdded` names the existing entry's logical
 *   index without adding anything.
 * - `DuplicateId`, `InvalidAnchor`, `AlreadyAdded` and `MissingContent` are refusals: nothing was added and the bar
 *   is unchanged (the placement overload logs once).
 */
enum class StatusBarPlaceStatus : std::uint8_t
{
    Placed,           ///< Placed exactly where the request asked.
    PlacedByFallback, ///< The anchor was missing; placed at the item's append() position.
    DuplicateId,      ///< A status item with the same non-empty id already exists.
    AlreadyAdded,     ///< The same item object is already registered.
    InvalidAnchor,    ///< Before/After without exactly one usable anchor.
    MissingContent,   ///< The item has no content control installed.
};

/**
 * @brief Result of a status bar item placement request.
 */
struct StatusBarPlaceResult
{
    StatusBarPlaceStatus status = StatusBarPlaceStatus::Placed; ///< What happened.
    int                  index  = -1;                           ///< Logical index across both sides, or -1 when not added.
};

VN_APPFWGUI_NS_END
