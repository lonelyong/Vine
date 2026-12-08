#include "RobotStudioRibbon.hpp"

#include <memory>
#include <span>

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CommandItems.hpp>
#include <vine/appfw/gui/DockPanel.hpp>
#include <vine/appfw/gui/DockPanelToggles.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonBar.hpp>
#include <vine/appfw/gui/RibbonGroup.hpp>
#include <vine/appfw/gui/RibbonTab.hpp>

namespace robotstudio
{

std::unique_ptr<vn::appfw::gui::DockPanelToggles>
installRobotStudioRibbon(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy,
                         std::span<vn::appfw::gui::DockPanel* const> panels)
{
    auto* bar = window.ribbonBar();
    if (bar == nullptr) {
        return nullptr;
    }

    // THE RIBBON IS THE EDITING SURFACE. Creating a document and writing it to a file are file-like decisions, so
    // they live in the Backstage where opening one does (`3.20`): this tab holds the edits of a document that is
    // already open - reload it from its source, grow its chain - plus the way back to every panel (`2.26`).
    auto* document_group = vn::appfw::gui::buildCommandGroup(
        u8"robotstudio.document",
        vn::appfw::translate("robotstudio", "Document"),
        {
            { vn::appfw::translate("robotstudio", "Reload"), u8":/robotstudio/icons/reload.svg", u8"reload_document" },
        },
        policy);

    // The builder's own actions: binding a name opens the declared parameter form or acts on the selection, so the
    // ribbon carries no field and no edit logic of its own (C8).

    // CREATION HAS NO ROW TO CLICK: `add_link` grows the definition the open document states, so it sits here with the
    // two imports - while the verbs that NAME an existing link (remove, rename, re-parent, the joint's values) stay on
    // the row's own surfaces (`2.40`).
    auto* link_group = vn::appfw::gui::buildCommandGroup(
        u8"robotstudio.link",
        vn::appfw::translate("robotstudio", "Link"),
        {
            { vn::appfw::translate("robotstudio", "Add link"), u8":/robotstudio/icons/add_link.svg", u8"add_link" },
        },
        policy);

    // The scene's two imports: importing into an ALREADY OPEN document is an edit of it, so these are ribbon entries and
    // not Backstage pages (`2.32`) - a device and a rigid object are the two things a workcell is assembled from
    // (`2.38`). The buttons open the declarations' own forms, so the panel carries no field of its own (`C8`).
    auto* object_group = vn::appfw::gui::buildCommandGroup(
        u8"robotstudio.object",
        vn::appfw::translate("robotstudio", "Object"),
        {
            { vn::appfw::translate("robotstudio", "Import device"), u8":/robotstudio/icons/import_device.svg",
              u8"add_device" },
            { vn::appfw::translate("robotstudio", "Import rigid object"), u8":/robotstudio/icons/import_object.svg",
              u8"add_rigid_object" },
        },
        policy);

    // ONE GROUP NAMES ONE SUBJECT, SO A GROUP THE OPEN DOCUMENT CANNOT USE IS NOT SHOWN (`2.41`): the link verbs act on
    // a device definition and the two imports on a workcell, and the document's type cannot change while that document
    // is open. The framework therefore hides an entry whose refusal the open document cannot outlive (never one a click
    // can remove), and a group's title band leaves with its last shown entry. `Document` binds `reload_document`, which
    // serves both types, so it keeps the default policy: with no document open it stays and is disabled with the
    // reason (`R9`).
    for (auto* group : { link_group, object_group }) {
        if (group != nullptr) {
            group->setRefusalPolicy(vn::appfw::CommandRefusalPolicy::Hide);
        }
    }

    // THE EDITING TAB: what can be done to an open document, and nothing else. Which docks are open is the window's
    // arrangement rather than an edit, so the toggles get a page of their own below (`2.32`, `2.39`).
    //
    // THE TITLE NAMES THE SUBJECT, NOT THE PRODUCT (`G12`): the tab edits a device definition or a workcell, and "Robot"
    // names the application - the window's title already says it - so the page reads "Edit", the word MeshStudio's
    // editing page uses for the same subject (`G6`).
    auto tab = std::make_unique<vn::appfw::gui::RibbonTab>();
    tab->setId(u8"robotstudio.tab.edit");
    tab->setRole(vn::appfw::gui::RibbonTabRole::Tools);
    tab->setTitle(vn::appfw::translate("robotstudio", "Edit"));
    if (document_group != nullptr) {
        tab->addGroup(document_group);
    }
    if (link_group != nullptr) {
        tab->addGroup(link_group);
    }
    if (object_group != nullptr) {
        tab->addGroup(object_group);
    }
    if (tab->numGroups() > 0) {
        bar->addTab(tab.release(), vn::appfw::gui::RibbonPlacement::after(u8"vine.tab.render"));
    }

    // THE WINDOW'S OWN PAGE IS THE PRODUCT'S: the shell's page of that name holds the render pipeline and the shading
    // modes, so the toggles get a page of their own, after the editing tab. Every product panel starts collapsed
    // (`2.26`), so this page is the one place a panel is asked for.
    std::unique_ptr<vn::appfw::gui::DockPanelToggles> toggles;
    if (!panels.empty()) {
        auto* panels_group = new vn::appfw::gui::RibbonGroup();
        panels_group->setId(u8"robotstudio.panels");
        panels_group->setTitle(vn::appfw::translate("robotstudio", "Panels"));
        toggles = std::make_unique<vn::appfw::gui::DockPanelToggles>(*panels_group, panels);

        auto view_tab = std::make_unique<vn::appfw::gui::RibbonTab>();
        view_tab->setId(u8"robotstudio.tab.view");
        view_tab->setRole(vn::appfw::gui::RibbonTabRole::View);
        view_tab->setTitle(vn::appfw::translate("robotstudio", "View"));
        view_tab->addGroup(panels_group);
        // A missing editing tab falls back to the end of the bar's non-terminal block, so one call covers both cases.
        bar->addTab(view_tab.release(), vn::appfw::gui::RibbonPlacement::after(u8"robotstudio.tab.edit"));
    }

    return toggles;
}

} // namespace robotstudio
