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
#include <vine/appfw/gui/GuiOptions.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>
#include <vine/appfw/gui/DockPanelManager.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/plugin_export.hpp>
#include <vine/async/DetachedTask.hpp>
#include <vine/io/IoError.hpp>
#include <vine/logging/Log.hpp>
#include <vine/meshio/MeshFormat.hpp>

#include "LaunchedFiles.hpp"
#include "MeshDocument.hpp"
#include "MeshDocumentOpeners.hpp"
#include "MeshInfoPanel.hpp"
#include "MeshRenderView.hpp"
#include "MeshStructurePanel.hpp"
#include "MeshStudioBackstage.hpp"
#include "MeshStudioRibbon.hpp"
#include "MeshRead.hpp"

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

} // namespace

/// Dock-panel identities keyed by `DockPanelManager::findPanel()` and persisted layout slots; they carry the product id.
constexpr const char8_t* kMeshInfoPanelId      = u8"meshstudio.dock.info";
constexpr const char8_t* kMeshStructurePanelId = u8"meshstudio.dock.structure";

MeshStudioPlugin::MeshStudioPlugin() = default;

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
    // needs a render backend, and panels/ribbon/Backstage need widgets.
    if (app->hasCapability(vn::appfw::HostCapability::Widgets)) {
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

    if (auto* wnd = vn::appfw::gui::MainWindow::current(); wnd != nullptr) {
        removeMeshStudioBackstage(*wnd, backstage_pages_);
    }
    else {
        // No window left to withdraw from: the wrapper owners still have to go.
        backstage_pages_.export_page.reset();
        backstage_pages_.export_item.reset();
    }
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
    documents->registerType(registration);

    // The ONE payload opener: a plugin hands over a Model through MeshDocumentPayload and gets the ordinary mesh
    // document; the opener applies the viewer acceptance rule and builds the document with no source.
    documents->registerOpener<meshstudio::kit::MeshDocumentPayload>({
      .type_id = MeshDocument::kTypeId,
      .open    = [](const meshstudio::kit::MeshDocumentPayload& payload) -> std::unique_ptr<vn::appfw::Document> {
          return openMeshDocumentPayload(payload);
      },
    });

    // The meshio formats, registered through the one format registry: read -> readMeshFile() -> MeshDocumentPayload;
    // write -> kit::exportModel() over the content payload. A format the registry holds reaches the shell's open
    // flow, the Open/Save pages and the save-as flow without a product command (`appfw-document-model.md` 2.12).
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
        if (!documents->registerFormat(format)) {
            VN_LOGW("meshstudio: the '{}' format for 'mesh' was not registered", format.name.as_std_str());
        }
    }

    // MeshStudio registers mesh formats only: B-rep files (STEP, IGES, BREP) are BrepStudio's document type and
    // format table (`brepstudio.md` 2.3, ADR-2026-12-27-meshstudio-is-mesh-only.md).
}

void MeshStudioPlugin::installGuiContributions(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window)
{
    // The product's whole widget contribution, in one place: two docking panels, one ribbon tab and the file pages.
    // The order is not arbitrary - the ribbon and the pages bind command names, and the commands were registered with
    // the document surface above, before this runs (apps-product-template.md 2.11).
    installMeshInfoPanel(app, window);
    installMeshStructurePanel(app, window);
    installRibbon(app, window);
    installBackstage(app, window);
}

void MeshStudioPlugin::installRibbon(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window)
{
    // The ribbon belongs to app_shell, which this plugin depends on; a host that built no ribbon leaves the tab
    // uninstalled, exactly like a host with no dock manager leaves the panels. The tab is editing only: the camera
    // preference is the shell's `Navigation` group, not this product's.
    installMeshStudioRibbon(window, app.commandPolicy());
}

void MeshStudioPlugin::installBackstage(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window)
{
    backstage_pages_ = installMeshStudioBackstage(window, app.commandPolicy());
}

void MeshStudioPlugin::installMeshInfoPanel(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window)
{
    auto* docks = window.dockPanelManager();
    if (docks == nullptr) {
        VN_LOGW("meshstudio: the main window has no dock panel manager; the info panel is not installed");
        return;
    }

    auto* panel = new MeshInfoPanel();
    // The id is claimed by the registration itself: a duplicate is refused, and the panel cannot be renamed afterwards
    // (DockPanel::setId), so the identity findById() answers is the one registration was given.
    if (docks->createPanel(kMeshInfoPanelId, vn::appfw::translate("meshstudio", "Information"), panel, vn::appfw::gui::DockAreas::Right) == nullptr) {
        // If docking did not take ownership, delete the panel rather than leak an unowned widget.
        delete panel;
        return;
    }

    if (auto* documents = app.documentManager(); documents != nullptr) {
        panel->followDocumentManager(*documents);
    }
}

void MeshStudioPlugin::installMeshStructurePanel(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window)
{
    auto* docks = window.dockPanelManager();
    if (docks == nullptr) {
        VN_LOGW("meshstudio: the main window has no dock panel manager; the structure panel is not installed");
        return;
    }

    auto* documents = app.documentManager();
    if (documents == nullptr) {
        return;
    }

    auto* panel = new MeshStructurePanel();
    if (docks->createPanel(kMeshStructurePanelId, vn::appfw::translate("meshstudio", "Structure"), panel, vn::appfw::gui::DockAreas::Right) == nullptr) {
        delete panel; // Not adopted means no owner remains (see installMeshInfoPanel).
        return;
    }

    // The panel finds the current document's view through the window: selection and visibility are view state.
    panel->follow(*documents, window);
}

} // namespace meshstudio

/// The plugin icon (inline SVG): the same mark the application uses (triangulated mesh with vertex dots). An SVG
/// containing commas lives in a named constant: VN_DECLARE_PLUGIN is a macro, and a bare comma inside its arguments
/// splits the parameter list.
constexpr const char8_t* kPluginIcon =
    u8R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 256"><defs><linearGradient id="meshstudioBg" x1="30" y1="18" x2="226" y2="238" gradientUnits="userSpaceOnUse"><stop offset="0" stop-color="#24c4a4"/><stop offset="1" stop-color="#0b7e6b"/></linearGradient></defs><rect x="10" y="10" width="236" height="236" rx="54" fill="url(#meshstudioBg)"/><rect x="12.5" y="12.5" width="231" height="231" rx="51.5" fill="none" stroke="#ffffff" stroke-opacity=".24" stroke-width="3"/><g stroke="#ffffff" stroke-width="11" stroke-linejoin="round" stroke-linecap="round"><path d="M128 128 128 48 196 88Z" fill="#c9fff2"/><path d="M128 128 196 88 196 168Z" fill="#ffffff" fill-opacity=".46"/><path d="M128 128 196 168 128 208Z" fill="#ffffff" fill-opacity=".34"/><path d="M128 128 128 208 60 168Z" fill="#ffffff" fill-opacity=".50"/><path d="M128 128 60 168 60 88Z" fill="#ffffff" fill-opacity=".34"/><path d="M128 128 60 88 128 48Z" fill="#ffffff" fill-opacity=".52"/></g><g fill="#ffffff"><circle cx="128" cy="48" r="10"/><circle cx="196" cy="88" r="10"/><circle cx="196" cy="168" r="10"/><circle cx="128" cy="208" r="10"/><circle cx="60" cy="168" r="10"/><circle cx="60" cy="88" r="10"/><circle cx="128" cy="128" r="11"/></g></svg>)SVG";

// The macro expands in the global namespace (VN_DEFINE_MODULE_COMMAND_QUEUE() defines functions in vn::appfw::detail,
// so the class name is qualified, as with gfx_backend_vk and demo_plugin).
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
                  kPluginIcon,
                  { u8"app_shell" })
