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
 * @brief The shell's status-bar mirror of the current view's selection mode and selection summary.
 *
 * @details
 * - Registers two `StatusBarItem`s on the window's status bar, each with one content control:
 *   - `app_shell.statusbar.selection_mode` (right side, role `Document`, title `Selection mode`, overflow priority
 *     `StatusBarItem::kOverflowPriorityAction`): an icon-only mode button whose click opens a `QMenu` list of the
 *     current view's offered `SelectionDomains` options (option icon, translated label, check mark on the active
 *     entry) - never a combo box. The style's menu-indicator arrow and menu-button area are suppressed so the active
 *     option's icon (or a neutral fallback glyph) stays centred;
 *   - `app_shell.statusbar.selection_summary` (left side, role `Document`, title `Selection info`, overflow priority
 *     `StatusBarItem::kOverflowPriorityReadout`): a translated selection-summary label supplied by the same view's
 *     `SelectionSummary` ability. The summary is plain text (elided at 280 px with the full text in its tooltip),
 *     carries no total count and hides while empty.
 *   The split follows the two status-bar zones: the right zone holds stable action controls, the left zone holds
 *   variable readouts. The mode button is anchored right and does not move when the summary text or a transient
 *   message changes; under width pressure the summary yields before default-priority items and the action survives.
 * - Each item is offered only while its content exists: the mode item while the view offers domain options and the
 *   summary item while the summary text is non-empty. A summary-only view shows the summary without a mode button.
 * - Follows a `CentralDocumentHost`: connects `currentViewChanged`, then reads `currentView()` once for the initial
 *   state because the event is not replayed. On every view switch the previous view's ability subscriptions are
 *   disconnected before the new view is inspected, the mode menu is repopulated from the view's ordered option
 *   table, and the button icon/checked entry and summary label are synchronised immediately.
 * - A user pick calls the view ability's `setActiveSelectionDomain(id)`; an external active-domain change arrives
 *   through the ability event and is mirrored silently into the button/menu; a refused pick re-mirrors the active id.
 *   `SelectionSummary::selectionSummaryChanged` refreshes the summary label and its item visibility.
 * - Owns no selection state, domain table, summary text or view: all of those live in the view. The presenter owns
 *   its two item wrappers and two content wrappers; the shell withdraws its status items with
 *   `StatusBar::removeItems("app_shell")` before destroying the presenter. The window and host are borrowed; the
 *   native status bar is guarded by `QPointer<QWidget>` inside the implementation so a window destroyed first (or an
 *   item removed externally before window teardown) leaves teardown inert and safe.
 */
class SelectionStatusPresenter {
  public:
    /**
     * @brief Builds the presenter and registers its status-bar items on @p window.
     *
     * @param window Main window whose status bar receives the items; borrowed (a window destroyed first leaves the
     *               presenter inert and safe to destroy).
     * @param host   Document host to follow, or nullptr to follow the GUI application's central document host.
     */
    explicit SelectionStatusPresenter(vn::appfw::gui::MainWindow& window, vn::appfw::gui::CentralDocumentHost* host = nullptr);

    /// Disconnects host/view subscriptions and removes the items if they are still registered, then frees wrappers.
    ~SelectionStatusPresenter();

    SelectionStatusPresenter(const SelectionStatusPresenter&)            = delete;
    SelectionStatusPresenter& operator=(const SelectionStatusPresenter&) = delete;

  private:
    struct Impl;
    /// Encapsulates the native widgets, subscriptions and teardown order behind a Qt-free interface.
    std::unique_ptr<Impl> impl_;
};

} // namespace vn::app_shell
