#pragma once

#include <memory>

#include <vine/Signal.hpp>

namespace vn::appfw::gui
{

class CentralDocumentHost;
class DocumentView;
class MainWindow;
class RibbonComboBox;
class SelectionDomains;
class StatusBar;
class StatusBarItem;

} // namespace vn::appfw::gui

namespace vn::app_shell
{

/**
 * @brief The shell's one status-bar mirror of the current view's selection-domain ability.
 *
 * @details
 * - Registers one right-side `StatusBarItem` (`app_shell.statusbar.selection`, role `Document`, provider `app_shell`)
 *   on the window's status bar whose content is a mirror-safe `RibbonComboBox` picker. The item is registered hidden
 *   and shown only when the bound view offers at least one selection domain.
 * - Follows a `CentralDocumentHost`: connects `currentViewChanged`, then reads `currentView()` once for the initial
 *   state because the event is not replayed. On every view switch the previous view's ability event is disconnected
 *   before the new view is inspected, the picker is repopulated from the view's ordered option table, its active id
 *   is read immediately, and the item visibility follows "has an ability with options".
 * - A user pick calls the view ability's `setActiveSelectionDomain(id)`; an external active-domain change arrives
 *   through the ability event and is mirrored silently into the picker; a refused pick re-mirrors the active id so
 *   the control never shows a choice the view did not take.
 * - Owns no selection state, domain table or view: the active domain is per-document view state. The presenter owns
 *   its item and picker wrappers; the shell withdraws its status items with `StatusBar::removeItems("app_shell")`
 *   before destroying the presenter. The window and host are borrowed: a window destroyed first takes the native item
 *   with it, leaving the wrapper and subscriptions inert for teardown.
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

    /// Disconnects the host/view subscriptions and removes the item if it is still registered, then frees wrappers.
    ~SelectionStatusPresenter();

    SelectionStatusPresenter(const SelectionStatusPresenter&)            = delete;
    SelectionStatusPresenter& operator=(const SelectionStatusPresenter&) = delete;

  private:
    bool isAttached() const;
    void bindHost(vn::appfw::gui::CentralDocumentHost* host);
    void bindView(vn::appfw::gui::DocumentView* view);
    void hideItem();
    void mirrorActive();
    void onUserPick();

  private:
    /// The picker content wrapper; declared before the item so the item wrapper is destroyed first.
    std::unique_ptr<vn::appfw::gui::RibbonComboBox> picker_;
    /// The status-bar item wrapper (borrowed by the bar while registered).
    std::unique_ptr<vn::appfw::gui::StatusBarItem> item_;

    /// The status bar the item is registered on; borrowed, null if the window has none.
    vn::appfw::gui::StatusBar* status_bar_ = nullptr;
    /// The host this presenter follows; borrowed.
    vn::appfw::gui::CentralDocumentHost* host_ = nullptr;
    /// The currently bound view's selection-domain ability; borrowed, null when the current view has none.
    vn::appfw::gui::SelectionDomains* ability_ = nullptr;

    /// Subscription to the host's current-view announcement.
    vn::Connection host_connection_;
    /// Subscription to the bound view's active-selection-domain event.
    vn::Connection view_connection_;
    /// Subscription to the picker's user-pick event.
    vn::Connection picker_connection_;
};

} // namespace vn::app_shell
