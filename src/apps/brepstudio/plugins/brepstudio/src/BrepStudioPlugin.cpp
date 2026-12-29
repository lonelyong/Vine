#include "BrepStudioPlugin.hpp"

#include <memory>
#include <utility>
#include <vector>

#include <brepstudio/kit/BrepDocumentPayload.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/PluginLoadContext.hpp>
#include <vine/appfw/StartupProgress.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/DockPanel.hpp>
#include <vine/appfw/gui/DockPanelManager.hpp>
#include <vine/appfw/gui/DockPanelToggles.hpp>
#include <vine/appfw/gui/DocumentViewRegistry.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>
#include <vine/appfw/gui/Icon.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/StatusBar.hpp>
#include <vine/appfw/plugin_export.hpp>
#include <vine/brepio/BrepLoader.hpp>
#include <vine/logging/Log.hpp>

#include "BrepCloseQuestion.hpp"
#include "BrepDisplayStatusPresenter.hpp"
#include "BrepDocument.hpp"
#include "BrepDocumentOpeners.hpp"
#include "BrepInfoPanel.hpp"
#include "BrepRead.hpp"
#include "BrepRenderView.hpp"
#include "BrepStructurePanel.hpp"
#include "BrepStudioBackstage.hpp"
#include "BrepStudioRibbon.hpp"
#include "BrepPanelIcons.hpp"

namespace brepstudio
{

namespace
{

/// Dock-panel identities carry the product id so their slots cannot collide with another product.
constexpr const char8_t* kInfoPanelId      = u8"brepstudio.dock.info";
constexpr const char8_t* kStructurePanelId = u8"brepstudio.dock.structure";

} // namespace

BrepStudioPlugin::BrepStudioPlugin() = default;

BrepStudioPlugin::~BrepStudioPlugin() = default;

vn::async::Task<void> BrepStudioPlugin::load(vn::appfw::PluginLoadContext* context)
{
    auto* app = context != nullptr ? context->application() : nullptr;
    if (app == nullptr) {
        co_return;
    }

    if (context != nullptr) {
        if (auto* registry = context->configRegistry(); registry != nullptr) {
            if (!registerBrepDisplayConfig(*registry)) {
                VN_LOGW("brepstudio: the display precision settings were not registered (already taken)");
            }
        }
    }

    registerDocumentSurface(*app);

    if (vn::appfw::StartupProgress* progress = vn::appfw::StartupProgress::current(); progress != nullptr) {
        progress->setLabel(vn::appfw::translate("brepstudio", "Preparing BRep Studio"));
    }

    if (app->hasCapability(vn::appfw::HostCapability::Widgets)) {
        installCloseQuestion(*app);
        if (app->hasCapability(vn::appfw::HostCapability::Render)) {
            registerView(*app);
        }
        if (auto* window = vn::appfw::gui::MainWindow::current(); window != nullptr) {
            installGuiContributions(*app, *window);
        }
    }
    co_return;
}

void BrepStudioPlugin::unload(vn::appfw::PluginLoadContext* context)
{
    static_cast<void>(context);
    if (auto* app = vn::appfw::Application::current(); app != nullptr) {
        if (auto* documents = app->documentManager(); documents != nullptr) {
            documents->setCloseQuestion({});
        }
    }
    if (auto* window = vn::appfw::gui::MainWindow::current(); window != nullptr) {
        window->setCloseGate({});
        if (auto* status = window->statusBar(); status != nullptr) {
            static_cast<void>(status->removeItems(kBrepStudioStatusProvider));
        }
        removeBrepStudioBackstage(*window, backstage_pages_);
    }
    else {
        backstage_pages_.export_page.reset();
        backstage_pages_.export_item.reset();
    }
    display_status_presenter_.reset();
}

void BrepStudioPlugin::registerDocumentSurface(vn::appfw::Application& app)
{
    auto* documents = app.documentManager();
    if (documents == nullptr) {
        return;
    }

    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id      = BrepDocument::kTypeId;
    registration.display_name = vn::appfw::translate("brepstudio", "BRep");
    registration.description  = vn::appfw::translate("brepstudio", "BRep document: an assembly source with a tessellated display");
    // The type's content payload: a format's write receives this (never the BrepDocument), and it is the same
    // payload the opener accepts; the source snapshot is the part a writer needs.
    registration.content      = brepDocumentPayload;
    // No create factory: the skeleton opens B-rep files only.
    if (!documents->registerType(registration)) {
        VN_LOGW("brepstudio: the 'brep' document type was not registered");
        return;
    }

    documents->registerOpener<brepstudio::kit::BrepDocumentPayload>({
      .type_id = BrepDocument::kTypeId,
      .open    = [](const brepstudio::kit::BrepDocumentPayload& payload) -> std::unique_ptr<vn::appfw::Document> {
          return openBrepDocumentPayload(payload);
      },
    });

    for (vn::appfw::DocumentFormatRegistration& format :
         brepFormatRegistrations(vn::String(BrepDocument::kTypeId), app.configManager())) {
        if (!documents->registerFormat(format)) {
            VN_LOGW("brepstudio: the '{}' format for 'brep' was not registered", format.name.as_std_str());
        }
    }
}

void BrepStudioPlugin::installCloseQuestion(vn::appfw::Application& app)
{
    auto* documents = app.documentManager();
    if (documents == nullptr) {
        return;
    }
    documents->setCloseQuestion([](vn::appfw::Document& document) { return closeQuestion().resolve(document); });
}

void BrepStudioPlugin::installQuitQuestion(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window)
{
    auto* documents = app.documentManager();
    auto* commands  = app.commandManager();
    if (documents == nullptr || commands == nullptr) {
        return;
    }
    window.setCloseGate([documents, commands] { return askToQuit(*documents, *commands); });
}

void BrepStudioPlugin::registerView(vn::appfw::Application& app)
{
    auto* gui_app = dynamic_cast<vn::appfw::gui::GuiApplication*>(&app);
    if (gui_app == nullptr) {
        return;
    }
    auto* views = gui_app->viewRegistry();
    if (views == nullptr) {
        return;
    }
    if (!views->registerView(BrepDocument::kTypeId, &createBrepRenderView)) {
        VN_LOGW("brepstudio: the view for 'brep' was not registered");
    }
}

void BrepStudioPlugin::installGuiContributions(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window)
{
    installQuitQuestion(app, window);

    auto* docks = window.dockPanelManager();
    auto* documents = app.documentManager();
    if (docks == nullptr || documents == nullptr) {
        VN_LOGW("brepstudio: the main window has no dock panel manager; panels are not installed");
        return;
    }

    // The panels are docked on screen as before, but each offers its own picture and joins the View page's Document
    // group, so closing one with its X hides it and the toggle brings it back.
    std::vector<vn::appfw::gui::DockPanel*> panels;

    auto* info = new BrepInfoPanel();
    if (auto* info_dock = docks->createPanel(kInfoPanelId, vn::appfw::translate("brepstudio", "Information"), info,
                                             vn::appfw::gui::DockAreas::Right)) {
        info_dock->setIcon(vn::appfw::gui::Icon(kInfoPanelIcon));
        info->followDocumentManager(*documents);
        panels.push_back(info_dock);
    }
    else {
        delete info;
    }

    auto* structure = new BrepStructurePanel();
    if (auto* structure_dock = docks->createPanel(kStructurePanelId, vn::appfw::translate("brepstudio", "Structure"),
                                                  structure, vn::appfw::gui::DockAreas::Left)) {
        structure_dock->setIcon(vn::appfw::gui::Icon(kStructurePanelIcon));
        structure->follow(*documents, window);
        panels.push_back(structure_dock);
    }
    else {
        delete structure;
    }

    panel_toggles_   = installBrepStudioRibbon(window, app.commandPolicy(), panels);
    backstage_pages_ = installBrepStudioBackstage(window, app.commandPolicy());
    auto* gui_app    = dynamic_cast<vn::appfw::gui::GuiApplication*>(&app);
    display_status_presenter_ =
      std::make_unique<BrepDisplayStatusPresenter>(window, gui_app != nullptr ? gui_app->centralDocumentHost() : nullptr);
}

} // namespace brepstudio

/// Product plugin metadata: the same mark the application uses (B-rep solid with an offset planar face).
constexpr const char8_t* kBrepStudioPluginIcon =
    u8R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 256"><defs><linearGradient id="brepstudioBg" x1="30" y1="18" x2="226" y2="238" gradientUnits="userSpaceOnUse"><stop offset="0" stop-color="#4593f7"/><stop offset="1" stop-color="#1858c6"/></linearGradient></defs><rect x="10" y="10" width="236" height="236" rx="54" fill="url(#brepstudioBg)"/><rect x="12.5" y="12.5" width="231" height="231" rx="51.5" fill="none" stroke="#ffffff" stroke-opacity=".24" stroke-width="3"/><path d="M66 96 128 132 128 192 66 156Z" fill="#ffffff" fill-opacity=".86" stroke="#ffffff" stroke-width="11" stroke-linejoin="round"/><path d="M128 132 190 96 190 156 128 192Z" fill="#ffffff" fill-opacity=".58" stroke="#ffffff" stroke-width="11" stroke-linejoin="round"/><path d="M128 36 190 72 128 108 66 72Z" fill="#d9f0ff" stroke="#ffffff" stroke-width="11" stroke-linejoin="round"/></svg>)SVG";

VN_DECLARE_PLUGIN(brepstudio::BrepStudioPlugin,
                  u8"b7e4a9c2-5d1f-4a83-9c6e-2f8b7d1a6e42",
                  u8"brepstudio",
                  u8"BrepStudio",
                  u8"1.0.0",
                  u8"1.0.0",
                  u8"BrepStudio: B-rep assembly inspection and editing",
                  u8"Vine",
                  u8"dev@vine.example",
                  u8"https://github.com/vine/brepstudio",
                  kBrepStudioPluginIcon,
                  { u8"app_shell" })
