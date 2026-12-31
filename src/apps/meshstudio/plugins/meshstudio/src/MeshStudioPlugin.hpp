#pragma once

#include <memory>
#include <span>
#include <vector>

#include <vine/Signal.hpp>
#include <vine/appfw/Plugin.hpp>

#include "MeshStudioBackstage.hpp"

namespace vn::appfw
{

class Application;

} // namespace vn::appfw

namespace vn::appfw::gui
{

class DockPanel;
class DockPanelToggles;
class MainWindow;

} // namespace vn::appfw::gui

namespace meshstudio
{

class MeshAvailabilityRefresh;
class MeshSelectionToolStatusPresenter;
class MeshShortcut;

/**
 * @brief The Mesh Studio product plugin: one mesh document type, its view, three panels and the shell contributions.
 *
 * @details
 * - It registers the `mesh` document type, its ONE content payload opener and its meshio formats; the shell's open
 *   flow turns a file into that payload and the opener builds the `MeshDocument`.
 * - It contributes the mesh view (a render-capable widget host), the Structure panel on the left and the
 *   Information and Properties panels on the right, the Edit and View ribbon tabs and the Export Backstage page.
 *   Every surface binds command names, so enablement and tooltips come from the command registry.
 * - Capability gating: document surface and commands exist in every host; widgets, panels, ribbon and Backstage
 *   need `Widgets`, and the view additionally needs `Render`.
 * - Panels and other contributions are registrations: `load()` hands panels to the window's `DockPanelManager`
 *   and the Backstage page wrapper is kept until `unload()`, which withdraws only this product's page by provider.
 */
class MeshStudioPlugin : public vn::appfw::Plugin {
  public:
    MeshStudioPlugin();
    ~MeshStudioPlugin() override;

  public:
    vn::async::Task<void> load(vn::appfw::PluginLoadContext* context) override;

    /**
     * @brief Withdraws this product's Backstage page so no entry outlives the plugin's command registration.
     *
     * @param context Current unload context.
     */
    void unload(vn::appfw::PluginLoadContext* context) override;

  private:
    /**
     * @brief Registers the document type, its one payload opener and its meshio formats (no UI).
     *
     * @param app Host application.
     */
    void registerDocumentSurface(vn::appfw::Application& app);

    /**
     * @brief Registers the document type -> view factory (GUI hosts with a render capability only).
     *
     * @param app Host application.
     */
    void registerView(vn::appfw::Application& app);

    /**
     * @brief Installs every widget contribution on the window resolved by `load()`.
     *
     * @details
     * - Order matters: the document surface (type, opener, formats, commands) is registered before this runs, so
     *   the ribbon and Backstage bindings can resolve their command names. Each contribution remains its own
     *   function so tests can drive it directly.
     * - The window is passed in rather than re-resolved through `MainWindow::current()`: contributions depend on
     *   the window this load found, not on ambient state (`apps-product-template.md` 2.11).
     *
     * @param app    Host application (the document manager backs the panels).
     * @param window Main window receiving the panels, ribbon tab and Backstage page.
     */
    void installGuiContributions(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window);

    /// Installs the unsaved-changes close question for dirty mesh documents; GUI hosts only.
    void installCloseQuestion(vn::appfw::Application& app);

    /// Installs the window close gate that asks about dirty documents and running work before quitting.
    void installQuitQuestion(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window);

    /// Creates the mesh information panel and docks it on the right; returns the dock panel or nullptr.
    vn::appfw::gui::DockPanel* installMeshInfoPanel(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window);

    /// Creates the structure panel (node tree, visibility, size readout) and docks it on the left; returns the dock
    /// panel or nullptr.
    vn::appfw::gui::DockPanel* installMeshStructurePanel(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window);

    /// Creates the properties panel (selection, name editor, transform and entries) and docks it on the right; returns
    /// the dock panel or nullptr.
    vn::appfw::gui::DockPanel* installMeshPropertiesPanel(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window);

    /// Adds the product's Edit and View tabs; returns the View tab's panel-toggle owner, or nullptr.
    std::unique_ptr<vn::appfw::gui::DockPanelToggles> installRibbon(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window,
                                                                     std::span<vn::appfw::gui::DockPanel* const> panels);

    /// Adds the product's Export Backstage page; leaves empty owners in a host without a Backstage.
    void installBackstage(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window);

    /**
     * @brief Opens the files this process was launched with once the boot is over.
     *
     * @details
     * - The boot is over at `Application::bootFinished()`, where a top-level command is first admitted. Each file
     *   is opened by dispatching the shell's `open_document` command with the `mesh` type id, so the launch gets
     *   the command's progress bar, cancel button, history entry and failure sentence instead of a second reading
     *   path.
     * - The handler starts a detached coroutine (`openLaunchedFiles()`) holding no plugin state, so the work
     *   survives the plugin being disabled mid-run and needs no bookkeeping beyond the connection.
     * - Called only from `load()`'s `Widgets` branch, which owns the windowed-host question; a console host loads
     *   this plugin too and passes its file as a command argument, so subscribing there would open it twice.
     *
     * @param app Application whose boot is observed; borrowed for the connection's lifetime.
     */
    void subscribeLaunchedFiles(vn::appfw::Application& app);

    /// Backstage page owners; the page widget belongs to the Backstage while the wrapper/actions live here.
    MeshStudioBackstage backstage_pages_;

    /// View tab panel-toggle owner; must outlive the ribbon buttons it drives.
    std::unique_ptr<vn::appfw::gui::DockPanelToggles> panel_toggles_;

    /// Window-level view-state command shortcuts (`F`, `H`, `Shift+H`, `Alt+H`); removed on unload.
    std::vector<std::unique_ptr<MeshShortcut>> shortcuts_;

    /// Keeps command-item availability in step with the current view's selection/visibility (widget hosts).
    std::unique_ptr<MeshAvailabilityRefresh> availability_refresh_;

    /// The status bar's selection-tool action following the current mesh view (widget hosts).
    std::unique_ptr<MeshSelectionToolStatusPresenter> selection_tool_status_;

    /// Connection to `Application::bootFinished()`; cancelled in `unload()` so a reloaded plugin adds its own.
    vn::Connection boot_finished_;
};

} // namespace meshstudio
