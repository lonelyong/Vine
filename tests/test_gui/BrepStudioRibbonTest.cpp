// BrepStudio's ribbon contributions: the Edit tab names the product's commands and the View page offers the way back
// to every docked panel. The installers are ordinary functions, so the cases call the same code the plugin's load()
// calls.

#include <gtest/gtest.h>

#include <memory>
#include <vector>

#include <QCoreApplication>
#include <QIcon>
#include <QString>
#include <QToolButton>
#include <QWidget>

#include <vine/Events.hpp>
#include <vine/String.hpp>
#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/DockPanel.hpp>
#include <vine/appfw/gui/DockPanelManager.hpp>
#include <vine/appfw/gui/DockPanelToggles.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonBar.hpp>
#include <vine/appfw/gui/RibbonGroup.hpp>
#include <vine/appfw/gui/RibbonTab.hpp>

#include "BrepInfoPanel.hpp"
#include "BrepStructurePanel.hpp"
#include "BrepStudioRibbon.hpp"
#include "BrepPanelIcons.hpp"

namespace guifw = vn::appfw::gui;

namespace
{

int tabIndex(guifw::RibbonBar& bar, const guifw::RibbonTab* tab)
{
    for (int index = 0; index < bar.numTabs(); ++index) {
        if (bar.tabAt(index) == tab) {
            return index;
        }
    }
    return -1;
}

} // namespace

TEST(BrepStudioRibbonTest, TheViewTabOffersBothPanelsAndFollowsAClose)
{
    auto  wnd   = std::make_unique<guifw::MainWindow>();
    auto* docks = wnd->dockPanelManager();
    ASSERT_NE(nullptr, docks);

    auto* info_dock = docks->createPanel(u8"brepstudio.dock.test.info",
                                         vn::appfw::translate("brepstudio", "Information"), new brepstudio::BrepInfoPanel(),
                                         guifw::DockAreas::Right);
    ASSERT_NE(nullptr, info_dock);
    info_dock->setIcon(guifw::Icon(brepstudio::kInfoPanelIcon));

    auto* structure_dock = docks->createPanel(u8"brepstudio.dock.test.structure",
                                              vn::appfw::translate("brepstudio", "Structure"),
                                              new brepstudio::BrepStructurePanel(), guifw::DockAreas::Left);
    ASSERT_NE(nullptr, structure_dock);
    structure_dock->setIcon(guifw::Icon(brepstudio::kStructurePanelIcon));

    std::vector<guifw::DockPanel*> panels{ info_dock, structure_dock };
    auto toggles = brepstudio::installBrepStudioRibbon(*wnd, vn::appfw::CommandPolicy{}, panels);
    ASSERT_NE(toggles, nullptr) << "the View page is the way back to a closed panel";

    auto* bar = wnd->ribbonBar();
    ASSERT_NE(bar, nullptr);
    auto* edit_tab = bar->findTab(u8"brepstudio.tab.brep");
    ASSERT_NE(edit_tab, nullptr);
    EXPECT_EQ(edit_tab->role(), guifw::RibbonTabRole::Tools);

    auto* view_tab = bar->findTab(u8"brepstudio.tab.view");
    ASSERT_NE(view_tab, nullptr);
    EXPECT_EQ(view_tab->role(), guifw::RibbonTabRole::View);
    EXPECT_EQ(view_tab->title(), vn::appfw::translate("brepstudio", "View"));
    EXPECT_GT(tabIndex(*bar, view_tab), tabIndex(*bar, edit_tab)) << "the View page follows the editing tab";

    auto* group = view_tab->findGroup(u8"brepstudio.panels.document");
    ASSERT_NE(group, nullptr);
    EXPECT_EQ(group->title(), vn::appfw::translate("brepstudio", "Document"));
    EXPECT_EQ(view_tab->numGroups(), 1);
    EXPECT_EQ(edit_tab->findGroup(u8"brepstudio.panels.document"), nullptr);

    ASSERT_EQ(toggles->buttons().size(), 2u);
    EXPECT_EQ(toggles->buttons()[0]->text(), vn::appfw::translate("brepstudio", "Information"));
    EXPECT_EQ(toggles->buttons()[1]->text(), vn::appfw::translate("brepstudio", "Structure"));
    EXPECT_FALSE(toggles->buttons()[0]->icon().isNull());
    EXPECT_FALSE(toggles->buttons()[1]->icon().isNull());
    EXPECT_TRUE(toggles->buttons()[0]->isChecked());
    EXPECT_TRUE(toggles->buttons()[1]->isChecked());

    vn::EventArgs args;
    toggles->buttons()[0]->clicked.trigger(*toggles->buttons()[0], args);
    EXPECT_TRUE(info_dock->isCollapsed());
    EXPECT_FALSE(toggles->buttons()[0]->isChecked());

    toggles->buttons()[0]->clicked.trigger(*toggles->buttons()[0], args);
    EXPECT_FALSE(info_dock->isCollapsed());
    EXPECT_TRUE(toggles->buttons()[0]->isChecked());

    // A panel closed by its own X hides through the same collapse path, and the toggle follows it.
    structure_dock->collapse();
    EXPECT_FALSE(toggles->buttons()[1]->isChecked());
    toggles->buttons()[1]->clicked.trigger(*toggles->buttons()[1], args);
    EXPECT_FALSE(structure_dock->isCollapsed());
    EXPECT_TRUE(toggles->buttons()[1]->isChecked());
}

TEST(BrepStudioRibbonTest, NoViewPageWithoutADockedPanel)
{
    auto  wnd = std::make_unique<guifw::MainWindow>();
    auto* bar = wnd->ribbonBar();
    ASSERT_NE(bar, nullptr);

    std::vector<guifw::DockPanel*> panels;
    EXPECT_EQ(brepstudio::installBrepStudioRibbon(*wnd, vn::appfw::CommandPolicy{}, panels), nullptr);
    EXPECT_NE(bar->findTab(u8"brepstudio.tab.brep"), nullptr) << "the Edit tab does not depend on a docked panel";
    EXPECT_EQ(bar->findTab(u8"brepstudio.tab.view"), nullptr) << "a page with no toggle is not added";

    auto  second_wnd = std::make_unique<guifw::MainWindow>();
    auto* second_bar = second_wnd->ribbonBar();
    ASSERT_NE(second_bar, nullptr);
    std::vector<guifw::DockPanel*> null_panels{ nullptr };
    EXPECT_EQ(brepstudio::installBrepStudioRibbon(*second_wnd, vn::appfw::CommandPolicy{}, null_panels), nullptr);
    EXPECT_EQ(second_bar->findTab(u8"brepstudio.tab.view"), nullptr);
}

TEST(BrepStudioRibbonTest, EveryPanelPictureResolves)
{
    for (const char8_t* path : { brepstudio::kInfoPanelIcon, brepstudio::kStructurePanelIcon }) {
        const QIcon icon(QString::fromUtf8(reinterpret_cast<const char*>(path)));
        EXPECT_FALSE(icon.isNull()) << "the panel picture " << reinterpret_cast<const char*>(path)
                                    << " is not in res/brepstudio.qrc";
    }
}
