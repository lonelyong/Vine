#include "MeshStudioPlugin.hpp"

#include <filesystem>
#include <string_view>
#include <utility>
#include <vector>

#include <QFile>

#include <meshstudio/kit/MeshDocumentPayload.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/PluginLoadContext.hpp>
#include <vine/appfw/StartupProgress.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/DocumentViewRegistry.hpp>
#include <vine/appfw/gui/DockPanel.hpp>
#include <vine/appfw/gui/DockPanelManager.hpp>
#include <vine/appfw/gui/DockPanelToggles.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>
#include <vine/appfw/gui/GuiOptions.hpp>
#include <vine/appfw/gui/Icon.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/StatusBar.hpp>
#include <vine/appfw/plugin_export.hpp>
#include <vine/async/DetachedTask.hpp>
#include <vine/io/IoError.hpp>
#include <vine/logging/Log.hpp>
#include <vine/meshio/MeshFormat.hpp>

#include "MeshAvailabilityRefresh.hpp"
#include "MeshCloseQuestion.hpp"
#include "LaunchedFiles.hpp"
#include "MeshDocument.hpp"
#include "MeshDocumentOpeners.hpp"
#include "MeshInfoPanel.hpp"
#include "MeshPropertiesPanel.hpp"
#include "MeshRead.hpp"
#include "MeshRenderView.hpp"
#include "MeshSelectionToolStatusPresenter.hpp"
#include "MeshShortcuts.hpp"
#include "MeshStructurePanel.hpp"
#include "MeshStudioBackstage.hpp"
#include "MeshStudioMark.hpp"
#include "MeshStudioRibbon.hpp"
#include "MeshPanelIcons.hpp"

namespace meshstudio
{

namespace
{

/**
 * @brief Reads one of this product's SVG resource files (a document type's inline-SVG icon).
 *
 * @param path Qt resource path.
 * @return The SVG text, or an empty string when the resource is missing.
 */
vn::String resourceSvg(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QByteArray bytes = file.readAll();
    return vn::String::fromUtf8(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
}

/// Registers the `mesh` document type, its content payload callback and its display metadata.
void registerMeshType(vn::appfw::DocumentManager& documents)
{
    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id      = MeshDocument::kTypeId;
    registration.display_name = vn::appfw::translate("meshstudio", "Mesh");
    registration.description  = vn::appfw::translate("meshstudio", "Mesh document: a parsed mesh");
    registration.icon         = resourceSvg(QStringLiteral(":/meshstudio/icons/open.svg"));
    // The type's content payload: a format's write receives this (never the MeshDocument). The kit's payload is the
    // one value both directions share (`meshstudio.md` 2.20). It carries the generic model alone; MeshStudio's
    // document is mesh-only.
    registration.content = [](const vn::appfw::Document& document) -> std::unique_ptr<vn::Object> {
        const auto* mesh = dynamic_cast<const MeshDocument*>(&document);
        if (mesh == nullptr || mesh->model() == nullptr) {
            return nullptr;
        }
        auto payload          = std::make_unique<meshstudio::kit::MeshDocumentPayload>();
        payload->display_name = mesh->title();
        payload->model        = mesh->sharedModel();
        return payload;
    };
    documents.registerType(registration);
}

/// Registers the ONE payload opener: a plugin hands over a Model through MeshDocumentPayload and gets the ordinary
/// mesh document, with the viewer acceptance rule applied and no source recorded.
void registerMeshOpener(vn::appfw::DocumentManager& documents)
{
    documents.registerOpener<meshstudio::kit::MeshDocumentPayload>({
      .type_id = MeshDocument::kTypeId,
      .open    = [](const meshstudio::kit::MeshDocumentPayload& payload) -> std::unique_ptr<vn::appfw::Document> {
          return openMeshDocumentPayload(payload);
      },
    });
}

/// Registers the meshio formats through the one format registry: read -> readMeshFormatPayload, write -> exportModel
/// over the content payload, so the shell's open flow, Open/Save pages and save-as reach each format without a product
/// command.
void registerMeshFormats(vn::appfw::DocumentManager& documents)
{
    for (const vn::meshio::MeshFormat mesh_format : vn::meshio::allFormats()) {
        const vn::meshio::MeshFormatInfo& info = vn::meshio::formatInfo(mesh_format);
        const std::string_view            extension(info.extension);
        vn::appfw::DocumentFormatRegistration format;
        format.type_id = MeshDocument::kTypeId;
        format.name    = vn::String::fromUtf8(vn::meshio::formatName(mesh_format));
        if (extension.size() > 1 && extension.front() == '.') {
            format.extensions.push_back(vn::String::fromUtf8(extension.substr(1)));
        }
        format.read = [](const vn::appfw::DocumentSource& source, const vn::appfw::CommandArguments&,
                         vn::progress::ProgressRange progress) -> std::unique_ptr<vn::Object> {
            return readMeshFormatPayload(source, std::move(progress));
        };
        format.write = [mesh_format](const vn::Object& content, const vn::appfw::DocumentSource& source) -> bool {
            const auto* payload = vn::obj_cast<meshstudio::kit::MeshDocumentPayload>(&content);
            if (payload == nullptr || payload->model == nullptr || !vn::appfw::isFileSource(source)) {
                return false;
            }
            const vn::io::IoError error = kit::exportModel(*payload->model, vn::appfw::fileSourcePath(source), mesh_format, false);
            if (error != vn::io::IoError::Ok) {
                VN_LOGW("meshstudio: writing {} failed: {}", vn::meshio::formatName(mesh_format), vn::io::ioErrorName(error));
                return false;
            }
            return true;
        };
        if (!documents.registerFormat(format)) {
            VN_LOGW("meshstudio: the '{}' format for 'mesh' was not registered", format.name.as_std_str());
        }
    }
}

} // namespace

/// Dock-panel identities keyed by `DockPanelManager::findPanel()` and persisted layout slots; they carry the product id.
constexpr const char8_t* kMeshInfoPanelId       = u8"meshstudio.dock.info";
constexpr const char8_t* kMeshStructurePanelId  = u8"meshstudio.dock.structure";
constexpr const char8_t* kMeshPropertiesPanelId = u8"meshstudio.dock.properties";

MeshStudioPlugin::MeshStudioPlugin() = default;
MeshStudioPlugin::~MeshStudioPlugin() = default;

vn::async::Task<void> MeshStudioPlugin::load(vn::appfw::PluginLoadContext* context)
{
    auto* app = context != nullptr ? context->application() : nullptr;
    if (app == nullptr) {
        co_return;
    }

    registerDocumentSurface(*app);

    if (vn::appfw::StartupProgress* progress = vn::appfw::StartupProgress::current(); progress != nullptr) {
        progress->setLabel(vn::appfw::translate("meshstudio", "Preparing Mesh Studio"));
    }

    // A capability is a fact about the process, not a test on the objects it happened to build
    // (appfw-app-hosts.md 2.4). The document surface and commands exist in every host; the view additionally
    // needs a render backend, and panels/ribbon/Backstage/close questions need widgets.
    if (app->hasCapability(vn::appfw::HostCapability::Widgets)) {
        installCloseQuestion(*app);
        if (app->hasCapability(vn::appfw::HostCapability::Render)) {
            registerView(*app);
        }
        if (auto* wnd = vn::appfw::gui::MainWindow::current(); wnd != nullptr) {
            installGuiContributions(*app, *wnd);
        }
        subscribeLaunchedFiles(*app);
    }

    co_return;
}

void MeshStudioPlugin::unload(vn::appfw::PluginLoadContext* context)
{
    static_cast<void>(context);

    // The boot notification is one shot, but a reloaded plugin must add its own instead of leaving a connection
    // that names this instance's state.
    boot_finished_.disconnect();

    if (auto* app = vn::appfw::Application::current(); app != nullptr) {
        if (auto* documents = app->documentManager(); documents != nullptr) {
            documents->setCloseQuestion({});
        }
    }
    if (auto* wnd = vn::appfw::gui::MainWindow::current(); wnd != nullptr) {
        wnd->setCloseGate({});
        if (auto* status = wnd->statusBar(); status != nullptr) {
            static_cast<void>(status->removeItems(kMeshStudioStatusProvider));
        }
        removeMeshStudioBackstage(*wnd, backstage_pages_);
    }
    else {
        // No window left to withdraw from: the wrapper owners still have to go.
        backstage_pages_.export_page.reset();
        backstage_pages_.export_item.reset();
    }
    panel_toggles_.reset();
    shortcuts_.clear();
    availability_refresh_.reset();
    selection_tool_status_.reset();
}

void MeshStudioPlugin::installCloseQuestion(vn::appfw::Application& app)
{
    auto* documents = app.documentManager();
    if (documents == nullptr) {
        return;
    }
    documents->setCloseQuestion([](vn::appfw::Document& document) { return closeQuestion().resolve(document); });
}

void MeshStudioPlugin::installQuitQuestion(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window)
{
    auto* documents = app.documentManager();
    auto* commands  = app.commandManager();
    if (documents == nullptr || commands == nullptr) {
        return;
    }
    window.setCloseGate([documents, commands] { return askToQuit(*documents, *commands); });
}

void MeshStudioPlugin::subscribeLaunchedFiles(vn::appfw::Application& app)
{
    boot_finished_ = app.bootFinished().connect([](vn::appfw::Application& started_app, vn::EventArgs&) {
        // The GUI command line has one parser, and it is not this handler's: `parseGuiInvocation()` separates
        // `--open`'s value and the options Qt already consumed from the file arguments, so no option reaches the
        // opener as a path.
        vn::appfw::gui::GuiInvocation invocation = vn::appfw::gui::parseGuiInvocation();
        if (invocation.files.empty()) {
            return;
        }

        // Detached on purpose: this handler runs from the boot driver, the application is already serving, and
        // the files are opened by their own coroutine (one `open_document` per file, with the command's progress
        // and cancel) rather than by holding the boot open.
        [](vn::appfw::Application& app, std::vector<std::filesystem::path> files) -> vn::async::DetachedTask {
            co_await openLaunchedFiles(app, files);
        }(started_app, std::move(invocation.files));
    });
}

void MeshStudioPlugin::registerView(vn::appfw::Application& app)
{
    auto* gui_app = dynamic_cast<vn::appfw::gui::GuiApplication*>(&app);
    if (gui_app == nullptr) {
        return;
    }
    auto* views = gui_app->viewRegistry();
    if (views == nullptr) {
        return;
    }

    if (!views->registerView(MeshDocument::kTypeId, &createRenderView)) {
        VN_LOGW("meshstudio: the view for '{}' was not registered (taken, or empty id)", "mesh");
    }
}

void MeshStudioPlugin::registerDocumentSurface(vn::appfw::Application& app)
{
    auto* documents = app.documentManager();
    if (documents == nullptr) {
        return;
    }
    // MeshStudio registers mesh formats only: B-rep files (STEP, IGES, BREP) are BrepStudio's document type and
    // format table (`brepstudio.md` 2.3, ADR-2026-12-27-meshstudio-is-mesh-only.md).
    registerMeshType(*documents);
    registerMeshOpener(*documents);
    registerMeshFormats(*documents);
}

void MeshStudioPlugin::installGuiContributions(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window)
{
    // The product's whole widget contribution, in one place: three docking panels, the Edit and View ribbon tabs, the
    // file page and the quit gate. The order is not arbitrary - the ribbon and the pages bind command names, and the
    // commands were registered with the document surface above, before this runs (apps-product-template.md 2.11).
    installQuitQuestion(app, window);
    // Structure is the navigation panel (left); Information is the readout (right), matching the other products.
    std::vector<vn::appfw::gui::DockPanel*> panels;
    if (auto* structure = installMeshStructurePanel(app, window); structure != nullptr) {
        panels.push_back(structure);
    }
    if (auto* info = installMeshInfoPanel(app, window); info != nullptr) {
        panels.push_back(info);
    }
    if (auto* properties = installMeshPropertiesPanel(app, window); properties != nullptr) {
        panels.push_back(properties);
    }
    panel_toggles_ = installRibbon(app, window, panels);
    installBackstage(app, window);
    shortcuts_ = installMeshStudioShortcuts(window, app.commandPolicy());

    // Bound command items ask their commands whether they can run now; announce each selection/domain/visibility or
    // current-view change once so commands that read the live view stay greyed or enabled before the click. The
    // window adopts the GuiApplication's central host only when the first document is shown, so resolve that host
    // from the application until the window names it.
    if (auto* commands = app.commandManager(); commands != nullptr) {
        auto* host = window.centralDocumentHost();
        if (host == nullptr) {
            if (auto* gui = dynamic_cast<vn::appfw::gui::GuiApplication*>(&app); gui != nullptr) {
                host = gui->centralDocumentHost();
            }
        }
        if (host != nullptr) {
            availability_refresh_ = std::make_unique<MeshAvailabilityRefresh>(*commands, *host);
        }
    }

    // The status bar's selection-tool action follows the current mesh view like the availability refresh does; the
    // presenter resolves the application's central host itself when the window has not adopted one yet.
    selection_tool_status_ = std::make_unique<MeshSelectionToolStatusPresenter>(window);
}

std::unique_ptr<vn::appfw::gui::DockPanelToggles>
MeshStudioPlugin::installRibbon(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window,
                                std::span<vn::appfw::gui::DockPanel* const> panels)
{
    // The ribbon belongs to app_shell, which this plugin depends on; a host that built no ribbon leaves the tabs
    // uninstalled, exactly like a host with no dock manager leaves the panels.
    return installMeshStudioRibbon(window, app.commandPolicy(), panels);
}

void MeshStudioPlugin::installBackstage(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window)
{
    backstage_pages_ = installMeshStudioBackstage(window, app.commandPolicy());
}

vn::appfw::gui::DockPanel* MeshStudioPlugin::installMeshInfoPanel(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window)
{
    auto* docks = window.dockPanelManager();
    if (docks == nullptr) {
        VN_LOGW("meshstudio: the main window has no dock panel manager; the info panel is not installed");
        return nullptr;
    }

    auto* panel = new MeshInfoPanel();
    // The id is claimed by the registration itself: a duplicate is refused, and the panel cannot be renamed afterwards
    // (DockPanel::setId), so the identity findById() answers is the one registration was given.
    auto* dock = docks->createPanel(kMeshInfoPanelId, vn::appfw::translate("meshstudio", "Information"), panel, vn::appfw::gui::DockAreas::Right);
    if (dock == nullptr) {
        // If docking did not take ownership, delete the panel rather than leak an unowned widget.
        delete panel;
        return nullptr;
    }
    dock->setIcon(vn::appfw::gui::Icon(kInfoPanelIcon));

    if (auto* documents = app.documentManager(); documents != nullptr) {
        panel->followDocumentManager(*documents);
    }
    return dock;
}

vn::appfw::gui::DockPanel* MeshStudioPlugin::installMeshStructurePanel(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window)
{
    auto* docks = window.dockPanelManager();
    if (docks == nullptr) {
        VN_LOGW("meshstudio: the main window has no dock panel manager; the structure panel is not installed");
        return nullptr;
    }

    auto* documents = app.documentManager();
    if (documents == nullptr) {
        return nullptr;
    }

    auto* panel = new MeshStructurePanel();
    panel->setCommandPolicy(app.commandPolicy());
    auto* dock = docks->createPanel(kMeshStructurePanelId, vn::appfw::translate("meshstudio", "Structure"), panel, vn::appfw::gui::DockAreas::Left);
    if (dock == nullptr) {
        delete panel; // Not adopted means no owner remains (see installMeshInfoPanel).
        return nullptr;
    }
    dock->setIcon(vn::appfw::gui::Icon(kStructurePanelIcon));

    // The panel finds the current document's view through the window: selection and visibility are view state.
    panel->follow(*documents, window);
    return dock;
}

vn::appfw::gui::DockPanel* MeshStudioPlugin::installMeshPropertiesPanel(vn::appfw::Application& app,
                                                                          vn::appfw::gui::MainWindow& window)
{
    auto* docks = window.dockPanelManager();
    auto* documents = app.documentManager();
    if (docks == nullptr || documents == nullptr) {
        return nullptr;
    }
    auto* panel = new MeshPropertiesPanel();
    auto* dock = docks->createPanel(kMeshPropertiesPanelId, vn::appfw::translate("meshstudio", "Properties"),
                                    panel, vn::appfw::gui::DockAreas::Right);
    if (dock == nullptr) {
        delete panel;
        return nullptr;
    }
    dock->setIcon(vn::appfw::gui::Icon(kPropertiesPanelIcon));
    panel->follow(*documents, window);
    return dock;
}

} // namespace meshstudio

// The plugin's identity mark is the product's application artwork, embedded from the one artwork source.
VN_DECLARE_PLUGIN(meshstudio::MeshStudioPlugin,
                  u8"6d1f3b90-7c4e-4a2f-9d38-5e2b8a4c1f77",
                  u8"meshstudio",
                  u8"Mesh Studio",
                  u8"1.0.0",
                  u8"1.0.0",
                  u8"Mesh Studio: mesh inspection and processing",
                  u8"Vine",
                  u8"dev@vine.example",
                  u8"https://github.com/vine/meshstudio",
                  vn::apps::MeshStudioMarkSvg,
                  { u8"app_shell" })
