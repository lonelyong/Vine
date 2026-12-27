#include "BrepStudioRibbon.hpp"

#include <memory>

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CommandItems.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonBar.hpp>
#include <vine/appfw/gui/RibbonGroup.hpp>
#include <vine/appfw/gui/RibbonTab.hpp>

namespace brepstudio
{

void installBrepStudioRibbon(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy)
{
    auto* bar = window.ribbonBar();
    if (bar == nullptr) {
        return;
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
    tab->setTitle(vn::appfw::translate("brepstudio", "B-Rep"));
    if (document_group != nullptr) {
        tab->addGroup(document_group);
    }
    if (edit_group != nullptr) {
        tab->addGroup(edit_group);
    }
    if (tab->numGroups() == 0) {
        return;
    }
    bar->addTab(tab.release(), vn::appfw::gui::RibbonPlacement::after(u8"vine.tab.render"));
}

} // namespace brepstudio
