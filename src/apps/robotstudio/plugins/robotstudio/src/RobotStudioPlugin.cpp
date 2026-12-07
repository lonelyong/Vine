#include "RobotStudioPlugin.hpp"

#include <memory>
#include <utility>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/PluginLoadContext.hpp>
#include <vine/appfw/StartupProgress.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/DockPanelManager.hpp>
#include <vine/appfw/gui/DocumentViewRegistry.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/plugin_export.hpp>
#include <vine/logging/Log.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <robotstudio/kit/DeviceEdit.hpp>

#include "DeviceDocument.hpp"
#include "LinkInfoPanel.hpp"
#include "LinkListPanel.hpp"
#include "MaterialListPanel.hpp"
#include "RobotOpeners.hpp"
#include "RobotPayloads.hpp"
#include "PropertiesPanel.hpp"
#include "RobotRenderView.hpp"
#include "SceneObjectTreePanel.hpp"
#include "RobotStudioBackstage.hpp"
#include "RobotStudioRibbon.hpp"
#include "SceneDocument.hpp"
#include "TeachingPanel.hpp"

namespace robotstudio
{

namespace
{

/// Dock-panel identities carry the product id for the reason the ribbon tab does: two products cannot land in one slot
/// (`apps-product-template.md` 2.11). They are also the key a saved layout addresses.
constexpr const char8_t* kSceneObjectTreePanelId = u8"robotstudio.dock.structure";
constexpr const char8_t* kPropertiesPanelId      = u8"robotstudio.dock.properties";
constexpr const char8_t* kTeachingPanelId        = u8"robotstudio.dock.teaching";
constexpr const char8_t* kLinkListPanelId        = u8"robotstudio.dock.links";
constexpr const char8_t* kLinkInfoPanelId        = u8"robotstudio.dock.link_info";
constexpr const char8_t* kMaterialListPanelId    = u8"robotstudio.dock.materials";

/**
 * @brief Docks one panel and starts it following the current document.
 *
 * @details
 * - The manager owns the panel once it is docked; a refusal leaves it unowned, so it is deleted here.
 * - A panel that was docked subscribes itself (`PanelBase::follow`), so there is no callback for the host to keep.
 *
 * @param docks     The window's dock manager.
 * @param documents The document manager the panel follows.
 * @param window    The window the panel resolves its view through.
 * @param id        The panel's identity.
 * @param title     The pane title.
 */
template <typename Panel>
void installPanel(vn::appfw::gui::DockPanelManager& docks, vn::appfw::DocumentManager& documents,
                  vn::appfw::gui::MainWindow& window, const char8_t* id, const vn::String& title)
{
    auto* panel = new Panel();
    if (docks.createDockPanel(id, title, panel, vn::appfw::gui::DockAreas::Right) == nullptr) {
        delete panel;
        VN_LOGW("robotstudio: the '{}' panel was not installed (its id is taken, or the window has no dock area)",
                title.as_std_str());
        return;
    }
    panel->follow(documents, window);
}

} // namespace

VN_OBJECT_META_IMPL(RobotStudioPlugin, vn::appfw::Plugin)

RobotStudioPlugin::RobotStudioPlugin() = default;

vn::async::Task<void> RobotStudioPlugin::load(vn::appfw::PluginLoadContext* context)
{
    auto* app = context != nullptr ? context->application() : nullptr;
    if (app == nullptr) {
        co_return;
    }

    registerDocumentSurface(*app);

    if (vn::appfw::StartupProgress* progress = vn::appfw::StartupProgress::current(); progress != nullptr) {
        progress->setLabel(vn::appfw::translate("robotstudio", "Preparing Robot Studio"));
    }

    if (app->hasCapability(vn::appfw::HostCapability::Widgets)) {
        if (app->hasCapability(vn::appfw::HostCapability::Render)) {
            registerView(*app);
        }
        if (auto* window = vn::appfw::gui::MainWindow::current(); window != nullptr) {
            installGuiContributions(*app, *window);
        }
    }

    co_return;
}

void RobotStudioPlugin::unload(vn::appfw::PluginLoadContext* context)
{
    static_cast<void>(context);
    if (auto* window = vn::appfw::gui::MainWindow::current(); window != nullptr) {
        removeRobotStudioBackstage(*window, backstage_);
    }
    else {
        backstage_.open.reset();
        backstage_.device_item.reset();
        backstage_.scene_item.reset();
    }
}

void RobotStudioPlugin::registerDocumentSurface(vn::appfw::Application& app)
{
    auto* documents = app.documentManager();
    if (documents == nullptr) {
        return;
    }

    vn::appfw::DocumentTypeRegistration device_registration;
    device_registration.type_id      = DeviceDocument::kTypeId;
    device_registration.display_name = vn::appfw::translate("robotstudio", "Device");
    device_registration.description  = vn::appfw::translate("robotstudio", "One robot device definition");
    // A NEW device definition starts here: the shell's own `open_document` asks this factory for an empty robot (one
    // base link), and the product's link edit grows it. The shell command is the surface, so the product adds no
    // second "new document" command.
    device_registration.create = []() -> vn::appfw::Document* {
        std::unique_ptr<vn::robotics::workcell::Device> device =
          robotstudio::kit::createDevice(vn::appfw::translate("robotstudio", "Untitled robot"));
        if (device == nullptr) {
            return nullptr;
        }
        return new DeviceDocument(vn::appfw::translate("robotstudio", "Untitled robot"), {},
                                  std::shared_ptr<vn::robotics::workcell::Device>(std::move(device)));
    };
    documents->registerType(device_registration);

    vn::appfw::DocumentTypeRegistration scene_registration;
    scene_registration.type_id      = SceneDocument::kTypeId;
    scene_registration.display_name = vn::appfw::translate("robotstudio", "Scene");
    scene_registration.description  = vn::appfw::translate("robotstudio", "One workcell of devices and rigid objects");
    documents->registerType(scene_registration);

    documents->registerOpener<DeviceFilePayload>({
      .type_id       = vn::String(DeviceDocument::kTypeId),
      .open          = [](const DeviceFilePayload& payload) -> vn::appfw::Document* { return openDeviceFilePayload(payload); },
      .source_scheme = u8"file",
    });
    documents->registerOpener<LoadedDevicePayload>({
      .type_id = vn::String(DeviceDocument::kTypeId),
      .open    = [](const LoadedDevicePayload& payload) -> vn::appfw::Document* { return openLoadedDevicePayload(payload); },
    });

    documents->registerOpener<WorkcellFilePayload>({
      .type_id       = vn::String(SceneDocument::kTypeId),
      .open          = [](const WorkcellFilePayload& payload) -> vn::appfw::Document* { return openWorkcellFilePayload(payload); },
      .source_scheme = u8"file",
    });
    documents->registerOpener<LoadedWorkcellPayload>({
      .type_id = vn::String(SceneDocument::kTypeId),
      .open    = [](const LoadedWorkcellPayload& payload) -> vn::appfw::Document* { return openLoadedWorkcellPayload(payload); },
    });
}

void RobotStudioPlugin::registerView(vn::appfw::Application& app)
{
    // Only a GUI host has a view registry: a headless run has no "what the central area shows" question at all.
    auto* gui_app = dynamic_cast<vn::appfw::gui::GuiApplication*>(&app);
    if (gui_app == nullptr) {
        return;
    }
    auto* views = gui_app->viewRegistry();
    if (views == nullptr) {
        return;
    }

    // ONE view for BOTH type ids: the factory takes the document family, not a concrete type, because both documents
    // answer the same scene source. Registering the same factory twice is what makes "show a robot" and "show a
    // workcell" one conversion (2.4).
    if (!views->registerView(DeviceDocument::kTypeId, &createRobotRenderView)) {
        VN_LOGW("robotstudio: the view for '{}' was not registered (taken, or empty id)", "device");
    }
    if (!views->registerView(SceneDocument::kTypeId, &createRobotRenderView)) {
        VN_LOGW("robotstudio: the view for '{}' was not registered (taken, or empty id)", "scene");
    }
}

void RobotStudioPlugin::installGuiContributions(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window)
{
    // The panels read the document and the view the ribbon's commands act on, so they are installed beside the tab:
    // every surface here binds a name or reads state, none of them owns content (2.12).
    installPanels(app, window);
    installRobotStudioRibbon(window, app.commandPolicy());
    backstage_ = installRobotStudioBackstage(window, app.commandPolicy());
}

void RobotStudioPlugin::installPanels(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window)
{
    auto* docks = window.dockPanelManager();
    if (docks == nullptr) {
        VN_LOGW("robotstudio: the main window has no dock panel manager; the panels are not installed");
        return;
    }
    auto* documents = app.documentManager();
    if (documents == nullptr) {
        return;
    }

    installPanel<SceneObjectTreePanel>(*docks, *documents, window, kSceneObjectTreePanelId,
                                 vn::appfw::translate(u8"robotstudio", u8"Structure"));
    installPanel<PropertiesPanel>(*docks, *documents, window, kPropertiesPanelId,
                                  vn::appfw::translate(u8"robotstudio", u8"Properties"));
    installPanel<TeachingPanel>(*docks, *documents, window, kTeachingPanelId,
                                vn::appfw::translate(u8"robotstudio", u8"Teaching"));
    // The builder's two surfaces: the chain it grows and the facts of the link it names. They read the same document
    // and the same view selection as the other panels, so a link picked in the picture moves all three. The titles are
    // the reference tool's own words for these two surfaces: a link list, and one link's information.
    installPanel<LinkListPanel>(*docks, *documents, window, kLinkListPanelId,
                                vn::appfw::translate(u8"robotstudio", u8"Link List"));
    installPanel<LinkInfoPanel>(*docks, *documents, window, kLinkInfoPanelId,
                                vn::appfw::translate(u8"robotstudio", u8"Link Information"));
    // The material library the builder edits: a device's named materials, their colours and how many link visuals use
    // each. It is a definition surface, so it is read-only for a scene instance (2.20).
    installPanel<MaterialListPanel>(*docks, *documents, window, kMaterialListPanelId,
                                    vn::appfw::translate(u8"robotstudio", u8"Materials"));
}

} // namespace robotstudio

// The plugin entry points and this module's command queue. The macro expands at global scope, so the class name is
// fully qualified; the queue must belong to exactly one module, which is why this is here and not in a header.
VN_DECLARE_PLUGIN(robotstudio::RobotStudioPlugin,
                  u8"9c2d6f41-3b8e-4f5a-8d17-6a0e4c2b9d53",
                  u8"robotstudio",
                  u8"Robot Studio",
                  u8"1.0.0",
                  u8"1.0.0",
                  u8"Robot Studio: robot devices and workcell scenes",
                  u8"Vine",
                  u8"dev@vine.example",
                  u8"https://github.com/vine/robotstudio",
                  u8"",
                  { u8"app_shell" })
