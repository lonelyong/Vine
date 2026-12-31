#include "MeshStudioRibbon.hpp"

#include <memory>

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CommandItems.hpp>
#include <vine/appfw/gui/DockPanelToggles.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonBar.hpp>
#include <vine/appfw/gui/RibbonGroup.hpp>
#include <vine/appfw/gui/RibbonTab.hpp>

namespace meshstudio
{

std::unique_ptr<vn::appfw::gui::DockPanelToggles>
installMeshStudioRibbon(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy,
                        std::span<vn::appfw::gui::DockPanel* const> panels)
{
    auto* bar = window.ribbonBar();
    if (bar == nullptr) {
        return nullptr;
    }

    // THE PRODUCT'S POLICY DECIDES THE SURFACE, its own tabs included: a command it hides gets no button, a group
    // left with no entry is not added, and a tab left with no group is not added either. The command name IS the
    // button's identity: its enabled state, tooltip and click all follow the command registration, so a button
    // cannot disagree with the command it names.
    //
    // ONE TAB NAMES ONE SUBJECT: Edit holds only document edits, Select holds the view's working set (selection is
    // view state, never dirty and never in history), and View holds framing, visibility and panel layout. The Edit
    // and Select tabs group by task, not by algorithm: Document anchors the open document's history and reset (a
    // divider keeps reload apart from undo/redo); Modify acts on the current selection (delete triangles, merge
    // nodes); Refine changes the surface (simplify, generate normals); Cleanup removes/repairs defects (weld, compact,
    // flip normals). Every button is a command binding, so policy, enablement and tooltip come from the registry.
    auto* document_group = vn::appfw::gui::buildCommandGroup(
        u8"meshstudio.document",
        vn::appfw::translate("meshstudio", "Document"),
        {
            { vn::appfw::translate("meshstudio", "Undo"), u8":/meshstudio/icons/undo.svg", u8"undo_edit" },
            { vn::appfw::translate("meshstudio", "Redo"), u8":/meshstudio/icons/redo.svg", u8"redo_edit" },
            vn::appfw::gui::divider(),
            { vn::appfw::translate("meshstudio", "Reload"), u8":/meshstudio/icons/reload.svg", u8"reload_document" },
        },
        policy);

    auto* modify_group = vn::appfw::gui::buildCommandGroup(
        u8"meshstudio.modify",
        vn::appfw::translate("meshstudio", "Modify"),
        {
            { vn::appfw::translate("meshstudio", "Delete Triangles"), u8":/meshstudio/icons/delete.svg", u8"delete_triangles" },
            { vn::appfw::translate("meshstudio", "Merge Nodes"), u8":/meshstudio/icons/merge.svg", u8"merge" },
        },
        policy);

    auto* refine_group = vn::appfw::gui::buildCommandGroup(
        u8"meshstudio.refine",
        vn::appfw::translate("meshstudio", "Refine"),
        {
            { vn::appfw::translate("meshstudio", "Simplify"), u8":/meshstudio/icons/simplify.svg", u8"simplify" },
            { vn::appfw::translate("meshstudio", "Generate Normals"), u8":/meshstudio/icons/normals.svg", u8"generate_normals" },
        },
        policy);

    auto* cleanup_group = vn::appfw::gui::buildCommandGroup(
        u8"meshstudio.cleanup",
        vn::appfw::translate("meshstudio", "Cleanup"),
        {
            { vn::appfw::translate("meshstudio", "Weld Vertices"), u8":/meshstudio/icons/weld.svg", u8"weld_vertices" },
            { vn::appfw::translate("meshstudio", "Compact Vertices"), u8":/meshstudio/icons/compact.svg",
              u8"compact_vertices" },
            { vn::appfw::translate("meshstudio", "Flip Normals"), u8":/meshstudio/icons/flip_normals.svg", u8"flip_normals" },
        },
        policy);

    auto edit_tab = std::make_unique<vn::appfw::gui::RibbonTab>();
    edit_tab->setId(u8"meshstudio.tab.mesh");
    edit_tab->setRole(vn::appfw::gui::RibbonTabRole::Tools);
    edit_tab->setTitle(vn::appfw::translate("meshstudio", "Edit"));
    for (auto* group : { document_group, modify_group, refine_group, cleanup_group }) {
        if (group != nullptr) {
            edit_tab->addGroup(group);
        }
    }
    if (edit_tab->numGroups() > 0) {
        bar->addTab(edit_tab.release(), vn::appfw::gui::RibbonPlacement::after(u8"vine.tab.render"));
    }

    // THE SELECT TAB HOLDS THE WORKING SET: selection is view state, so it has its own subject instead of sitting in
    // Edit with the document commands that consume it. It is the place later selection tools (box, grow/shrink) grow.
    auto* select_group = vn::appfw::gui::buildCommandGroup(
        u8"meshstudio.select",
        vn::appfw::translate("meshstudio", "Selection"),
        {
            { vn::appfw::translate("meshstudio", "Select All"), u8":/meshstudio/icons/select_all.svg", u8"select_all" },
            { vn::appfw::translate("meshstudio", "Invert Selection"), u8":/meshstudio/icons/invert_selection.svg",
              u8"invert_selection" },
            { vn::appfw::translate("meshstudio", "Clear Selection"), u8":/meshstudio/icons/clear_selection.svg",
              u8"clear_selection" },
        },
        policy);

    auto select_tab = std::make_unique<vn::appfw::gui::RibbonTab>();
    select_tab->setId(u8"meshstudio.tab.select");
    select_tab->setRole(vn::appfw::gui::RibbonTabRole::Tools);
    select_tab->setTitle(vn::appfw::translate("meshstudio", "Select"));
    if (select_group != nullptr) {
        select_tab->addGroup(select_group);
    }
    if (select_tab->numGroups() > 0) {
        bar->addTab(select_tab.release(), vn::appfw::gui::RibbonPlacement::after(u8"meshstudio.tab.mesh"));
    }

    // THE VIEW TAB SPLITS BY VIEW CONCERN: how the camera frames the selection (Navigate), what geometry the view
    // hides (Visibility), and which panels are open (Panels). Framing and visibility are different jobs, so they are
    // not one mixed group; panels are window arrangement and sit last. A host with no docked panel still gets both
    // view groups; hidden commands drop their buttons.
    auto* navigate_group = vn::appfw::gui::buildCommandGroup(
        u8"meshstudio.navigate",
        vn::appfw::translate("meshstudio", "Navigate"),
        {
            { vn::appfw::translate("meshstudio", "Frame Selection"), u8":/meshstudio/icons/frame.svg", u8"frame_selection" },
        },
        policy);

    auto* visibility_group = vn::appfw::gui::buildCommandGroup(
        u8"meshstudio.visibility",
        vn::appfw::translate("meshstudio", "Visibility"),
        {
            { vn::appfw::translate("meshstudio", "Hide Selected"), u8":/meshstudio/icons/hide.svg", u8"hide_selected" },
            { vn::appfw::translate("meshstudio", "Show All"), u8":/meshstudio/icons/show_all.svg", u8"show_all" },
        },
        policy);

    auto view_tab = std::make_unique<vn::appfw::gui::RibbonTab>();
    view_tab->setId(u8"meshstudio.tab.view");
    view_tab->setRole(vn::appfw::gui::RibbonTabRole::View);
    view_tab->setTitle(vn::appfw::translate("meshstudio", "View"));

    if (navigate_group != nullptr) {
        view_tab->addGroup(navigate_group);
    }
    if (visibility_group != nullptr) {
        view_tab->addGroup(visibility_group);
    }

    std::unique_ptr<vn::appfw::gui::DockPanelToggles> toggles;
    if (!panels.empty()) {
        auto* group = new vn::appfw::gui::RibbonGroup();
        group->setId(u8"meshstudio.panels");
        group->setTitle(vn::appfw::translate("meshstudio", "Panels"));
        toggles = std::make_unique<vn::appfw::gui::DockPanelToggles>(*group, panels);
        if (toggles->buttons().empty()) {
            toggles.reset();
            delete group;
        }
        else {
            view_tab->addGroup(group);
        }
    }
    if (view_tab->numGroups() > 0) {
        bar->addTab(view_tab.release(), vn::appfw::gui::RibbonPlacement::after(u8"meshstudio.tab.select"));
    }
    return toggles;
}

} // namespace meshstudio
