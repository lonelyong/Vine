// The shell's catalogue under a product command policy (AppConfig::commands): a command the product does not show
// gets no item, and a group, tab or navigation page left with nothing is not added. The cases call the same builders
// the plugin's load() calls, so what they pin is the shell's own code rather than a restatement of it.

#include <gtest/gtest.h>

#include <memory>

#include <QToolButton>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/gui/Backstage.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonBar.hpp>
#include <vine/appfw/gui/RibbonGroup.hpp>
#include <vine/appfw/gui/RibbonTab.hpp>

#include "AppShellUi.hpp"
#include "commands/ShadingModeCommands.hpp"

namespace guifw = vn::appfw::gui;

namespace
{

/**
 * @brief Number of command buttons a group's native panel holds, or -1 when the group has no native panel.
 *
 * @param group Group to inspect.
 * @return The button count.
 */
int buttonCount(const guifw::RibbonGroup& group)
{
    auto* widget = group.impl<QWidget>();
    return widget != nullptr ? static_cast<int>(widget->findChildren<QToolButton*>().size()) : -1;
}

} // namespace

TEST(AppShellCatalogueTest, HiddenAndExcludedCommandsGetNoButton)
{
    auto  wnd = std::make_unique<guifw::MainWindow>();
    auto* bar = wnd->ribbonBar();
    ASSERT_NE(bar, nullptr);

    vn::appfw::CommandPolicy policy;
    policy.hidden   = { vn::String(vn::app_shell::kShadingModeWireframeCommand) };
    policy.excluded = { vn::String(vn::app_shell::kShadowsCommand) };

    vn::app_shell::buildAppShellRibbon(wnd.get(), policy);

    auto* view_tab = bar->findTab(u8"vine.tab.view");
    ASSERT_NE(view_tab, nullptr);
    auto* pipeline_group = view_tab->findGroup(u8"view.pipeline");
    auto* feature_group  = view_tab->findGroup(u8"view.features");
    ASSERT_NE(pipeline_group, nullptr);
    ASSERT_NE(feature_group, nullptr);

    EXPECT_EQ(buttonCount(*pipeline_group), 2);
    EXPECT_EQ(buttonCount(*feature_group), 5) << "the seven entries minus the hidden Wireframe and the excluded Shadows";
}

TEST(AppShellCatalogueTest, AGroupWithNothingShownIsNotAdded)
{
    auto  wnd = std::make_unique<guifw::MainWindow>();
    auto* bar = wnd->ribbonBar();
    ASSERT_NE(bar, nullptr);

    vn::appfw::CommandPolicy policy;
    policy.hidden = { vn::String(vn::app_shell::kPipelineForwardCommand), vn::String(vn::app_shell::kPipelineDeferredCommand) };

    vn::app_shell::buildAppShellRibbon(wnd.get(), policy);

    auto* view_tab = bar->findTab(u8"vine.tab.view");
    ASSERT_NE(view_tab, nullptr) << "the features group still has entries";
    EXPECT_EQ(view_tab->findGroup(u8"view.pipeline"), nullptr) << "a group left with no entry is not added";
    EXPECT_NE(view_tab->findGroup(u8"view.features"), nullptr);
}

TEST(AppShellCatalogueTest, ATabWithNothingShownIsNotAdded)
{
    auto  wnd = std::make_unique<guifw::MainWindow>();
    auto* bar = wnd->ribbonBar();
    ASSERT_NE(bar, nullptr);

    vn::appfw::CommandPolicy policy;
    policy.hidden = {
        vn::String(vn::app_shell::kPipelineForwardCommand),      vn::String(vn::app_shell::kPipelineDeferredCommand),
        vn::String(vn::app_shell::kShadingModeLitCommand),       vn::String(vn::app_shell::kShadingModeFlatCommand),
        vn::String(vn::app_shell::kShadingModeUnlitCommand),     vn::String(vn::app_shell::kShadingModeNormalsCommand),
        vn::String(vn::app_shell::kShadingModeWireframeCommand), vn::String(vn::app_shell::kShadowsCommand),
        vn::String(vn::app_shell::kAntiAliasingCommand),
    };

    vn::app_shell::buildAppShellRibbon(wnd.get(), policy);

    EXPECT_EQ(bar->findTab(u8"vine.tab.view"), nullptr) << "a tab left with no group is not added";
    EXPECT_NE(bar->findTab(u8"vine.tab.plugins"), nullptr);
    EXPECT_NE(bar->findTab(u8"vine.tab.help"), nullptr);
}

TEST(AppShellCatalogueTest, ANavigationPageWithNothingShownIsNotAdded)
{
    auto wnd = std::make_unique<guifw::MainWindow>();
    ASSERT_NE(wnd->ribbonBar(), nullptr);

    vn::appfw::CommandPolicy policy;
    policy.hidden = { vn::String(u8"show_plugins"), vn::String(u8"show_render_backends"), vn::String(u8"show_config") };

    vn::app_shell::buildAppShellBackstage(wnd.get(), policy);

    auto* backstage = wnd->backstage();
    ASSERT_NE(backstage, nullptr);
    EXPECT_EQ(backstage->findPage(u8"vine.backstage.plugins"), nullptr) << "a navigation page left with no entry is not added";
    EXPECT_NE(backstage->findPage(u8"vine.backstage.help"), nullptr);
    EXPECT_NE(backstage->findPage(u8"vine.backstage.about"), nullptr) << "About carries a body: it is content, not an empty page";
}
