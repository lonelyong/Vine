#pragma once

namespace vn::appfw
{

struct CommandPolicy;

} // namespace vn::appfw

namespace vn::appfw::gui
{

class MainWindow;

} // namespace vn::appfw::gui

namespace robotstudio
{

/**
 * @brief Adds the product's Robot tab after the shell's View tab.
 *
 * @param window Main window whose ribbon receives the tab.
 * @param policy Product command policy; a hidden command gets no button.
 */
void installRobotStudioRibbon(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy);

} // namespace robotstudio
