#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <vine/raw_ptr.hpp>

namespace vn::appfw
{

struct CommandPolicy;

} // namespace vn::appfw

namespace vn::appfw::gui
{

class MainWindow;
class ConsolePanel;

} // namespace vn::appfw::gui

namespace vn::app_shell
{

/**
 * @brief Builds the shell's standard Ribbon catalogue: View (the base display group), Plugins and Help (terminal).
 *
 * The catalogue belongs to the host (appfw-ribbon.md §2.6): a plugin anchors to a role, never to these titles. Each
 * button is bound to a registered command name and its state follows that command (appfw-command-binding.md);
 * adding an entry is a single catalogue entry. The display buttons are the shell's own commands: they own no view,
 * they drive whatever 3D area the dispatch target answers through `gui::View3D`.
 *
 * THE PRODUCT DECIDES WHAT IS ON ITS SURFACE: a command the policy does not show gets no button, and a group or tab
 * left with no entry is not added at all - the shell builds no empty container. The groups come from
 * `gui::buildCommandGroup()`, the framework's one implementation of that rule, so the same shell serves a product that
 * ships fewer display choices without a second catalogue.
 *
 * @param wnd    Target main window; its RibbonBar receives the tabs.
 * @param policy Product command policy (see AppConfig::commands).
 */
void buildAppShellRibbon(vn::appfw::gui::MainWindow* wnd, const vn::appfw::CommandPolicy& policy);

/**
 * @brief Builds the shell's Backstage: the Plugins and Help navigation pages and the About content page.
 *
 * The pages navigate; an entry is still a command (the command name is the identity), so the ribbon catalogue and
 * the Backstage show the same commands on two surfaces. The Help page is terminal, like the Help tab
 * (`appfw-backstage.md`).
 *
 * A command the policy does not show gets no entry; a navigation page left with nothing is not added (a page with a
 * body, such as About, is content and stays). See `buildAppShellRibbon()` for the rule.
 *
 * @param wnd    Target main window; it receives the Backstage.
 * @param policy Product command policy (see AppConfig::commands).
 */
void buildAppShellBackstage(vn::appfw::gui::MainWindow* wnd, const vn::appfw::CommandPolicy& policy);

/**
 * @brief Installs the shell's console: docks it at the bottom and binds it to the host's visual user I/O.
 *
 * @details
 * - ONE INSTALLATION, ONE SUBJECT: the panel exists to be the application's visual I/O (output and prompts), so the
 *   dock and the binding are stated together; a docked panel nobody bound would show output it could never prompt in.
 * - THE SHELL CREATES NO SIDE PANELS: a panel belongs to whoever has something to put in it, so a product plugin
 *   creates and names its own; an empty panel with a title would only leave a blank column.
 * - THE CENTRAL AREA IS NOT THE SHELL'S: a 3D content is a document, and a document brings its own view and render
 *   surface (appfw-document-model.md §7/§9); the shell leaves the central slot empty and the document host takes it
 *   over when a document is shown.
 * - THE ID IS CLAIMED AT REGISTRATION (`dock_console`): `DockPanel::setId` refuses a different value after the panel
 *   is registered, so the id overload is the one call that makes the identity true.
 *
 * @param wnd Target main window.
 * @return The console panel, borrowed (the dock manager owns it); null when the host has no visual user I/O (a console
 *         that cannot prompt is not docked) or the dock refused the id/area.
 */
raw_ptr<vn::appfw::gui::ConsolePanel> installAppShellConsole(vn::appfw::gui::MainWindow* wnd);

} // namespace vn::app_shell
