#include "RobotStudioPlugin.hpp"

#include <memory>
#include <utility>
#include <vector>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/PluginLoadContext.hpp>
#include <vine/appfw/StartupProgress.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/DockPanel.hpp>
#include <vine/appfw/gui/DockPanelManager.hpp>
#include <vine/appfw/gui/DockPanelToggles.hpp>
#include <vine/appfw/gui/DocumentViewRegistry.hpp>
#include <vine/appfw/gui/CommandInputFormRegistry.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>
#include <vine/appfw/gui/Icon.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/plugin_export.hpp>
#include <vine/logging/Log.hpp>

#include "LinkInfoPanel.hpp"
#include "LinkListPanel.hpp"
#include "MaterialListPanel.hpp"
#include "DeviceInfoPanel.hpp"
#include "PanelIcons.hpp"
#include "SceneObjectInfoPanel.hpp"
#include "SceneObjectPosePanel.hpp"
#include "SceneRenderView.hpp"
#include "RoboticsDocumentTypes.hpp"
#include "SceneObjectTreePanel.hpp"
#include "RobotStudioBackstage.hpp"
#include "RobotStudioRibbon.hpp"
#include "TeachingPanel.hpp"
#include "CloseQuestion.hpp"
#include "ProductInputForm.hpp"

namespace robotstudio
{

namespace
{

/// Dock-panel identities carry the product id for the reason the ribbon tab does: two products cannot land in one slot
/// (`apps-product-template.md` 2.11). They are also the key a saved layout addresses.
constexpr const char8_t* kSceneObjectTreePanelId = u8"robotstudio.dock.structure";
/// The dock id stays the user-visible word "properties": a saved layout addresses this string, so the class name
/// (`SceneObjectInfoPanel`, the facts it shows) and the dock's title are allowed to differ (`C14`).
constexpr const char8_t* kSceneObjectInfoPanelId = u8"robotstudio.dock.properties";
constexpr const char8_t* kSceneObjectPosePanelId = u8"robotstudio.dock.pose";
constexpr const char8_t* kTeachingPanelId        = u8"robotstudio.dock.teaching";
constexpr const char8_t* kLinkListPanelId        = u8"robotstudio.dock.links";
constexpr const char8_t* kLinkInfoPanelId        = u8"robotstudio.dock.link_info";
constexpr const char8_t* kMaterialListPanelId    = u8"robotstudio.dock.materials";
constexpr const char8_t* kDeviceInfoPanelId      = u8"robotstudio.dock.info";

/// The commands whose input the product presents itself. ONE list, so `load()` and `unload()` cannot disagree about
/// what was registered - a factory left behind would name code in this module after it is unloaded.
constexpr const char8_t* kInputFormCommands[] = { u8"add_link", u8"add_device", u8"add_rigid_object",
                                                  u8"add_coordinate" };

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
 * @param icon      The picture the panel's ribbon toggle shows (`PanelIcons.hpp`).
 * @param area      The side the panel docks on by default: a list on the left, a fact or edit surface on the right.
 * @return The docked panel, or nullptr when the manager refused it.
 */
template <typename Panel>
vn::appfw::gui::DockPanel* installPanel(vn::appfw::gui::DockPanelManager& docks,
                                        vn::appfw::DocumentManager& documents, vn::appfw::gui::MainWindow& window,
                                        const char8_t* id, const vn::String& title, const char8_t* icon,
                                        vn::appfw::gui::DockAreas area)
{
    auto* panel = new Panel();
    vn::appfw::gui::DockPanel* docked = docks.createPanel(id, title, panel, area);
    if (docked == nullptr) {
        delete panel;
        VN_LOGW("robotstudio: the '{}' panel was not installed (its id is taken, or the window has no dock area)",
                title.as_std_str());
        return nullptr;
    }

    // The panel states its own picture, and the toggles group shows it: pairing panels with icons here or in the ribbon
    // would be a second table that drifts the first time a panel is added (2.26, G1).
    docked->setIcon(vn::appfw::gui::Icon(icon));
    panel->follow(documents, window);
    return docked;
}

} // namespace

RobotStudioPlugin::RobotStudioPlugin() = default;

RobotStudioPlugin::~RobotStudioPlugin() = default;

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
        // ONE install for the whole product: the question is the application's answer to a document's close veto, and
        // only a host with a user interface has somebody to ask (2.7).
        installCloseQuestion(*app);
        if (app->hasCapability(vn::appfw::HostCapability::Render)) {
            registerView(*app);
        }
        if (auto* window = vn::appfw::gui::MainWindow::current(); window != nullptr) {
            installGuiContributions(*app, *window);
            // The product's own input forms: `add_link` chooses among the OPEN DEVICE's links and the scene's three
            // creates among the open workcell's objects, which the cached declarations cannot carry. Registered only
            // where a window exists (a form is a widget).
            installInputForms(*app);
        }
    }

    co_return;
}

void RobotStudioPlugin::unload(vn::appfw::PluginLoadContext* context)
{
    static_cast<void>(context);
    // The installed question and the window's quit gate both name code in this module, and the manager and the window
    // outlive the plugin: an unloaded plugin must leave nothing behind that either could still call.
    if (auto* app = vn::appfw::Application::current(); app != nullptr) {
        if (auto* documents = app->documentManager(); documents != nullptr) {
            documents->setCloseQuestion({});
        }
        // The registered factories name code in this module: leaving a row behind would dispatch into an unmapped page
        // the next time a click asks for that command's input.
        if (auto* gui_app = dynamic_cast<vn::appfw::gui::GuiApplication*>(app); gui_app != nullptr) {
            if (auto* forms = gui_app->commandInputFormRegistry(); forms != nullptr) {
                for (const char8_t* command : kInputFormCommands) {
                    static_cast<void>(forms->unregisterForm(vn::String(command)));
                }
            }
        }
    }
    if (auto* window = vn::appfw::gui::MainWindow::current(); window != nullptr) {
        window->setCloseGate({});
        removeRobotStudioBackstage(*window, backstage_);
    }
    else {
        backstage_.new_page.reset();
        backstage_.new_items.clear();
    }
}

void RobotStudioPlugin::registerDocumentSurface(vn::appfw::Application& app)
{
    auto* documents = app.documentManager();
    if (documents == nullptr) {
        return;
    }

    // The two document types and their openers are one surface: a type states what a new one may be told and how it
    // is made, and its openers say what it can be built FROM. Both live in RoboticsDocumentTypes so a suite installs
    // exactly what load() installs.
    installRobotStudioDocumentTypes(*documents);
    installRobotStudioOpeners(*documents);
}

void RobotStudioPlugin::installCloseQuestion(vn::appfw::Application& app)
{
    auto* documents = app.documentManager();
    if (documents == nullptr) {
        return;
    }
    // The one wired question, asked only when a document's own rule refused its close; it captures nothing, so the
    // manager keeps no state of this module's making (unload clears the callback all the same).
    documents->setCloseQuestion([](vn::appfw::Document& document) { return closeQuestion().resolve(document); });
}

void RobotStudioPlugin::installQuitQuestion(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window)
{
    auto* documents = app.documentManager();
    auto* commands  = app.commandManager();
    if (documents == nullptr || commands == nullptr) {
        return;
    }
    // THE PRODUCT ASKS, THE WINDOW IS THE MOMENT (`appfw-close-and-quit.md` F5, 2.15): the gate is asked for every
    // close request, and the last window closing is what ends the process.
    window.setCloseGate([documents, commands] { return askToQuit(*documents, *commands); });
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

    // ONE view for EVERY robot document type: the factory takes the document family, not a concrete type, because
    // every document answers the same scene source. Registering one factory for the product's type list is what makes
    // "show a robot" and "show a workcell" one conversion (2.4); a third type joins the list, not this function.
    for (const char8_t* type_id : kRoboticsDocumentTypeIds) {
        if (!views->registerView(type_id, &createSceneRenderView)) {
            VN_LOGW("robotstudio: the view for '{}' was not registered (taken, or empty id)",
                    vn::String(type_id).as_std_str());
        }
    }
}

void RobotStudioPlugin::installInputForms(vn::appfw::Application& app)
{
    // The form table is GUI-only: a headless host has none, and a console never consults one.
    auto* gui_app = dynamic_cast<vn::appfw::gui::GuiApplication*>(&app);
    if (gui_app == nullptr) {
        return;
    }
    auto* forms = gui_app->commandInputFormRegistry();
    if (forms == nullptr) {
        return;
    }

    // Canonical command name: the collector resolves an alias before it asks the table, so a row is keyed by the
    // command's own name. The factory builds one form per read; the form copies whatever it keeps from the request.
    //
    // ONE FORM FOR EVERY COMMAND THAT NAMES A DOCUMENT OBJECT (`2.43`): the rows are the request's declaration, and the
    // only thing the product adds is the names of the open document's objects - the scene's objects for the three
    // creates, the definition's links for `add_link`. A command whose parent is a plain name needs no row here at all.
    for (const char8_t* name : kInputFormCommands) {
        const vn::String command(name);
        const bool       registered = forms->registerForm(
          command, [](const vn::appfw::CommandInputRequest& request) -> std::unique_ptr<vn::appfw::gui::CommandInputForm> {
              return std::make_unique<ProductInputForm>(request);
          });
        if (!registered) {
            VN_LOGW("robotstudio: the input form for '{}' was not registered (already taken)", command.as_std_str());
        }
    }
}

void RobotStudioPlugin::installGuiContributions(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window)
{
    // The quit question comes first: it is the one surface that must already be in place when the window is closed,
    // whatever else failed to install.
    installQuitQuestion(app, window);

    // The panels read the document and the view the ribbon's commands act on, so they are installed beside the tab:
    // every surface here binds a name or reads state, none of them owns content (2.12).
    const PanelGroups panels = installPanels(app, window);
    panel_toggles_           = installRobotStudioRibbon(window, app.commandPolicy(), panels);
    backstage_               = installRobotStudioBackstage(window, app.commandPolicy());
}

PanelGroups RobotStudioPlugin::installPanels(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window)
{
    PanelGroups groups;

    auto* docks = window.dockPanelManager();
    if (docks == nullptr) {
        VN_LOGW("robotstudio: the main window has no dock panel manager; the panels are not installed");
        return groups;
    }
    auto* documents = app.documentManager();
    if (documents == nullptr) {
        return groups;
    }

    // THE LISTS ARE THE PANEL'S SUBJECT, which is what the View page's groups name (2.26): Properties reports the open
    // document itself, the four device panels show ONE device (a definition, or a scene's selected instance), and the
    // object tree and Teaching are the scene's - its objects, its motion. A document type does not decide the list.
    // A LIST READS ON THE LEFT, A FACT OR EDIT SURFACE ON THE RIGHT: the two chain surfaces (the object tree and the
    // link list) are the things a user picks FROM, while the properties, one link's facts, the materials and teaching
    // are what a pick is shown IN. The side states that job beside the subject, so a returned window reads the same
    // way the first time.
    groups.document.push_back(installPanel<SceneObjectInfoPanel>(
      *docks, *documents, window, kSceneObjectInfoPanelId,
      vn::appfw::translate(u8"robotstudio", u8"Properties"), kPropertiesPanelIcon, vn::appfw::gui::DockAreas::Right));
    groups.scene.push_back(installPanel<SceneObjectTreePanel>(
      *docks, *documents, window, kSceneObjectTreePanelId,
      vn::appfw::translate(u8"robotstudio", u8"Scene Object Tree"), kStructurePanelIcon,
      vn::appfw::gui::DockAreas::Left));
    groups.scene.push_back(installPanel<TeachingPanel>(*docks, *documents, window, kTeachingPanelId,
                                                       vn::appfw::translate(u8"robotstudio", u8"Teaching"),
                                                       kTeachingPanelIcon, vn::appfw::gui::DockAreas::Right));
    // The cell's objects have no other mover: a scene states where one sits through this panel, and a device definition
    // has no scene object to place (2.44).
    groups.scene.push_back(installPanel<SceneObjectPosePanel>(*docks, *documents, window, kSceneObjectPosePanelId,
                                                              vn::appfw::translate(u8"robotstudio", u8"Pose"),
                                                              kPosePanelIcon, vn::appfw::gui::DockAreas::Right));
    // The builder's two surfaces: the chain it grows and the facts of the link it names. They read the same document
    // and the same view selection as the other panels, so a link picked in the picture moves all three. The titles are
    // the reference tool's own words for these two surfaces: a link list, and one link's information.
    groups.device.push_back(installPanel<LinkListPanel>(*docks, *documents, window, kLinkListPanelId,
                                                        vn::appfw::translate(u8"robotstudio", u8"Link List"),
                                                        kLinkListPanelIcon, vn::appfw::gui::DockAreas::Left));
    groups.device.push_back(installPanel<LinkInfoPanel>(*docks, *documents, window, kLinkInfoPanelId,
                                                        vn::appfw::translate(u8"robotstudio", u8"Link Information"),
                                                        kLinkInfoPanelIcon, vn::appfw::gui::DockAreas::Right));
    // The material library the builder edits: a device's named materials, their colours and how many link visuals use
    // each. It is a definition surface, so it is read-only for a scene instance (2.20).
    groups.device.push_back(installPanel<MaterialListPanel>(*docks, *documents, window, kMaterialListPanelId,
                                                            vn::appfw::translate(u8"robotstudio", u8"Materials"),
                                                            kMaterialListPanelIcon, vn::appfw::gui::DockAreas::Right));
    // The definition's identity, solver preference, misc parameters and - for a scanner - its measurement volume:
    // the reference builder's device information surface, edited in place and read-only for a scene instance (2.45).
    groups.device.push_back(installPanel<DeviceInfoPanel>(
      *docks, *documents, window, kDeviceInfoPanelId,
      vn::appfw::translate(u8"robotstudio", u8"Device Information"), kDeviceInfoPanelIcon,
      vn::appfw::gui::DockAreas::Right));

    // EVERY PANEL STARTS HIDDEN, and they are hidden together: a panel's subject is the current document, so with none
    // open it has nothing to show (2.26). Docking first and hiding afterwards keeps the one tab group the side holds -
    // hiding each panel as it arrived would build a splitter per panel and remove it again.
    for (const std::vector<vn::appfw::gui::DockPanel*>* const row : { &groups.document, &groups.device, &groups.scene }) {
        for (vn::appfw::gui::DockPanel* panel : *row) {
            if (panel != nullptr) {
                panel->collapse();
            }
        }
    }

    return groups;
}

} // namespace robotstudio

/// Product plugin metadata: the same mark the application uses (articulated robot arm with gripper).
constexpr const char8_t* kRobotStudioPluginIcon =
    u8R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 256"><defs><linearGradient id="robotstudioBg" x1="30" y1="18" x2="226" y2="238" gradientUnits="userSpaceOnUse"><stop offset="0" stop-color="#f6a02e"/><stop offset="1" stop-color="#d45d0e"/></linearGradient></defs><rect x="10" y="10" width="236" height="236" rx="54" fill="url(#robotstudioBg)"/><rect x="12.5" y="12.5" width="231" height="231" rx="51.5" fill="none" stroke="#ffffff" stroke-opacity=".24" stroke-width="3"/><g transform="translate(0 -6)"><g fill="none" stroke="#ffffff" stroke-linecap="round" stroke-linejoin="round"><path d="M54 198h92" stroke-width="22"/><path d="M96 198v-34" stroke-width="24"/><path d="M108 148l56-44" stroke-width="26"/><path d="M166 110l18 46" stroke-width="22"/><path d="M160 174h52" stroke-width="16"/><path d="M172 178v24" stroke-width="15"/><path d="M200 178v24" stroke-width="15"/></g><g fill="#ffffff"><circle cx="96" cy="158" r="21"/><circle cx="164" cy="104" r="17"/><circle cx="186" cy="158" r="15"/></g><g fill="url(#robotstudioBg)"><circle cx="96" cy="158" r="6"/><circle cx="164" cy="104" r="5"/><circle cx="186" cy="158" r="5"/></g></g></svg>)SVG";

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
                  kRobotStudioPluginIcon,
                  { u8"app_shell" })
