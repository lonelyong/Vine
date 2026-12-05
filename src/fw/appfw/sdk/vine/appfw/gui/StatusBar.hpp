#pragma once

#include <cstdint>

#include "Control.hpp"

VN_APPFWGUI_NS_BEGIN

/**
 * @brief Which end of the status bar an item occupies.
 *
 * @details
 * - Left items follow the window's transient message area, so a product's own status text sits with it.
 * - Right items are permanent indicators and are laid out from the right edge inward; the framework's progress cluster
 *   lives there.
 * - The side is fixed when the item is added: moving an item is remove plus add.
 */
enum class StatusBarSide : std::uint8_t
{
    Left,
    Right,
};

/**
 * @brief The window's status bar as a framework surface: transient messages plus items on two sides.
 *
 * @details
 * - An item is any `Control` (a framework wrapper or a product's own), placed by SIDE and add order: the left block
 *   follows the message area, the right block sits from the right edge inward.
 * - The bar BORROWS an item: its native widget is owned by the bar from `addItem()` on (Qt reparents and destroys it),
 *   and the wrapper releases itself when that widget is destroyed. `removeItem()` gives the widget back, hidden and
 *   unparented, so a plugin's `unload()` can drop what it added without waiting for the window to die.
 * - `Control::name()` is the item's stable id when it is set; a duplicate non-empty id is refused, an anonymous item
 *   (no name) is allowed.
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
     * @param msg        Message text; an empty string clears the message.
     * @param timeout_ms How long the message stays, in milliseconds; 0 keeps it until the next message.
     */
    void showMessage(const String& msg, int timeout_ms = 0);

    /**
     * @brief Adds a control as a status bar item and hands its native widget to the bar.
     *
     * @details
     * - Appends to the item's side; a later `removeItem()` plus `addItem()` is how an item moves.
     * - Refused when the control is null or detached, when it was already added, or when its non-empty name is taken.
     * - The caller keeps the wrapper: do not delete it while it is added. The bar destroys the native widget, and the
     *   wrapper releases itself with it (UIElement ownership model).
     *
     * @param item Control to add; it must wrap a native widget.
     * @param side Which end of the bar the item occupies.
     * @return true when the item was added.
     */
    bool addItem(Control* item, StatusBarSide side);

    /**
     * @brief Removes an item and gives its native widget back, hidden and unparented.
     *
     * @details
     * - The bar destroys nothing: the caller still owns the wrapper (and usually deletes it right after).
     * - Removing an item that was never added is a no-op.
     *
     * @param item The item to remove.
     * @return true when the item was in the bar.
     */
    bool removeItem(Control* item);

    /**
     * @brief Number of items currently added.
     *
     * @return The item count across both sides.
     */
    int numItems() const;

    /**
     * @brief Returns the item at a logical index.
     *
     * @details
     * - The logical order is the left block (add order) followed by the right block (add order), so a caller can walk
     *   the whole bar without knowing which side a given item chose.
     *
     * @param index Zero-based logical index.
     * @return The item, or nullptr when the index is out of range.
     */
    Control* itemAt(int index) const;

    /**
     * @brief Finds an item by its stable id (`Control::name()`).
     *
     * @param name Item id to look up; an empty id never matches.
     * @return The item, or nullptr when no item has that id.
     */
    Control* findItem(const String& name) const;

  private:
    struct Impl;
    Impl*       dptr();
    const Impl* dptr() const;
};

VN_APPFWGUI_NS_END
