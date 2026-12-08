#pragma once

#include <memory>
#include <span>

namespace vn::appfw
{

struct CommandPolicy;

} // namespace vn::appfw

namespace vn::appfw::gui
{

class DockPanel;
class DockPanelToggles;
class MainWindow;

} // namespace vn::appfw::gui

namespace robotstudio
{

/**
 * @brief Adds the product's Robot tab after the shell's View tab, with a toggle per panel in it.
 *
 * @details
 * - The Robot tab edits an open document (Document / Object); the Object group imports a device or a rigid object
 *   into the open document, because assembling a workcell is an edit of the document that is open and not a decision
 *   about which document exists (`2.32`, `2.38`). The link verbs are not here: the link list's menu and the link
 *   information panel state them, and an entry belongs to a surface whose subject it names (`2.40`).
 * - The `Panels` group - one toggle per product dock - gets a page of its own, `robotstudio.tab.view` (title `View`,
 *   role `View`), placed after the editing tab: which docks are open is the window's arrangement, while the shell's page
 *   of that name is the RENDER page (pipeline and shading, `2.39`). One name, one subject.
 * - The toggles follow the panes (`DockPanelToggles`), so the caller has to keep the returned object for as long as
 *   the window lives.
 *
 * @param window Main window whose ribbon receives the tab.
 * @param policy Product command policy; a hidden command gets no button.
 * @param panels The product's docked panels, in ribbon order; borrowed.
 * @return The panel toggles, or nullptr when no group was created (no tab, or no panels).
 */
std::unique_ptr<vn::appfw::gui::DockPanelToggles>
installRobotStudioRibbon(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy,
                         std::span<vn::appfw::gui::DockPanel* const> panels);

} // namespace robotstudio
