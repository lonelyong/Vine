#pragma once

#include <span>
#include <vector>

#include <vine/Signal.hpp>
#include <vine/appfw/appfw_global.hpp>

#include "Gui.hpp"
#include "RibbonButton.hpp"

VN_APPFWGUI_NS_BEGIN

class DockPanel;
class RibbonGroup;

/**
 * @brief One ribbon toggle per dock panel: checked while the panel is on screen, clicked to hide or bring it back.
 *
 * @details
 * - THIS IS THE SURFACE A HIDDEN PANEL NEEDS. Closing a panel hides it (`DockPanel::onClosing()`), so a window that
 *   starts with its panels hidden - or lets the user close one - owes the user a way back. The toggle is that way.
 * - The rule is the PANEL's, not this object's: checked means the panel is on screen, and a click is
 *   `DockPanel::toggleOnScreen()` - collapse when showing, expand when collapsed, unpin when auto-hidden. A menu
 *   item or a shortcut that shows a panel calls the same function, so the three answers cannot be stated twice.
 * - The buttons follow the panes both ways: a panel hidden by its own close button unchecks its toggle, because the
 *   object subscribes to `DockPanel::on_screen_changed` instead of polling, and that subscription is the one owner of
 *   the check state.
 * - The group and its buttons belong to the ribbon (and so to the window); this object only adds them and keeps the
 *   subscriptions. It must outlive them, which is the window's lifetime for a plugin that keeps it as a member, or the
 *   product's ribbon state otherwise.
 *
 * @note The panel's title is the button's label and its icon the button's picture: a panel that renames itself after
 *   this call does not rename its button, and a panel without an icon leaves the button without one (no default is
 *   invented where the panel states nothing).
 *
 * @warning The panels must outlive this object, and one must not be destroyed while its toggle exists
 *   (`DockPanelManager::removePanel()` on a panel offered here leaves the button naming a dead panel). Remove the
 *   panel only after the group - and with it the button - is gone.
 */
class VN_APPFW_API DockPanelToggles final {

  public:
    /**
     * @brief Appends one toggle per panel to the group, in the order given.
     *
     * @details
     * - A null entry is skipped, and a panel without a title gets an empty label rather than a generated one: the label
     *   is display text, and inventing one would put a second name on the panel.
     * - The group takes the buttons over (the same ownership rule as `RibbonGroup::addButton()`), so a group that is
     *   never added to a tab still owns and destroys them.
     *
     * @param group  Group that receives the buttons.
     * @param panels Panels to offer, in ribbon order; borrowed, and expected to outlive this object.
     */
    DockPanelToggles(RibbonGroup& group, std::span<DockPanel* const> panels);

    /**
     * @brief Cancels the subscriptions; the buttons and panels stay as they are.
     */
    ~DockPanelToggles();

    DockPanelToggles(const DockPanelToggles&)            = delete;
    DockPanelToggles& operator=(const DockPanelToggles&) = delete;

  public:
    /**
     * @brief The buttons this object created, in the order of the panels (borrowed).
     *
     * @return The created buttons; empty when every panel passed was nullptr.
     */
    std::span<RibbonButton* const> buttons() const;

  private:
    std::vector<RibbonButton*> buttons_;
    std::vector<Connection>    on_screen_;
};

VN_APPFWGUI_NS_END
