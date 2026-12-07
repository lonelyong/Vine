#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <memory>
#include <vector>

#include <vine/String.hpp>
#include <vine/raw_ptr.hpp>

#include "Gui.hpp"

VN_APPFWGUI_NS_BEGIN

class DockPanel;
class MainWindow;
class UIElement;

/**
 * @brief Manages the lifecycle and organization of DockPanel instances.
 *
 * Owns an internal DockingPaneManager and provides factory methods to create dock panels; every panel it accepts is
 * managed (and owned) until removeDockPanel(), or until the window dies.
 */
class VN_APPFW_API DockPanelManager final {

  public:
    DockPanelManager();
    ~DockPanelManager();

    /**
     * @brief Sets the window the panes dock into; every add and remove needs it.
     *
     * @details
     * - `MainWindow` calls it once in its constructor. Without it, `addDockPanel()` refuses: a pane created on a
     *   manager with no window would never be shown.
     * - A window element whose `impl()` is not a `QWidget` is refused with a warning.
     *
     * @param wnd Window element; nullptr or a non-widget is refused.
     */
    void setWindow(UIElement* wnd);

    /** Set the central working-area widget (replaces the default placeholder) */
    void setCentralWidget(UIElement* widget);

    /** Get the element currently installed as the central widget, or nullptr when none was set. */
    raw_ptr<UIElement> centralWidget() const;

    /** Get the root widget to embed in a window's central area */
    raw_ptr<UIElement> root() const;

    /**
     * @brief Creates and docks a panel with an explicit identity.
     *
     * @details
     * - The id is claimed here: a duplicate among the managed panels, or a malformed area, is refused and the new
     *   wrapper is deleted before returning nullptr.
     * - Ownership: the manager owns the returned panel until `removeDockPanel()`; the caller never deletes it.
     *
     * @param id      Panel identity, non-empty and unique among the managed panels.
     * @param title   Pane title.
     * @param content Content element, or nullptr for an empty panel.
     * @param area    Exactly one side; `None` and a multi-side value are refused.
     * @return The managed panel, or nullptr when the id, the area or the window precondition is refused.
     */
    DockPanel* createDockPanel(const String& id, const String& title, UIElement* content, DockAreas area);

    /**
     * @brief Creates and docks a panel with a generated identity.
     *
     * @details An anonymous panel is fine for a test or a transient surface; use the id overload when the panel is
     * looked up later. Ownership and the area rule are those of the id overload.
     *
     * @param title   Pane title.
     * @param content Content element, or nullptr for an empty panel.
     * @param area    Exactly one side.
     * @return The managed panel, or nullptr when refused.
     */
    DockPanel* createDockPanel(const String& title, UIElement* content, DockAreas area);

    /**
     * @brief Creates and docks an empty panel with a generated identity.
     *
     * @param title Pane title.
     * @param area  Exactly one side.
     * @return The managed panel, or nullptr when refused.
     */
    DockPanel* createDockPanel(const String& title, DockAreas area);

    /**
     * @brief Registers a panel the caller built, and docks it.
     *
     * @details
     * - Ownership moves to the manager on success: it deletes the wrapper on `removeDockPanel()` and keeps it for the
     *   window's lifetime otherwise. A caller must not delete it afterwards.
     * - Refused (false, the panel stays the caller's) when no window was set, the area is not exactly one side, or
     *   another managed panel already carries that id.
     * - An empty id receives a generated one here, so every managed panel has an identity from this call on.
     *
     * @param panel Panel to register; nullptr is refused.
     * @param area  Exactly one side.
     * @return true when this call took the panel into the managed set.
     */
    bool addDockPanel(DockPanel* panel, DockAreas area);

    /**
     * @brief Removes a dock panel and deletes its wrapper.
     *
     * @details
     * - THIS IS THE ONE PATH THAT DESTROYS A PANEL: closing one hides it (`DockPanel::collapse()`), removing one
     *   destroys it.
     * - `DockPanel::onClosing()` is asked first, once, whatever the panel's state; a veto leaves the panel and its pane
     *   exactly as they were. The manager asks rather than relying on the library's close, which asks that hook only for
     *   a tab member.
     * - Otherwise the pane is closed, the library takes over the container (and the content inside it), the wrapper is
     *   deleted, and every pointer returned earlier by panels()/findById()/findByTitle() is invalid.
     *
     * @param panel Panel to remove; nullptr is ignored.
     */
    void removeDockPanel(DockPanel* panel);

    /** Find a DockPanel by its unique id; nullptr when no managed panel carries it. */
    DockPanel* findById(const String& id) const;

    /**
     * @brief Finds the first managed panel whose title equals the text.
     *
     * @note The title is display text, not an identity: it is localized and two panels may share it. Prefer
     *       `findById()` to address a panel.
     *
     * @param title Text to match.
     * @return The first match, or nullptr.
     */
    DockPanel* findByTitle(const String& title) const;

    /** Number of managed panels, including a collapsed or closed one; not a visibility count. */
    int count() const;

    /**
     * @brief Managed panels in creation order; a collapsed or closed pane stays registered. Borrowed pointers.
     *
     * @note The set is derived, not kept: it is the docking library's live panes associated with their wrappers. A pane
     *       destroyed with its window takes its entry with it - the wrapper destroys itself in that same moment - so
     *       that path has no unregister call to make. removeDockPanel() is the path for a pane that stays alive: it
     *       clears the association before deleting the wrapper. Deleting a managed wrapper directly is not an
     *       alternative - the wrapper owns its container, so its destructor takes the pane with it.
     */
    std::vector<DockPanel*> panels() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

VN_APPFWGUI_NS_END
