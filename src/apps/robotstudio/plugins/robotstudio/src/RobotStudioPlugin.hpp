#pragma once

#include <vine/appfw/Plugin.hpp>

#include "RobotStudioBackstage.hpp"

namespace vn::appfw
{

class Application;

} // namespace vn::appfw

namespace vn::appfw::gui
{

class MainWindow;

} // namespace vn::appfw::gui

namespace robotstudio
{

/**
 * @brief The RobotStudio content plugin: two document types, their openers, the commands and the product's surfaces.
 *
 * @details
 * - The document surface (two types, four openers) is registered in every host; the view needs `Widgets` AND
 *   `Render`, the ribbon tab and the Backstage page need `Widgets`, and the window the load resolved is handed to
 *   the installers.
 * - The two document types are `device` (one device definition) and `scene` (one workcell); neither has a create
 *   factory, because only a payload opens one.
 * - One view serves both types: `RobotRenderView` is registered for both ids, because both documents answer the same
 *   `SceneSource` (`.ai/design/robotstudio.md` 2.4, F4). Three dock panels follow the current document and its view on
 *   their own (F5-F7): each subscribes to the document manager, so the host only creates and docks them.
 */
class RobotStudioPlugin : public vn::appfw::Plugin {
    VN_OBJECT_META_DECL;

  public:
    RobotStudioPlugin();

  public:
    vn::async::Task<void> load(vn::appfw::PluginLoadContext* context) override;

    void unload(vn::appfw::PluginLoadContext* context) override;

  private:
    /**
     * @brief Registers the two document types and the openers that build them.
     *
     * @param app The host application.
     */
    void registerDocumentSurface(vn::appfw::Application& app);

    /**
     * @brief Registers the one 3D view for both document type ids.
     *
     * @param app The host application.
     */
    void registerView(vn::appfw::Application& app);

    /**
     * @brief Installs the product's widget contributions on the window the load resolved.
     *
     * @param app    The host application.
     * @param window The current main window.
     */
    void installGuiContributions(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window);

    /**
     * @brief Docks the structure, properties and joint panels, each following the current document by itself.
     *
     * @param app    The host application.
     * @param window The current main window.
     */
    void installPanels(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window);

  private:
    RobotStudioBackstage backstage_;
};

} // namespace robotstudio
