#include "MeshStudioRibbon.hpp"

#include <memory>

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CommandItems.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonBar.hpp>
#include <vine/appfw/gui/RibbonTab.hpp>

namespace meshstudio
{

void installMeshStudioRibbon(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy)
{
    auto* bar = window.ribbonBar();
    if (bar == nullptr) {
        return;
    }

    // THE PRODUCT'S POLICY DECIDES THE SURFACE, its own tab included: a command it hides gets no button, a group
    // left with no entry is not added, and a tab left with no group is not added either. The command name IS the
    // button's identity: its enabled state, tooltip and click all follow the command registration, so a button
    // cannot disagree with the command it names.
    auto* mesh_group = vn::appfw::gui::buildCommandGroup(
        u8"meshstudio.mesh",
        vn::appfw::translate("meshstudio", "Mesh"),
        {
            { vn::appfw::translate("meshstudio", "Simplify"), u8":/meshstudio/icons/simplify.svg", u8"simplify" },
            { vn::appfw::translate("meshstudio", "Normals"), u8":/meshstudio/icons/normals.svg", u8"generate_normals" },
            { vn::appfw::translate("meshstudio", "Delete"), u8":/meshstudio/icons/delete.svg", u8"delete_triangles" },
            { vn::appfw::translate("meshstudio", "Merge"), u8":/meshstudio/icons/merge.svg", u8"merge" },
            { vn::appfw::translate("meshstudio", "Frame"), u8":/meshstudio/icons/frame.svg", u8"frame_selection" },
        },
        policy);

    // A SECOND GROUP, because `Mesh` names mesh algorithms and this entry is not one: reload re-reads the file this
    // document came from, so it belongs to the document being edited rather than to a processing step
    // (`meshstudio-reload.md` 2.6). It sits LAST so the destructive entry is not adjacent to the editing buttons.
    auto* document_group = vn::appfw::gui::buildCommandGroup(
        u8"meshstudio.document",
        vn::appfw::translate("meshstudio", "Document"),
        {
            { vn::appfw::translate("meshstudio", "Reload from source"), u8":/meshstudio/icons/reload.svg",
              u8"reload_document" },
        },
        policy);

    auto tab = std::make_unique<vn::appfw::gui::RibbonTab>();
    tab->setId(u8"meshstudio.tab.mesh");
    tab->setRole(vn::appfw::gui::RibbonTabRole::Tools);
    tab->setTitle(vn::appfw::translate("meshstudio", "Edit"));
    if (mesh_group != nullptr) {
        tab->addGroup(mesh_group);
    }
    if (document_group != nullptr) {
        tab->addGroup(document_group);
    }
    if (tab->numGroups() == 0) {
        return;
    }

    // Content work belongs beside the shell's Render tab, before plugin management and help. A missing anchor
    // (a shell that built no Render tab) falls back to the end of the non-terminal block, which is still correct.
    bar->addTab(tab.release(), vn::appfw::gui::RibbonPlacement::after(u8"vine.tab.view"));
}

} // namespace meshstudio
