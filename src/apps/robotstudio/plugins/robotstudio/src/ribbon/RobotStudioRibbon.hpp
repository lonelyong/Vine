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
 * - The tab carries the product's own surfaces (Document / Link / Object) and a Panels group: the panels start hidden,
 *   so the group is the one place a panel is asked for (`2.26`).
 * - The Object group imports a device or a rigid object into the open document: assembling a workcell is an edit of the
 *   document that is open, not a decision about which document exists (`2.32`, `2.38`).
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
