#pragma once

namespace vn::appfw
{

struct CommandPolicy;

} // namespace vn::appfw

namespace vn::appfw::gui
{

class MainWindow;

} // namespace vn::appfw::gui

namespace vn::meshstudio
{

/**
 * @brief Adds the product's Edit tab - its model-editing commands - to the shell's ribbon.
 *
 * @details
 * - The tab holds command buttons, not code: a button names a command (`simplify`, `generate_normals`,
 *   `frame_selection`) and `CommandManager` then answers whether it can run now, what to say about it and what
 *   a click does. A processing button is therefore greyed out with its reason while no model document is open,
 *   without this function knowing what a document is.
 * - File commands are not here: `open_mesh_file` and `export` belong to the shell's file Backstage (see
 *   MeshStudioBackstage.hpp), so the ribbon tab names what it edits rather than how a document got there.
 * - The tab is placed next to the shell's View tab (`vine.tab.view`), so content work lands before the Plugins
 *   and Help tabs; the placement falls back to the end of the block if that anchor does not exist.
 * - Nothing is built in a host without widgets: the caller only calls this once it has a main window, and the
 *   plugin declares `app_shell` as a dependency so the shell's tabs exist first.
 * - The product's command policy decides the surface: a command it does not show gets no button, and a tab left with
 *   no group is not added (AppConfig::commands).
 *
 * @param window Main window whose ribbon receives the tab.
 * @param policy Product command policy (see AppConfig::commands).
 */
void installMeshStudioRibbon(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy);

} // namespace vn::meshstudio
