#include "AppShellUi.hpp"

#include <memory>

#include <QtGlobal>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/AboutPanel.hpp>
#include <vine/appfw/gui/Backstage.hpp>
#include <vine/appfw/gui/CommandItems.hpp>
#include <vine/appfw/gui/ConsolePanel.hpp>
#include <vine/appfw/gui/DockPanel.hpp>
#include <vine/appfw/gui/DockPanelManager.hpp>
#include <vine/appfw/gui/Icon.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonBar.hpp>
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
 * @brief Adds a command entry to a Backstage page, or answers false when the product keeps it off its surface.
 *
 * @details
 * - Whether the entry EXISTS is the framework helper's decision (`gui::addBackstageCommand()`,
 *   appfw-command-binding.md §2.8); this wrapper only turns "an item was added" into what a page needs to know before it
 *   is added itself.
 * - The shell leaves the action to the process: the shell is installed once and lives as long as the application, and
 *   the page does not own its items (BackstagePage::addItem()).
 *
 * @param page    Target page.
 * @param text    Entry label.
 * @param icon    Entry icon resource path.
 * @param command Canonical command name the item is bound to.
 * @param policy  Product command policy (AppConfig::commands).
 * @return true when the entry was added.
 */
bool addCommandEntry(vn::appfw::gui::BackstagePage& page, const String& text, const String& icon, const String& command,
                     const vn::appfw::CommandPolicy& policy)
{
    return vn::appfw::gui::addBackstageCommand(page, text, icon, command, policy) != nullptr;
}

} // namespace

void buildAppShellRibbon(vn::appfw::gui::MainWindow* wnd, const vn::appfw::CommandPolicy& policy)
{
    auto* bar = wnd->ribbonBar();

    // THE RENDER PAGE: how the picture is made - the `Pipeline`, `Shading` and `Effects` groups below. It is titled
    // Render and not View because the page holds rendering only: the camera metaphor it once carried was withdrawn
    // (`graphics-navigation.md` D8 - a preference is not a ribbon state), and the window's own arrangement (which docks
    // are open) is a PRODUCT's View page, so the two pages do not share a name. The ID says what the page IS - `vine.tab.render`,
    // which other products anchor to - while the role stays `RibbonTabRole::View`: the role is the conventional
    // placement category (Home / View / Tools / Plugins / Help), not the page's name.
    //
    // A shading mode is a base capability of any presentation with a 3D area (gui::View3D), not a document type's
    // feature: the commands live in this shared plugin, and a target without an area refuses at dispatch (with no
    // view shown, NeedsView greys the buttons out).
    // THREE GROUPS BY WHAT THE READER IS CHOOSING, NOT BY COST. `Pipeline` is the render path (Forward / Deferred).
    // `Shading` is how the surface is shown: the five mutually exclusive shading MODES (the forward picture is the only
    // path with geometry to shade, so the manager greys them while the requested path is Deferred), then a divider and
    // the independent Backface culling switch (which faces are drawn). The divider stays because it separates an
    // exclusive choice from an on/off switch, not two costs. `Effects` is the picture-quality pair: Shadows and
    // Anti-aliasing. Anti-aliasing is a forward feature and greys itself on Deferred, while shadows are a photo of the
    // content and stay available on both paths. The style / recipe command families and their rebuild costs live on the
    // commands, not on the groups: a switch's tooltip states its cost, and each button reads as what it chooses.
    // EVERY SWITCH carries a checked provider read from the dispatch target (isCurrentShadingMode /
    // isCurrentRenderPath / isBackfaceCullingEnabled / isShadowsEnabled / isAntiAliasingEnabled), so switching
    // documents or running a command moves the highlight instead of the button remembering a stale state.
    auto* pipeline_group = vn::appfw::gui::buildCommandGroup(
        u8"render.pipeline",
        vn::appfw::translate("app_shell", "Pipeline"),
        {
            { vn::appfw::translate("app_shell", "Forward"), u8":/icons/pipeline_forward.svg", kPipelineForwardCommand,
              [] { return isCurrentRenderPath(vn::graphics::ShadingPath::Forward); } },
            { vn::appfw::translate("app_shell", "Deferred"), u8":/icons/pipeline_deferred.svg", kPipelineDeferredCommand,
              [] { return isCurrentRenderPath(vn::graphics::ShadingPath::Deferred); } },
        },
        policy);

    auto* shading_group = vn::appfw::gui::buildCommandGroup(
        u8"render.shading",
        vn::appfw::translate("app_shell", "Shading"),
        {
            { vn::appfw::translate("app_shell", "Lit"), u8":/icons/shading_lit.svg", kShadingModeLitCommand,
              [] { return isCurrentShadingMode(vn::graphics::ShadingMode::Lit); } },
            { vn::appfw::translate("app_shell", "Flat"), u8":/icons/shading_flat.svg", kShadingModeFlatCommand,
              [] { return isCurrentShadingMode(vn::graphics::ShadingMode::Flat); } },
            { vn::appfw::translate("app_shell", "Unlit"), u8":/icons/shading_unlit.svg", kShadingModeUnlitCommand,
              [] { return isCurrentShadingMode(vn::graphics::ShadingMode::Unlit); } },
            { vn::appfw::translate("app_shell", "Normals"), u8":/icons/shading_normals.svg", kShadingModeNormalsCommand,
              [] { return isCurrentShadingMode(vn::graphics::ShadingMode::Normals); } },
            { vn::appfw::translate("app_shell", "Wireframe"), u8":/icons/shading_wireframe.svg", kShadingModeWireframeCommand,
              [] { return isCurrentShadingMode(vn::graphics::ShadingMode::Wireframe); } },
            // Backface culling answers "which faces are drawn", so it sits with how the surface is shown; the divider
            // keeps the exclusive mode choice apart from the independent switch.
            vn::appfw::gui::divider(),
            { vn::appfw::translate("app_shell", "Backface culling"), u8":/icons/backface_culling.svg", kBackfaceCullingCommand,
              [] { return isBackfaceCullingEnabled(); } },
        },
        policy);

    auto* effects_group = vn::appfw::gui::buildCommandGroup(
        u8"render.effects",
        vn::appfw::translate("app_shell", "Effects"),
        {
            { vn::appfw::translate("app_shell", "Shadows"), u8":/icons/shadows.svg", kShadowsCommand,
              [] { return isShadowsEnabled(); } },
            { vn::appfw::translate("app_shell", "Anti-aliasing"), u8":/icons/anti_aliasing.svg", kAntiAliasingCommand,
              [] { return isAntiAliasingEnabled(); } },
        },
        policy);

    // THE PAGE IS THE DISPLAY HALF AND NOTHING ELSE. The camera's metaphor is an application PREFERENCE
    // (`CameraManipulator::preferredMode()`, stated as `general.behavior.navigation_mode` in the configuration window):
    // it is not a ribbon state, it needs no document, and a page built only from commands is a page the product's
    // policy may take away - which is exactly what "every group here is a command" should mean.
    if (pipeline_group != nullptr || shading_group != nullptr || effects_group != nullptr) {
        auto* render_tab = new vn::appfw::gui::RibbonTab();
        render_tab->setId(u8"vine.tab.render");
        render_tab->setRole(vn::appfw::gui::RibbonTabRole::View);
        render_tab->setTitle(vn::appfw::translate("app_shell", "Render"));
        if (pipeline_group != nullptr) {
            render_tab->addGroup(pipeline_group);
        }
        if (shading_group != nullptr) {
            render_tab->addGroup(shading_group);
        }
        if (effects_group != nullptr) {
            render_tab->addGroup(effects_group);
        }
        bar->addTab(render_tab);
    }

    auto* plugin_group = vn::appfw::gui::buildCommandGroup(
        u8"plugins.manage",
        vn::appfw::translate("app_shell", "Plugin management"),
        {
            { vn::appfw::translate("app_shell", "Plugin information"), u8":/icons/show_plugins.svg", u8"show_plugins", {} },
            { vn::appfw::translate("app_shell", "Render backends"), u8":/icons/show_plugins.svg", u8"show_render_backends", {} },
            { vn::appfw::translate("app_shell", "Configuration"), u8":/icons/show_config.svg", u8"show_config", {} },
        },
        policy);

    if (plugin_group != nullptr) {
        auto* plugin_tab = new vn::appfw::gui::RibbonTab();
        plugin_tab->setId(u8"vine.tab.plugins");
        plugin_tab->setRole(vn::appfw::gui::RibbonTabRole::Plugins);
        plugin_tab->setTitle(vn::appfw::translate("app_shell", "Plugins"));
        plugin_tab->addGroup(plugin_group);
        bar->addTab(plugin_tab);
    }

    auto* help_group = vn::appfw::gui::buildCommandGroup(
        u8"help.commands",
        vn::appfw::translate("app_shell", "Help"),
        {
            { vn::appfw::translate("app_shell", "Tasks"), u8":/icons/show_tasks.svg", u8"show_tasks", {} },
            { vn::appfw::translate("app_shell", "Command manager"), u8":/icons/show_commands.svg", u8"show_commands", {} },
            { vn::appfw::translate("app_shell", "Document manager"), u8":/icons/show_documents.svg", u8"show_document_types", {} },
            { vn::appfw::translate("app_shell", "Help"), u8":/icons/show_help.svg", u8"show_help", {} },
            { vn::appfw::translate("app_shell", "About"), u8":/icons/about.svg", u8"about", {} },
        },
        policy);

    if (help_group != nullptr) {
        auto* help_tab = new vn::appfw::gui::RibbonTab();
        help_tab->setId(u8"vine.tab.help");
        help_tab->setRole(vn::appfw::gui::RibbonTabRole::Help);
        // 帮助是终止 tab：任何插件 tab 都不能排到它后面（解析器会把越界请求夹回前面）。
        help_tab->setPolicy(vn::appfw::gui::RibbonTabPolicy::Terminal);
        help_tab->setTitle(vn::appfw::translate("app_shell", "Help"));
        help_tab->addGroup(help_group);
        bar->addTab(help_tab);
    }
}

void buildAppShellBackstage(vn::appfw::gui::MainWindow* wnd, const vn::appfw::CommandPolicy& policy)
{
    // 应用按钮打开 Backstage：页面只是导航，条目仍是命令（命令名就是身份）。
    auto* backstage = new vn::appfw::gui::Backstage(wnd);

    // A NAVIGATION PAGE WITH NOTHING IN IT IS NOT A PAGE: an entry the product hides is not created, and a page left
    // with no entry is dropped with it. A page that carries a body (About) is content, not navigation, and stays.
    auto plugins_page = std::make_unique<vn::appfw::gui::BackstagePage>();
    plugins_page->setId(u8"vine.backstage.plugins");
    plugins_page->setTitle(vn::appfw::translate("app_shell", "Plugins"));
    plugins_page->setRole(vn::appfw::gui::BackstagePageRole::Plugins);
    plugins_page->setProvider(u8"app_shell");
    plugins_page->setIcon(vn::appfw::gui::Icon(u8":/icons/show_plugins.svg"));
    bool plugins_any = false;
    plugins_any |= addCommandEntry(*plugins_page, vn::appfw::translate("app_shell", "Plugin information"),
                                   u8":/icons/show_plugins.svg", u8"show_plugins", policy);
    plugins_any |= addCommandEntry(*plugins_page, vn::appfw::translate("app_shell", "Render backends"),
                                   u8":/icons/show_plugins.svg", u8"show_render_backends", policy);
    plugins_any |= addCommandEntry(*plugins_page, vn::appfw::translate("app_shell", "Configuration"),
                                   u8":/icons/show_config.svg", u8"show_config", policy);
    if (plugins_any && backstage->addPage(plugins_page.get())) {
        static_cast<void>(plugins_page.release());
    }

    auto help_page = std::make_unique<vn::appfw::gui::BackstagePage>();
    help_page->setId(u8"vine.backstage.help");
    help_page->setTitle(vn::appfw::translate("app_shell", "Help"));
    help_page->setRole(vn::appfw::gui::BackstagePageRole::Help);
    // 帮助页是终止页：插件页可以按 role 排在它前面，但排不到它后面（与 Ribbon 的帮助 tab 同一条规则）。
    help_page->setPolicy(vn::appfw::gui::BackstagePagePolicy::Terminal);
    help_page->setProvider(u8"app_shell");
    help_page->setIcon(vn::appfw::gui::Icon(u8":/icons/show_help.svg"));
    bool help_any = false;
    help_any |= addCommandEntry(*help_page, vn::appfw::translate("app_shell", "Help"), u8":/icons/show_help.svg",
                                u8"show_help", policy);
    help_any |= addCommandEntry(*help_page, vn::appfw::translate("app_shell", "Tasks"), u8":/icons/show_tasks.svg",
                                u8"show_tasks", policy);
    help_any |= addCommandEntry(*help_page, vn::appfw::translate("app_shell", "Command manager"),
                                u8":/icons/show_commands.svg", u8"show_commands", policy);
    help_any |= addCommandEntry(*help_page, vn::appfw::translate("app_shell", "Document manager"),
                                u8":/icons/show_documents.svg", u8"show_document_types", policy);
    // About is not an item here: it is already a navigation page, and an item runs a command that leaves the
    // Backstage before it runs. A page navigation written as an item would close and reopen the whole overlay
    // on every click. The ribbon's Help tab still offers the command for a one-click way into that page.
    if (help_any && backstage->addPage(help_page.get())) {
        static_cast<void>(help_page.release());
    }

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

rptr<vn::appfw::gui::ConsolePanel> installAppShellConsole(vn::appfw::gui::MainWindow* wnd)
{
    auto* manager = wnd->dockPanelManager();

    // THE HOST'S VISUAL I/O IS THE CONSOLE'S REASON TO EXIST: without one the panel would show output and could never
    // answer a prompt, so nothing is docked - the binding is not a second, optional half.
    auto* app = vn::appfw::Application::current();
    auto* io  = app != nullptr ? ::vn::obj_cast<vn::appfw::gui::VisualUserIO>(app->userIO()) : nullptr;
    if (io == nullptr) {
        VN_LOGW("app_shell: no visual user I/O to bind the console to; no console is docked");
        return nullptr;
    }

    // THE ID IS CLAIMED BY THE CALL THAT REGISTERS THE PANEL: `DockPanel::setId` refuses a different value after
    // registration, so the id overload is the one spelling of "this dock is dock_console". No content yet - a refused
    // dock costs nothing.
    auto* console_dock = manager->createPanel(u8"dock_console", vn::appfw::translate("app_shell", "Console"), nullptr, vn::appfw::gui::DockAreas::Bottom);
    if (console_dock == nullptr) {
        VN_LOGW("app_shell: the console dock was refused (the id is taken, or the bottom area is invalid)");
        return nullptr;
    }

    // The pane owns the content it shows; the manager owns the pane.
    auto* console_panel = new vn::appfw::gui::ConsolePanel();
    console_dock->setContent(console_panel);
    io->setConsolePanel(console_panel);
    return console_panel;
}

} // namespace vn::app_shell