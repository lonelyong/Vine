#include "MeshStudioPlugin.hpp"

#include <filesystem>
#include <string_view>
#include <utility>
#include <vector>

#include <QFile>

#include <meshstudio/kit/ModelDocumentPayload.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/PluginLoadContext.hpp>
#include <vine/appfw/StartupProgress.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/DockPanel.hpp>
#include <vine/appfw/gui/DockPanelManager.hpp>
#include <vine/appfw/gui/DocumentViewRegistry.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>
#include <vine/appfw/gui/GuiOptions.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/plugin_export.hpp>
#include <vine/async/DetachedTask.hpp>
#include <vine/brepio/BrepLoader.hpp>
#include <vine/io/IoError.hpp>
#include <vine/logging/Log.hpp>
#include <vine/meshio/MeshFormat.hpp>

#include "LaunchedFiles.hpp"
#include "MeshStudioBackstage.hpp"
#include "MeshStudioRibbon.hpp"
#include "ModelDocument.hpp"
#include "ModelDocumentOpeners.hpp"
#include "ModelInfoPanel.hpp"
#include "ModelPayloads.hpp"
#include "ModelRenderView.hpp"
#include "ModelStepFormat.hpp"
#include "ModelStructurePanel.hpp"

namespace meshstudio
{

namespace
{

/**
 * @brief The text of one of this product's resource SVG files (a document type's inline-SVG icon).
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

/// Dock-panel identities are looked up by `DockPanelManager::findPanel()` and are the slot a persisted layout would
/// key on, so they carry the product id like the ribbon tab and the Backstage provider: two products' panels cannot
/// land in one slot (apps-product-template.md 2.11).
constexpr const char8_t* kModelInfoPanelId      = u8"meshstudio.dock.model_info";
constexpr const char8_t* kModelStructurePanelId = u8"meshstudio.dock.model_structure";

MeshStudioPlugin::MeshStudioPlugin() = default;

vn::async::Task<void> MeshStudioPlugin::load(vn::appfw::PluginLoadContext* context)
{
    auto* app = context != nullptr ? context->application() : nullptr;
    if (app == nullptr) {
        co_return;
    }

    registerDocumentSurface(*app);

    // The STEP precision settings are read by the STEP format's reader when an open starts, so they exist before
    // any document can be opened (`meshstudio.md` 2.21).
    if (auto* registry = context->configRegistry(); registry != nullptr) {
        if (!registerStepPrecision(*registry)) {
            VN_LOGW("meshstudio: the STEP precision settings were not registered (already taken)");
        }
    }

    if (vn::appfw::StartupProgress* progress = vn::appfw::StartupProgress::current(); progress != nullptr) {
        progress->setLabel(vn::appfw::translate("meshstudio", "Preparing Mesh Studio"));
    }

    // A capability is a fact about the process, not a test on the objects it happened to build
    // (appfw-app-hosts.md 2.4). The document surface and the commands exist in every host; a view, a panel, a ribbon
    // tab and a Backstage page need widgets, and the view additionally needs a render backend because it builds its
    // own RenderControl. A console run therefore registers the same commands and reaches them through CommandManager.
    if (app->hasCapability(vn::appfw::HostCapability::Widgets)) {
        if (app->hasCapability(vn::appfw::HostCapability::Render)) {
            registerView(*app);
        }
        // The window is resolved once, here, and handed to the contributions: an installer that looked it up again
        // would depend on ambient state instead of on the window this load found (apps-product-template.md 2.11).
        // A widget-capable host with no current window yet (a test, an early load) installs no widget contribution.
        if (auto* wnd = vn::appfw::gui::MainWindow::current(); wnd != nullptr) {
            installGuiContributions(*app, *wnd);
        }
        // The files this process was launched with are opened once the boot is over (see subscribeLaunchedFiles).
        subscribeLaunchedFiles(*app);
    }

    co_return;
}

void MeshStudioPlugin::unload(vn::appfw::PluginLoadContext* context)
{
    static_cast<void>(context);

    // The boot notification is one shot, but a reloaded plugin must add its own instead of leaving a connection that
    // names this instance's state.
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

        // Detached on purpose: this handler runs from the boot driver, the application is already serving, and the
        // files are opened by their own coroutine (one `open_document` per file, with the command's progress
        // and cancel) rather than by holding the boot open.
        [](vn::appfw::Application& app, std::vector<std::filesystem::path> files) -> vn::async::DetachedTask {
            co_await openLaunchedFiles(app, files);
        }(started_app, std::move(invocation.files));
    });
}

void MeshStudioPlugin::registerView(vn::appfw::Application& app)
{
    // 视图注册表只有 GUI 宿主才有（视图就是 UIElement）：无头运行里根本没有"中央区显示什么"这件事。
    auto* gui_app = dynamic_cast<vn::appfw::gui::GuiApplication*>(&app);
    if (gui_app == nullptr) {
        return;
    }

    auto* views = gui_app->viewRegistry();
    if (views == nullptr) {
        return;
    }

    // 一类型一份视图：`"model"` 的**渲染方式**登记在这里（视图就是渲染器，见 ModelRenderView），
    // 谁来登记不受限制（可以是拥有这个类型的插件，也可以不是）。
    if (!views->registerView(ModelDocument::kTypeId, &createRenderView)) {
        VN_LOGW("meshstudio: the view for '{}' was not registered (taken, or empty id)", "model");
    }
}

void MeshStudioPlugin::registerDocumentSurface(vn::appfw::Application& app)
{
    auto* documents = app.documentManager();
    if (documents == nullptr) {
        return;
    }

    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id      = ModelDocument::kTypeId;
    registration.display_name = vn::appfw::translate("meshstudio", "Model");
    registration.description  = vn::appfw::translate("meshstudio", "Mesh Studio document: a parsed mesh");
    // 没有 create 工厂是**合法**的：模型只能从载荷打开（can_create == false，面板会如实说"否（只能打开）"）。
    registration.icon         = resourceSvg(QStringLiteral(":/meshstudio/icons/open.svg"));
    // The type's content payload: a format's write receives this (never the ModelDocument). The kit's payload is the
    // one value both directions share (`meshstudio.md` 2.20).
    registration.content      = [](const vn::appfw::Document& document) -> std::unique_ptr<vn::Object> {
        const auto* model_document = dynamic_cast<const ModelDocument*>(&document);
        if (model_document == nullptr || model_document->model() == nullptr) {
            return nullptr;
        }
        auto payload          = std::make_unique<meshstudio::kit::ModelDocumentPayload>();
        payload->display_name = model_document->title();
        payload->model        = model_document->sharedModel();
        payload->topology_map = model_document->sharedTopologyMap();
        return payload;
    };
    documents->registerType(registration);

    documents->registerOpener<MeshPayload>({
      .type_id = ModelDocument::kTypeId,
      .open    = [](const MeshPayload& payload) -> std::unique_ptr<vn::appfw::Document> {
          // 怎么读、补不补法线，都在这里（header-only，所以用例可以直接拿同一段代码验）。
          return openMeshPayload(payload);
      },
      // A memory payload is not a location, so the document it builds records no source and cannot be reloaded
      // (`meshstudio-reload.md` 3.3).
    });

    documents->registerOpener<MeshFilePayload>({
      .type_id = ModelDocument::kTypeId,
      .open    = [](const MeshFilePayload& payload) -> std::unique_ptr<vn::appfw::Document> {
          // 怎么读、用什么选项读，都在这里（header-only，所以用例可以直接拿同一段代码验）。
          return openMeshFilePayload(payload);
      },
    });

    documents->registerOpener<LoadedModelPayload>({
      .type_id = ModelDocument::kTypeId,
      .open    = [](const LoadedModelPayload& payload) -> std::unique_ptr<vn::appfw::Document> {
          // The half that reads already happened on a worker; this opener only turns the result into a document, so
          // the document door stays one door.
          return openLoadedModelPayload(payload);
      },
      // The payload carries whatever source its producer read from; this opener copies it into the document.
    });

    // The kit's payload is the public creation entry and the type's content payload: a plugin opens a Model through
    // it, and a format's read returns it.
    documents->registerOpener<meshstudio::kit::ModelDocumentPayload>({
      .type_id = ModelDocument::kTypeId,
      .open    = [](const meshstudio::kit::ModelDocumentPayload& payload) -> std::unique_ptr<vn::appfw::Document> {
          return openModelDocumentPayload(payload);
      },
    });

    // The meshio formats, registered through the one format registry: read -> readModelFile() -> ModelDocumentPayload;
    // write -> kit::exportModel() over the content payload. A format the registry holds reaches the shell's open
    // flow, the Open/Save pages and the save-as flow without a product command (`appfw-document-model.md` 2.12).
    for (const vn::meshio::MeshFormat mesh_format : vn::meshio::allFormats()) {
        const vn::meshio::MeshFormatInfo& info = vn::meshio::formatInfo(mesh_format);
        const std::string_view            extension(info.extension);
        vn::appfw::DocumentFormatRegistration format;
        format.type_id = ModelDocument::kTypeId;
        format.name    = vn::String::fromUtf8(vn::meshio::formatName(mesh_format));
        if (extension.size() > 1 && extension.front() == '.') {
            format.extensions.push_back(vn::String::fromUtf8(extension.substr(1)));
        }
        format.read = [](const vn::appfw::DocumentSource& source, vn::progress::ProgressRange progress) -> std::unique_ptr<vn::Object> {
            if (!vn::appfw::isFileSource(source)) {
                VN_LOGW("meshstudio: a model format reads file: sources only");
                return nullptr;
            }
            ModelFileReadResult read = readModelFile(vn::appfw::fileSourcePath(source), std::move(progress));
            if (read.model == nullptr) {
                VN_LOGW("meshstudio: {}", read.reason.as_std_str());
                return nullptr;
            }
            auto payload          = std::make_unique<meshstudio::kit::ModelDocumentPayload>();
            payload->display_name = std::move(read.display_name);
            payload->model        = std::move(read.model);
            return payload;
        };
        format.write = [mesh_format](const vn::Object& content, const vn::appfw::DocumentSource& source) -> bool {
            const auto* payload = vn::obj_cast<meshstudio::kit::ModelDocumentPayload>(&content);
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
            VN_LOGW("meshstudio: the '{}' format for 'model' was not registered", format.name.as_std_str());
        }
    }

    // The B-rep formats: registered only when this build links the OpenCASCADE backend, because a picker must not
    // offer a file the reader would refuse (brepio's own rule). The reader turns the file into one solid node over
    // bounded face/edge chunk entries plus a paired topology map through `readModelFile()`, which releases the
    // BrepShape as soon as the meshes own the geometry (`meshstudio.md` 2.21).
    if (!vn::brepio::BrepLoader::supportedExtensions().empty()) {
        vn::appfw::DocumentFormatRegistration step_format = stepFormatRegistration(app.configManager());
        if (!documents->registerFormat(step_format)) {
            VN_LOGW("meshstudio: the 'step' format for 'model' was not registered");
        }
    }
}

void MeshStudioPlugin::installGuiContributions(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window)
{
    // The product's whole widget contribution, in one place: two docking panels, one ribbon tab and the file pages.
    // The order is not arbitrary - the ribbon and the pages bind command names, and the commands were registered with
    // the document surface above, before this runs (apps-product-template.md 2.11).
    installModelInfoPanel(app, window);
    installModelStructurePanel(app, window);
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

void MeshStudioPlugin::installModelInfoPanel(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window)
{
    auto* docks = window.dockPanelManager();
    if (docks == nullptr) {
        VN_LOGW("meshstudio: the main window has no dock panel manager; the info panel is not installed");
        return;
    }

    auto* panel = new ModelInfoPanel();
    // The id is claimed by the registration itself: a duplicate is refused, and the panel cannot be renamed afterwards
    // (DockPanel::setId), so the identity findById() answers is the one registration was given.
    if (docks->createPanel(kModelInfoPanelId, vn::appfw::translate("meshstudio", "Model information"), panel, vn::appfw::gui::DockAreas::Right) == nullptr) {
        // 没挂上就自己删：dock 面板接管内容所有权（DockPanel::setContent），没接管就不能留一个没人拥有的控件。
        delete panel;
        return;
    }

    // 挂上之后再接线：面板跟着**当前文档**走，它自己听事件（"面板自己的内容自己听"）。
    if (auto* documents = app.documentManager(); documents != nullptr) {
        panel->followDocumentManager(*documents);
    }
}

void MeshStudioPlugin::installModelStructurePanel(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window)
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

    auto* panel = new ModelStructurePanel();
    if (docks->createPanel(kModelStructurePanelId, vn::appfw::translate("meshstudio", "Structure"), panel, vn::appfw::gui::DockAreas::Right) == nullptr) {
        delete panel; // 没接管就不能留一个没人拥有的控件（见 installModelInfoPanel）。
        return;
    }

    // 面板从窗口找回当前文档的视图：选择与显隐是视图状态，面板只是读写它（见 ModelStructurePanel）。
    panel->follow(*documents, window);
}

} // namespace meshstudio

/// 插件图标（内联 SVG）。含逗号的 SVG 要放在命名常量里：VN_DECLARE_PLUGIN 是宏，圆括号外层的逗号会把参数切开。
constexpr const char8_t* kPluginIcon =
    u8R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><g fill="none" stroke="#2a7ac9" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M12 3.2 20 7.6v8.8L12 20.8 4 16.4V7.6z"/><path d="M4 16.4 12 12l8 4.4"/><path d="M12 3.2V12"/></g></svg>)SVG";

// 宏在**全局命名空间**展开（VN_DEFINE_MODULE_COMMAND_QUEUE() 在 vn::appfw::detail 里定义函数，要求展开位置必须
// 包着那个命名空间），所以类名写成全限定名 —— 同 gfx_backend_vk 与 demo_plugin。
VN_DECLARE_PLUGIN(meshstudio::MeshStudioPlugin,
                  u8"6d1f3b90-7c4e-4a2f-9d38-5e2b8a4c1f77",
                  u8"meshstudio",
                  u8"Mesh Studio",
                  u8"1.0.0",
                  u8"1.0.0",
                  u8"Mesh Studio: mesh inspection and model information",
                  u8"Vine",
                  u8"dev@vine.example",
                  u8"https://github.com/vine/meshstudio",
                  kPluginIcon,
                  { u8"app_shell" })
