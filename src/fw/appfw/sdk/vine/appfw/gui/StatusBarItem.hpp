#pragma once

#include <vine/String.hpp>

#include "Control.hpp"
#include "Gui.hpp"

VN_APPFWGUI_NS_BEGIN

/**
 * @brief One registered contribution to the status bar: metadata plus its single content control.
 *
 * @details
 * - The item is a `Control` wrapper around its own native container with one content slot (`setContent()` /
 *   `content()`): an item that needs several controls builds them inside one content `Control`.
 * - `id`, `role`, `side`, `provider`, `title` and `overflowPriority` are read once by `StatusBar::addItem()`; changing
 *   them afterwards does not re-key, re-role, move, relabel or re-prioritise the running entry. Set them before adding
 *   the item.
 * - `id` is an ASCII stable identity, unique among non-empty ids across both status-bar sides; an empty id is not
 *   addressable and takes no part in anchors or duplicate checks. `Control::name()` remains the widget name and is
 *   not the item identity.
 * - The container is a bare item cell with no horizontal or vertical inset and its content vertically centred; the
 *   `StatusBar` owns the row height, the spacing between cells and the end insets at both bar ends. The item never
 *   owns its content wrapper: the container owns the content's native widget while installed and the caller keeps
 *   both wrappers alive (deleting the item wrapper before the content wrapper). A content control is installed in at
 *   most one item at a time; replacing it returns the previous native widget to its wrapper.
 * - While added to a `StatusBar`, the bar owns the native container and destroys it with the window; the wrapper
 *   stays caller-owned. `StatusBar::removeItem()` / `removeItems()` restore the wrapper's ownership of its container.
 */
class VN_APPFW_API StatusBarItem : public Control {
    VN_OBJECT_META_DECL

  public:
    /// Overflow priority preset for a passive variable readout: it yields before default-priority items.
    static constexpr int kOverflowPriorityReadout = -100;
    /// Overflow priority preset for a stable action control: it outlives default-priority variable content.
    static constexpr int kOverflowPriorityAction = 100;

  public:
    /**
     * @brief Creates an empty item; set id, role, side, provider, title, overflowPriority and content before adding it.
     */
    StatusBarItem();
    ~StatusBarItem() override;

  public:
    /**
     * @brief Sets the stable id used for lookup, anchors and duplicate checks.
     *
     * @details
     * - Read when the item is added; changing it afterwards does not re-key the running entry.
     * - ASCII and not translated; an empty id means "not addressable".
     *
     * @param id Stable identity, or empty for none.
     */
    void setId(const String& id);

    /**
     * @brief Returns the stable id of the item.
     *
     * @return The id, or an empty string when none was set.
     */
    String id() const;

    /**
     * @brief Sets the semantic role used for anchors and role-bearing append order.
     *
     * @details
     * - Read when the item is added; changing it afterwards does not re-role the running entry.
     * - `StatusBarItemRole::None` means no semantic role: the item is reachable by id only.
     *
     * @param role Semantic role of the item, or `StatusBarItemRole::None`.
     */
    void setRole(StatusBarItemRole role);

    /**
     * @brief Returns the semantic role of the item.
     *
     * @return The role, or `StatusBarItemRole::None` when none was set.
     */
    StatusBarItemRole role() const;

    /**
     * @brief Sets which status-bar zone the item goes to.
     *
     * @details
     * - Read when the item is added; moving an item to the other side is `removeItem()` plus `addItem()`.
     *
     * @param side Target side of the bar.
     */
    void setSide(StatusBarSide side);

    /**
     * @brief Returns the side the item declares.
     *
     * @return The declared side; `StatusBarSide::Left` by default.
     */
    StatusBarSide side() const;

    /**
     * @brief Sets the human-readable title shown for this item in the status bar's visibility menu.
     *
     * @details
     * - The title is UI text owned by the producer, so a product translates it before setting it. The bar never
     *   translates item titles.
     * - Read when the item is added, like every other item metadata field. An item with an empty title or an empty id
     *   is not listed in the context menu, so it cannot be hidden or restored by the user; `setItemVisible()` still
     *   controls it programmatically.
     *
     * @param title Translated display title, or empty to omit the item from the visibility menu.
     */
    void setTitle(const String& title);

    /**
     * @brief Returns the item's visibility-menu title.
     *
     * @return The title, or an empty string when none was set.
     */
    String title() const;

    /**
     * @brief Sets how strongly the item survives when the status bar runs out of horizontal room.
     *
     * @details
     * - Overflow keeps whole items, never squeezes them: when the offered, user-visible items do not fit the bar
     *   width, lower-priority items are hidden first. Higher values stay visible longer; the default is 0.
     * - Ties consider earlier logical entries first, so equal-priority items keep their left-to-right precedence when
     *   the width budget cannot fit all of them.
     * - Read when the item is added, like every other metadata field. This is not placement order: `role()` and
     *   `StatusBarPlacement` own where the item sits; the priority only chooses which items yield under space pressure.
     * - Use `kOverflowPriorityAction` for stable action controls and `kOverflowPriorityReadout` for passive variable
     *   readouts; the default 0 leaves an item between the two.
     *
     * @param priority Survival priority; larger values survive longer.
     */
    void setOverflowPriority(int priority);

    /**
     * @brief Returns the item's overflow survival priority.
     *
     * @return The overflow priority; 0 by default.
     */
    int overflowPriority() const;

    /**
     * @brief Sets who contributes this item, for provider-based withdrawal on plugin unload.
     *
     * @details
     * - Read when the item is added; `StatusBar::removeItems()` matches the provider recorded on the entry.
     * - A label for grouping and diagnostics, not a permission boundary. An empty provider never matches removal.
     *
     * @param provider Contributor id, or empty for none.
     */
    void setProvider(const String& provider);

    /**
     * @brief Returns the contributor id of the item.
     *
     * @return The provider, or an empty string when none was set.
     */
    String provider() const;

    /**
     * @brief Installs one content control into the item's container.
     *
     * @details
     * - The content widget is reparented into the item's container and vertically centred inside it, so the container
     *   takes the content's size hint (the status bar supplies spacing between cells and the end insets); the content
     *   wrapper's owns-native flag is cleared (the `BackstagePage::setBody()` body rule) and the installed widget is
     *   shown whenever the item container is shown. The content wrapper stays caller-owned and must outlive its
     *   installation.
     * - Installing a new content returns the previous native widget to its wrapper (hidden and unparented), so it can
     *   be installed elsewhere or deleted by its owner.
     * - Refused when @p content is null, the item itself, or wraps no native widget; the existing content stays.
     * - Installing the already-installed content is a successful no-op.
     * - A control must be installed in at most one item at a time; installing a control still held by another item is
     *   a caller contract violation (replace it in the previous item first).
     * - May be called before or after `StatusBar::addItem()`; the container updates in place.
     *
     * @param content Content control to show, or null to be refused.
     * @return true when @p content was installed or was already installed; false when refused.
     */
    bool setContent(Control* content);

    /**
     * @brief Returns the installed content control.
     *
     * @return The content control (borrowed; the caller owns it), or nullptr while none is installed.
     */
    Control* content() const;

  private:
    struct Impl;
    Impl*       dptr();
    const Impl* dptr() const;
};

VN_APPFWGUI_NS_END
