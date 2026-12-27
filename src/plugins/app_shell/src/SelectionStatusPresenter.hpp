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
 * @brief The shell's status-bar mirror of the current view's selection: a left summary readout and a right mode button.
 *
 * @details
 * - Registers two `StatusBarItem`s on the window's status bar, both role `Document` and provider `app_shell`:
 *   - `app_shell.statusbar.selection_summary` in the left zone: a plain-text selection-summary label supplied by the
 *     view's `SelectionSummary` ability (for example a selected item's name or `3 faces`), hidden while the
 *     summary is empty;
 *   - `app_shell.statusbar.selection_mode` in the right zone: an icon-only `QToolButton` whose click opens a
 *     `QMenu` list of the current view's offered `SelectionDomains` options (option icon, translated label, check
 *     mark on the active entry) - never a combo box. The button hides the style's menu-indicator arrow so the icon
 *     stays centred, and shows the active option's icon (or a neutral fallback glyph) with a tooltip/accessibility
 *     name built from the translated `What a click selects` phrase and the active label.
 *   Each item is shown when its own ability contributes content: a summary-only view shows the left readout without a
 *   mode button, and a domains-only view shows the right button without a summary.
 * - Follows a `CentralDocumentHost`: connects `currentViewChanged`, then reads `currentView()` once for the initial
 *   state because the event is not replayed. On every view switch the previous view's ability subscriptions are
 *   disconnected before the new view is inspected, the mode menu is repopulated from the view's ordered option
 *   table, and the button icon/checked entry and summary label are synchronised immediately.
 * - A user pick calls the view ability's `setActiveSelectionDomain(id)`; an external active-domain change arrives
 *   through the ability event and is mirrored silently into the button/menu; a refused pick re-mirrors the active id.
 *   `SelectionSummary::selectionSummaryChanged` refreshes the summary label and summary item visibility.
 * - Owns no selection state, domain table, summary text or view: all of those live in the view. The presenter owns
 *   both items and their content wrappers; the shell withdraws its status items with
 *   `StatusBar::removeItems("app_shell")` before destroying the presenter. The window and host are borrowed; the
 *   native status bar is guarded by `QPointer<QWidget>` inside the implementation so a window destroyed first (or
 *   an item removed externally before window teardown) leaves teardown inert and safe.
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

    /// Disconnects host/view subscriptions and removes any registered items, then frees the wrappers.
    ~SelectionStatusPresenter();

    SelectionStatusPresenter(const SelectionStatusPresenter&)            = delete;
    SelectionStatusPresenter& operator=(const SelectionStatusPresenter&) = delete;

  private:
    struct Impl;
    /// Encapsulates the native widgets, subscriptions and teardown order behind a Qt-free interface.
    std::unique_ptr<Impl> impl_;
};

} // namespace vn::app_shell
