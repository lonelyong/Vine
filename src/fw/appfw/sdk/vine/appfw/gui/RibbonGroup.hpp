#pragma once

#include <vine/appfw/CommandAvailability.hpp>
#include <vine/raw_ptr.hpp>

#include "Control.hpp"
#include "Gui.hpp"

VN_APPFWGUI_NS_BEGIN

class RibbonButton;
class RibbonAction;
class RibbonComboBox;
class Control;

/**
 * @brief Ribbon group (wraps SARibbonPanel): a container for a set of
 * buttons/controls.
 *
 * Supports a title, adding/removing buttons, separators, layout modes
 * (three-row/two-row/single-row), panel-level batch icon sizes and styles,
 * and a top-right option button.
 *
 * @note This header includes and exposes no Qt types. Panel-level global
 * properties such as title height and spacing are managed uniformly by
 * SARibbonBar and are not wrapped here.
 */
class VN_APPFW_API RibbonGroup : public Control {
    VN_OBJECT_META_DECL

  public:
    RibbonGroup();
    virtual ~RibbonGroup();

  public:
    /**
     * @brief Sets the group title.
     */
    void setTitle(const String& t);
    /**
     * @brief Gets the group title.
     */
    String title() const;

    /**
     * @brief Sets the stable id used for lookups and placement anchors.
     *
     * @details
     * - The id is unique within the owning tab; set it before adding the group to a tab.
     * - An empty id means the group cannot be anchored to and is excluded from duplicate checks.
     *
     * @param id Group id, or empty for none.
     */
    void setId(const String& id);

    /**
     * @brief Returns the stable id of the group.
     *
     * @return The id, or an empty string when none was set.
     */
    String id() const;

  public:
    /**
     * @brief Adds a button (row proportion chosen automatically by button size: large occupies a full row / medium two rows / small one row).
     */
    void addButton(RibbonButton* b);
    /**
     * @brief Removes a button (detaches it from the panel; the underlying control is released later).
     */
    void removeButton(RibbonButton* b);
    /**
     * @brief Adds a generic control container (any native control; row proportion same as addButton).
     */
    void addControl(Control* w, RibbonItemSize size);
    /**
     * @brief Adds a ribbon combo box.
     *
     * @details
     * - It is `addControl()` with the combo's own default row proportion (`Medium`): a value picker wants a readable
     *   field, not the single row of a small button and not the whole panel height of a large one. A caller that wants
     *   another proportion calls `addControl()` itself.
     * - The group takes the widget over (the same ownership rule as `addControl()`).
     *
     * @param b    Combo box to add; must not be null.
     * @param size Row proportion; `Medium` by default.
     */
    void addComboBox(RibbonComboBox* b, RibbonItemSize size = RibbonItemSize::Medium);
    /**
     * @brief Removes a generic control container.
     */
    void removeControl(Control* w);
    /**
     * @brief Adds a separator between buttons.
     */
    void addSeparator();

    /**
     * @brief States how this group's button entries present a refusal (see `CommandRefusalPolicy`).
     *
     * @details
     * - The group-level spelling of `RibbonButton::setRefusalPolicy()`: a group states its subject once ("the link
     *   chain", "the workcell's objects") instead of marking each entry, and a button added later inherits the rule.
     * - `Disable` (the default) greys a refused entry with its reason; `Hide` takes away the entries of a refusal about
     *   which document is open (none, or another type), and the group's title band leaves with the last of them
     *   (`hasShownItems()`); `Ignore` leaves each button as its owner set it.
     * - The refusal is still the command's own declaration; the group declares no document-type table, so a command
     *   that learns to accept another type appears again with no edit.
     *
     * @param policy How a refusal is presented; `CommandRefusalPolicy::Disable` by default.
     */
    void setRefusalPolicy(CommandRefusalPolicy policy);

    /**
     * @brief Whether the group currently carries at least one shown item.
     *
     * @details
     * - A group that carries nothing shown is hidden, title band included: the band names a subject whose entries are
     *   not on the page, which is worse than not showing the subject.
     * - A group with no items at all (no button added, no control) is never hidden by this rule: an empty group is its
     *   builder's defect, not a document-type fact.
     *
     * @return true when at least one button or control of this group is on the page.
     */
    bool hasShownItems() const;

  public:
    /**
     * @brief Sets the panel layout mode: three rows / two rows / single row.
     *
     * @note When the panel is added to a RibbonBar, the BAR's default layout
     * mode overrides any previously set value.
     */
    void                  setLayoutMode(RibbonPanelLayoutMode m);
    RibbonPanelLayoutMode layoutMode() const;
    /**
     * @brief Sets whether the panel expands horizontally (for expandable controls such as Gallery).
     */
    void setExpanding(bool on);
    bool expanding() const;
    /**
     * @brief Sets whether the user may right-click to customize the panel.
     */
    void setCanCustomize(bool on);
    bool canCustomize() const;
    /**
     * @brief Panel-level large-button icon size (batch setting).
     */
    void setLargeIconSize(const Size& s);
    Size largeIconSize() const;
    /**
     * @brief Panel-level small-button icon size (batch setting).
     */
    void setSmallIconSize(const Size& s);
    Size smallIconSize() const;
    /**
     * @brief Panel-level batch setting: whether text is placed to the right of
     * the icon.
     *
     * Cascades to and overrides the iconRightText state of all buttons in the
     * panel.
     *
     * @note Applies only to RibbonButton inside the panel; plain controls
     * added via addControl are unaffected. This writes the same underlying
     * state as RibbonButton::setIconRightText: a group-level call overrides
     * button-level settings, after which per-button calls can fine-tune until
     * the next group-level call. Reading returns the panel-level flag (the
     * batch setting), not per-button fine-tuning results.
     */
    void setIconRightText(bool on);
    bool iconRightText() const;
    /**
     * @brief Panel-level batch setting: whether button text auto-wraps.
     *
     * @note Applies only to RibbonButton inside the panel; plain controls
     * added via addControl are unaffected. SARibbonPanel::setEnableWordWrap is
     * protected (for internal synchronization only), so here we iterate over
     * the buttons that **already exist** in the panel and set them one by one;
     * **buttons added later will not inherit** the setting. A group-level call
     * overrides button-level wordWrap; reading returns the current setting
     * (stored in Impl).
     */
    void setWordWrap(bool on);
    bool wordWrap() const;

  public:
    /**
     * @brief Sets the option button; pass nullptr to clear it.
     *
     * @note The panel does not own the QAction; when the passed item is
     * destroyed the button is cleared automatically.
     */
    void                  setOptionAction(RibbonAction* item);
    raw_ptr<RibbonAction> optionAction() const;

  private:
    /// Recomputes whether any item of this group is shown, and shows/hides the group to match.
    void updateShownItems();

    struct Impl;
    Impl*       dptr();
    const Impl* dptr() const;
};

VN_APPFWGUI_NS_END
