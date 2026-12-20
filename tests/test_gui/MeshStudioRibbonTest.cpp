// The product's ribbon contribution: the Edit tab exists, sits next to the shell's View tab, and names the
// model-editing commands the product registers plus the reload of the document's own source. File commands that
// choose a file live in the Backstage, not here. The tab is built by the same function the plugin calls at load
// time, so the cases pin the plugin's own code rather than a restatement.
//
// The buttons are command bindings (RibbonButton::setCommand): their enabled state, tooltip and click all come
// from the command registry, so what this file pins is the structure and the placement - the part a command
// name cannot state.
//
// Nothing about the camera is here: the navigation metaphor is the application's PREFERENCE and the shell states it
// (`CameraManipulator::preferredMode()`, app_shell's `Navigation` group, pinned by `AppShellCatalogueTest`).

#include <gtest/gtest.h>

#include <memory>

#include <QToolButton>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonBar.hpp>
#include <vine/appfw/gui/RibbonGroup.hpp>
#include <vine/appfw/gui/RibbonTab.hpp>

#include "MeshStudioRibbon.hpp"

namespace guifw = vn::appfw::gui;

namespace
{

/**
 * @brief Logical index of a tab in the bar, or -1 when it is not there.
 */
int tabIndex(const guifw::RibbonBar& bar, const guifw::RibbonTab* tab)
{
    for (int index = 0; index < bar.numTabs(); ++index) {
        if (bar.tabAt(index) == tab) {
            return index;
        }
    }
    return -1;
}

} // namespace

TEST(MeshStudioRibbonTest, AddsTheEditTabAfterTheShellsViewTab)
{
    auto  wnd = std::make_unique<guifw::MainWindow>();
    auto* bar = wnd->ribbonBar();
    ASSERT_NE(bar, nullptr);

    // The shell's View tab, as app_shell builds it: it is the anchor the product's tab names.
    auto* view_tab = new guifw::RibbonTab();
    view_tab->setId(u8"vine.tab.render");
    view_tab->setRole(guifw::RibbonTabRole::View);
    view_tab->setTitle(u8"View");
    bar->addTab(view_tab);

    meshstudio::installMeshStudioRibbon(*wnd, vn::appfw::CommandPolicy{});

    auto* tab = bar->findTab(u8"meshstudio.tab.mesh");
    ASSERT_NE(tab, nullptr);
    EXPECT_EQ(tab->role(), guifw::RibbonTabRole::Tools);
    EXPECT_EQ(tab->title(), vn::String(u8"Edit"));
    ASSERT_EQ(tab->numGroups(), 2) << "the algorithms and the document's own source are two groups";

    EXPECT_EQ(tab->findGroup(u8"meshstudio.model"), nullptr) << "Open / Export sit on the Backstage, not the ribbon";

    // `reload_document` is not a mesh algorithm: own group, FIRST on the tab, bound by command name like every
    // other entry - it is the way back out of an edit, so it is not behind the algorithms being undone
    // (meshstudio-reload.md 2.6).
    auto* document_group = tab->findGroup(u8"meshstudio.document");
    ASSERT_NE(document_group, nullptr);
    EXPECT_EQ(tab->groupAt(0), document_group) << "reload is the first thing on the tab";
    const auto buttons = document_group->impl<QWidget>()->findChildren<QToolButton*>();
    ASSERT_EQ(buttons.size(), 1);
    EXPECT_EQ(buttons.front()->text().toStdString(), vn::appfw::translate("meshstudio", "Reload").as_std_str())
        << "the entry is labelled after the action it names";

    auto* mesh_group = tab->findGroup(u8"meshstudio.mesh");
    ASSERT_NE(mesh_group, nullptr);
    EXPECT_EQ(tab->groupAt(1), mesh_group) << "the algorithms follow the reload entry";

    const int view_index = tabIndex(*bar, view_tab);
    const int mesh_index = tabIndex(*bar, tab);
    ASSERT_GE(view_index, 0);
    ASSERT_GE(mesh_index, 0);
    EXPECT_EQ(mesh_index, view_index + 1) << "content work belongs beside Render, not after plugin management";
    EXPECT_EQ(view_tab->numGroups(), 0) << "the product contributes nothing to the shell's View page";
}

TEST(MeshStudioRibbonTest, StillAddsTheTabWhenTheShellHasNoViewTab)
{
    auto  wnd = std::make_unique<guifw::MainWindow>();
    auto* bar = wnd->ribbonBar();
    ASSERT_NE(bar, nullptr);

    // No anchor: the placement falls back to the end of the block, which is what keeps a product visible in a
    // host whose shell is built differently.
    meshstudio::installMeshStudioRibbon(*wnd, vn::appfw::CommandPolicy{});

    EXPECT_NE(bar->findTab(u8"meshstudio.tab.mesh"), nullptr);
}

TEST(MeshStudioRibbonTest, ACommandTheProductHidesGetsNoButtonAndAnEmptyGroupDropsTheTab)
{
    auto  wnd = std::make_unique<guifw::MainWindow>();
    auto* bar = wnd->ribbonBar();
    ASSERT_NE(bar, nullptr);

    // One of five mesh commands hidden: that group still edits the model, with the other four entries.
    vn::appfw::CommandPolicy one_hidden;
    one_hidden.hidden = { vn::String(u8"simplify") };
    meshstudio::installMeshStudioRibbon(*wnd, one_hidden);

    auto* tab = bar->findTab(u8"meshstudio.tab.mesh");
    ASSERT_NE(tab, nullptr);
    auto* group = tab->findGroup(u8"meshstudio.mesh");
    ASSERT_NE(group, nullptr);
    EXPECT_EQ(group->impl<QWidget>()->findChildren<QToolButton*>().size(), 4) << "the hidden command gets no button";
    EXPECT_NE(tab->findGroup(u8"meshstudio.document"), nullptr) << "the other group is unaffected";

    // The one entry of the document group hidden: that whole group has nothing to hold, so it is not added, and the
    // tab survives on its algorithms alone.
    auto  wnd_reload_hidden = std::make_unique<guifw::MainWindow>();
    auto* bar_reload_hidden = wnd_reload_hidden->ribbonBar();
    ASSERT_NE(bar_reload_hidden, nullptr);

    vn::appfw::CommandPolicy reload_hidden;
    reload_hidden.hidden = { vn::String(u8"reload_document") };
    meshstudio::installMeshStudioRibbon(*wnd_reload_hidden, reload_hidden);

    auto* reload_hidden_tab = bar_reload_hidden->findTab(u8"meshstudio.tab.mesh");
    ASSERT_NE(reload_hidden_tab, nullptr) << "a tab left with one group is still added";
    EXPECT_EQ(reload_hidden_tab->numGroups(), 1);
    EXPECT_EQ(reload_hidden_tab->findGroup(u8"meshstudio.document"), nullptr) << "no empty group is added";

    // The mirror case: only the reload entry is shown, so the tab exists on that one group.
    auto  wnd_mesh_hidden = std::make_unique<guifw::MainWindow>();
    auto* bar_mesh_hidden = wnd_mesh_hidden->ribbonBar();
    ASSERT_NE(bar_mesh_hidden, nullptr);

    vn::appfw::CommandPolicy mesh_hidden;
    mesh_hidden.hidden = { vn::String(u8"simplify"), vn::String(u8"generate_normals"), vn::String(u8"delete_triangles"),
                           vn::String(u8"merge"), vn::String(u8"frame_selection") };
    meshstudio::installMeshStudioRibbon(*wnd_mesh_hidden, mesh_hidden);

    auto* mesh_hidden_tab = bar_mesh_hidden->findTab(u8"meshstudio.tab.mesh");
    ASSERT_NE(mesh_hidden_tab, nullptr) << "the reload entry keeps the tab alive on its own";
    EXPECT_EQ(mesh_hidden_tab->numGroups(), 1);
    EXPECT_NE(mesh_hidden_tab->findGroup(u8"meshstudio.document"), nullptr);

    // Every command hidden: the groups have nothing to hold, so the tab is not added either.
    auto  wnd_all_hidden = std::make_unique<guifw::MainWindow>();
    auto* bar_all_hidden = wnd_all_hidden->ribbonBar();
    ASSERT_NE(bar_all_hidden, nullptr);

    vn::appfw::CommandPolicy all_hidden;
    all_hidden.hidden = { vn::String(u8"simplify"), vn::String(u8"generate_normals"), vn::String(u8"delete_triangles"), vn::String(u8"merge"),
                           vn::String(u8"frame_selection"), vn::String(u8"reload_document") };
    meshstudio::installMeshStudioRibbon(*wnd_all_hidden, all_hidden);

    EXPECT_EQ(bar_all_hidden->findTab(u8"meshstudio.tab.mesh"), nullptr) << "a tab left with no group is not added";
}
