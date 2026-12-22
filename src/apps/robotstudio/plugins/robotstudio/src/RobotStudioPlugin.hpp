#pragma once

#include <memory>
#include <vector>

#include <vine/appfw/Plugin.hpp>

#include "RobotStudioBackstage.hpp"
#include "RobotStudioRibbon.hpp"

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

namespace robotstudio
{

/**
 * @brief The RobotStudio content plugin: two document types, their openers, the commands and the product's surfaces.
 *
 * @details
 * - The document surface (two types, four openers) is registered in every host; the view needs `Widgets` AND
 *   `Render`, the ribbon tab and the Backstage page need `Widgets`, and the window the load resolved is handed to
 *   the installers.
 * - The two document types are `device` (one device definition) and `scene` (one workcell). BOTH have a create
 *   factory: a new device states its kind (`kit::deviceKinds()`, `2.23`), a new scene starts empty (`2.24`). A scene
 *   is also opened from a payload; a device from its file or a loaded measurement.
 * - One view serves both types: `SceneRenderView` is registered for both ids, because both documents answer the same
 *   `SceneSource` (`.ai/design/robotstudio.md` 2.4, F4). Eight dock panels follow the current document and its view on
 *   their own (F5-F7, F12-F13, F17, F32, F33): each subscribes to the document manager, so the host only creates and docks them.
 * - THE TWO DOCUMENT TYPES ARE DIFFERENT THINGS: `device` is one device DEFINITION, the thing a scene is later
 *   assembled from, and `scene` is one workcell of instances (`2.2`). Both have a create factory: a new device
 *   states its kind from `kit::deviceKinds()`, and a new scene starts as an empty workcell (`2.23`, `2.24`).
 * - The builder panels state edits as commands (the link list's context actions, the link information form, the
 *   structure tree's scene menu, the material list's form); no panel mutates a definition, a workcell or a document's
 *   flags (`C8`).
 * - The command set is the product's vocabulary: `reload_document`, the creation verbs `create_device` / `create_scene`,
 *   the builder's `add_link` / `rename_link` / `remove_link` / `set_link_parent` / `set_joint`, the material library's
 *   `add_material` / `set_material_color` / `remove_material` / `assign_visual_material`, and the scene's
 *   `add_rigid_object` / `rename_object` / `mount_object` / `remove_object`. Each is registered by its own
 *   `VN_DECLARE_COMMAND`, so the module's queue is the one list. Opening a document is the shell's open flow and the
 *   type's registered `.rsdev` / `.rscell` formats (`appfw-document-model.md` 2.12).
 */
class RobotStudioPlugin : public vn::appfw::Plugin {
  public:
    RobotStudioPlugin();

    /**
     * @brief Releases the ribbon's panel toggles (defined beside their definition, so the header stays light).
     */
    ~RobotStudioPlugin() override;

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
     * @brief Installs the product's question asked when a document's own rule refuses its close.
     *
     * @details
     * - The framework asks it only after the close gate reported work still acting on the document and the document's
     *   own `canClose()` refused, so the order is `appfw-close-and-quit.md` 2.14 and not this product's choice.
     * - Installed only where `Widgets` exists: a question needs somebody to answer it.
     *
     * @param app The host application.
     */
    void installCloseQuestion(vn::appfw::Application& app);

    /**
     * @brief Installs the window's close gate: the same question, asked before the process ends.
     *
     * @details
     * - The window is where a quit is asked (`appfw-close-and-quit.md` F5, 2.15): the last window closing is what ends
     *   the process, and `askToQuit()` answers in the same order a document close uses - work first, then every
     *   unsaved document, then work again.
     * - Installed only where `Widgets` exists, like the document question.
     *
     * @param app    The host application.
     * @param window The current main window.
     */
    void installQuitQuestion(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window);

    /**
     * @brief Registers the one 3D view for both document type ids.
     *
     * @param app The host application.
     */
    void registerView(vn::appfw::Application& app);

    /**
     * @brief Registers the product's own input forms for the commands whose candidates are facts of the open document.
     *
     * @details
     * - `add_link`'s parent is a fact of the OPEN definition (its links) and the scene's three creates choose among the
     *   open workcell's objects, which a cached declaration cannot carry (`2.12`, `2.43`). The product therefore
     *   presents those commands with `ProductInputForm` - the framework's declaration form plus the open document's
     *   names - and the collector prefers it over the generated dialog.
     * - GUI-only, and undone in `unload()`: the factories name code in this module.
     *
     * @param app The host application.
     */
    void installInputForms(vn::appfw::Application& app);

    /**
     * @brief Installs the product's widget contributions on the window the load resolved.
     *
     * @param app    The host application.
     * @param window The current main window.
     */
    void installGuiContributions(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window);

    /**
     * @brief Docks the scene object tree, properties, teaching, link-list, link-information and material-list panels,
     *        each following the current document by itself, and starts every one of them hidden.
     *
     * @details A panel's subject is the current document: with none open it has nothing to show, so the window opens
     * with the picture alone and the View page's panel groups bring a panel back when it is asked for (`2.26`). The
     * panels come back grouped by the subject each one shows (`PanelGroups`), because that is what the page names.
     *
     * @param app    The host application.
     * @param window The current main window.
     * @return The panels that were docked, one list per subject; borrowed, owned by the window's dock manager.
     */
    PanelGroups installPanels(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window);

  private:
    RobotStudioBackstage backstage_;

    /// One toggle owner per panel group (they follow the panes), so the window keeps them alive.
    std::vector<std::unique_ptr<vn::appfw::gui::DockPanelToggles>> panel_toggles_;
};

} // namespace robotstudio
