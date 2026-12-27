#pragma once

#include <memory>

namespace vn::appfw::gui
{

class CentralDocumentHost;
class MainWindow;

} // namespace vn::appfw::gui

namespace vn::app_shell
{

/**
 * @brief The shell's one status-bar mirror of the current view's selection mode and selection summary.
 *
 * @details
 * - Registers one right-side `StatusBarItem` (`app_shell.statusbar.selection`, role `Document`, provider `app_shell`)
 *   on the window's status bar. Its content is a compact composite owned by the presenter implementation:
 *   - an icon-only mode button whose click opens a `QMenu` list of the current view's offered `SelectionDomains`
 *     options (option icon, translated label, check mark on the active entry) - never a combo box;
 *   - a translated selection-summary label reported by the same view's `SelectionSummary` ability, hidden while
 *     the summary is empty.
 *   The item is shown whenever the bound view offers at least one domain option or a non-empty selection summary;
 *   a view that reports only a selection summary still contributes the summary without a mode button.
 * - Follows a `CentralDocumentHost`: connects `currentViewChanged`, then reads `currentView()` once for the initial
 *   state because the event is not replayed. On every view switch the previous view's ability subscriptions are
 *   disconnected before the new view is inspected, the mode menu is repopulated from the view's ordered option
 *   table, and the button icon/checked entry and summary label are synchronised immediately.
 * - A user pick calls the view ability's `setActiveSelectionDomain(id)`; an external active-domain change arrives
 *   through the ability event and is mirrored silently into the button/menu; a refused pick re-mirrors the active id.
 *   `SelectionSummary::selectionSummaryChanged` refreshes the summary label and item visibility.
 * - Owns no selection state, domain table, summary text or view: all of those live in the view. The presenter owns
 *   its item and composite content wrappers; the shell withdraws its status items with
 *   `StatusBar::removeItems("app_shell")` before destroying the presenter. The window and host are borrowed; the
 *   native status bar is guarded by `QPointer<QWidget>` inside the implementation so a window destroyed first (or an
 *   item removed externally before window teardown) leaves teardown inert and safe.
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
    struct Impl;
    /// Encapsulates the native widgets, subscriptions and teardown order behind a Qt-free interface.
    std::unique_ptr<Impl> impl_;
};

} // namespace vn::app_shell
