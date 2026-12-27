#pragma once

#include <memory>

#include <vine/Signal.hpp>
#include <vine/appfw/Plugin.hpp>

namespace vn::app_shell
{

class ConsoleLogRouter;
class NavigationPreferenceLink;
class RecentPage;
class FilePages;
class SelectionStatusPresenter;

/**
 * @brief The product's base application: the standard command catalogue, the standard UI and the startup beats.
 *
 * @details
 * - THE VOCABULARY IS THE SHELL'S (`G1`, `G5`): the commands under `commands/` - document lifecycle, display, console
 *   and information - are product vocabulary (names, groups, texts, availability policy), so they live here and the
 *   plugin manager registers them in every host. The framework owns the mechanism they run on and never the words
 *   (appfw-app-hosts.md §2.17).
 * - THE UI IS ONE HALF: AppShellUi builds the Ribbon catalogue, the Backstage and the docks; ConsoleLogRouter owns the
 *   console-log routing; `load()` builds them only when the host provides `Widgets`, so a console host gets the
 *   commands and none of the windows.
 * - THE COMMANDS ASK FOR ABILITIES, NOT WIDGETS (`G14`): a display command states its choice through the view ability
 *   the dispatch target answers (`gui::View3D`: the borrowed `Viewer` plus a frame request) and owns no area, so the
 *   same commands can serve a headless render host without moving.
 * - It owns the SHELL and no area: the standard catalogue (View / Plugins / Help), the docks, the console routing
 *   and the application-level choices - which backend the process names, which document `--open` shows - made in its
 *   own startup beats. A document brings its own view and render surface (one document, one view, its own resources -
 *   appfw-document-model.md §7/§9), so the central area is the document host's and the content plugin owns what it
 *   draws.
 */
class AppShellPlugin : public vn::appfw::Plugin {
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
    vn::async::Task<void> load(vn::appfw::PluginLoadContext* context) override;

    /**
     * @brief Opens the document named on the command line, once every plugin has loaded.
     *
     * WHY HERE: a document's type, openers and view are registered by plugins, so the open cannot run before the
     * whole load pass is done; the manager runs postLoad() at exactly that point. Opening here also builds the
     * document's render session before the first paint, which is what lets the first frame be the off-screen warm-up
     * frame.
     *
     * @param context Load context (the open goes through the application's document manager).
     * @return A task that completes when the document (if one was named) is shown.
     */
    vn::async::Task<void> postLoad(vn::appfw::PluginLoadContext* context) override;

    void unload(vn::appfw::PluginLoadContext* context) override;

    /// Stated out of line: the link is an incomplete type here (its definition lives in NavigationPreference.hpp).
    ~AppShellPlugin() override;

  private:
    /// Keeps the stored navigation preference and the live one in step; the shell owns it for the process.
    std::unique_ptr<NavigationPreferenceLink> navigation_link_;

    /// Routes default-logger records to the console panel and owns the console log level; reset on unload.
    std::unique_ptr<ConsoleLogRouter> console_log_router_;

    /// The Backstage "Recent" page: built from the recent-documents list and rebuilt whenever it changes.
    std::unique_ptr<RecentPage> recent_page_;

    /// The Backstage "Open" and "Save" pages: built from the registered document types and rebuilt when one is added.
    std::unique_ptr<FilePages> file_pages_;

    /// The shared status-bar selection-domain picker following the current view; withdrawn on unload.
    std::unique_ptr<SelectionStatusPresenter> selection_presenter_;

    /// Whether the shell registered the `create_document` input form (the type picker); removed on unload.
    bool create_document_form_registered_{ false };

    /// Whether the shell registered the `open_document` input form (the file picker); removed on unload.
    bool open_document_form_registered_{ false };

    /// Connection from the status bar's background badge to this shell's task list command; dropped on unload.
    vn::Connection tasks_requested_;
};

} // namespace vn::app_shell
