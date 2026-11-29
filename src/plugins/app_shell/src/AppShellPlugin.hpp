#pragma once

#include <vine/appfw/Plugin.hpp>

#include "AppShellUi.hpp"

VN_APPFW_NS_BEGIN

/**
 * @brief App shell plugin: the product's standard UI and its base display commands.
 *
 * The plugin is a thin orchestrator: the Ribbon/dock catalogue is built by AppShellUi, the console-log routing
 * (config item, config sync, sink) is owned by ConsoleLogRouter, and the display commands (`set_shading_*`) live
 * under `commands/` next to the shell's other commands.
 *
 * It owns the SHELL and no area: the standard catalogue (View / Plugins / Help), the docks, the console routing and
 * the application-level choices (which backend the process names, which document `--open` shows). A document brings
 * its own view and render surface - one document, one view, its own resources (appfw-document-model.md §7/§9) - so
 * the central area is the document host's and the content plugin owns what it draws. The display commands are no
 * exception: they own no view either, they drive whatever 3D area the dispatch target answers through
 * `gui::View3D`.
 */
class AppShellPlugin : public Plugin {
    VN_OBJECT_META_DECL;

  public:
    AppShellPlugin();

  public:
    /**
     * @brief Builds the shell's interface: the Ribbon, the workspace docks and the console binding.
     *
     * Three stretches with a turn of the event loop in between (see the implementation). Every one of them is
     * application-thread work - widgets and graphics objects - so the boot staying responsive comes from the plugin
     * handing the thread back, not from the work moving off it.
     *
     * @param context Load context exposing host capabilities.
     * @return A task that completes when the shell's interface is up.
     */
    vn::async::Task<void> load(PluginLoadContext* context) override;

    /**
     * @brief Opens the document named on the command line, once every plugin has loaded.
     *
     * WHY HERE: a document's type, openers and view are registered by plugins, so the open cannot run before the
     * whole load pass is done; the manager runs postLoad() at exactly that point. Opening here also builds the
     * document's render session before the first paint, which is what lets the first frame be the off-screen warm-up
     * frame (see `openDocumentFromCommandLine()` in AppShellUi.hpp).
     *
     * @param context Load context (the open goes through the application's document manager).
     * @return A task that completes when the document (if one was named) is shown.
     */
    vn::async::Task<void> postLoad(PluginLoadContext* context) override;

    void unload(PluginLoadContext* context) override;

  private:
    /// Dock layout built by load() (owned by the window's dock manager).
    AppShellDock dock_;
};

VN_APPFW_NS_END
