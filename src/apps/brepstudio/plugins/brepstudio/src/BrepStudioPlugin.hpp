#pragma once

#include <memory>

#include <vine/appfw/Plugin.hpp>

#include "BrepStudioBackstage.hpp"

namespace vn::appfw
{

class Application;

} // namespace vn::appfw

namespace vn::appfw::gui
{

class DockPanelToggles;
class MainWindow;

} // namespace vn::appfw::gui

namespace brepstudio
{

class BrepDisplayStatusPresenter;

/**
 * @brief The BrepStudio content plugin: the `brep` document type, formats, view, panels, commands and shell entries.
 *
 * @details
 * - Every host gets the `brep` document surface, readable STEP/IGES/BREP formats (STEP also writable) with the
 *   product display precision config/read parameters, product commands (`delete_face`, `modify_face`, undo/redo,
 *   reload, frame, export_mesh) and the standalone CLI `convert` action. A host
 *   with `Widgets`/`Render` also gets the 3D view, structure/information panels, Edit and View ribbon tabs,
 *   Export Backstage page, the right-side display-mode status action and the dirty-document close/quit question.
 * - The document, view and panels are plugin-private; the editable source/projection rules live in
 *   `brepstudio::Kit` and the B-rep modules. Opening files is the shell's registered format flow.
 */
class BrepStudioPlugin : public vn::appfw::Plugin {
  public:
    BrepStudioPlugin();

    /**
     * @brief Releases the View page's panel toggles (defined beside their definition, so the header stays light).
     */
    ~BrepStudioPlugin() override;

  public:
    vn::async::Task<void> load(vn::appfw::PluginLoadContext* context) override;

    /**
     * @brief Withdraws the product's Backstage page before the plugin unloads.
     *
     * @param context Unload context.
     */
    void unload(vn::appfw::PluginLoadContext* context) override;

  private:
    /**
     * @brief Registers the `brep` type, its content payload, opener and readable/writable formats.
     *
     * @param app Host application.
     */
    void registerDocumentSurface(vn::appfw::Application& app);

    /**
     * @brief Installs the product's question asked when a dirty document refuses to close.
     *
     * @details
     * - Installed only where `Widgets` exists; the framework asks it only after the close gate reported work still
     *   acting on the document and the document's own `canClose()` refused.
     *
     * @param app Host application.
     */
    void installCloseQuestion(vn::appfw::Application& app);

    /**
     * @brief Installs the window's close gate: the same question asked before the process ends.
     *
     * @param app    Host application.
     * @param window Current main window.
     */
    void installQuitQuestion(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window);

    /**
     * @brief Registers the product view for the `brep` document type (GUI hosts only).
     *
     * @param app Host application.
     */
    void registerView(vn::appfw::Application& app);

    /**
     * @brief Installs the information and structure panels on @p window.
     *
     * @param app    Host application.
     * @param window Current main window.
     */
    void installGuiContributions(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window);

    /// Backstage page owners; the page widget belongs to the Backstage, the wrapper/action to this plugin.
    BrepStudioBackstage backstage_pages_;

    /// Owner of the View page's panel toggles, kept alive for the window's lifetime.
    std::unique_ptr<vn::appfw::gui::DockPanelToggles> panel_toggles_;

    /// Status-bar display-mode switcher following the current B-rep view; withdrawn on unload.
    std::unique_ptr<BrepDisplayStatusPresenter> display_status_presenter_;
};

} // namespace brepstudio
