#include "AppShellPlugin.hpp"

#include <cstdlib>
#include <string_view>
#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/StartupProgress.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/Backstage.hpp>
#include <vine/appfw/gui/CommandInputFormRegistry.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>
#include <vine/appfw/gui/GuiOptions.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/ProgressPresenter.hpp>
#include <vine/appfw/gui/RenderControl.hpp>
#include <vine/appfw/gui/StatusBar.hpp>
#include <vine/appfw/gui/VisualUserIO.hpp>
#include <vine/appfw/plugin_export.hpp>
#include <vine/logging/Log.hpp>

#include "AppShellUi.hpp"
#include "ConsoleLogRouter.hpp"
#include "CreateDocumentForm.hpp"
#include "FilePages.hpp"
#include "NavigationPreference.hpp"
#include "OpenDocumentForm.hpp"
#include "RecentPage.hpp"
#include "SelectionStatusPresenter.hpp"

namespace
{

/**
 * @brief 上报当前相位。启动期没有上报口（无头启动、或启动已经结束）时是空操作，所以调用处不必判断。
 */
void reportPhase(const vn::String& text)
{
    if (vn::appfw::StartupProgress* progress = vn::appfw::StartupProgress::current(); progress != nullptr) {
        progress->setLabel(text);
    }
}

/**
 * @brief Names the render backend this application runs its render surfaces on.
 *
 * THE APPLICATION NAMES ITS BACKEND. The registry answers what is installed; asking it for "the first one" would
 * pick by the ALPHABET, so a newly installed plugin could switch every window's renderer without a line changing
 * here (G4). This also lets another installed backend run in a normal build: `VN_RENDER_BACKEND=<name>`.
 * Runs before any window or document exists: a document's view attaches when it is shown.
 */
void chooseRenderBackend()
{
    vn::String name(u8"vk");
    if (const char* chosen = std::getenv("VN_RENDER_BACKEND"); chosen != nullptr && *chosen != '\0') {
        name = vn::String::fromUtf8(chosen);
    }
    vn::appfw::gui::RenderControl::setDefaultBackendName(name);
}

/**
 * @brief Opens the document type named on the command line (`--open <type-id>`), if one was asked for.
 *
 * Goes through the SAME path the user's own command goes through (`DocumentManager::create`), not through anything
 * shell-specific, so a type that has no create factory simply is not openable this way. The host follows the
 * document manager's `current_changed`, so the window takes no part in the open.
 *
 * The grammar is not read here: `parseGuiInvocation()` owns the GUI command line (it also tells a file argument from
 * an option, which is why the shell does not scan `argv` itself any more).
 */
void openDocumentFromCommandLine()
{
    const vn::String type_id = vn::appfw::gui::parseGuiInvocation().open_type_id;
    if (type_id.empty()) {
        return;
    }

    auto* app       = vn::appfw::Application::current();
    auto* documents = app != nullptr ? app->documentManager() : nullptr;
    if (documents == nullptr) {
        return;
    }

    // 和用户自己的命令走**同一条**路：能不能建由文档类型自己说了算（没有 create 工厂的类型就是打不开）。
    vn::appfw::Document* document = documents->create(type_id);
    if (document == nullptr) {
        // 值可能是任意用户输入，直接当成一段字节打出来（不做任何解释）：它是命令行的回显，不是标识符解析。
        const std::string_view requested{ reinterpret_cast<const char*>(type_id.data()), type_id.size() };
        VN_LOGW("app_shell: --open {} could not be opened (no such type, or it cannot be created)", requested);
        return;
    }
    documents->setCurrent(document);
}

} // namespace

namespace vn::app_shell
{

AppShellPlugin::AppShellPlugin() = default;

AppShellPlugin::~AppShellPlugin() = default;

vn::async::Task<void> AppShellPlugin::load(vn::appfw::PluginLoadContext* context)
{
    // This plugin loads in EVERY host: its text and document commands are registered statically by the plugin manager
    // and stay available. Only the widget-building half needs `Widgets`, and the capability - not "is there a window
    // right now" - is the fact that says so. A console host therefore gets the shell's commands and none of its windows.
    static_cast<void>(context);
    const auto* app = vn::appfw::Application::current();
    if (app == nullptr || !app->hasCapability(vn::appfw::HostCapability::Widgets)) {
        co_return;
    }
    auto* wnd = vn::appfw::gui::MainWindow::current();
    if (!wnd) {
        co_return;
    }

    // 这一拍的三段各自报一次相位：进度按相位跳（每个相位内不再动），所以每一段开始前把“在干什么”说清楚。

    // WHICH BACKEND comes first: `postLoad` opens the document named on the command line, and a document's view
    // attaches as soon as it is shown - so the application's choice has to be made before any window exists.
    chooseRenderBackend();

    reportPhase(vn::appfw::translate("app_shell", "Preparing the ribbon"));
    registerNavigationPreference(context);
    if (auto* config = app->configManager(); config != nullptr) {
        navigation_link_ = std::make_unique<NavigationPreferenceLink>(*config);
    }
    buildAppShellRibbon(wnd, app->commandPolicy());
    buildAppShellBackstage(wnd, app->commandPolicy());
    selection_presenter_ = std::make_unique<SelectionStatusPresenter>(*wnd);
    recent_page_ = std::make_unique<RecentPage>();
    recent_page_->install(*wnd, app->commandPolicy());
    if (auto* documents = app->documentManager(); documents != nullptr) {
        file_pages_ = std::make_unique<FilePages>();
        file_pages_->install(*wnd, app->commandPolicy(), *documents);
    }

    // In a GUI the two document doors are PRESENTATIONS, not parameter dialogs: `create_document` asks for the type
    // by display name and icon (the form answers `--type <id>`), and `open_document` is the file picker itself (the
    // suffix selects the type and format, so the form answers `--input file:<path>`). A console host, which has no
    // form table, keeps prompting through UserIO.
    if (auto* gui = dynamic_cast<vn::appfw::gui::GuiApplication*>(vn::appfw::Application::current()); gui != nullptr) {
        if (auto* forms = gui->commandInputFormRegistry(); forms != nullptr) {
            if (auto* documents = app->documentManager(); documents != nullptr) {
                create_document_form_registered_ = forms->registerForm(
                  u8"create_document",
                  [documents](const vn::appfw::CommandInputRequest& request) -> std::unique_ptr<vn::appfw::gui::CommandInputForm> {
                      return std::make_unique<CreateDocumentForm>(*documents, request.title);
                  });
                if (!create_document_form_registered_) {
                    VN_LOGW("app_shell: the input form for 'create_document' was not registered (already taken)");
                }
                open_document_form_registered_ = forms->registerForm(
                  u8"open_document",
                  [documents](const vn::appfw::CommandInputRequest& request) -> std::unique_ptr<vn::appfw::gui::CommandInputForm> {
                      return std::make_unique<OpenDocumentForm>(*documents, request.title);
                  });
                if (!open_document_form_registered_) {
                    VN_LOGW("app_shell: the input form for 'open_document' was not registered (already taken)");
                }
            }
        }
    }

    reportPhase(vn::appfw::translate("app_shell", "Preparing the panels"));
    auto* console_panel = installAppShellConsole(wnd);

    // The status bar's background badge is the task list's second entry: the framework's presenter reports the click,
    // and the shell decides what it opens. The connection lives here, not in the framework, so appfw keeps naming no
    // shell command (appfw-progress.md 2.7).
    if (auto* gui = dynamic_cast<vn::appfw::gui::GuiApplication*>(vn::appfw::Application::current()); gui != nullptr) {
        if (auto* presenter = gui->progressPresenter(); presenter != nullptr) {
            tasks_requested_ = presenter->tasks_requested.connect([](vn::appfw::gui::ProgressPresenter&, vn::EventArgs&) {
                if (auto* app = vn::appfw::Application::current(); app != nullptr) {
                    if (auto* commands = app->commandManager(); commands != nullptr) {
                        // A fire-and-forget trigger: the command reports its own refusal (no window, a dock refusal).
                        commands->executeDetached(u8"show_tasks");
                    }
                }
            });
        }
    }

    // 控制台日志路由：配置项注册、配置同步与 sink 安装（见 ConsoleLogRouter）。
    reportPhase(vn::appfw::translate("app_shell", "Connecting the console"));
    console_log_router_.reset();
    if (console_panel != nullptr) {
        console_log_router_ = std::make_unique<ConsoleLogRouter>(console_panel, context);
    }
    co_return;
}

vn::async::Task<void> AppShellPlugin::postLoad(vn::appfw::PluginLoadContext* context)
{
    (void)context;

    auto* wnd = vn::appfw::gui::MainWindow::current();
    if (!wnd) {
        co_return;
    }

    // 启动参数指定的那份文档**在启动里**打开（不是启动后第一拍）：打开会建会话，而**在窗口上屏之前**建会话，
    // 那第一帧才是屏外的预热帧、由线程池渲染（`initAsync()` 的契约）。排到窗口上屏之后，第一帧就由应用线程
    // 渲染，启动占用判据直接超（实测 204 ms / 限 150 ms）—— 这正是"宿主给时机"要早给的原因。
    openDocumentFromCommandLine();
    co_return;
}

void AppShellPlugin::unload(vn::appfw::PluginLoadContext* context)
{
    (void)context;
    // The shell's own subscription goes with the shell; the presenter (and its widget) outlives the plugin.
    tasks_requested_.disconnect();
    console_log_router_.reset();

    // The input-form factories name code in this module: unregister them before the library goes away, so a later
    // read cannot call into an unmapped page. The flags keep an unload after a refused registration from dropping
    // another plugin's row.
    if (create_document_form_registered_ || open_document_form_registered_) {
        const bool had_create = std::exchange(create_document_form_registered_, false);
        const bool had_open   = std::exchange(open_document_form_registered_, false);
        if (auto* app = vn::appfw::Application::current(); app != nullptr) {
            if (auto* gui = dynamic_cast<vn::appfw::gui::GuiApplication*>(app); gui != nullptr) {
                if (auto* forms = gui->commandInputFormRegistry(); forms != nullptr) {
                    if (had_create) {
                        static_cast<void>(forms->unregisterForm(u8"create_document"));
                    }
                    if (had_open) {
                        static_cast<void>(forms->unregisterForm(u8"open_document"));
                    }
                }
            }
        }
    }

    // The shell bound the console to the application's visual I/O; a plugin that unloads hands that seam back, or the
    // I/O keeps a panel whose owner is gone (VisualUserIO guards a dead panel, but the binding would be stale).
    if (auto* app = vn::appfw::Application::current(); app != nullptr) {
        if (auto* io = ::vn::obj_cast<vn::appfw::gui::VisualUserIO>(app->userIO()); io != nullptr) {
            io->setConsolePanel(nullptr);
        }
    }

    // Withdraw the shell's status items before releasing the presenter's wrappers, then do the same for the
    // Backstage pages whose ribbon actions belong to this module.
    if (auto* wnd = vn::appfw::gui::MainWindow::current(); wnd != nullptr) {
        if (auto* status = wnd->statusBar(); status != nullptr) {
            static_cast<void>(status->removeItems(u8"app_shell"));
        }
    }
    selection_presenter_.reset();

    file_pages_.reset();
    recent_page_.reset();
    if (auto* wnd = vn::appfw::gui::MainWindow::current(); wnd != nullptr) {
        if (auto* backstage = wnd->backstage(); backstage != nullptr) {
            backstage->removePages(u8"app_shell");
        }
    }
}

} // namespace vn::app_shell

/// 插件图标（内联 SVG）。含逗号的 SVG 要放在命名常量里：VN_DECLARE_PLUGIN 是宏，
/// 圆括号外层的逗号会把参数切开。
constexpr const char8_t* kPluginIcon =
    u8R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><g fill="none" stroke="#4c9a2a" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><rect x="3" y="4.5" width="18" height="15" rx="2"/><path d="M3 9h18"/><path d="M7.5 12.5h4.5"/><path d="M7.5 16h7" stroke-dasharray="3,2"/></g></svg>)SVG";

// 宏在**全局命名空间**展开（VN_DEFINE_MODULE_COMMAND_QUEUE() 在 vn::appfw::detail 里定义函数，
// 要求展开位置必须包着那个命名空间），所以类名写成全限定名 —— 同 demo_plugin 与 meshstudio。
VN_DECLARE_PLUGIN(vn::app_shell::AppShellPlugin,
                  u8"759ff6a5-21b2-43a3-bf0d-67b215e4a8f8",
                  u8"app_shell",
                  u8"AppShell",
                  u8"1.0.0",
                  u8"1.0.0",
                  u8"应用外壳：基础界面（显示模式、插件信息与配置管理）",
                  u8"Vine",
                  u8"dev@vine.example",
                  u8"https://github.com/vine/app_shell",
                  kPluginIcon,
                  {})
