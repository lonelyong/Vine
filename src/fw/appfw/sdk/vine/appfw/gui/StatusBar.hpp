#pragma once

#include <vine/String.hpp>

#include "Control.hpp"
#include "Gui.hpp"
#include "StatusBarItem.hpp"
#include "StatusBarPlacement.hpp"

VN_APPFWGUI_NS_BEGIN

/**
 * @brief The window's status bar as a framework surface: transient messages plus registered items on two sides.
 *
 * @details
 * - An item is a `StatusBarItem` declaring a stable id, a semantic role, a side, a provider and one content control.
 *   The bar keeps one logical order (left block, then right block, each in resolved order) and mirrors it into Qt's
 *   normal-widget (left) and permanent-widget (right) zones: Left is the variable/status zone whose widgets a
 *   transient message temporarily replaces; Right is the stable/action zone anchored to the right edge. Stable
 *   action controls use `StatusBarItem::kOverflowPriorityAction` and passive variable readouts use
 *   `StatusBarItem::kOverflowPriorityReadout`; width overflow drops readouts before neutral items and actions.
 * - Registration goes through `addItem(item, placement)`: placement resolves order against already-registered items on
 *   the same side, a missing anchor falls back to the item's append position, and every outcome is a status.
 * - The bar BORROWS an item wrapper: its native container becomes a Qt child of the bar from `addItem()` on, and the
 *   bar destroys the container with the window. Wrappers stay caller-owned. `removeItem()`/`removeItems(provider)`
 *   return the container hidden and unparented and restore the wrapper's ownership.
 * - The bar has one fixed row height derived from its font metrics, so adding, hiding or removing an item never
 *   resizes the bar or moves the window's central area; item cells centre their content vertically in that row while
 *   the bar supplies 6 px spacing between cells and a 6 px inset at both ends.
 * - Visibility requires three independent conditions: the owner's availability (`setItemVisible()`), the user's
 *   visibility choice (`setItemUserVisible()`, toggled by the right-click visibility menu), and room. An item is
 *   shown only when all three allow it; a hidden item stays registered, queryable and anchorable at its logical
 *   position while its container leaves the native layout. `showMessage()` remains the transient message road and
 *   does not create a registered item.
 * - Right-clicking the bar or any item opens a visibility menu listing the offered items that carry both an id and a
 *   title, with a check mark for each item's user visibility. The menu is created on demand and never changes
 *   registration or order.
 * - The bar never squeezes items below their natural width. Offered, user-visible items are considered by descending
 *   `StatusBarItem::overflowPriority()` and then ascending logical order; each is kept whole only when its natural
 *   width fits the remaining budget, and the rest are hidden until room returns. Content owns its own width bound,
 *   elision and tooltip; the bar has no per-item maximum width.
 * - Metadata (`id`, `role`, `side`, `provider`, `title`, `overflowPriority`) is read when an item is added; changing it
 *   on the item afterwards does not move, re-key, relabel or re-prioritise the entry. An item belongs to at most one
 *   bar at a time.
 */
class VN_APPFW_API StatusBar : public Control {
    VN_OBJECT_META_DECL

  public:
    StatusBar();
    StatusBar(UIElement* parent);
    ~StatusBar() override;

  public:
    /**
     * @brief Shows a transient message in the bar's left message area.
     *
     * @details
     * - While a message shows, Qt hides the normal (left-side) item widgets for its duration; permanent (right-side)
     *   items stay visible.
     *
     * @param msg        Message text; an empty string clears the message.
     * @param timeout_ms How long the message stays, in milliseconds; 0 keeps it until the next message.
     */
    void showMessage(const String& msg, int timeout_ms = 0);

    /**
     * @brief Registers a status bar item by its declared side and resolves its order.
     *
     * @details
     * - Metadata and the side are read from @p item once; set them before the call.
     * - Refusals are decided before any native change, in the fixed precedence `AlreadyAdded`, `DuplicateId`,
     *   `MissingContent`, `InvalidAnchor`. The first refusal is the result; it adds nothing and logs once. A missing
     *   anchor is not a refusal: it places the item at its `append()` position and reports `PlacedByFallback`.
     * - On `Placed`/`PlacedByFallback` the item wrapper's owns-native flag is cleared and its container becomes a Qt
     *   child of the native bar: inserted at the resolved position while it is currently shown, or kept hidden and
     *   owned when overflow hides it immediately.
     *
     * @param item      Item to add; must not be null.
     * @param placement Where to place it relative to already-registered items on the same side.
     * @return The outcome and the item's logical index across both sides (hidden items included), or -1 when refused
     *         for `DuplicateId`/`InvalidAnchor`/`MissingContent`; `AlreadyAdded` returns the existing logical index.
     * @throws vn::Exception with code `ARGUMENT_NULL` when @p item is null.
     */
    StatusBarPlaceResult addItem(StatusBarItem* item, const StatusBarPlacement& placement);

    /**
     * @brief Removes an item and hands its native container back, hidden and unparented.
     *
     * @details
     * - The bar destroys nothing: the caller still owns the wrapper and may add it again (starting offered and
     *   user-visible at a newly resolved position, subject to the current width budget). The wrapper's owns-native flag
     *   is restored.
     * - Removing an item that is not in this bar is a no-op.
     *
     * @param item Item to remove; null is ignored.
     * @return true when the item was registered in this bar.
     */
    bool removeItem(StatusBarItem* item);

    /**
     * @brief Removes every item contributed by one provider, hidden items included.
     *
     * @details
     * - Each removed item follows the `removeItem()` hand-back rule; wrappers are never deleted.
     * - An empty provider matches nothing.
     *
     * @param provider Contributor id to withdraw; empty is ignored.
     * @return The number of items removed.
     */
    int removeItems(const String& provider);

    /**
     * @brief Finds a registered item by its exact stable id.
     *
     * @param id Item id to look up; an empty id never matches.
     * @return The item in logical order (hidden included), or nullptr when no item has that id.
     */
    StatusBarItem* findItem(const String& id) const;

    /**
     * @brief Finds the first registered item with the given role in logical order.
     *
     * @param role Role to look up; `StatusBarItemRole::None` never matches.
     * @return The first matching item (hidden included), or nullptr when no item has that role.
     */
    StatusBarItem* findItem(StatusBarItemRole role) const;

    /**
     * @brief Number of registered items, hidden items included.
     *
     * @return The item count across both sides.
     */
    int numItems() const;

    /**
     * @brief Returns the item at a logical index.
     *
     * @details
     * - The logical order is the left block followed by the right block, each in resolved display order left to right;
     *   hidden items stay in that order at their resolved position.
     *
     * @param index Zero-based logical index.
     * @return The item, or nullptr when the index is out of range.
     */
    StatusBarItem* itemAt(int index) const;

    /**
     * @brief Sets the owner's availability request for a registered item without changing registration or order.
     *
     * @details
     * - An added item is offered by default; this is bar state, separate from `Control::setVisible()`.
     * - This is the programmatic availability channel, not the user's choice. Hiding it removes it from the display
     *   while keeping the native container owned by the bar; offering it again makes it eligible to show, but it
     *   stays hidden while `isItemUserVisible()` is false or the bar lacks room.
     * - A hidden item remains queryable and anchorable, and the state is dropped by removal (a re-added item starts
     *   offered and user-visible).
     * - An item not registered in this bar is ignored.
     *
     * @param item    Item to offer or withdraw; null is ignored.
     * @param visible true to offer it, false to withdraw it.
     */
    void setItemVisible(StatusBarItem* item, bool visible);

    /**
     * @brief Sets the user's show/hide choice for a registered item, as toggled by the visibility menu.
     *
     * @details
     * - Defaults to visible for every registration and is independent of `setItemVisible()`: an owner that offers an
     *   item again never overrides the user's choice, and a visibility-menu toggle never changes the owner's
     *   availability.
     * - Hiding keeps the native container owned by the bar but removes it from the native layout; showing reinserts
     *   it at its logical position when the owner offers it and there is room. The state is dropped by removal (a
     *   re-added item starts user-visible).
     * - An item not registered in this bar is ignored.
     *
     * @param item    Item to show or hide for the user; null is ignored.
     * @param visible true for user-visible, false for user-hidden.
     */
    void setItemUserVisible(StatusBarItem* item, bool visible);

    /**
     * @brief Reports the user's visibility choice for a registered item.
     *
     * @param item Item to query.
     * @return true when registered and not hidden by the user; false when hidden by the user or not registered.
     */
    bool isItemUserVisible(const StatusBarItem* item) const;

    /**
     * @brief Reports whether a registered item is currently shown in the bar.
     *
     * @details
     * - This is the effective answer: the item is registered, offered, user-visible and fits the current bar width.
     *   An item hidden only because of overflow reports false until room returns.
     *
     * @param item Item to query.
     * @return true when the item is currently shown; false when unregistered, owner-hidden, user-hidden or overflowed.
     */
    bool isItemVisible(const StatusBarItem* item) const;

  private:
    struct Impl;
    Impl*       dptr();
    const Impl* dptr() const;
};

VN_APPFWGUI_NS_END
