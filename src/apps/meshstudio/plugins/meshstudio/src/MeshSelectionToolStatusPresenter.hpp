#pragma once

#include <memory>

namespace vn::appfw::gui
{

class CentralDocumentHost;
class MainWindow;

} // namespace vn::appfw::gui

namespace meshstudio
{

/// Stable status-bar item id of MeshStudio's selection-tool action.
inline constexpr const char8_t* kMeshSelectionToolStatusItemId = u8"meshstudio.statusbar.selection_tool";

/// Provider id recorded on MeshStudio's status-bar items; plugin unload withdraws them by this id.
inline constexpr const char8_t* kMeshStudioStatusProvider = u8"meshstudio";

/**
 * @brief MeshStudio's status-bar selection-tool switcher for the current mesh view.
 *
 * @details
 * - Registers one right-side `StatusBarItem` `meshstudio.statusbar.selection_tool` (role `Document`, title
 *   `Selection tool`, provider `meshstudio`, overflow priority `StatusBarItem::kOverflowPriorityAction`) placed after
 *   the shell's selection-mode action. Its content is an icon-only `QToolButton` whose click opens a `QMenu` listing
 *   the selection tools (`Select`, `Box Select`) with the option icon, translated label and a check mark on the active
 *   tool - modeled on the shared selection-mode button.
 * - The presenter owns no tool state: a menu pick calls `MeshRenderView::setSelectionTool()` and the checked entry
 *   and button icon follow `MeshRenderView::selectionToolChanged`, whether the change came from the menu, the ribbon
 *   command, the `B` shortcut or a view API call.
 * - Follows a `CentralDocumentHost`: connects `currentViewChanged`, reads `currentView()` once for the initial state,
 *   and binds only when the current view is a `MeshRenderView`. On a document switch it disconnects the previous view,
 *   rebuilds the menu for the new view and mirrors that view's tool immediately; a non-mesh view or no current view
 *   hides the item while keeping it registered.
 * - Owns its item wrapper and content wrapper; the plugin withdraws the item with `removeItems("meshstudio")` before
 *   destroying the presenter. The window, host and current view are borrowed, and a `QPointer<QWidget>` guards the
 *   native status bar so window teardown before the presenter leaves teardown inert and safe.
 */
class MeshSelectionToolStatusPresenter {
  public:
    /**
     * @brief Builds the presenter and registers its status-bar item on @p window.
     *
     * @param window Main window whose status bar receives the item; borrowed (a window destroyed first leaves the
     *               presenter inert and safe to destroy).
     * @param host   Document host to follow, or nullptr to follow the GUI application's central document host.
     */
    explicit MeshSelectionToolStatusPresenter(vn::appfw::gui::MainWindow& window,
                                              vn::appfw::gui::CentralDocumentHost* host = nullptr);

    /// Disconnects host/view subscriptions and removes the item if it is still registered, then frees wrappers.
    ~MeshSelectionToolStatusPresenter();

    MeshSelectionToolStatusPresenter(const MeshSelectionToolStatusPresenter&)            = delete;
    MeshSelectionToolStatusPresenter& operator=(const MeshSelectionToolStatusPresenter&) = delete;

  private:
    struct Impl;
    /// Encapsulates the native widgets, subscriptions and teardown order behind a Qt-free interface.
    std::unique_ptr<Impl> impl_;
};

} // namespace meshstudio
