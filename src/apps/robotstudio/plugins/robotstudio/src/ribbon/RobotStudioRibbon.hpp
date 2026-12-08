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
 * @brief Adds the product's Edit tab after the shell's Render page, with a toggle per panel in it.
 *
 * @details
 * - The Edit tab edits an open document (Document / Link / Object); the Link group creates a link and the Object group
 *   imports a device or a rigid object into the open document, because growing what is open is an edit of it and not a
 *   decision about which document exists (`2.32`, `2.38`). Creation has no row to click, so it is here; the verbs that
 *   name an existing link live on the link's own surfaces (`2.40`). The title names that subject rather than the
 *   product: the window's own title says which application this is (`G12`).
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
