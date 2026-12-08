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
    auto* link_group = vn::appfw::gui::buildCommandGroup(
        u8"robotstudio.link",
        vn::appfw::translate("robotstudio", "Link"),
        {
            { vn::appfw::translate("robotstudio", "Add link"), u8":/robotstudio/icons/add_link.svg", u8"add_link" },
            { vn::appfw::translate("robotstudio", "Remove link"), u8":/robotstudio/icons/remove_link.svg",
              u8"remove_link" },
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

    // THE PANELS GROUP IS THE WAY BACK FROM HIDDEN: every product panel starts collapsed (2.26), so one surface has to
    // name every panel the product docks. That surface is the shell's View page and not this tab: what a toggle answers
    // is what you SEE, which is the page's subject (Pipeline / Features / Navigation), while this tab edits the open
    // document (2.32, 2.39). `addGroup()` falls back to the end of the page when the anchor group is absent, so a host
    // with fewer display groups needs no branch here.
    std::unique_ptr<vn::appfw::gui::DockPanelToggles> toggles;
    if (!panels.empty()) {
        auto* panels_group = new vn::appfw::gui::RibbonGroup();
        panels_group->setId(u8"robotstudio.panels");
        panels_group->setTitle(vn::appfw::translate("robotstudio", "Panels"));
        toggles = std::make_unique<vn::appfw::gui::DockPanelToggles>(*panels_group, panels);

        if (vn::appfw::gui::RibbonTab* const view_page = bar->findTab(u8"vine.tab.view"); view_page != nullptr) {
            view_page->addGroup(panels_group, vn::appfw::gui::RibbonPlacement::after(u8"view.features"));
        }
        else {
            // A host that built no display page still owes the user one place to ask for a panel, so the product states
            // that page itself - and in that configuration it is the window's only View page.
            auto view_tab = std::make_unique<vn::appfw::gui::RibbonTab>();
            view_tab->setId(u8"robotstudio.tab.view");
            view_tab->setRole(vn::appfw::gui::RibbonTabRole::View);
            view_tab->setTitle(vn::appfw::translate("robotstudio", "View"));
            view_tab->addGroup(panels_group);
            bar->addTab(view_tab.release());
        }
    }

    auto tab = std::make_unique<vn::appfw::gui::RibbonTab>();
    tab->setId(u8"robotstudio.tab.robot");
    tab->setRole(vn::appfw::gui::RibbonTabRole::Tools);
    tab->setTitle(vn::appfw::translate("robotstudio", "Robot"));
    if (document_group != nullptr) {
        tab->addGroup(document_group);
    }
    if (link_group != nullptr) {
        tab->addGroup(link_group);
    }
    if (object_group != nullptr) {
        tab->addGroup(object_group);
    }
    if (tab->numGroups() == 0) {
        // Nothing left to edit; the View page may still carry the toggles, so the caller keeps them.
        return toggles;
    }

    bar->addTab(tab.release(), vn::appfw::gui::RibbonPlacement::after(u8"vine.tab.view"));

    return toggles;
}

} // namespace robotstudio
