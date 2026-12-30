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

namespace meshstudio
{

/**
 * @brief Installs MeshStudio's Edit tab and View tab (with one toggle per dock panel).
 *
 * @details
 * - The Edit tab holds command buttons, not code: a button names a command (`undo_edit`, `redo_edit`,
 *   `reload_document`, `select_all`, `invert_selection`, `clear_selection`, `delete_triangles`, `merge`, `simplify`,
 *   `generate_normals`, `weld_vertices`, `compact_vertices`, `flip_normals`) and `CommandManager` answers whether it
 *   can run now, what to say about it and what a click does. Selection/visibility/history-dependent commands override
 *   `availability()` and the plugin's `MeshAvailabilityRefresh` announces view state changes, so a button without a
 *   runnable action is greyed with its reason instead of failing after the click. The task groups read left to right: `Document`
 *   (history, divider, reload), `Select` (selection commands), `Modify` (selection edits), `Refine` (surface
 *   algorithms) and `Cleanup` (topology repairs).
 * - The View tab is the product's own view surface: a `Panels` group with `DockPanelToggles` for the docking panels
 *   (closing a panel hides it; the toggle is the way back), a `Navigate` group for `frame_selection` and a
 *   `Visibility` group for `hide_selected` and `show_all`. Nothing about shading or the camera metaphor is here: the
 *   shell's Render page owns rendering switches and the application preference owns navigation mode.
 * - File commands that choose a file are not here: the shell's `FilePages` carries Open/Save and this product's
 *   Backstage page carries `export` (see MeshStudioBackstage.hpp).
 * - The product's command policy decides the command surface: a command it does not show gets no button, a command
 *   group left with no entry is not added, and a tab left with no group is not added (`AppConfig::commands`).
 *
 * @param window Host main window; borrowed.
 * @param policy Product command policy deciding which command entries are shown.
 * @param panels Docked product panels, in ribbon order; borrowed, and expected to outlive the returned owner.
 * @return The View tab's toggle owner, or nullptr when no panel toggle was added.
 */
std::unique_ptr<vn::appfw::gui::DockPanelToggles>
installMeshStudioRibbon(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy,
                        std::span<vn::appfw::gui::DockPanel* const> panels = {});

} // namespace meshstudio
