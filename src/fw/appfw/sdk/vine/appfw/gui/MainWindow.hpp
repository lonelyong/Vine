#pragma once

#include <vector>

#include <vine/raw_ptr.hpp>

#include "Gui.hpp"
#include "Window.hpp"

VN_APPFWGUI_NS_BEGIN

class RibbonBar;
class StatusBar;
class DockPanelManager;
class CentralDocumentHost;
class Backstage;

class VN_APPFW_API MainWindow : public Window {
    VN_OBJECT_META_DECL

    friend class RibbonBar;
    friend class StatusBar;

  public:
    MainWindow();
    ~MainWindow() override;

  public:
    /**
     * @brief Returns the currently shown main window, or nullptr if none.
     *
     * @return The main window instance.
     */
    static MainWindow* current();

  public:
    raw_ptr<RibbonBar>        ribbonBar() const;
    raw_ptr<StatusBar>        statusBar() const;
    raw_ptr<DockPanelManager> dockPanelManager() const;

    /**
     * @brief Returns the document host this window's central area shows, or nullptr when that area is not one.
     *
     * @details
     * - The window owns the docking layout, and the host installs itself into that layout's central slot; this is
     *   therefore the way to reach THAT host from the window, without reproducing the layout walk (docks -> central
     *   slot -> cast) at every call site.
     * - It answers the CONTAINER, not a view: which view is on screen, and which view shows a given document, stay
     *   the host's answers (`currentView()` / `findView()`); a command takes its target from
     *   `gui::resolveCommandTarget()` instead, because that answer has to belong to one execution rather than to the
     *   window (see `ADR-2026-10-24-command-target-no-window-query.md`).
     * - A panel or a status surface that follows the current document is the non-command consumer this accessor
     *   exists for; before it, each product walked the layout itself and the same three lines existed twice.
     *
     * @return The host, borrowed (it outlives this window); nullptr when no dock manager exists, when the central
     *         slot holds something else, or while the host has not taken that slot yet - it leaves the shell's own
     *         central content alone until the first document is presented (`CentralDocumentHost` contract 2).
     */
    raw_ptr<CentralDocumentHost> centralDocumentHost() const;

    /**
     * @brief Installs the Backstage the application button opens and takes ownership of it.
     *
     * @details
     * - A previous Backstage is destroyed after the ribbon stops pointing at it.
     * - While a Backstage is installed, the application button's menu is detached
     *   (see RibbonBar::setBackstage()); nullptr restores the menu mode.
     *
     * @param backstage Backstage to own, or nullptr to remove the current one.
     */
    void setBackstage(Backstage* backstage);

    /**
     * @brief Returns the installed Backstage.
     *
     * @return The owned Backstage, or nullptr when none is installed.
     */
    Backstage* backstage() const;

    // "Which 3D area?" is NOT answered here any more: a command reads it from its execution target
    // (gui::resolveCommandTarget() at dispatch, see CommandTarget.hpp), which keeps the answer per execution instead
    // of per window. The window keeps only what it OWNS - the host it installed, whose views that host answers for.

  private:
    struct Impl;
    Impl*       dptr();
    const Impl* dptr() const;
};

VN_APPFWGUI_NS_END
