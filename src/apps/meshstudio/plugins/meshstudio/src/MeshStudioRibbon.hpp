#pragma once

namespace vn::appfw
{

struct CommandPolicy;

} // namespace vn::appfw

namespace vn::appfw::gui
{

class MainWindow;

} // namespace vn::appfw::gui

namespace meshstudio
{

/**
 * @brief Adds the product's ribbon contribution: its Edit tab.
 *
 * @details
 * - The Edit tab holds command buttons, not code: a button names a command (`simplify`, `generate_normals`,
 *   `frame_selection`, `reload_document`) and `CommandManager` then answers whether it can run now, what to say
 *   about it and what a click does. A processing button is therefore greyed out with its reason while no model
 *   document is open, without this function knowing what a document is.
 * - The `Mesh` group names mesh algorithms and holds nothing else; `reload_document` is the content's origin rather
 *   than an algorithm, so it stands in its own `Document` group at the head of the tab - a user reaching for it is
 *   undoing an edit, not looking through the algorithms (`meshstudio-reload.md` 2.6).
 * - NOTHING ABOUT THE CAMERA IS HERE. A navigation metaphor is an application PREFERENCE
 *   (`CameraManipulator::preferredMode()`), stated once by the shell's `Navigation` group; a product that has a 3D
 *   area contributes no camera control, because the preference is not its document's fact (`appfw-app-hosts.md`
 *   2.17).
 * - File commands that choose a FILE are not here: the shell's `FilePages` carries Open/Save and this product's
 *   Backstage page carries `export` (see MeshStudioBackstage.hpp), so the ribbon tab names what it edits rather
 *   than how a document got there.
 * - The Edit tab is placed after the shell's render page (`vine.tab.render`), so content work lands before the Plugins
 *   and Help tabs; the placement falls back to the end of the block if that anchor does not exist.
 * - Nothing is built in a host without widgets: the caller only calls this once it has a main window, and the
 *   plugin declares `app_shell` as a dependency so the shell's tabs exist first.
 * - The product's command policy decides the command surface: a command it does not show gets no button, a command
 *   group left with no entry is not added, and a tab left with no group is not added (`AppConfig::commands`).
 *
 * @param window Main window whose ribbon receives the contribution.
 * @param policy Product command policy (see AppConfig::commands).
 */
void installMeshStudioRibbon(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy);

} // namespace meshstudio
