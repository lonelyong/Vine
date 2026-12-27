#pragma once

#include <vine/appfw/gui/Control.hpp>

#include <vine/Events.hpp>
#include <vine/Ptr.hpp>
#include <vine/String.hpp>

VN_APPFW_NS_BEGIN
class Document;
class DocumentManager;
VN_APPFW_NS_END

VN_APPFWGUI_NS_BEGIN

class DocumentView;
class DocumentViewRegistry;
class DockPanelManager;

/**
 * @brief Document event arguments carrying the host's newly synced current view.
 *
 * @details
 * - `view()` is the view the host's `currentView()` answers at the moment the event fires: borrowed, valid until its
 *   document closes, or nullptr when there is no current document or its type has no view.
 */
class VN_APPFW_API CurrentViewEventArgs : public EventArgs {
    VN_OBJECT_META_DECL;

  public:
    /**
     * @brief Wraps the synced current view.
     *
     * @param view Current view (borrowed), or nullptr for "no current view".
     */
    explicit CurrentViewEventArgs(rptr<DocumentView> view);

    /**
     * @brief Returns the current view carried by the event.
     *
     * @return The view, borrowed and valid while its document stays open; nullptr when there is no current view.
     */
    rptr<DocumentView> view() const;

  private:
    rptr<DocumentView> view_;
};

/**
 * @brief The central client area as "the current document is what the middle of the window shows" - the GUI host's
 *        default behaviour.
 *
 * The framework owns this, not every application: seeing the current document is what a document GUI does, and each
 * host writing its own version means each host getting the same things subtly wrong (which view, when to build it,
 * when to drop it, and what to say when there is nothing to show).
 *
 * THE FRAMEWORK'S DEFAULT DOCUMENT GUI, built by `GuiApplication` for a window with a docking area. THE TAB STRIP,
 * FLOATING AND THE MESSAGE PAGES ARE FIXED HERE, not configured: one tab per open document (the bar hides at one), a
 * page movable into its own window, and a sentence when the area cannot show the document. WHAT STAYS WITH THE
 * PRODUCT is the policy AROUND those surfaces - whether opening a document also selects it, how many documents may be
 * open, what a close refuses - all done through `DocumentManager` and its events.
 *
 * THERE IS NO HOST FACTORY: the GUI application builds this host when a window has a docking area, and a product
 * composes around it (its view factory, its panels, its commands). A custom document UI needs a seam designed with its
 * first real consumer (`G8`), not an extension point kept empty.
 *
 * ADOPTION IS HOW THE WINDOW ANSWERS IT: when the host takes the central slot it adopts its window
 * (`MainWindow::adoptDocumentHost()`), so `MainWindow::centralDocumentHost()` answers it directly - no layout walk, no
 * cast - and answers nullptr again when the host is destroyed.
 *
 * ONE TRUTH, DERIVED ONCE: `DocumentManager::current()` decides which document is current; this host never keeps a
 * second answer. Everything it shows is derived from it in one place (syncToCurrentDocument()):
 *   - the tab strip selects the current document's tab;
 *   - the central area shows the current document's page, or a message page that says why it cannot (no current
 *     document, the current document is floating in its own window, or its type has no view);
 *   - the current document's view is the one whose activate() is in effect (see DocumentView);
 *   - the window title presents the current document's title beside the application name (or the application name
 *     alone when no document is current); `saved_as` re-reads titles for a document whose title follows its source.
 * Because the central area never shows a document that is not current, the tab highlight, the visible page and the
 * command target (`resolveCommandTarget()`) always agree.
 *
 * EVERY GESTURE IS A REQUEST, NEVER A SECOND OWNER: clicking a tab calls DocumentManager::setCurrent(), activating a
 * floating document window calls the same, and the API call coming the other way (`setCurrent`) moves the tab and the
 * page. That is the whole loop (R7): the manager decides, the host follows.
 *
 * THE CONTRACTS, and each one is a bug somebody writes by hand otherwise:
 *   1. the central slot is filled ONCE. DockPanelManager::setCentralWidget() replaces what is there and the docking
 *      library reparents the widget, which recreates its native window - doing that per document switch is exactly the
 *      `Pending -> Presenting` dance a render control must not be dragged through. The host installs its container the
 *      first time it has something to show and then only switches pages inside it;
 *   2. it does not take the central area before it has to: until the first document is presented, whatever the shell put
 *      there (a demo scene, a welcome page) stays visible and untouched;
 *   3. ONE VIEW PER DOCUMENT INSTANCE, built lazily the first time that document is shown, kept while it is open
 *      (so its camera/selection/scroll survive switching away and back) and destroyed when it closes;
 *   4. a type with no registered view gets a page that SAYS SO, naming the type - never a blank area;
 *   5. switching between two documents of the same type switches pages and nothing else: no rebuild, no re-registration;
 *   6. OWNERSHIP is split on purpose: the host owns the view OBJECTS (destroyed when their document closes) and the
 *      container owns the page WIDGETS. A view handed to the host is therefore taken over with owns=false - a widget
 *      that dies with the container would otherwise run UIElement's self-destruct and delete a view object the host is
 *      still holding;
 *   7. a document that is in its own window is STILL a tab, and while it is current the central area says so instead
 *      of showing another document - "which document" has one answer even when there are several windows.
 *
 * A 3D view brings its own render control (see DocumentView), so switching between two 3D documents moves nothing but
 * the page: the control, its surface and its session stay where they were.
 *
 * MULTI-DOCUMENT: every open document gets one tab, in the order it was opened (moving a tab reorders the strip and
 * nothing else). The strip appears only when a second document is open, so a single-document application sees no tab
 * bar at all. The strip's context menu offers float/dock and close - each one a REQUEST through the same manager API.
 * Closing the current document REQUESTS the tab that takes its place (same position, else the one before): a QTabBar
 * cannot render "nothing selected" while tabs exist, and this request is what keeps the highlighted tab and the page
 * under it showing the same document.
 *
 * FLOATING IS NOT DOCKING: setFloating() moves the view's page into a small top-level window this host owns. That
 * window is deliberately NOT a DockingPane, so it has no docking targets at all - it cannot be dropped on an edge, an
 * auto-hide strip or another pane, and its only ways back are the dock button, the tab's context menu, the API, or
 * closing the document. That is the whole rule: a document is shown either as a tab in the central area or as its own
 * window, never as a dock panel (see .ai/design/appfw-document-model.md and
 * ADR-2026-10-28-document-tabs-and-floating.md).
 *
 * THREAD AFFINITY: application (GUI) thread only.
 */
class VN_APPFW_API CentralDocumentHost : public Control {
    VN_OBJECT_META_DECL

  public:
    /**
     * @brief Builds the host and starts following the document manager.
     *
     * The host subscribes to `opened`/`closed`/`current_changed` here and syncs once, so documents that were already
     * open when it was built get their tabs and the current one is presented immediately.
     *
     * @param documents Document manager to follow; borrowed, must outlive the host.
     * @param views     View registry to look document types up in; borrowed, must outlive the host.
     * @param docks     Docking layout whose central slot the host installs into; borrowed, must outlive the host. Its
     *                  window is the one that adopts the host (MainWindow::centralDocumentHost()).
     */
    CentralDocumentHost(vn::appfw::DocumentManager& documents, DocumentViewRegistry& views, DockPanelManager& docks);
    ~CentralDocumentHost() override;

  public:
    /**
     * @brief Returns the current document's view - in the central area or in its own window.
     *
     * @return The view (borrowed; it lives as long as its document), or nullptr when there is no current document or
     *         its type has no view.
     */
    rptr<DocumentView> currentView() const;

    /**
     * @brief Returns what the central area is showing right now.
     *
     * @details
     * - That is the current view's content(), or a message page while there is nothing to put there: no current
     *   document, the current document is floating in its own window, or its type has no view.
     *
     * @return The element in the central area, or nullptr before the host has taken the area over.
     */
    rptr<UIElement> shownContent() const;

    /**
     * @brief Finds the view built for a document, if it has one by now.
     *
     * @param document Document to look up.
     * @return The cached view, or nullptr when that document was never shown (views are built lazily).
     */
    rptr<DocumentView> findView(const vn::appfw::Document& document) const;

    /**
     * @brief Floats a document's view into its own window, or docks it back into the tab strip.
     *
     * @details
     * - Floating builds the document's view on demand (the first one it needs), takes its page out of the central
     *   stack and puts it in a top-level window this host owns.
     * - The window is not a docking pane on purpose: it has no drop targets, so the document can only come back here
     *   (the window's dock button, the tab's context menu, this call, or closing the document).
     * - While the floated document is current, the central area shows a message page naming it instead of another
     *   document's page: the central area only ever shows the current document.
     * - Docking back returns the page to the central stack; it becomes the visible page when the document is current.
     * - A document whose type has no view cannot float: there is no page to move, so the call does nothing.
     *
     * @param document Document to move; must be open in this host's manager.
     * @param floating true to float, false to dock back.
     */
    void setFloating(vn::appfw::Document& document, bool floating);

    /**
     * @brief Reports whether a document is shown in its own window.
     *
     * @param document Document to query.
     * @return true when the document is floating, false when it is (or is not) presented in the tab strip.
     */
    bool isFloating(const vn::appfw::Document& document) const;

    /**
     * @brief Number of open documents presented by this host (one tab each, floating included).
     *
     * @return The tab count; 0 when the manager has no documents.
     */
    int documentCount() const;

    /**
     * @brief Gets the document behind a tab.
     *
     * @param index Tab position, 0-based, in open/moved order.
     * @return The document, or nullptr when @p index is out of range.
     */
    vn::appfw::Document* documentAt(int index) const;

    /**
     * @brief Reports whether the host has taken over the central slot.
     *
     * @return true once the host installed its container into the docking layout.
     */
    bool ownsCentralArea() const;

  public:
    /**
     * @brief Fired once after the host syncs an actual change of its current view identity.
     *
     * @details
     * - Fires after `syncToCurrentDocument()` resolved (and lazily created) the view, deactivated the previous view,
     *   activated the new one and assigned the host's current view; the event therefore always carries the view
     *   `currentView()` answers (or nullptr for "no current view").
     * - Fires on `current_changed` when the view identity changes and on the host's `closed`-driven replacement
     *   selection; it does not fire on `saved_as`, on content changes, or when floating/docking keeps the same view.
     * - Not replayed: the constructor's initial sync establishes the initial view without emitting, so a consumer
     *   connects and reads `currentView()` once for the initial state.
     * - Closing the current document produces `current_changed(nullptr)` and this event with nullptr before `closed`
     *   destroys the view, so a consumer releasing view connections on every announcement never holds a dead view.
     */
    Event<CentralDocumentHost, CurrentViewEventArgs> currentViewChanged;

  private:
    /**
     * @brief Derives the screen from the manager's current document: tab selection, central page, active view.
     *
     * @details
     * - Private on purpose: it is the ONE place the display is derived, and its triggers are events plus the host's own
     *   actions, never a caller. It runs on `current_changed`, once at construction (no event replays a document that is
     *   already current), and after setFloating() moves a page - the manager's state does not change there, but what the
     *   central area shows does.
     * - Deriving from `DocumentManager::current()` every time is what keeps the three visible answers (selected tab,
     *   central content, active view) from drifting apart.
     * - When the current view identity actually changed, announces the synced view through `currentViewChanged`; the
     *   constructor's initial sync passes `announce = false` because no subscriber can exist yet.
     *
     * @param announce true to emit `currentViewChanged` when the current view identity changed.
     */
    void syncToCurrentDocument(bool announce = true);

    void          installIntoCentralArea();
    DocumentView* obtainView(vn::appfw::Document& document);

  private:
    struct Impl;
    Impl*       dptr();
    const Impl* dptr() const;
};

VN_APPFWGUI_NS_END
