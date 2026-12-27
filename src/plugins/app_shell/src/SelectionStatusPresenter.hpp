#pragma once

#include <memory>

#include <QPointer>
#include <QWidget>

#include <vine/Signal.hpp>
#include <vine/String.hpp>

class QLabel;
class QMenu;
class QToolButton;

namespace vn::appfw::gui
{

class CentralDocumentHost;
class Control;
class DocumentView;
class MainWindow;
class SelectionDomains;
class SelectionSummary;
class StatusBar;
class StatusBarItem;

} // namespace vn::appfw::gui

namespace vn::app_shell
{

/**
 * @brief The shell's one status-bar mode button and selection-summary mirror of the current view.
 *
 * @details
 * - Registers one right-side `StatusBarItem` (`app_shell.statusbar.selection`, role `Document`, provider `app_shell`)
 *   on the window's status bar. Its content is a compact composite: an icon-only mode button whose popup menu lists
 *   the current view's offered `SelectionDomains` options (icon, translated label, checked active entry), followed
 *   by a translated selection-summary label reported by the same view's `SelectionSummary` ability. The item is
 *   registered hidden and shown only when the bound view offers at least one selection domain.
 * - Follows a `CentralDocumentHost`: connects `currentViewChanged`, then reads `currentView()` once for the initial
 *   state because the event is not replayed. On every view switch the previous view's ability subscriptions are
 *   disconnected before the new view is inspected, the popup list is repopulated from the view's ordered option
 *   table, and the button icon/checked entry and summary label are synchronised immediately.
 * - A user pick calls the view ability's `setActiveSelectionDomain(id)`; an external active-domain change arrives
 *   through the ability event and is mirrored silently into the button/menu; a refused pick re-mirrors the active id.
 *   `SelectionSummary::selectionSummaryChanged` refreshes the summary label; an empty summary hides the label while
 *   the mode button stays visible.
 * - Owns no selection state, domain table, summary text or view: all of those live in the view. The presenter owns
 *   its item and composite content wrappers; the shell withdraws its status items with
 *   `StatusBar::removeItems("app_shell")` before destroying the presenter. The window and host are borrowed; the
 *   native status bar is guarded by `QPointer<QWidget>` so a window destroyed first (or an item removed externally
 *   before window teardown) leaves teardown inert and safe.
 */
class SelectionStatusPresenter {
  public:
    /**
     * @brief Builds the presenter and registers its status-bar item on @p window.
     *
     * @param window Main window whose status bar receives the item; borrowed (a window destroyed first leaves the
     *               presenter inert and safe to destroy).
     * @param host   Document host to follow, or nullptr to follow the GUI application's central document host.
     */
    explicit SelectionStatusPresenter(vn::appfw::gui::MainWindow& window, vn::appfw::gui::CentralDocumentHost* host = nullptr);

    /// Disconnects host/view subscriptions and removes the item if it is still registered, then frees wrappers.
    ~SelectionStatusPresenter();

    SelectionStatusPresenter(const SelectionStatusPresenter&)            = delete;
    SelectionStatusPresenter& operator=(const SelectionStatusPresenter&) = delete;

  private:
    bool isAttached() const;
    void bindHost(vn::appfw::gui::CentralDocumentHost* host);
    void bindView(vn::appfw::gui::DocumentView* view);
    void hideItem();
    void mirrorActive();
    void refreshSummary();
    void onUserPick(const vn::String& id);

  private:
    /// The composite content wrapper; declared before the item so the item wrapper is destroyed first.
    std::unique_ptr<vn::appfw::gui::Control> content_;
    /// The status-bar item wrapper (borrowed by the bar while registered).
    std::unique_ptr<vn::appfw::gui::StatusBarItem> item_;

    /// Icon-only mode button inside @p content_; owned by the native content widget.
    QToolButton* mode_button_ = nullptr;
    /// Popup list of offered selection domains; owned by @p mode_button_.
    QMenu* menu_ = nullptr;
    /// Selection-summary label inside @p content_; owned by the native content widget.
    QLabel* summary_label_ = nullptr;

    /// The status bar the item is registered on; borrowed, null if the window has none.
    vn::appfw::gui::StatusBar* status_bar_ = nullptr;
    /// The native status bar guard, cleared with the window so teardown never dereferences a destroyed wrapper.
    QPointer<QWidget>         status_bar_native_;
    /// The host this presenter follows; borrowed.
    vn::appfw::gui::CentralDocumentHost* host_ = nullptr;
    /// The currently bound view's selection-domain ability; borrowed, null when the current view has none.
    vn::appfw::gui::SelectionDomains* ability_ = nullptr;
    /// The currently bound view's selection-summary ability; borrowed, null when the view does not implement it.
    vn::appfw::gui::SelectionSummary* summary_ability_ = nullptr;

    /// Subscription to the host's current-view announcement.
    vn::Connection host_connection_;
    /// Subscription to the bound view's active-selection-domain event.
    vn::Connection view_connection_;
    /// Subscription to the bound view's selection-summary event.
    vn::Connection summary_connection_;
};

} // namespace vn::app_shell
