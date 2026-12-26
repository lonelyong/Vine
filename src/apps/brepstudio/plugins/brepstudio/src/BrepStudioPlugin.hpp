#pragma once

#include <vine/appfw/Plugin.hpp>

#include "BrepStudioBackstage.hpp"

namespace vn::appfw
{

class Application;

} // namespace vn::appfw

namespace vn::appfw::gui
{

class MainWindow;

} // namespace vn::appfw::gui

namespace brepstudio
{

/**
 * @brief The BrepStudio content plugin: the `brep` document type, formats, view, panels, commands and shell entries.
 *
 * @details
 * - Every host gets the `brep` document surface, readable STEP/IGES/BREP formats and product commands
 *   (`delete_face`, undo/redo, reload, frame, export_mesh, convert). A host with `Widgets`/`Render` also gets the
 *   3D view, structure/information panels, B-Rep ribbon tab and Export Backstage page.
 * - The document, view and panels are plugin-private; the editable source/projection rules live in
 *   `brepstudio::Kit` and the B-rep modules. Opening files is the shell's registered format flow.
 */
class BrepStudioPlugin : public vn::appfw::Plugin {
  public:
    BrepStudioPlugin();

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
     * @brief Registers the `brep` type, its payload opener and its readable formats.
     *
     * @param app Host application.
     */
    void registerDocumentSurface(vn::appfw::Application& app);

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
};

} // namespace brepstudio
