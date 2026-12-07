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
 * - The two document types are `device` (one device definition) and `scene` (one workcell). The device type has a
 *   create factory, so the shell's `open_document` builds a new robot from `kit::createDevice`; the scene type is
 *   opened from a payload.
 * - One view serves both types: `RobotRenderView` is registered for both ids, because both documents answer the same
 *   `SceneSource` (`.ai/design/robotstudio.md` 2.4, F4). Six dock panels follow the current document and its view on
 *   their own (F5-F7, F12-F13, F17): each subscribes to the document manager, so the host only creates and docks them.
 * - The builder panels state edits as commands (the link list's context actions, the link information form, the
 *   structure tree's scene menu, the material list's form); no panel mutates a definition, a workcell or a document's
 *   flags (`C8`).
 * - The command set is the product's vocabulary: `open_device` / `open_scene` / `reload_document`, the builder's
 *   `add_link` / `rename_link` / `remove_link` / `set_link_parent` / `set_joint`, the material library's `add_material` /
 *   `set_material_color` / `remove_material` / `assign_visual_material`, and the scene's `add_rigid_object` /
 *   `rename_object` / `mount_object` / `remove_object`. Each is registered by its own `VN_DECLARE_COMMAND`, so the
 *   module's queue is the one list.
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
     * @brief Docks the structure, properties, teaching, link-list, link-information and material-list panels, each
     *        following the current document by itself.
     *
     * @param app    The host application.
     * @param window The current main window.
     */
    void installPanels(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window);

  private:
    RobotStudioBackstage backstage_;
};

} // namespace robotstudio
