#pragma once

namespace vn::appfw::gui
{

class MainWindow;

} // namespace vn::appfw::gui

namespace vn::meshstudio
{

/**
 * @brief Adds the product's Mesh tab - its model and processing commands - to the shell's ribbon.
 *
 * @details
 * - The tab holds command buttons, not code: a button names a command (`open_mesh_file`, `export`, `simplify`,
 *   `generate_normals`) and `CommandManager` then answers whether it can run now, what to say about it and what
 *   a click does. A processing button is therefore greyed out with its reason while no model document is open,
 *   without this function knowing what a document is.
 * - The tab is placed next to the shell's View tab (`vine.tab.view`), so content work lands before the Plugins
 *   and Help tabs; the placement falls back to the end of the block if that anchor does not exist.
 * - Nothing is built in a host without widgets: the caller only calls this once it has a main window, and the
 *   plugin declares `app_shell` as a dependency so the shell's tabs exist first.
 *
 * @param window Main window whose ribbon receives the tab.
 */
void installMeshStudioRibbon(vn::appfw::gui::MainWindow& window);

} // namespace vn::meshstudio
