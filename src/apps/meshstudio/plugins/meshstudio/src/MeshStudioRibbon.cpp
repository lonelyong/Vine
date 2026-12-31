#include "MeshStudioRibbon.hpp"

#include <memory>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CentralDocumentHost.hpp>
#include <vine/appfw/gui/CommandItems.hpp>
#include <vine/appfw/gui/DockPanelToggles.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonBar.hpp>
#include <vine/appfw/gui/RibbonGroup.hpp>
#include <vine/appfw/gui/RibbonTab.hpp>

#include "MeshRenderView.hpp"
#include "MeshSelectionTool.hpp"

namespace meshstudio
{

namespace
{

/**
 * @brief The current mesh view whose selection tool the checkable tool entries mirror, or nullptr.
 *
 * @details
 * - The window adopts the central host only when the first document is shown; until then the application's host is
 *   the one that will hold the views. Either way the provider is asked when the binding refreshes, so a tool switch
 *   from any source (command, status bar, view API) re-reads the view's own tool instead of a cached copy.
 *
 * @param window Host window whose ribbon carries the entries; borrowed.
 * @return The current mesh view, or nullptr when no mesh view is current.
 */
MeshRenderView* currentMeshView(const vn::appfw::gui::MainWindow& window)
{
    auto* host = window.centralDocumentHost();
    if (host == nullptr) {
        if (auto* app = dynamic_cast<vn::appfw::gui::GuiApplication*>(vn::appfw::Application::current()); app != nullptr) {
            host = app->centralDocumentHost();
        }
    }
    return host != nullptr ? dynamic_cast<MeshRenderView*>(host->currentView()) : nullptr;
}

} // namespace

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
    // ONE TAB NAMES ONE SUBJECT, AND THE SUBJECT IS THE STATE OWNER: Edit holds only document edits (dirty and
    // history), View holds only view state (selection, visibility, framing and panel layout - never dirty, never in
    // history). The Edit tab groups by task, not by algorithm: Document anchors the open document's history and reset
    // (a divider keeps reload apart from undo/redo); Modify acts on the current selection (delete triangles, merge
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

    // THE VIEW TAB HOLDS EVERY VIEW STATE, ONE TAB FOR ONE STATE OWNER: what a left press does (the selection tool),
    // the working set (selection commands), what geometry is hidden (visibility), how the camera frames the selection
    // (navigate) and which panels are open (panels) are all view state - never dirty, never in history. The tool group
    // leads because it is the mode everything else works in: Select (click) and Box Select are the two checkable,
    // mutually exclusive tools, each with its checked state read from the current view's SelectionTool. The Selection
    // group holds the set commands that act on the selection now. The hidden-selection helpers in the Visibility group
    // name the two sides of the same working-set action so "select, then hide" never changes tabs.
    auto* select_tool_group = vn::appfw::gui::buildCommandGroup(
        u8"meshstudio.select",
        vn::appfw::translate("meshstudio", "Select"),
        {
            { vn::appfw::translate("meshstudio", "Click"), u8":/meshstudio/icons/click_select.svg", u8"click_select",
              [&window] {
                  auto* view = currentMeshView(window);
                  return view != nullptr && view->selectionTool() == SelectionTool::Click;
              } },
            { vn::appfw::translate("meshstudio", "Box Select"), u8":/meshstudio/icons/box_select.svg", u8"box_select",
              [&window] {
                  auto* view = currentMeshView(window);
                  return view != nullptr && view->selectionTool() == SelectionTool::Box;
              } },
        },
        policy);

    auto* selection_group = vn::appfw::gui::buildCommandGroup(
        u8"meshstudio.selection",
        vn::appfw::translate("meshstudio", "Selection"),
        {
            { vn::appfw::translate("meshstudio", "Select All"), u8":/meshstudio/icons/select_all.svg", u8"select_all" },
            { vn::appfw::translate("meshstudio", "Invert Selection"), u8":/meshstudio/icons/invert_selection.svg",
              u8"invert_selection" },
            { vn::appfw::translate("meshstudio", "Clear Selection"), u8":/meshstudio/icons/clear_selection.svg",
              u8"clear_selection" },
        },
        policy);

    auto* visibility_group = vn::appfw::gui::buildCommandGroup(
        u8"meshstudio.visibility",
        vn::appfw::translate("meshstudio", "Visibility"),
        {
            { vn::appfw::translate("meshstudio", "Hide Selected"), u8":/meshstudio/icons/hide.svg", u8"hide_selected" },
            { vn::appfw::translate("meshstudio", "Hide Unselected"), u8":/meshstudio/icons/isolate.svg",
              u8"hide_unselected" },
            { vn::appfw::translate("meshstudio", "Show All"), u8":/meshstudio/icons/show_all.svg", u8"show_all" },
        },
        policy);

    auto* navigate_group = vn::appfw::gui::buildCommandGroup(
        u8"meshstudio.navigate",
        vn::appfw::translate("meshstudio", "Navigate"),
        {
            { vn::appfw::translate("meshstudio", "Frame Selection"), u8":/meshstudio/icons/frame.svg", u8"frame_selection" },
        },
        policy);

    auto view_tab = std::make_unique<vn::appfw::gui::RibbonTab>();
    view_tab->setId(u8"meshstudio.tab.view");
    view_tab->setRole(vn::appfw::gui::RibbonTabRole::View);
    view_tab->setTitle(vn::appfw::translate("meshstudio", "View"));

    for (auto* group : { select_tool_group, selection_group, visibility_group, navigate_group }) {
        if (group != nullptr) {
            view_tab->addGroup(group);
        }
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
        bar->addTab(view_tab.release(), vn::appfw::gui::RibbonPlacement::after(u8"meshstudio.tab.mesh"));
    }
    return toggles;
}

} // namespace meshstudio
