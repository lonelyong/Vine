// The product's ribbon contribution: the Edit tab names document/edit commands and the View tab offers the panel
// toggles plus the view commands. The installers are ordinary functions, so the cases call the same code the
// plugin's load() calls.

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

#include "MeshInfoPanel.hpp"
#include "MeshPropertiesPanel.hpp"
#include "MeshStructurePanel.hpp"
#include "MeshStudioRibbon.hpp"
#include "MeshPanelIcons.hpp"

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

TEST(MeshStudioRibbonTest, AddsTheEditAndViewTabsAfterTheShellsRenderTab)
{
    auto  wnd = std::make_unique<guifw::MainWindow>();
    auto* bar = wnd->ribbonBar();
    ASSERT_NE(bar, nullptr);

    // The shell's Render tab, as app_shell builds it: it is the anchor the product's Edit tab names.
    auto* shell_tab = new guifw::RibbonTab();
    shell_tab->setId(u8"vine.tab.render");
    shell_tab->setRole(guifw::RibbonTabRole::View);
    shell_tab->setTitle(u8"Render");
    bar->addTab(shell_tab);

    auto toggles = meshstudio::installMeshStudioRibbon(*wnd, vn::appfw::CommandPolicy{});
    EXPECT_EQ(toggles, nullptr) << "no docked panel means no panel toggles";

    auto* edit_tab = bar->findTab(u8"meshstudio.tab.mesh");
    ASSERT_NE(edit_tab, nullptr);
    EXPECT_EQ(edit_tab->role(), guifw::RibbonTabRole::Tools);
    EXPECT_EQ(edit_tab->title(), vn::String(u8"Edit"));
    ASSERT_EQ(edit_tab->numGroups(), 4) << "Document, Modify, Refine and Cleanup are document-edit groups";

    EXPECT_EQ(edit_tab->findGroup(u8"meshstudio.model"), nullptr) << "Open / Export sit on the Backstage, not the ribbon";
    EXPECT_EQ(edit_tab->findGroup(u8"meshstudio.selection"), nullptr) << "selection is view state, not a document edit";

    auto* document_group = edit_tab->findGroup(u8"meshstudio.document");
    ASSERT_NE(document_group, nullptr);
    EXPECT_EQ(edit_tab->groupAt(0), document_group) << "recovery commands lead the Edit tab";
    const auto document_buttons = document_group->impl<QWidget>()->findChildren<QToolButton*>();
    ASSERT_EQ(document_buttons.size(), 3);
    EXPECT_EQ(document_buttons[0]->text().toStdString(), vn::appfw::translate("meshstudio", "Undo").as_std_str());
    EXPECT_EQ(document_buttons[1]->text().toStdString(), vn::appfw::translate("meshstudio", "Redo").as_std_str());
    EXPECT_EQ(document_buttons[2]->text().toStdString(), vn::appfw::translate("meshstudio", "Reload").as_std_str());

    auto* modify_group = edit_tab->findGroup(u8"meshstudio.modify");
    ASSERT_NE(modify_group, nullptr);
    EXPECT_EQ(edit_tab->groupAt(1), modify_group);
    EXPECT_EQ(modify_group->title(), vn::appfw::translate("meshstudio", "Modify"));
    const auto modify_buttons = modify_group->impl<QWidget>()->findChildren<QToolButton*>();
    ASSERT_EQ(modify_buttons.size(), 2);
    EXPECT_EQ(modify_buttons[0]->text().toStdString(), vn::appfw::translate("meshstudio", "Delete Triangles").as_std_str());
    EXPECT_EQ(modify_buttons[1]->text().toStdString(), vn::appfw::translate("meshstudio", "Merge Nodes").as_std_str());

    auto* refine_group = edit_tab->findGroup(u8"meshstudio.refine");
    ASSERT_NE(refine_group, nullptr);
    EXPECT_EQ(edit_tab->groupAt(2), refine_group);
    EXPECT_EQ(refine_group->title(), vn::appfw::translate("meshstudio", "Refine"));
    const auto refine_buttons = refine_group->impl<QWidget>()->findChildren<QToolButton*>();
    ASSERT_EQ(refine_buttons.size(), 2);
    EXPECT_EQ(refine_buttons[0]->text().toStdString(), vn::appfw::translate("meshstudio", "Simplify").as_std_str());
    EXPECT_EQ(refine_buttons[1]->text().toStdString(), vn::appfw::translate("meshstudio", "Generate Normals").as_std_str());

    auto* cleanup_group = edit_tab->findGroup(u8"meshstudio.cleanup");
    ASSERT_NE(cleanup_group, nullptr);
    EXPECT_EQ(edit_tab->groupAt(3), cleanup_group);
    EXPECT_EQ(cleanup_group->title(), vn::appfw::translate("meshstudio", "Cleanup"));
    const auto cleanup_buttons = cleanup_group->impl<QWidget>()->findChildren<QToolButton*>();
    ASSERT_EQ(cleanup_buttons.size(), 3);
    EXPECT_EQ(cleanup_buttons[0]->text().toStdString(), vn::appfw::translate("meshstudio", "Weld Vertices").as_std_str());
    EXPECT_EQ(cleanup_buttons[1]->text().toStdString(), vn::appfw::translate("meshstudio", "Compact Vertices").as_std_str());
    EXPECT_EQ(cleanup_buttons[2]->text().toStdString(), vn::appfw::translate("meshstudio", "Flip Normals").as_std_str());

    EXPECT_EQ(bar->findTab(u8"meshstudio.tab.select"), nullptr) << "selection is view state and lives on the View tab";

    auto* view_tab = bar->findTab(u8"meshstudio.tab.view");
    ASSERT_NE(view_tab, nullptr);
    EXPECT_EQ(view_tab->role(), guifw::RibbonTabRole::View);
    EXPECT_EQ(view_tab->title(), vn::String(u8"View"));
    ASSERT_EQ(view_tab->numGroups(), 4) << "Select, Selection, Visibility and Navigate exist even without docked panels";

    auto* select_tool_group = view_tab->findGroup(u8"meshstudio.select");
    ASSERT_NE(select_tool_group, nullptr);
    EXPECT_EQ(view_tab->groupAt(0), select_tool_group) << "the selection tools lead the view-state tab";
    EXPECT_EQ(select_tool_group->title(), vn::appfw::translate("meshstudio", "Select"));
    const auto tool_buttons = select_tool_group->impl<QWidget>()->findChildren<QToolButton*>();
    ASSERT_EQ(tool_buttons.size(), 2);
    EXPECT_EQ(tool_buttons[0]->text().toStdString(), vn::appfw::translate("meshstudio", "Click").as_std_str());
    EXPECT_EQ(tool_buttons[1]->text().toStdString(), vn::appfw::translate("meshstudio", "Box Select").as_std_str());

    auto* selection_group = view_tab->findGroup(u8"meshstudio.selection");
    ASSERT_NE(selection_group, nullptr);
    EXPECT_EQ(view_tab->groupAt(1), selection_group) << "the working set follows the selection tools";
    EXPECT_EQ(selection_group->title(), vn::appfw::translate("meshstudio", "Selection"));
    const auto select_buttons = selection_group->impl<QWidget>()->findChildren<QToolButton*>();
    ASSERT_EQ(select_buttons.size(), 3);
    EXPECT_EQ(select_buttons[0]->text().toStdString(), vn::appfw::translate("meshstudio", "Select All").as_std_str());
    EXPECT_EQ(select_buttons[1]->text().toStdString(), vn::appfw::translate("meshstudio", "Invert Selection").as_std_str());
    EXPECT_EQ(select_buttons[2]->text().toStdString(), vn::appfw::translate("meshstudio", "Clear Selection").as_std_str());

    auto* visibility_group = view_tab->findGroup(u8"meshstudio.visibility");
    ASSERT_NE(visibility_group, nullptr);
    EXPECT_EQ(view_tab->groupAt(2), visibility_group);
    EXPECT_EQ(visibility_group->title(), vn::appfw::translate("meshstudio", "Visibility"));
    const auto visibility_buttons = visibility_group->impl<QWidget>()->findChildren<QToolButton*>();
    ASSERT_EQ(visibility_buttons.size(), 3);
    EXPECT_EQ(visibility_buttons[0]->text().toStdString(), vn::appfw::translate("meshstudio", "Hide Selected").as_std_str());
    EXPECT_EQ(visibility_buttons[1]->text().toStdString(), vn::appfw::translate("meshstudio", "Hide Unselected").as_std_str());
    EXPECT_EQ(visibility_buttons[2]->text().toStdString(), vn::appfw::translate("meshstudio", "Show All").as_std_str());

    auto* navigate_group = view_tab->findGroup(u8"meshstudio.navigate");
    ASSERT_NE(navigate_group, nullptr);
    EXPECT_EQ(view_tab->groupAt(3), navigate_group);
    EXPECT_EQ(navigate_group->title(), vn::appfw::translate("meshstudio", "Navigate"));
    const auto navigate_buttons = navigate_group->impl<QWidget>()->findChildren<QToolButton*>();
    ASSERT_EQ(navigate_buttons.size(), 1);
    EXPECT_EQ(navigate_buttons[0]->text().toStdString(), vn::appfw::translate("meshstudio", "Frame Selection").as_std_str());

    const int shell_index = tabIndex(*bar, shell_tab);
    const int edit_index  = tabIndex(*bar, edit_tab);
    const int view_index  = tabIndex(*bar, view_tab);
    ASSERT_GE(shell_index, 0);
    ASSERT_GE(edit_index, 0);
    ASSERT_GE(view_index, 0);
    EXPECT_EQ(edit_index, shell_index + 1) << "document edits belong beside Render";
    EXPECT_EQ(view_index, edit_index + 1) << "the View tab follows the Edit tab";
    EXPECT_EQ(shell_tab->numGroups(), 0) << "the product contributes nothing to the shell's Render page";
}

TEST(MeshStudioRibbonTest, StillAddsTheTabsWhenTheShellHasNoRenderTab)
{
    auto  wnd = std::make_unique<guifw::MainWindow>();
    auto* bar = wnd->ribbonBar();
    ASSERT_NE(bar, nullptr);

    meshstudio::installMeshStudioRibbon(*wnd, vn::appfw::CommandPolicy{});

    EXPECT_NE(bar->findTab(u8"meshstudio.tab.mesh"), nullptr);
    EXPECT_EQ(bar->findTab(u8"meshstudio.tab.select"), nullptr);
    EXPECT_NE(bar->findTab(u8"meshstudio.tab.view"), nullptr);
}

TEST(MeshStudioRibbonTest, TheViewTabOffersBothPanelsAndFollowsAClose)
{
    auto  wnd   = std::make_unique<guifw::MainWindow>();
    auto* docks = wnd->dockPanelManager();
    ASSERT_NE(nullptr, docks);

    auto* structure_dock = docks->createPanel(u8"meshstudio.dock.test.structure", vn::appfw::translate("meshstudio", "Structure"),
                                              new meshstudio::MeshStructurePanel(), guifw::DockAreas::Left);
    ASSERT_NE(nullptr, structure_dock);
    structure_dock->setIcon(guifw::Icon(meshstudio::kStructurePanelIcon));

    auto* info_dock = docks->createPanel(u8"meshstudio.dock.test.info", vn::appfw::translate("meshstudio", "Information"),
                                         new meshstudio::MeshInfoPanel(), guifw::DockAreas::Right);
    ASSERT_NE(nullptr, info_dock);
    info_dock->setIcon(guifw::Icon(meshstudio::kInfoPanelIcon));

    auto* properties_dock = docks->createPanel(u8"meshstudio.dock.test.properties", vn::appfw::translate("meshstudio", "Properties"),
                                               new meshstudio::MeshPropertiesPanel(), guifw::DockAreas::Right);
    ASSERT_NE(nullptr, properties_dock);
    properties_dock->setIcon(guifw::Icon(meshstudio::kPropertiesPanelIcon));

    std::vector<guifw::DockPanel*> panels{ structure_dock, info_dock, properties_dock };
    auto toggles = meshstudio::installMeshStudioRibbon(*wnd, vn::appfw::CommandPolicy{}, panels);
    ASSERT_NE(toggles, nullptr) << "the View tab is the way back to a closed panel";

    auto* bar = wnd->ribbonBar();
    ASSERT_NE(bar, nullptr);
    auto* view_tab = bar->findTab(u8"meshstudio.tab.view");
    ASSERT_NE(view_tab, nullptr);
    auto* group = view_tab->findGroup(u8"meshstudio.panels");
    ASSERT_NE(group, nullptr);
    EXPECT_EQ(group->title(), vn::appfw::translate("meshstudio", "Panels"));
    EXPECT_EQ(view_tab->numGroups(), 5) << "Select, Selection, Visibility, Navigate and Panels";
    EXPECT_EQ(view_tab->groupAt(4), group) << "panel toggles come after the viewport commands";

    ASSERT_EQ(toggles->buttons().size(), 3u);
    EXPECT_EQ(toggles->buttons()[0]->text(), vn::appfw::translate("meshstudio", "Structure"));
    EXPECT_EQ(toggles->buttons()[1]->text(), vn::appfw::translate("meshstudio", "Information"));
    EXPECT_EQ(toggles->buttons()[2]->text(), vn::appfw::translate("meshstudio", "Properties"));
    EXPECT_FALSE(toggles->buttons()[0]->icon().isNull());
    EXPECT_FALSE(toggles->buttons()[1]->icon().isNull());
    EXPECT_FALSE(toggles->buttons()[2]->icon().isNull());
    EXPECT_TRUE(toggles->buttons()[0]->isChecked());
    EXPECT_TRUE(toggles->buttons()[1]->isChecked());
    EXPECT_TRUE(toggles->buttons()[2]->isChecked());

    vn::EventArgs args;
    toggles->buttons()[1]->clicked.trigger(*toggles->buttons()[1], args);
    EXPECT_TRUE(info_dock->isCollapsed());
    EXPECT_FALSE(toggles->buttons()[1]->isChecked());

    toggles->buttons()[1]->clicked.trigger(*toggles->buttons()[1], args);
    EXPECT_FALSE(info_dock->isCollapsed());
    EXPECT_TRUE(toggles->buttons()[1]->isChecked());

    structure_dock->collapse();
    EXPECT_FALSE(toggles->buttons()[0]->isChecked());
    toggles->buttons()[0]->clicked.trigger(*toggles->buttons()[0], args);
    EXPECT_FALSE(structure_dock->isCollapsed());
    EXPECT_TRUE(toggles->buttons()[0]->isChecked());
}

TEST(MeshStudioRibbonTest, EveryPanelPictureResolves)
{
    for (const char8_t* path : { meshstudio::kInfoPanelIcon, meshstudio::kStructurePanelIcon, meshstudio::kPropertiesPanelIcon }) {
        const QIcon icon(QString::fromUtf8(reinterpret_cast<const char*>(path)));
        EXPECT_FALSE(icon.isNull()) << "the panel picture " << reinterpret_cast<const char*>(path)
                                    << " is not in res/res.qrc";
    }
}

TEST(MeshStudioRibbonTest, EveryRibbonButtonCarriesAPicture)
{
    auto wnd = std::make_unique<guifw::MainWindow>();
    meshstudio::installMeshStudioRibbon(*wnd, vn::appfw::CommandPolicy{});
    auto* bar = wnd->ribbonBar();
    ASSERT_NE(bar, nullptr);

    for (const char8_t* id : { u8"meshstudio.tab.mesh", u8"meshstudio.tab.view" }) {
        auto* tab = bar->findTab(id);
        ASSERT_NE(tab, nullptr);
        for (int group_index = 0; group_index < tab->numGroups(); ++group_index) {
            auto* group = tab->groupAt(group_index);
            ASSERT_NE(group, nullptr);
            for (QToolButton* button : group->impl<QWidget>()->findChildren<QToolButton*>()) {
                EXPECT_FALSE(button->icon().isNull())
                  << "'" << button->text().toStdString() << "' in " << tab->title().as_std_str()
                  << " has no icon in res/res.qrc";
            }
        }
    }
}

TEST(MeshStudioRibbonTest, ACommandTheProductHidesGetsNoButtonAndAnEmptyGroupDropsTheTab)
{
    auto  wnd = std::make_unique<guifw::MainWindow>();
    auto* bar = wnd->ribbonBar();
    ASSERT_NE(bar, nullptr);

    // One Refine command hidden: that group still offers its other entry; the other groups are unaffected.
    vn::appfw::CommandPolicy one_hidden;
    one_hidden.hidden = { vn::String(u8"simplify") };
    meshstudio::installMeshStudioRibbon(*wnd, one_hidden);

    auto* edit_tab = bar->findTab(u8"meshstudio.tab.mesh");
    ASSERT_NE(edit_tab, nullptr);
    auto* refine_group = edit_tab->findGroup(u8"meshstudio.refine");
    ASSERT_NE(refine_group, nullptr);
    EXPECT_EQ(refine_group->impl<QWidget>()->findChildren<QToolButton*>().size(), 1);
    EXPECT_NE(edit_tab->findGroup(u8"meshstudio.document"), nullptr) << "the other groups are unaffected";
    EXPECT_NE(edit_tab->findGroup(u8"meshstudio.cleanup"), nullptr);
    EXPECT_NE(edit_tab->findGroup(u8"meshstudio.modify"), nullptr);

    // Every history/document command hidden: that group is not added, and the tab survives on the other groups.
    auto  wnd_doc_hidden = std::make_unique<guifw::MainWindow>();
    auto* bar_doc_hidden = wnd_doc_hidden->ribbonBar();
    ASSERT_NE(bar_doc_hidden, nullptr);

    vn::appfw::CommandPolicy doc_hidden;
    doc_hidden.hidden = { vn::String(u8"undo_edit"), vn::String(u8"redo_edit"), vn::String(u8"reload_document") };
    meshstudio::installMeshStudioRibbon(*wnd_doc_hidden, doc_hidden);

    auto* doc_hidden_tab = bar_doc_hidden->findTab(u8"meshstudio.tab.mesh");
    ASSERT_NE(doc_hidden_tab, nullptr);
    EXPECT_EQ(doc_hidden_tab->numGroups(), 3);
    EXPECT_EQ(doc_hidden_tab->findGroup(u8"meshstudio.document"), nullptr) << "no empty group is added";

    // Every Edit command hidden: the Edit tab disappears, but the View tab remains.
    auto  wnd_edit_hidden = std::make_unique<guifw::MainWindow>();
    auto* bar_edit_hidden = wnd_edit_hidden->ribbonBar();
    ASSERT_NE(bar_edit_hidden, nullptr);

    vn::appfw::CommandPolicy edit_hidden;
    edit_hidden.hidden = { vn::String(u8"simplify"), vn::String(u8"generate_normals"), vn::String(u8"weld_vertices"),
                           vn::String(u8"compact_vertices"), vn::String(u8"flip_normals"), vn::String(u8"delete_triangles"),
                           vn::String(u8"merge"), vn::String(u8"undo_edit"), vn::String(u8"redo_edit"),
                           vn::String(u8"reload_document") };
    meshstudio::installMeshStudioRibbon(*wnd_edit_hidden, edit_hidden);

    EXPECT_EQ(bar_edit_hidden->findTab(u8"meshstudio.tab.mesh"), nullptr) << "a tab left with no group is not added";
    EXPECT_NE(bar_edit_hidden->findTab(u8"meshstudio.tab.view"), nullptr) << "the View tab is independent";

    // Every selection command hidden: the Selection group disappears, but the View tab survives on its other groups.
    auto  wnd_select_hidden = std::make_unique<guifw::MainWindow>();
    auto* bar_select_hidden = wnd_select_hidden->ribbonBar();
    ASSERT_NE(bar_select_hidden, nullptr);

    vn::appfw::CommandPolicy select_hidden;
    select_hidden.hidden = { vn::String(u8"select_all"), vn::String(u8"box_select"), vn::String(u8"click_select"),
                             vn::String(u8"invert_selection"), vn::String(u8"clear_selection") };
    meshstudio::installMeshStudioRibbon(*wnd_select_hidden, select_hidden);

    auto* view_select_hidden = bar_select_hidden->findTab(u8"meshstudio.tab.view");
    ASSERT_NE(bar_select_hidden->findTab(u8"meshstudio.tab.mesh"), nullptr);
    ASSERT_NE(view_select_hidden, nullptr);
    EXPECT_EQ(view_select_hidden->findGroup(u8"meshstudio.selection"), nullptr) << "no empty group is added";
    EXPECT_EQ(view_select_hidden->findGroup(u8"meshstudio.select"), nullptr) << "no empty tool group is added";
    EXPECT_NE(view_select_hidden->findGroup(u8"meshstudio.visibility"), nullptr);
    EXPECT_NE(view_select_hidden->findGroup(u8"meshstudio.navigate"), nullptr);

    // Every command hidden and no panels: no product tab is added.
    auto  wnd_all_hidden = std::make_unique<guifw::MainWindow>();
    auto* bar_all_hidden = wnd_all_hidden->ribbonBar();
    ASSERT_NE(bar_all_hidden, nullptr);

    vn::appfw::CommandPolicy all_hidden;
    all_hidden.hidden = { vn::String(u8"simplify"), vn::String(u8"generate_normals"), vn::String(u8"weld_vertices"),
                          vn::String(u8"compact_vertices"), vn::String(u8"flip_normals"), vn::String(u8"delete_triangles"),
                          vn::String(u8"merge"), vn::String(u8"select_all"), vn::String(u8"box_select"),
                          vn::String(u8"click_select"), vn::String(u8"invert_selection"),
                          vn::String(u8"clear_selection"), vn::String(u8"undo_edit"),
                          vn::String(u8"redo_edit"),
                          vn::String(u8"reload_document"), vn::String(u8"frame_selection"), vn::String(u8"hide_selected"),
                          vn::String(u8"hide_unselected"), vn::String(u8"show_all") };
    meshstudio::installMeshStudioRibbon(*wnd_all_hidden, all_hidden);

    EXPECT_EQ(bar_all_hidden->findTab(u8"meshstudio.tab.mesh"), nullptr);
    EXPECT_EQ(bar_all_hidden->findTab(u8"meshstudio.tab.view"), nullptr) << "a view tab with no group is not added";
}
