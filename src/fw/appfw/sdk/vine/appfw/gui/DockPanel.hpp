#pragma once

#include <cstdint>

#include <vine/raw_ptr.hpp>

#include "Control.hpp"
#include "Gui.hpp"

class DockingPaneContainer; // the docking library's pane: this wrapper belongs to it, never the other way round

VN_APPFWGUI_NS_BEGIN

class DockPanelManager; // forward-declare for friend access

/**
 * @brief What a panel is doing right now, in the panel's own words.
 *
 * @details
 * - One value per presence the window can offer. The docking library names its states for itself; a caller of this SDK
 *   reads the panel's, so `Hidden` is spelled `Collapsed` (what the panel still has) and an unregistered wrapper is a
 *   state rather than "undefined".
 * - The underlying type is stated because a value may cross a seam; it is not the implementation's to pick.
 */
enum class DockPanelState : std::uint8_t
{
    Detached,  ///< Built, not registered with a manager yet: a handle with no pane.
    Collapsed, ///< Out of the dock tree; identity, content and side kept, `restore()` brings it back.
    Docked,    ///< In the window, a splitter of its own.
    Tabbed,    ///< A page in the tab group its side holds.
    Floating,  ///< A window of its own.
    Pinned     ///< An auto-hide strip button on its side's edge.
};

/**
 * @brief One dockable panel: the handle a product holds for a pane the window owns.
 *
 * @details
 * - The wrapper is detached until `DockPanelManager` registers it: the pane (and its window) belongs to the docking
 * library, and the wrapper dies with it.
 * - A panel is a PLACE, not a window: it can be collapsed (hidden while keeping its identity, content and side),
 *   auto-hidden (pinned to an edge strip) or floating, and `restore()` brings a collapsed one back into the tab group
 *   of the side it came from. `state()` names that presence once; the `isX()` queries are its cases.
 * - The close button on the pane HIDES the panel (see `onClosing()`); `DockPanelManager::removeDockPanel()` is the one
 *   path that destroys it.
 */
class VN_APPFW_API DockPanel : public Control {
    VN_OBJECT_META_DECL

    friend class DockPanelManager;

  public:
    DockPanel();
    virtual ~DockPanel();

    void         setFeatures(DockFeatures f);
    DockFeatures features() const;

    /**
     * @brief Renames the panel's label.
     *
     * @details
     * - The label is the pane's title AND `UIElement::name()`: a panel has one name, so this sets both, and
     *   `setName()` forwards here instead of letting a caller set a second name nothing displays.
     * - The tab strip and the title widget belong to the library, so the new text is pushed into the pane as well.
     *
     * @param t New label.
     */
    void   setTitle(const String& t);
    String title() const;
    /**
     * @brief Renames the panel: the inherited spelling of `setTitle()`.
     *
     * @param n New label.
     */
    void setName(const String& n) override;

    /**
     * @brief Sets the panel's identity before it is registered with a DockPanelManager.
     *
     * @details
     * - The id is what `DockPanelManager::findById()` answers and what a saved layout would key on, so it is claimed
     *   once: `addDockPanel()` refuses a duplicate and, after registration, a different value here is refused (logged)
     *   instead of silently splitting the identity from the key.
     * - An empty id is filled with a generated one by the manager at registration.
     *
     * @param i Identity to claim; ignored (with a warning) once the panel is registered and the value differs.
     */
    void   setId(const String& i);
    String id() const;

    /**
     * @brief Replaces the pane content.
     *
     * @param c Content to show, or nullptr to keep the current one.
     *
     * @note Ownership: the pane owns the widget it shows. The previous content's
     *       impl is deleted here (that is what the docking library expects when the
     *       client is swapped), so a caller that keeps the old UIElement must not own
     *       its impl. The pane's own destrutor takes the current content with it.
     */
    void               setContent(UIElement* c);
    raw_ptr<UIElement> content() const;

    /**
     * @brief The panel's presence, stated once: every `isX()` below answers one case of it.
     *
     * @details
     * - This is the panel's vocabulary, not the docking library's: what lives in a tab group is `Tabbed`, what was
     *   closed is `Collapsed`, and a wrapper no manager has registered is `Detached`.
     *
     * @return The state right now.
     */
    DockPanelState state() const;

    /**
     * @brief Answers one case of `state()`: where the panel is right now.
     *
     * @details
     * - `isDocked()` - a splitter of its own in the window; `isTabbed()` - a page of its side's tab group;
     *   `isCollapsed()` - closed, keeping identity, content and side; `isPinned()` - represented by an auto-hide
     *   strip button; `isFloating()` - a window of its own.
     *
     * @return true when the panel is in the state the name asks for.
     */
    bool isDocked() const;
    bool isTabbed() const;
    bool isCollapsed() const;
    bool isPinned() const;
    bool isFloating() const;

    /**
     * @brief Reports whether the pane is part of the visible layout right now: docked, tabbed or floating.
     *
     * @details
     * - This is the pane's state, not the widget's visibility (`Control::isVisible()`): a tab child's container is
     *   hidden while its page is on screen, so the widget cannot answer this question.
     * - Collapsed and pinned are not on screen: a pinned pane is represented by its strip button, and the pane itself
     *   is popped out on demand.
     *
     * @return true when the pane occupies space in the window (or is a floating window of its own).
     */
    bool isOnScreen() const;

    /**
     * @brief The side the pane occupies, or - while it is collapsed or auto-hidden - the side it returns to.
     *
     * @details
     * - In the window the live tree answers (`Docked` and `Tabbed` alike: a tab child occupies its group's side), so a
     *   pane the user dragged to another side answers where it IS.
     * - Out of the tree the panel answers the side it was on when it left (`collapse()`, `pin()`, `setFloating(true)`
     *   record it), which is where `restore()` will put it.
     *
     * @note Floating answers None: a floating pane has a position, not a side. Use isOnScreen() to ask whether the pane
     *   is part of the visible layout.
     *
     * @return The side, or None before the pane was ever docked.
     */
    DockAreas dockArea() const;

    /**
     * @brief Floats or docks the pane.
     *
     * Floating detaches the pane from the dock tree (the space goes back to the
     * remaining panes) and keeps its on-screen position; docking back returns it to
     * the area it was in when it was floated.
     *
     * @param floating true to float, false to dock back.
     */
    void setFloating(bool floating);
    /**
     * @brief Turns a docked pane into an auto-hide strip button on its side's edge.
     *
     * @note Only a docked pane can be pinned: the strip button is created from the splitter the pane leaves, so a tab
     *   child (which lives in its group's stack) and a collapsed pane have none to leave. The call does nothing for
     *   them.
     */
    void pin();
    /**
     * @brief Restores a pinned pane into the dock tree.
     *
     * @note A no-op unless the pane is pinned.
     */
    void unpin();
    /**
     * @brief Hides the pane and gives its space back (real collapse).
     *
     * @details
     * - THIS IS WHAT CLOSING A PANEL DOES (see `onClosing()`): the pane keeps its identity, its content and the side it
     *   came from, and `restore()` brings it back there. Nothing is destroyed, so a product can offer a toggle for it.
     * - The side is remembered, so a collapsed pane docks back into the tab group its siblings form on that side.
     */
    void collapse();
    /**
     * @brief Docks a collapsed pane back into the tab group of its remembered side, and shows it.
     *
     * @note A no-op unless the pane is collapsed. When nothing else is docked on that side it docks there alone.
     */
    void restore();
    /**
     * @brief Flips the panel between on screen and collapsed, the one rule a surface toggling it follows.
     *
     * @details
     * - On screen, it collapses; collapsed, it restores; pinned (auto-hidden), it unpins - the strip button already
     *   represents it, so "show" means undoing the auto-hide rather than docking a second time.
     * - This is the panel's own command, not a ribbon's: a menu item, a keyboard shortcut and a checkbox all mean the
     *   same three answers, so they call one function (`DockPanelToggles` is the ribbon that does).
     *
     * @note It never asks `onClosing()`: hiding is not a close request, and a toggle must not raise a save prompt.
     */
    void toggleVisibility();

    /**
     * @brief Fired whenever isOnScreen() may have changed (collapse, restore, pin, unpin, float, close).
     *
     * @details
     * - A surface that shows a pane's state - a View toggle - follows this event instead of polling.
     * - Dragging a pane to another place in the dock tree changes no state this wrapper owns, so it fires nothing.
     */
    Event<DockPanel, EventArgs> visibilityChanged;

  protected:
    /**
     * @brief Override to intercept a close REQUEST. Return false to veto.
     *
     * @details
     * - A request is the pane's own close button, and `DockPanelManager::removeDockPanel()` asks the same question
     *   before it destroys a panel. The framework's own commands - `collapse()`, `setFloating()`, `pin()`,
     *   `toggleVisibility()` - never ask, so a save prompt here is not raised when a toggle hides the panel or when a
     *   tab is dragged out into a floating window.
     * - Returning true does not destroy the pane: the close button COLLAPSES it, so the panel can be restored.
     *   `DockPanelManager::removeDockPanel()` is the one path that destroys a panel.
     * - A vetoed close leaves the pane exactly as it was.
     *
     * @return true to let the close hide the panel; false to veto it.
     */
    virtual bool onClosing();

  private:
    void attach(DockingPaneContainer* container); // only DockPanelManager may call
    void rememberSide();
    void announceVisibility();

    /**
     * @brief The close request handler installed on the pane; uninstalled while a command drives the library.
     *
     * @details
     * - The library asks this hook on two paths: the title button, and the tab group taking a member out. A command of
     *   ours can reach the second one (`collapse()`, and `floatPane()` on a tab child), which would run `onClosing()`
     *   for something that is not a close. The rule is therefore "a command is not a request": the commands mute this
     *   hook for their duration instead of flagging the re-entry.
     *
     * @param container Pane whose request arrived.
     * @return true when the library may close the pane itself, false when the panel already served the request.
     */
    static bool handleCloseRequest(DockingPaneContainer* container);

    struct Impl;
    Impl*       dptr();
    const Impl* dptr() const;
};

VN_APPFWGUI_NS_END
