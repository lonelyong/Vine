#pragma once

#include <functional>
#include <vector>

#include <vine/appfw/CommandAvailability.hpp>

#include "Control.hpp"
#include "Gui.hpp"
#include "Icon.hpp"

VN_APPFWGUI_NS_BEGIN

class RibbonAction;

/**
 * @brief Ribbon button (wraps SARibbonToolButton).
 *
 * Supports text, icon, common impl method wrappers, and a drop-down list:
 * once a RibbonAction is added, a QMenu is built automatically and attached
 * to the button (InstantPopup).
 *
 * @note This header includes and exposes no Qt types (icons are bridged via
 * Icon). Drop-down ownership rules: after an item's QAction is added to the
 * menu it is owned by the menu (the item is set to not own its impl); call
 * removeDropDownItem() before deleting an item. Separators are inserted via
 * addSeparator() and are not counted by dropDownItemCount()/dropDownItemAt();
 * to remove items or separators by position, use
 * dropDownEntryCount()/removeDropDownEntryAt() (unified counting).
 */
class VN_APPFW_API RibbonButton : public Control {
    VN_OBJECT_META_DECL

  public:
    RibbonButton();
    ~RibbonButton() override;

  public:
    /**
     * @brief Sets the button text.
     */
    void setText(const String& t);
    /**
     * @brief Gets the button text.
     */
    String text() const;

    /**
     * @brief Sets the button icon (bridged via Icon, no Qt exposed).
     */
    void setIcon(const Icon& ic);
    /**
     * @brief Gets the button icon.
     */
    Icon icon() const;

    /**
     * @brief Sets whether the button is checkable (toggle state).
     */
    void setCheckable(bool on);

    /**
     * @brief Gets whether the button has a toggle state.
     *
     * @return true when the button is checkable.
     */
    bool isCheckable() const;

    /**
     * @brief Sets whether the button is checked (requires setCheckable(true) first).
     */
    void setChecked(bool on);

    /**
     * @brief Gets whether the button is currently checked.
     *
     * @return true when the checkable button is checked.
     */
    bool isChecked() const;
    /**
     * @brief Sets the button size: large / medium / small.
     *
     * @note Medium is expressed through the panel row proportion; the button
     * itself renders as a small button (SARibbon has only two levels).
     */
    void           setButtonSize(RibbonItemSize s);
    RibbonItemSize buttonSize() const;

    /**
     * @brief Sets the arrangement of icon and text (including icon-only).
     *
     * @note Large buttons are "icon on top, text below" by default; style()
     * mainly affects small buttons or special arrangements.
     */
    void              setStyle(RibbonButtonStyle s);
    RibbonButtonStyle style() const;
    /**
     * @brief Sets the large-button icon size (used with setButtonSize(Large)).
     */
    void setLargeIconSize(const Size& s);
    Size largeIconSize() const;
    /**
     * @brief Sets the small-button icon size.
     */
    void setSmallIconSize(const Size& s);
    Size smallIconSize() const;
    /**
     * @brief Whether this button's text auto-wraps (common for large buttons).
     *
     * @note Overridden by RibbonGroup::setWordWrap (panel-level batch); the
     * group-level setting affects only buttons that exist at that time, and
     * buttons added later do not inherit it.
     */
    void setWordWrap(bool on);
    bool wordWrap() const;
    /**
     * @brief Whether this button's text is shown to the right of the icon.
     *
     * @note Overridden by RibbonGroup::setIconRightText (panel-level batch).
     */
    void setIconRightText(bool on);
    bool iconRightText() const;

    /**
     * @brief Appends a drop-down item (builds a QMenu and attaches it to the button, InstantPopup).
     */
    void addDropDownItem(RibbonAction* item);
    /**
     * @brief Removes a drop-down item (returns its QAction ownership).
     */
    void removeDropDownItem(RibbonAction* item);
    /**
     * @brief Clears all drop-down items (including separators).
     */
    void clearDropDownItems();
    /**
     * @brief Inserts a separator at the end of the drop-down menu (not counted as an item).
     */
    void addSeparator();
    /**
     * @brief Number of drop-down items (excluding separators).
     */
    size_t dropDownItemCount() const;
    /**
     * @brief Gets the item by drop-down index (excludes separators; out of range returns nullptr).
     */
    RibbonAction* dropDownItemAt(size_t i) const;
    /**
     * @brief Total entry count (including separators), used with removeDropDownEntryAt.
     */
    size_t dropDownEntryCount() const;
    /**
     * @brief Removes by total entry index (items/separators counted uniformly, 0-based; out of range is ignored).
     */
    void removeDropDownEntryAt(size_t i);

    /**
     * @brief Binds a user custom data pointer (the framework does not manage its lifetime).
     */
    void  setData(void* dptr);
    void* data() const;

    /**
     * @brief Sets the command name executed when the button is clicked (empty = unbinds the button).
     *
     * @details
     * - A bound button is a view of the command: its enabled state follows the command manager (registration, the
     *   user's enabled flag, and whether the command's NeedsDocument/NeedsView prerequisite is met right now), and
     *   its tooltip follows the command description.
     * - The enabled state is DERIVED, so setEnabled() on a bound button lasts only until the next refresh. Disabling
     *   a command for good is CommandManager::setCommandEnabled().
     *
     * @param command Registered command (or alias) name, or empty for "not a command button".
     */
    void setCommand(const String& command);
    /**
     * @brief Gets the configured command name.
     */
    String command() const;

    /**
     * @brief Lets the caller answer the toggle state of a command button.
     *
     * @details
     * - Once a provider is set the button becomes checkable, and the provider is asked again whenever the button
     *   refreshes (the command state changed, a command finished, the current document changed).
     * - The provider belongs to the bound command: with no command set there is nothing to refresh, so it takes
     *   effect once setCommand() names one. Without a provider the binding leaves the toggle to the caller.
     *
     * @param provider "is this mode on now"; an empty function gives the toggle back to the caller.
     */
    void setCheckedProvider(std::function<bool()> provider);

    /**
     * @brief States how this button presents a refusal of the bound command: greyed, hidden, or left to its owner.
     *
     * @details
     * - The refusal itself is the command's own declaration (`CommandRequirements::document_types` and the rest); this
     *   button only says how much room the answer deserves, so a command that learns to accept another document type
     *   needs no edit here.
     * - `Disable` (the default) keeps the button greyed with the refusal appended to its tooltip.
     * - `Hide` takes the button off its surface for a refusal about which document is open (none, or another type), and
     *   keeps it greyed for every refusal the current moment can remove - see `CommandRefusalPolicy`.
     * - `Ignore` leaves the button as its owner set it; the owner then owns the divergence from dispatch.
     * - A button that is not bound to a command is untouched either way: with no command there is nothing to refuse.
     *
     * @param policy How a refusal is presented; `CommandRefusalPolicy::Disable` by default.
     */
    void setRefusalPolicy(CommandRefusalPolicy policy);

  public:
    /// Triggered when the button is clicked.
    Event<RibbonButton, EventArgs> clicked;

  private:
    /// A group follows whether this button is on its surface, so an empty group can hide itself (`RibbonGroup`).
    friend class RibbonGroup;

    /// Whether the binding's last answer leaves the button shown.
    bool shownByBinding() const;

    /// Called after every refresh that changed the shown state; `RibbonGroup` installs it.
    void setShownHook(std::function<void()> hook);

    void rebuildMenu();

    struct Impl;
    Impl*       dptr();
    const Impl* dptr() const;
};

VN_APPFWGUI_NS_END
