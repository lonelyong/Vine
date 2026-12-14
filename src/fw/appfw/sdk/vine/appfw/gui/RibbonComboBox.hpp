#pragma once

#include <vine/Events.hpp>
#include <vine/String.hpp>

#include "Control.hpp"
#include "Gui.hpp"
#include "Icon.hpp"

VN_APPFWGUI_NS_BEGIN

/**
 * @brief Ribbon combo box (wraps `QComboBox`): a compact "pick one of N" entry for a ribbon group.
 *
 * @details
 * - SARibbon has NO combo-box class of its own: `SARibbonPanel` accepts any widget through `addWidget()` and the
 *   upstream demos put a plain `QComboBox` there. This wrapper is that widget with the framework's shape - a
 *   `Control`, a Qt-free header and a framework event - so a product never includes Qt to put a picker in a group
 *   (`RibbonGroup::addComboBox`).
 * - The alternatives in SARibbon model other things: `SARibbonGallery` is a popup grid of actions (a menu, not a
 *   value), and `SARibbonParamGrid` is a stack of labelled rows (a parameter form). A compact current-value picker is
 *   a combo box.
 * - AN ITEM IS A LABEL, AN OPTIONAL ICON AND A STABLE ID. The label is presentation (translated, may change); the
 *   icon is presentation too, and either may be omitted; the id is what the caller reads back, so a consumer does not
 *   depend on the item order, on a title or on an icon. `findId()` resolves an id to its index.
 * - `selection_changed` STATES A USER CHOICE (click or keyboard). `addItem()`, `clearItems()` and `setCurrentIndex()`
 *   are the PROGRAMMATIC writes and never raise it, so a control that mirrors some state into the combo cannot feed
 *   its own change back as if the user had picked it.
 *
 * @note The combo is a VALUE control, not a command: it carries no command name and runs nothing on selection. A
 *       host that wants a pick to run a command connects `selection_changed` and calls the command itself.
 */
class VN_APPFW_API RibbonComboBox : public Control {
    VN_OBJECT_META_DECL

  public:
    /** @brief Creates an empty combo box. */
    RibbonComboBox();

    /** @brief Destroys the combo box. */
    ~RibbonComboBox() override;

  public:
    /**
     * @brief Appends one entry without an icon.
     *
     * @details
     * - Appending never changes the current selection as a USER choice: an empty combo keeps index -1 silently,
     *   and a non-empty one keeps its selection.
     *
     * @param text Entry label; already translated.
     * @param id   Stable identity the caller reads back through currentId()/findId(); may be empty.
     */
    void addItem(const String& text, const String& id = String());

    /**
     * @brief Appends one entry with an icon.
     *
     * @details
     * - The icon is the entry's presentation, like the label: an icon resource path (or an existing `QIcon` through
     *   `Icon`) is drawn in the list and beside the selected entry, and a null icon leaves the entry text-only.
     * - The selection rule matches the icon-less overload: appending is not a user choice.
     *
     * @param icon Entry icon; a null icon leaves the entry text-only.
     * @param text Entry label; already translated.
     * @param id   Stable identity the caller reads back through currentId()/findId(); may be empty.
     */
    void addItem(const Icon& icon, const String& text, const String& id = String());

    /** @brief Removes every entry (and sets the current index to -1) without raising `selection_changed`. */
    void clearItems();

    /**
     * @brief Number of entries.
     *
     * @return The number of entries in the combo.
     */
    int itemCount() const;

    /**
     * @brief Label of one entry.
     *
     * @param index Entry index.
     * @return The label, or an empty string when @p index is out of range.
     */
    String itemText(int index) const;

    /**
     * @brief Icon of one entry.
     *
     * @param index Entry index.
     * @return The entry's icon; a null icon when the entry has none or @p index is out of range.
     */
    Icon itemIcon(int index) const;

    /**
     * @brief Stable id of one entry.
     *
     * @param index Entry index.
     * @return The id, or an empty string when the entry has none or @p index is out of range.
     */
    String itemId(int index) const;

    /**
     * @brief Index of the entry carrying @p id.
     *
     * @param id Stable id to look up.
     * @return The entry index, or -1 when no entry carries it.
     */
    int findId(const String& id) const;

    /**
     * @brief Index of the selected entry, or -1 when none is selected.
     *
     * @return The selected index, or -1.
     */
    int currentIndex() const;

    /**
     * @brief Selects an entry programmatically.
     *
     * @details
     * - This is the MIRROR write: it does not raise `selection_changed` (see the class note), so a control that shows
     *   external state can update itself without reporting a user choice back to the state's owner.
     *
     * @param index Entry index; -1 clears the selection, and an out-of-range value behaves like -1.
     */
    void setCurrentIndex(int index);

    /**
     * @brief Stable id of the selected entry, or an empty string when none is selected or it has no id.
     *
     * @return The selected entry's id, or an empty string.
     */
    String currentId() const;

    /**
     * @brief Sets the widget's minimum width in pixels.
     *
     * @param px Minimum width in pixels.
     */
    void setMinimumWidth(int px);

    /**
     * @brief Gets the widget's minimum width in pixels.
     *
     * @return The minimum width in pixels.
     */
    int minimumWidth() const;

  public:
    /// A user selection (click or keyboard); programmatic writes never raise it (see the class note).
    Event<RibbonComboBox, EventArgs> selection_changed;

  private:
    struct Impl;
    Impl* dptr();
};

VN_APPFWGUI_NS_END
