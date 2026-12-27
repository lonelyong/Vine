// The shell's catalogue under a product command policy (AppConfig::commands): a command the product does not show
// gets no item, and a group, tab or navigation page left with nothing is not added. The cases call the same builders
// the plugin's load() calls, so what they pin is the shell's own code rather than a restatement of it.

#include <gtest/gtest.h>

#include <memory>

#include <QToolButton>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/ConfigManager.hpp>
#include <vine/appfw/gui/Backstage.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonBar.hpp>
#include <vine/appfw/gui/RibbonGroup.hpp>
#include <vine/appfw/gui/RibbonTab.hpp>
#include <vine/graphics/CameraManipulator.hpp>

#include "AppShellUi.hpp"
#include "NavigationPreference.hpp"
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

    auto* render_tab = bar->findTab(u8"vine.tab.render");
    ASSERT_NE(render_tab, nullptr);
    auto* pipeline_group = render_tab->findGroup(u8"render.pipeline");
    auto* shading_group  = render_tab->findGroup(u8"render.shading");
    auto* effects_group  = render_tab->findGroup(u8"render.effects");
    ASSERT_NE(pipeline_group, nullptr);
    ASSERT_NE(shading_group, nullptr);
    ASSERT_NE(effects_group, nullptr);

    EXPECT_EQ(buttonCount(*pipeline_group), 2);
    EXPECT_EQ(buttonCount(*shading_group), 5) << "the five modes plus Backface culling, minus the hidden Wireframe";
    EXPECT_EQ(buttonCount(*effects_group), 1) << "Shadows is excluded, Anti-aliasing stays";
}

TEST(AppShellCatalogueTest, AGroupWithNothingShownIsNotAdded)
{
    auto  wnd = std::make_unique<guifw::MainWindow>();
    auto* bar = wnd->ribbonBar();
    ASSERT_NE(bar, nullptr);

    vn::appfw::CommandPolicy policy;
    policy.hidden = { vn::String(vn::app_shell::kPipelineForwardCommand), vn::String(vn::app_shell::kPipelineDeferredCommand) };

    vn::app_shell::buildAppShellRibbon(wnd.get(), policy);

    auto* render_tab = bar->findTab(u8"vine.tab.render");
    ASSERT_NE(render_tab, nullptr) << "the shading and effects groups still have entries";
    EXPECT_EQ(render_tab->findGroup(u8"render.pipeline"), nullptr) << "a group left with no entry is not added";
    EXPECT_NE(render_tab->findGroup(u8"render.shading"), nullptr);
    EXPECT_NE(render_tab->findGroup(u8"render.effects"), nullptr);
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
        vn::String(vn::app_shell::kShadingModeWireframeCommand), vn::String(vn::app_shell::kBackfaceCullingCommand),
        vn::String(vn::app_shell::kShadowsCommand),              vn::String(vn::app_shell::kAntiAliasingCommand),
    };

    vn::app_shell::buildAppShellRibbon(wnd.get(), policy);

    EXPECT_EQ(bar->findTab(u8"vine.tab.render"), nullptr) << "a tab left with no group is not added";
    EXPECT_NE(bar->findTab(u8"vine.tab.plugins"), nullptr);
    EXPECT_NE(bar->findTab(u8"vine.tab.help"), nullptr);
}

TEST(AppShellCatalogueTest, TheStoredPreferenceAndTheLiveOneFollowEachOther)
{
    // The link has two inputs (a configuration manager and the live preference), so it is driven here without an
    // application - and it lets go of its subscriptions when it dies, which is why a case may own one for a scope.
    using Mode = vn::graphics::CameraManipulator::Mode;
    const auto previous = vn::graphics::CameraManipulator::preferredMode();
    struct Restore {
        Mode mode;
        ~Restore()
        {
            vn::graphics::CameraManipulator::setPreferredMode(mode);
        }
    } restore{ previous };

    const vn::String& key = vn::app_shell::navigationModeConfigKey();
    vn::graphics::CameraManipulator::setPreferredMode(Mode::Orbit);
    vn::appfw::ConfigManager config;
    config.setString(key, vn::String(u8"trackball")); // what the last run stored

    {
        vn::app_shell::NavigationPreferenceLink link(config);
        EXPECT_EQ(vn::graphics::CameraManipulator::preferredMode(), Mode::Trackball)
            << "the stored value is the starting point";

        config.setString(key, vn::String(u8"first_person")); // the configuration window
        EXPECT_EQ(vn::graphics::CameraManipulator::preferredMode(), Mode::FirstPerson)
            << "a stored change reaches the live value";

        vn::graphics::CameraManipulator::setPreferredMode(Mode::Orbit); // the ribbon
        EXPECT_EQ(config.getString(key, vn::String()), vn::String(u8"turntable")) << "a pick is stored";

        config.setString(key, vn::String(u8"spaceship")); // a file written by another build
        EXPECT_EQ(vn::graphics::CameraManipulator::preferredMode(), Mode::Orbit)
            << "an unknown value is the default, not a refusal";
    }

    // The link let go with its owner: nothing writes to that configuration any more.
    vn::graphics::CameraManipulator::setPreferredMode(Mode::Trackball);
    EXPECT_EQ(config.getString(key, vn::String()), vn::String(u8"spaceship")) << "the link owns its subscriptions";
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
