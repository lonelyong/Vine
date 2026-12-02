#include "AppShellUi.hpp"

#include <functional>

#include <QtGlobal>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/AboutPanel.hpp>
#include <vine/appfw/gui/Backstage.hpp>
#include <vine/appfw/gui/ConsolePanel.hpp>
#include <vine/appfw/gui/DockPanel.hpp>
#include <vine/appfw/gui/DockPanelManager.hpp>
#include <vine/appfw/gui/Icon.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonAction.hpp>
#include <vine/appfw/gui/RibbonBar.hpp>
#include <vine/appfw/gui/RibbonButton.hpp>
#include <vine/appfw/gui/RibbonGroup.hpp>
#include <vine/appfw/gui/RibbonTab.hpp>
#include <vine/appfw/gui/VisualUserIO.hpp>

#include <vine/graphics/ShadingMode.hpp>
#include <vine/graphics/ShadingPath.hpp>

#include <vine/logging/Log.hpp>

#include <vine/String.hpp>

#include "commands/ShadingModeCommands.hpp"

namespace vn::app_shell
{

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
vn::appfw::gui::RibbonButton* addCommandButton(vn::appfw::gui::RibbonGroup* group, const String& text, const String& icon,
                                               const String& command, std::function<bool()> checked = {})
{
    auto* button = new vn::appfw::gui::RibbonButton();
    button->setText(text);
    button->setIcon(vn::appfw::gui::Icon(icon));
    button->setButtonSize(vn::appfw::gui::RibbonItemSize::Large);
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
void addBackstageCommand(vn::appfw::gui::BackstagePage* page, const String& text, const String& icon, const String& command)
{
    auto* item = new vn::appfw::gui::RibbonAction();
    item->setText(text);
    item->setIcon(vn::appfw::gui::Icon(icon));
    item->setCommand(command);
    page->addItem(item);
}

} // namespace

void buildAppShellRibbon(vn::appfw::gui::MainWindow* wnd)
{
    auto* bar = wnd->ribbonBar();

    // The Render tab is the shell's display half. A shading mode is a base capability of any presentation with a 3D
    // area (gui::View3D), not a document type's feature: the commands live in this shared plugin, and a target without
    // an area refuses at dispatch (with no view shown, NeedsView greys the buttons out).
    // The id and role stay `vine.tab.view` / RibbonTabRole::View: they are the anchor a product tab places beside, so
    // only the visible title changed.
    auto* view_tab = new vn::appfw::gui::RibbonTab();
    view_tab->setId(u8"vine.tab.view");
    view_tab->setRole(vn::appfw::gui::RibbonTabRole::View);
    view_tab->setTitle(vn::appfw::translate("app_shell", "Render"));
    bar->addTab(view_tab);
    auto* pipeline_group = new vn::appfw::gui::RibbonGroup();
    pipeline_group->setId(u8"view.pipeline");
    pipeline_group->setTitle(vn::appfw::translate("app_shell", "Pipeline"));
    view_tab->addGroup(pipeline_group);

    auto* feature_group = new vn::appfw::gui::RibbonGroup();
    feature_group->setId(u8"view.features");
    feature_group->setTitle(vn::appfw::translate("app_shell", "Features"));
    view_tab->addGroup(feature_group);

    auto* plugin_tab = new vn::appfw::gui::RibbonTab();
    plugin_tab->setId(u8"vine.tab.plugins");
    plugin_tab->setRole(vn::appfw::gui::RibbonTabRole::Plugins);
    plugin_tab->setTitle(vn::appfw::translate("app_shell", "Plugins"));
    bar->addTab(plugin_tab);
    auto* plugin_group = new vn::appfw::gui::RibbonGroup();
    plugin_group->setId(u8"plugins.manage");
    plugin_group->setTitle(vn::appfw::translate("app_shell", "Plugin management"));
    plugin_tab->addGroup(plugin_group);

    auto* help_tab = new vn::appfw::gui::RibbonTab();
    help_tab->setId(u8"vine.tab.help");
    help_tab->setRole(vn::appfw::gui::RibbonTabRole::Help);
    // 帮助是终止 tab：任何插件 tab 都不能排到它后面（解析器会把越界请求夹回前面）。
    help_tab->setPolicy(vn::appfw::gui::RibbonTabPolicy::Terminal);
    help_tab->setTitle(vn::appfw::translate("app_shell", "Help"));
    bar->addTab(help_tab);
    auto* help_group = new vn::appfw::gui::RibbonGroup();
    help_group->setId(u8"help.commands");
    help_group->setTitle(vn::appfw::translate("app_shell", "Help"));
    help_tab->addGroup(help_group);

    // TWO DIMENSIONS, two groups. The pipeline is structural (Forward / Deferred); everything in Features is a
    // property of a pipeline. The five shading modes are features of the FORWARD pipeline, so the manager greys them
    // while the requested path is Deferred (RenderPipelineCommand::availability). The last two are PLANNED features:
    // their commands answer NotApplicable everywhere, so the buttons are visible as goals and never pretend to work.
    // The checked state is read from the dispatch target (isCurrentShadingMode / isCurrentRenderPath), so switching
    // documents or running a command moves the highlight instead of the button remembering a stale state.
    addCommandButton(pipeline_group, vn::appfw::translate("app_shell", "Forward"), u8":/icons/pipeline_forward.svg", kPipelineForwardCommand,
                     [] { return isCurrentRenderPath(vn::graphics::ShadingPath::Forward); });
    addCommandButton(pipeline_group, vn::appfw::translate("app_shell", "Deferred"), u8":/icons/pipeline_deferred.svg", kPipelineDeferredCommand,
                     [] { return isCurrentRenderPath(vn::graphics::ShadingPath::Deferred); });

    addCommandButton(feature_group, vn::appfw::translate("app_shell", "Lit"), u8":/icons/shading_lit.svg", kShadingModeLitCommand,
                     [] { return isCurrentShadingMode(vn::graphics::ShadingMode::Lit); });
    addCommandButton(feature_group, vn::appfw::translate("app_shell", "Flat"), u8":/icons/shading_flat.svg", kShadingModeFlatCommand,
                     [] { return isCurrentShadingMode(vn::graphics::ShadingMode::Flat); });
    addCommandButton(feature_group, vn::appfw::translate("app_shell", "Unlit"), u8":/icons/shading_unlit.svg", kShadingModeUnlitCommand,
                     [] { return isCurrentShadingMode(vn::graphics::ShadingMode::Unlit); });
    addCommandButton(feature_group, vn::appfw::translate("app_shell", "Normals"), u8":/icons/shading_normals.svg", kShadingModeNormalsCommand,
                     [] { return isCurrentShadingMode(vn::graphics::ShadingMode::Normals); });
    addCommandButton(feature_group, vn::appfw::translate("app_shell", "Wireframe"), u8":/icons/shading_wireframe.svg", kShadingModeWireframeCommand,
                     [] { return isCurrentShadingMode(vn::graphics::ShadingMode::Wireframe); });

    // The planned features sit apart from the shipped ones, so the separator is also the honest split.
    feature_group->addSeparator();
    addCommandButton(feature_group, vn::appfw::translate("app_shell", "Shadows"), u8":/icons/shadows.svg", kShadowsCommand);
    addCommandButton(feature_group, vn::appfw::translate("app_shell", "Anti-aliasing"), u8":/icons/anti_aliasing.svg", kAntiAliasingCommand);

    addCommandButton(plugin_group, vn::appfw::translate("app_shell", "Plugin information"), u8":/icons/show_plugins.svg", u8"show_plugins");
    addCommandButton(plugin_group, vn::appfw::translate("app_shell", "Render backends"), u8":/icons/show_plugins.svg", u8"show_render_backends");
    addCommandButton(plugin_group, vn::appfw::translate("app_shell", "Configuration"), u8":/icons/show_config.svg", u8"show_config");
    addCommandButton(help_group, vn::appfw::translate("app_shell", "Command manager"), u8":/icons/show_commands.svg", u8"show_commands");
    addCommandButton(help_group, vn::appfw::translate("app_shell", "Document manager"), u8":/icons/show_documents.svg", u8"show_document_types");
    addCommandButton(help_group, vn::appfw::translate("app_shell", "Help"), u8":/icons/show_help.svg", u8"show_help");
    addCommandButton(help_group, vn::appfw::translate("app_shell", "About"), u8":/icons/about.svg", u8"about");
}

void buildAppShellBackstage(vn::appfw::gui::MainWindow* wnd)
{
    // 应用按钮打开 Backstage：页面只是导航，条目仍是命令（命令名就是身份）。
    auto* backstage = new vn::appfw::gui::Backstage(wnd);

    auto* plugins_page = new vn::appfw::gui::BackstagePage();
    plugins_page->setId(u8"vine.backstage.plugins");
    plugins_page->setTitle(vn::appfw::translate("app_shell", "Plugins"));
    plugins_page->setRole(vn::appfw::gui::BackstagePageRole::Plugins);
    plugins_page->setProvider(u8"app_shell");
    plugins_page->setIcon(vn::appfw::gui::Icon(u8":/icons/show_plugins.svg"));
    addBackstageCommand(plugins_page, vn::appfw::translate("app_shell", "Plugin information"), u8":/icons/show_plugins.svg", u8"show_plugins");
    addBackstageCommand(plugins_page, vn::appfw::translate("app_shell", "Render backends"), u8":/icons/show_plugins.svg", u8"show_render_backends");
    addBackstageCommand(plugins_page, vn::appfw::translate("app_shell", "Configuration"), u8":/icons/show_config.svg", u8"show_config");
    backstage->addPage(plugins_page);

    auto* help_page = new vn::appfw::gui::BackstagePage();
    help_page->setId(u8"vine.backstage.help");
    help_page->setTitle(vn::appfw::translate("app_shell", "Help"));
    help_page->setRole(vn::appfw::gui::BackstagePageRole::Help);
    // 帮助页是终止页：插件页可以按 role 排在它前面，但排不到它后面（与 Ribbon 的帮助 tab 同一条规则）。
    help_page->setPolicy(vn::appfw::gui::BackstagePagePolicy::Terminal);
    help_page->setProvider(u8"app_shell");
    help_page->setIcon(vn::appfw::gui::Icon(u8":/icons/show_help.svg"));
    addBackstageCommand(help_page, vn::appfw::translate("app_shell", "Help"), u8":/icons/show_help.svg", u8"show_help");
    addBackstageCommand(help_page, vn::appfw::translate("app_shell", "Command manager"), u8":/icons/show_commands.svg", u8"show_commands");
    addBackstageCommand(help_page, vn::appfw::translate("app_shell", "Document manager"), u8":/icons/show_documents.svg", u8"show_document_types");
    // About is not an item here: it is already a navigation page, and an item runs a command that leaves the
    // Backstage before it runs. A page navigation written as an item would close and reopen the whole overlay
    // on every click. The ribbon's Help tab still offers the command for a one-click way into that page.
    backstage->addPage(help_page);

    // “关于”是一块内容页（body）：内容属于应用（AppConfig::info），面板只负责排版。
    auto* about_page = new vn::appfw::gui::BackstagePage();
    about_page->setId(u8"vine.backstage.about");
    about_page->setTitle(vn::appfw::translate("app_shell", "About"));
    about_page->setRole(vn::appfw::gui::BackstagePageRole::About);
    about_page->setProvider(u8"app_shell");
    backstage->addPage(about_page);

    // 面板由页的 widget 持有，包装对象要活得比它久：外壳把它的生命期交给进程（与上面那些 RibbonAction 一致）。
    about_page->setBody(new vn::appfw::gui::AboutPanel());

    wnd->setBackstage(backstage);
}

vn::appfw::gui::ConsolePanel* buildAppShellDock(vn::appfw::gui::MainWindow* wnd)
{
    auto* manager = wnd->dockPanelManager();

    // 中央客户区**空着**：3D 内容现在是文档（一份文档一个视图、一块自己的渲染面），宿主的文档容器会在有当前文档时
    // 接管这一格，没文档时它就是窗口自己的背景。外壳不再在这里建 RenderControl / 发布它 —— 那是视图自己的事
    // （见 DemoView / appfw-document-model.md §7/§9）。
    //
    // 左栏/右栏不再有占位：一个没有内容的停靠面板只是在窗口里留一块空白，而面板属于放内容的那一方（产品插件用
    // createDockPanel(title, content, area) 自建、自命名），外壳只保留它自己确实有内容的 Console。

    auto* console_panel = new vn::appfw::gui::ConsolePanel();
    auto* console_dock  = manager->createDockPanel(vn::appfw::translate("app_shell", "Console"), console_panel, vn::appfw::gui::DockAreas::Bottom);
    console_dock->setId(u8"dock_console");

    // The panel is bound on the visual user I/O itself: that is where the output and the prompts go, and it is the panel
    // that decides whether the interactive console exists at all (a host whose UserIO does not take one has no console).
    auto* app = vn::appfw::Application::current();
    if (auto* io = app != nullptr ? ::vn::obj_cast<vn::appfw::gui::VisualUserIO>(app->userIO()) : nullptr) {
        io->setConsolePanel(console_panel);
    }
    else {
        VN_LOGW("app_shell: no visual user I/O to bind the console panel to; the console will show nothing");
    }

    return console_panel;
}

} // namespace vn::app_shell