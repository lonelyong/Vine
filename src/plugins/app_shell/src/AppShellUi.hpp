#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <vine/async/Task.hpp>

VN_APPFW_NS_BEGIN

namespace gui
{

class MainWindow;
class ConsolePanel;

} // namespace gui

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
void buildAppShellRibbon(gui::MainWindow* wnd);

/**
 * @brief Result of building the app shell dock layout.
 */
struct AppShellDock {
    /// Console panel created as the bottom dock (owned by the dock manager).
    gui::ConsolePanel* console_panel = nullptr;
};

/**
 * @brief Builds the app shell dock layout (left / right / bottom, plus the console).
 *
 * Creates the side panels and the bottom console and binds the console panel to the host's visual user I/O.
 *
 * THE CENTRAL AREA IS NOT THE SHELL'S ANY MORE (2026-09-27): the shell used to put a render control there and every
 * content plugin hung its scene on it. A 3D content is a DOCUMENT now, and a document brings its own view and its own
 * render surface (one document, one view, its own resources - see appfw-document-model.md §7/§9); the shell leaves the
 * central slot empty and the document host takes it over when a document is shown.
 *
 * @param wnd Target main window.
 * @return The built dock layout.
 */
AppShellDock buildAppShellDock(gui::MainWindow* wnd);

/**
 * @brief Names the render backend this application runs its render surfaces on.
 *
 * The registry lists what is installed and never decides which one is used: "the first entry" is ordered by the
 * backend's NAME, so a plugin would switch the renderer by being named earlier. The application states its choice
 * here, and `VN_RENDER_BACKEND` overrides it (that is how one build runs on another installed backend).
 *
 * Call it during startup, before any document opens: a document's view attaches when it is shown.
 */
void chooseRenderBackend();

/**
 * @brief Opens the document named by the command line, if one was asked for.
 *
 * `Vine --open <type-id>` starts with that document shown. It goes through the SAME path the user's own command goes
 * through (DocumentManager::create) rather than through anything shell-specific, so a type that has no create factory
 * simply is not openable this way - and it must run after every plugin has loaded, because that is when the types are
 * registered. AppShellPlugin::postLoad() is exactly that point.
 *
 * @param wnd Main window whose document host shows it.
 */
void openDocumentFromCommandLine(gui::MainWindow* wnd);

VN_APPFW_NS_END
