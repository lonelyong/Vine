#pragma once

#include <memory>

namespace vn::appfw::gui
{

class CentralDocumentHost;
class MainWindow;

} // namespace vn::appfw::gui

namespace brepstudio
{

/// Stable status-bar item id of BrepStudio's display-mode action.
inline constexpr const char8_t* kBrepDisplayModeStatusItemId = u8"brepstudio.statusbar.display_mode";

/// Provider id recorded on BrepStudio's status-bar items; plugin unload withdraws them by this id.
inline constexpr const char8_t* kBrepStudioStatusProvider = u8"brepstudio";

/**
 * @brief BrepStudio's status-bar display-mode switcher for the current B-rep view.
 *
 * @details
 * - Registers one right-side `StatusBarItem` `brepstudio.statusbar.display_mode` (role `Document`, title `Display
 *   mode`, provider `brepstudio`, overflow priority `StatusBarItem::kOverflowPriorityAction`) placed after the
 *   shell's selection-mode action. Its content is an icon-only `QToolButton` whose click opens a `QMenu` listing
 *   the view's display-mode options (`Edge`, `TopoDS_Face`, `Edge + Face`) with option icon, translated label and a
 *   check mark on the current mode - modeled on the shared selection-mode button.
 * - The presenter owns the option table's presentation facts (option ids `edge`/`face`/`edge_face`, labels and
 *   icons); `BrepDisplayMode.hpp` carries only the typed mode value, so the view and scene layers do not depend on
 *   appfw UI text or resources.
 * - Follows a `CentralDocumentHost`: connects `currentViewChanged`, reads `currentView()` once for the initial state,
 *   and binds only when the current view is a `BrepRenderView`. On a document switch it disconnects the previous
 *   view, clears/recreates the menu for the new view and mirrors that view's display mode immediately; a non-B-rep
 *   view or no current view hides the item while keeping it registered.
 * - A menu pick calls `BrepRenderView::setDisplayMode()`; external view changes arrive through
 *   `BrepRenderView::displayModeChanged` and update the button icon, tooltip and checked entry silently. The mode is
 *   temporary per-view state: the presenter caches no mode, writes no configuration and never touches the document.
 * - Owns its item wrapper and content wrapper; the plugin withdraws the item with `removeItems("brepstudio")` before
 *   destroying the presenter. The window, host and current view are borrowed, and a `QPointer<QWidget>` guards the
 *   native status bar so window teardown before the presenter leaves teardown inert and safe.
 */
class BrepDisplayStatusPresenter {
  public:
    /**
     * @brief Builds the presenter and registers its status-bar item on @p window.
     *
     * @param window Main window whose status bar receives the item; borrowed (a window destroyed first leaves the
     *               presenter inert and safe to destroy).
     * @param host   Document host to follow, or nullptr to follow the GUI application's central document host.
     */
    explicit BrepDisplayStatusPresenter(vn::appfw::gui::MainWindow& window,
                                        vn::appfw::gui::CentralDocumentHost* host = nullptr);

    /// Disconnects host/view subscriptions and removes the item if it is still registered, then frees wrappers.
    ~BrepDisplayStatusPresenter();

    BrepDisplayStatusPresenter(const BrepDisplayStatusPresenter&)            = delete;
    BrepDisplayStatusPresenter& operator=(const BrepDisplayStatusPresenter&) = delete;

  private:
    struct Impl;
    /// Encapsulates the native widgets, subscriptions and teardown order behind a Qt-free interface.
    std::unique_ptr<Impl> impl_;
};

} // namespace brepstudio
