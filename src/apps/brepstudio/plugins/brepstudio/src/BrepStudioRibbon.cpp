#include "BrepStudioRibbon.hpp"

#include <memory>

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CommandItems.hpp>
#include <vine/appfw/gui/DockPanelToggles.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonBar.hpp>
#include <vine/appfw/gui/RibbonGroup.hpp>
#include <vine/appfw/gui/RibbonTab.hpp>

namespace brepstudio
{

std::unique_ptr<vn::appfw::gui::DockPanelToggles>
installBrepStudioRibbon(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy,
                        std::span<vn::appfw::gui::DockPanel* const> panels)
{
    auto* bar = window.ribbonBar();
    if (bar == nullptr) {
        return nullptr;
    }

    auto* document_group = vn::appfw::gui::buildCommandGroup(
      u8"brepstudio.document", vn::appfw::translate("brepstudio", "Document"),
      {
        { vn::appfw::translate("brepstudio", "Reload"), u8":/brepstudio/icons/reload.svg", u8"reload_document" },
        { vn::appfw::translate("brepstudio", "Undo"), u8":/brepstudio/icons/undo.svg", u8"undo_edit" },
        { vn::appfw::translate("brepstudio", "Redo"), u8":/brepstudio/icons/redo.svg", u8"redo_edit" },
      },
      policy);

    auto* edit_group = vn::appfw::gui::buildCommandGroup(
      u8"brepstudio.edit", vn::appfw::translate("brepstudio", "B-Rep"),
      {
        { vn::appfw::translate("brepstudio", "Delete Face"), u8":/brepstudio/icons/delete.svg", u8"delete_face" },
        { vn::appfw::translate("brepstudio", "Modify Face"), u8":/brepstudio/icons/modify.svg", u8"modify_face" },
        { vn::appfw::translate("brepstudio", "Frame"), u8":/brepstudio/icons/frame.svg", u8"frame_selection" },
      },
      policy);

    auto tab = std::make_unique<vn::appfw::gui::RibbonTab>();
    tab->setId(u8"brepstudio.tab.brep");
    tab->setRole(vn::appfw::gui::RibbonTabRole::Tools);
    tab->setTitle(vn::appfw::translate("brepstudio", "Edit"));
    if (document_group != nullptr) {
        tab->addGroup(document_group);
    }
    if (edit_group != nullptr) {
        tab->addGroup(edit_group);
    }
    if (tab->numGroups() > 0) {
        bar->addTab(tab.release(), vn::appfw::gui::RibbonPlacement::after(u8"vine.tab.render"));
    }

    if (panels.empty()) {
        return nullptr;
    }

    // THE WINDOW'S OWN PAGE IS THE PRODUCT'S: the shell's Render page carries the render pipeline and shading switches,
    // so the panel toggles get a page of their own. Every BrepStudio panel shows the current B-rep document, so one
    // Document group names the subject; closing a panel hides it and its toggle is the way back.
    auto view_tab = std::make_unique<vn::appfw::gui::RibbonTab>();
    view_tab->setId(u8"brepstudio.tab.view");
    view_tab->setRole(vn::appfw::gui::RibbonTabRole::View);
    view_tab->setTitle(vn::appfw::translate("brepstudio", "View"));

    auto* group = new vn::appfw::gui::RibbonGroup();
    group->setId(u8"brepstudio.panels.document");
    group->setTitle(vn::appfw::translate("brepstudio", "Document"));
    auto toggles = std::make_unique<vn::appfw::gui::DockPanelToggles>(*group, panels);
    if (toggles->buttons().empty()) {
        delete group; // every panel failed to dock: a band with no button is not added
        return nullptr;
    }
    view_tab->addGroup(group);
    // A missing Edit tab falls back to the end of the bar's non-terminal block, so one call covers both cases.
    bar->addTab(view_tab.release(), vn::appfw::gui::RibbonPlacement::after(u8"brepstudio.tab.brep"));
    return toggles;
}

} // namespace brepstudio
