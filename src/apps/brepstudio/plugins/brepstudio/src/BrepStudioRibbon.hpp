#pragma once

#include <memory>
#include <span>

#include <vine/appfw/AppConfig.hpp>

namespace vn::appfw::gui
{

class DockPanel;
class DockPanelToggles;
class MainWindow;

} // namespace vn::appfw::gui

namespace brepstudio
{

/**
 * @brief Installs BrepStudio's Edit ribbon tab and its View page with one toggle per dock panel.
 *
 * @details
 * - Every edit button binds a command name through `buildCommandGroup()`, so enabled state, tooltip and click follow
 *   the command registration and product command policy. The tab sits after the shell's Render page and owns no
 *   file-open or save entries (those stay in the shell's Backstage/format flow).
 * - The View page (`brepstudio.tab.view`) sits after the Edit tab and carries one `Document` group whose
 *   `DockPanelToggles` offer the Information and Structure panels. Closing a panel hides it; the toggle is the way back
 *   and follows the pane's on-screen state.
 * - The caller keeps the returned toggle owner alive for as long as the window lives. A page with no docked panel is
 *   not added and the call returns nullptr.
 *
 * @param window Host main window; borrowed.
 * @param policy Product command policy deciding which entries are shown.
 * @param panels Docked product panels, in ribbon order; borrowed, and expected to outlive the returned owner.
 * @return The View page's toggle owner, or nullptr when no panel was given or no ribbon bar exists.
 */
std::unique_ptr<vn::appfw::gui::DockPanelToggles>
installBrepStudioRibbon(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy,
                        std::span<vn::appfw::gui::DockPanel* const> panels);

} // namespace brepstudio
