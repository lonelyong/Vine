#pragma once

#include <vine/appfw/appfw_global.hpp>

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
 * adding an entry is a single addCommandButton() call. The display buttons are the shell's own commands: they own
 * no view, they drive whatever 3D area the dispatch target answers through `gui::View3D`.
 *
 * @param wnd Target main window; its RibbonBar receives the tabs.
 */
void buildAppShellRibbon(vn::appfw::gui::MainWindow* wnd);

/**
 * @brief Builds the shell's Backstage: the Plugins and Help navigation pages and the About content page.
 *
 * The pages navigate; an entry is still a command (the command name is the identity), so the ribbon catalogue and
 * the Backstage show the same commands on two surfaces. The Help page is terminal, like the Help tab
 * (`appfw-backstage.md`).
 *
 * @param wnd Target main window; it receives the Backstage.
 */
void buildAppShellBackstage(vn::appfw::gui::MainWindow* wnd);

/**
 * @brief Builds the app shell dock layout: the bottom console, bound to the host's visual user I/O.
 *
 * The shell creates no side panels. A panel belongs to whoever has something to put in it, so a product plugin
 * creates and names its own (`MeshStudioPlugin`'s Structure and Model information panels); an empty panel with a
 * title would only leave a blank column in the window.
 *
 * THE CENTRAL AREA IS NOT THE SHELL'S ANY MORE (2026-09-27): the shell used to put a render control there and every
 * content plugin hung its scene on it. A 3D content is a DOCUMENT now, and a document brings its own view and its own
 * render surface (one document, one view, its own resources - see appfw-document-model.md §7/§9); the shell leaves the
 * central slot empty and the document host takes it over when a document is shown.
 *
 * @param wnd Target main window.
 * @return The console panel (owned by the dock manager): the one piece of the layout the console-log routing binds to.
 */
vn::appfw::gui::ConsolePanel* buildAppShellDock(vn::appfw::gui::MainWindow* wnd);

} // namespace vn::app_shell
