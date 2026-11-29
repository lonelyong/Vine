#include "AppShellUi.hpp"

#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <string>

#include <QtGlobal>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/PluginManager.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/AboutPanel.hpp>
#include <vine/appfw/gui/Backstage.hpp>
#include <vine/appfw/gui/ConsolePanel.hpp>
#include <vine/appfw/gui/DockPanel.hpp>
#include <vine/appfw/gui/DockPanelManager.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>
#include <vine/appfw/gui/Icon.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RenderControl.hpp>
#include <vine/appfw/gui/RibbonAction.hpp>
#include <vine/appfw/gui/RibbonBar.hpp>
#include <vine/appfw/gui/RibbonButton.hpp>
#include <vine/appfw/gui/RibbonGroup.hpp>
#include <vine/appfw/gui/RibbonTab.hpp>
#include <vine/appfw/gui/VisualUserIO.hpp>

#include <vine/graphics/ShadingMode.hpp>

#include <vine/logging/Log.hpp>

#include <vine/String.hpp>

#include "commands/ShadingModeCommands.hpp"

VN_APPFW_NS_BEGIN

namespace
{

/**
 * @brief Adds a large Ribbon button executing the given command by name.
 *
 * @param group Target group.
 * @param text Button label.
 * @param icon Icon resource path.
 * @param command Registered command name.
 * @param checked Optional "is this mode on now" provider; empty leaves the toggle to the caller.
 * @return The created button (owned by the group).
 */
gui::RibbonButton* addCommandButton(gui::RibbonGroup* group, const String& text, const String& icon, const String& command,
                                    std::function<bool()> checked = {})
{
    auto* button = new gui::RibbonButton();
    button->setText(text);
    button->setIcon(gui::Icon(icon));
    button->setButtonSize(gui::RibbonItemSize::Large);
    button->setCommand(command);
    if (checked) {
        button->setCheckedProvider(std::move(checked));
    }
    group->addButton(button);
    return button;
}

/**
 * @brief Adds a command entry to a Backstage page.
 *
 * @param page Target page.
 * @param text Entry label.
 * @param icon Entry icon resource path.
 * @param command Registered command name.
 */
void addBackstageCommand(gui::BackstagePage* page, const String& text, const String& icon, const String& command)
{
    auto* item = new gui::RibbonAction();
    item->setText(text);
    item->setIcon(gui::Icon(icon));
    item->setCommand(command);
    page->addItem(item);
}

} // namespace

void buildAppShellRibbon(gui::MainWindow* wnd)
{
    auto* bar = wnd->ribbonBar();

    // The View tab is the shell's display half. A shading mode is a base capability of any presentation with a 3D
    // area (gui::View3D), not a document type's feature: the commands live in this shared plugin, and a target without
    // an area refuses at dispatch (with no view shown, NeedsView greys the buttons out).
    auto* view_tab = new gui::RibbonTab();
    view_tab->setId(u8"vine.tab.view");
    view_tab->setRole(gui::RibbonTabRole::View);
    view_tab->setTitle(vn::appfw::translate("app_shell", "View"));
    bar->addTab(view_tab);
    auto* display_group = new gui::RibbonGroup();
    display_group->setId(u8"view.display");
    display_group->setTitle(vn::appfw::translate("app_shell", "Display"));
    view_tab->addGroup(display_group);

    auto* plugin_tab = new gui::RibbonTab();
    plugin_tab->setId(u8"vine.tab.plugins");
    plugin_tab->setRole(gui::RibbonTabRole::Plugins);
    plugin_tab->setTitle(vn::appfw::translate("app_shell", "Plugins"));
    bar->addTab(plugin_tab);
    auto* plugin_group = new gui::RibbonGroup();
    plugin_group->setId(u8"plugins.manage");
    plugin_group->setTitle(vn::appfw::translate("app_shell", "Plugin management"));
    plugin_tab->addGroup(plugin_group);

    auto* help_tab = new gui::RibbonTab();
    help_tab->setId(u8"vine.tab.help");
    help_tab->setRole(gui::RibbonTabRole::Help);
    // 帮助是终止 tab：任何插件 tab 都不能排到它后面（解析器会把越界请求夹回前面）。
    help_tab->setPolicy(gui::RibbonTabPolicy::Terminal);
    help_tab->setTitle(vn::appfw::translate("app_shell", "Help"));
    bar->addTab(help_tab);
    auto* help_group = new gui::RibbonGroup();
    help_group->setId(u8"help.commands");
    help_group->setTitle(vn::appfw::translate("app_shell", "Help"));
    help_tab->addGroup(help_group);

    // One button per mode. The checked state is "which mode is the target area's request in" and is read from the
    // dispatch target (isCurrentShadingMode), so switching documents or running a command moves the highlight instead
    // of the button remembering a mode that may be stale. The icons are this plugin's own resources (res/res.qrc,
    // prefix /icons); they moved here with the commands.
    addCommandButton(display_group, vn::appfw::translate("app_shell", "Lit"), u8":/icons/shading_lit.svg", vn::appfw::kShadingModeLitCommand,
                     [] { return vn::appfw::isCurrentShadingMode(vn::graphics::ShadingMode::Lit); });
    addCommandButton(display_group, vn::appfw::translate("app_shell", "Flat"), u8":/icons/shading_flat.svg", vn::appfw::kShadingModeFlatCommand,
                     [] { return vn::appfw::isCurrentShadingMode(vn::graphics::ShadingMode::Flat); });
    addCommandButton(display_group, vn::appfw::translate("app_shell", "Unlit"), u8":/icons/shading_unlit.svg", vn::appfw::kShadingModeUnlitCommand,
                     [] { return vn::appfw::isCurrentShadingMode(vn::graphics::ShadingMode::Unlit); });
    addCommandButton(display_group, vn::appfw::translate("app_shell", "Normals"), u8":/icons/shading_normals.svg", vn::appfw::kShadingModeNormalsCommand,
                     [] { return vn::appfw::isCurrentShadingMode(vn::graphics::ShadingMode::Normals); });
    addCommandButton(display_group, vn::appfw::translate("app_shell", "Wireframe"), u8":/icons/shading_wireframe.svg", vn::appfw::kShadingModeWireframeCommand,
                     [] { return vn::appfw::isCurrentShadingMode(vn::graphics::ShadingMode::Wireframe); });

    addCommandButton(plugin_group, vn::appfw::translate("app_shell", "Plugin information"), u8":/icons/show_plugins.svg", u8"show_plugins");
    addCommandButton(plugin_group, vn::appfw::translate("app_shell", "Render backends"), u8":/icons/show_plugins.svg", u8"show_render_backends");
    addCommandButton(plugin_group, vn::appfw::translate("app_shell", "Configuration"), u8":/icons/show_config.svg", u8"show_config");
    addCommandButton(help_group, vn::appfw::translate("app_shell", "Command manager"), u8":/icons/show_commands.svg", u8"show_commands");
    addCommandButton(help_group, vn::appfw::translate("app_shell", "Document manager"), u8":/icons/show_documents.svg", u8"show_document_types");
    addCommandButton(help_group, vn::appfw::translate("app_shell", "Help"), u8":/icons/show_help.svg", u8"show_help");
    addCommandButton(help_group, vn::appfw::translate("app_shell", "About"), u8":/icons/about.svg", u8"about");

    // 应用按钮打开 Backstage：页面只是导航，条目仍是命令（命令名就是身份）。
    auto* backstage = new gui::Backstage(wnd);

    auto* plugins_page = new gui::BackstagePage();
    plugins_page->setId(u8"vine.backstage.plugins");
    plugins_page->setTitle(vn::appfw::translate("app_shell", "Plugins"));
    plugins_page->setRole(gui::BackstagePageRole::Plugins);
    plugins_page->setProvider(u8"app_shell");
    plugins_page->setIcon(gui::Icon(u8":/icons/show_plugins.svg"));
    addBackstageCommand(plugins_page, vn::appfw::translate("app_shell", "Plugin information"), u8":/icons/show_plugins.svg", u8"show_plugins");
    addBackstageCommand(plugins_page, vn::appfw::translate("app_shell", "Render backends"), u8":/icons/show_plugins.svg", u8"show_render_backends");
    addBackstageCommand(plugins_page, vn::appfw::translate("app_shell", "Configuration"), u8":/icons/show_config.svg", u8"show_config");
    backstage->addPage(plugins_page);

    auto* help_page = new gui::BackstagePage();
    help_page->setId(u8"vine.backstage.help");
    help_page->setTitle(vn::appfw::translate("app_shell", "Help"));
    help_page->setRole(gui::BackstagePageRole::Help);
    // 帮助页是终止页：插件页可以按 role 排在它前面，但排不到它后面（与 Ribbon 的帮助 tab 同一条规则）。
    help_page->setPolicy(gui::BackstagePagePolicy::Terminal);
    help_page->setProvider(u8"app_shell");
    help_page->setIcon(gui::Icon(u8":/icons/show_help.svg"));
    addBackstageCommand(help_page, vn::appfw::translate("app_shell", "Help"), u8":/icons/show_help.svg", u8"show_help");
    addBackstageCommand(help_page, vn::appfw::translate("app_shell", "Command manager"), u8":/icons/show_commands.svg", u8"show_commands");
    addBackstageCommand(help_page, vn::appfw::translate("app_shell", "Document manager"), u8":/icons/show_documents.svg", u8"show_document_types");
    addBackstageCommand(help_page, vn::appfw::translate("app_shell", "About"), u8":/icons/about.svg", u8"about");
    backstage->addPage(help_page);

    // “关于”是一块内容页（body）：内容属于应用（AppConfig::info），面板只负责排版。
    auto* about_page = new gui::BackstagePage();
    about_page->setId(u8"vine.backstage.about");
    about_page->setTitle(vn::appfw::translate("app_shell", "About"));
    about_page->setRole(gui::BackstagePageRole::About);
    about_page->setProvider(u8"app_shell");
    backstage->addPage(about_page);

    // 面板由页的 widget 持有，包装对象要活得比它久：外壳把它的生命期交给进程（与上面那些 RibbonAction 一致）。
    about_page->setBody(new gui::AboutPanel());

    wnd->setBackstage(backstage);
}

AppShellDock buildAppShellDock(gui::MainWindow* wnd)
{
    AppShellDock result;

    auto* manager = wnd->dockPanelManager();

    auto* left_panel = manager->createDockPanel(vn::appfw::translate("app_shell", "Project"), gui::DockAreas::Left);
    left_panel->setId(u8"dock_project");

    // 中央客户区**空着**：3D 内容现在是文档（一份文档一个视图、一块自己的渲染面），宿主的文档容器会在有当前文档时
    // 接管这一格，没文档时它就是窗口自己的背景。外壳不再在这里建 RenderControl / 发布它 —— 那是视图自己的事
    // （见 DemoView / appfw-document-model.md §7/§9）。

    auto* right_panel = manager->createDockPanel(vn::appfw::translate("app_shell", "Properties"), gui::DockAreas::Right);
    right_panel->setId(u8"dock_properties");

    auto* console_panel = new gui::ConsolePanel();
    auto* console_dock  = manager->createDockPanel(vn::appfw::translate("app_shell", "Console"), console_panel, gui::DockAreas::Bottom);
    console_dock->setId(u8"dock_console");

    // The panel is bound on the visual user I/O itself: that is where the output and the prompts go, and it is the panel
    // that decides whether the interactive console exists at all (a host whose UserIO does not take one has no console).
    if (auto* io = ::vn::obj_cast<gui::VisualUserIO>(Application::current() ? Application::current()->userIO() : nullptr)) {
        io->setConsolePanel(console_panel);
    }
    else {
        VN_LOGW("app_shell: no visual user I/O to bind the console panel to; the console will show nothing");
    }

    result.console_panel = console_panel;
    return result;
}

void chooseRenderBackend()
{
    // THE APPLICATION NAMES ITS BACKEND. The registry answers what is installed; asking it for "the first one" would
    // pick by the ALPHABET, so a newly installed plugin could switch every window's renderer without a line changing
    // here (G4). This also lets another installed backend run in a normal build: `VN_RENDER_BACKEND=<name>`.
    String name(u8"vk");
    if (const char* chosen = std::getenv("VN_RENDER_BACKEND"); chosen != nullptr && *chosen != '\0') {
        name = String::fromUtf8(chosen);
    }
    vn::appfw::gui::RenderControl::setDefaultBackendName(name);
}

void openDocumentFromCommandLine(gui::MainWindow* wnd)
{
    (void)wnd; // 打开走文档管理器，不经过窗口；参数留着是因为调用点就在外壳里（将来要把它显示出来时就有地方）。

    const char* const* argv = Application::current() != nullptr ? Application::current()->argv() : nullptr;
    if (argv == nullptr) {
        return;
    }

    // `--open <type-id>`：找第一个出现在参数里的那个（值在下一个参数里）。值缺失时什么都不做。
    String type_id;
    for (const char* const* it = argv; *it != nullptr; ++it) {
        if (std::strcmp(*it, "--open") == 0) {
            const char* value = *(it + 1);
            if (value != nullptr) {
                type_id = String::fromUtf8(value);
            }
            break;
        }
    }
    if (type_id.empty()) {
        return;
    }

    auto* documents = Application::current() != nullptr ? Application::current()->documentManager() : nullptr;
    if (documents == nullptr) {
        return;
    }

    // 和用户自己的命令走**同一条**路：能不能建由文档类型自己说了算（没有 create 工厂的类型就是打不开）。
    Document* document = documents->create(type_id);
    if (document == nullptr) {
        // 值可能是任意用户输入，直接当成一段字节打出来（不做任何解释）：它是命令行的回显，不是标识符解析。
        const std::string_view requested{ reinterpret_cast<const char*>(type_id.data()), type_id.size() };
        VN_LOGW("app_shell: --open {} could not be opened (no such type, or it cannot be created)", requested);
        return;
    }
    documents->setCurrent(document);
}

VN_APPFW_NS_END