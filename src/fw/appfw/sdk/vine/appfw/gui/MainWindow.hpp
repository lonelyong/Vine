#pragma once

#include <vector>

#include <vine/Ptr.hpp>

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
    friend class CentralDocumentHost;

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
    rptr<RibbonBar>        ribbonBar() const;
    rptr<StatusBar>        statusBar() const;
    rptr<DockPanelManager> dockPanelManager() const;

    /**
     * @brief Sets the title of the document this window presents, or clears it.
     *
     * @details
     * - The window title is the application name when no document title is set, and `<document title> — <application
     *   name>` when one is. The application name is `Application::appInfo().name`, the same fact the about content
     *   reads (`appfw-app-info.md` 2.4).
     * - The framework's default document host calls this from `DocumentManager::current()` on `current_changed` and
     *   `saved_as`, so opening, switching and closing a document keep the title in step without product code
     *   (`appfw-document-model.md` 2.14).
     * - A custom host that presents documents sets it from the document it shows; an empty title restores the
     *   application name.
     *
     * @param title Document title to show; empty restores the application title.
     */
    void setDocumentTitle(const String& title);

    /**
     * @brief Returns the document title this window presents.
     *
     * @return The title set by setDocumentTitle(); empty when no document title is set.
     */
    String documentTitle() const;

    /**
     * @brief Returns the document host this window presents its documents in, or nullptr before one has installed.
     *
     * @details
     * - A HOST ADOPTS ITS WINDOW ONCE: `CentralDocumentHost` calls this window's `adoptDocumentHost()` when it installs
     *   into the central slot, so the answer is the host's own statement rather than a walk of the docking layout
     *   (docks -> central slot -> cast) repeated at every call site (`G1`, `G12`).
     * - It answers the CONTAINER, not a view: which view is on screen, and which view shows a given document, stay
     *   the host's answers (`currentView()` / `findView()`); a command takes its target from
     *   `gui::resolveCommandTarget()` instead, because that answer has to belong to one execution rather than to the
     *   window (see `ADR-2026-10-24-command-target-no-window-query.md`).
     * - A panel or a status surface that follows the current document is the non-command consumer this accessor
     *   exists for; before it, each product walked the layout itself and the same three lines existed twice.
     *
     * @return The host, borrowed (it outlives this window); nullptr while no host has taken the central slot yet - it
     *         leaves the shell's own central content alone until the first document is presented
     *         (`CentralDocumentHost` contract 2).
     */
    rptr<CentralDocumentHost> centralDocumentHost() const;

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
    /**
     * @brief Records the host that installed itself into this window's central area.
     *
     * @details
     * - Called by `CentralDocumentHost` when it takes the central slot, and with nullptr when it is destroyed; a
     *   product never calls it. Adoption is one-way for the window's lifetime: the host fills the central slot once and
     *   is not replaced (`CentralDocumentHost` contract 1).
     *
     * @param host Host that now presents this window's documents, or nullptr when it is going away.
     */
    void adoptDocumentHost(CentralDocumentHost* host);

    struct Impl;
    Impl*       dptr();
    const Impl* dptr() const;
};

VN_APPFWGUI_NS_END
