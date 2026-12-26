#pragma once

#include <vine/appfw/Plugin.hpp>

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
 * @brief The BrepStudio content plugin: the `brep` document type, its readable formats, its view and panels.
 *
 * @details
 * - The skeleton registers the document surface in every host and adds the view and dock panels where the host has
 *   `Widgets`/`Render`. Opening files is the shell's registered format flow; no product command exists yet.
 * - The document, view and panels are plugin-private; the editable source/projection rules live in
 *   `brepstudio::Kit` and the B-rep modules.
 */
class BrepStudioPlugin : public vn::appfw::Plugin {
  public:
    BrepStudioPlugin();

  public:
    vn::async::Task<void> load(vn::appfw::PluginLoadContext* context) override;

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
};

} // namespace brepstudio
