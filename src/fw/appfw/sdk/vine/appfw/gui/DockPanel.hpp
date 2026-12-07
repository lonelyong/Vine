#pragma once

#include <vine/raw_ptr.hpp>

#include "Control.hpp"
#include "Gui.hpp"

VN_APPFWGUI_NS_BEGIN

class DockPanelManager; // forward-declare for friend access

/**
 * @brief One dockable panel: the handle a product holds for a pane the window owns.
 *
 * @details
 * - The wrapper is detached until `DockPanelManager` registers it: the pane (and its window) belongs to the docking
 * library, and the wrapper dies with it.
 * - A panel is a PLACE, not a window: it can be collapsed (hidden while keeping its identity, content and side),
 *   auto-hidden (pinned to an edge strip) or floating, and `restore()` brings a collapsed one back into the tab group
 *   of the side it came from.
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

    void   setTitle(const String& t);
    String title() const;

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

    // State queries
    bool      isFloating() const;
    bool      isPinned() const;
    bool      isCollapsed() const;
    bool      isTabbed() const;
    /**
     * @brief The side the pane occupies, or - while it is collapsed or auto-hidden - the side it returns to.
     *
     * @note Floating answers None: a floating pane has a position, not a side. Use isOnScreen() to ask whether the pane
     *   is part of the visible layout.
     *
     * @return The side, or None before the pane was ever docked.
     */
    DockAreas dockArea() const;

    /**
     * @brief Reports whether the pane is part of the visible layout right now: docked, tabbed or floating.
     *
     * @details
     * - This is the pane's state, not the widget's visibility (`Control::isVisible()`): a tab child's container is
     *   hidden while its page is on screen, so the widget cannot answer this question.
     * - A collapsed pane and an auto-hidden (pinned) one are not on screen. Pinned is deliberately excluded: the strip
     *   button that represents it is what the user sees, and the pane itself is popped out on demand.
     *
     * @return true when the pane occupies space in the window (or is a floating window of its own).
     */
    bool isOnScreen() const;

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
     * @brief Turns the pane into an auto-hide strip button (real pin).
     */
    void pin();
    /**
     * @brief Restores a pinned pane into the dock tree.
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
     * @brief Fired whenever isOnScreen() may have changed (collapse, restore, pin, unpin, float, close).
     *
     * @details
     * - A surface that shows a pane's state - a View toggle - follows this event instead of polling.
     * - Dragging a pane to another place in the dock tree changes no state this wrapper owns, so it fires nothing.
     */
    Event<DockPanel, EventArgs> visibilityChanged;

  protected:
    /**
     * @brief Override to intercept close. Return false to veto.
     *
     * @details
     * - Returning true (the default) does not destroy the pane: the close button COLLAPSES it, so the panel can be
     *   restored. `DockPanelManager::removeDockPanel()` is the one path that destroys a panel.
     * - A vetoed close leaves the pane exactly as it was.
     *
     * @return true to let the close hide the panel; false to veto it.
     */
    virtual bool onClosing();

  private:
    void attach(UIObject* container); // only DockPanelManager may call
    void announceVisibility();

    struct Impl;
    Impl*       dptr();
    const Impl* dptr() const;
};

VN_APPFWGUI_NS_END
