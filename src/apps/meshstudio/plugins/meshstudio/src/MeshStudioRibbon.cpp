#include "MeshStudioRibbon.hpp"

#include <memory>

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CommandItems.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonBar.hpp>
#include <vine/appfw/gui/RibbonGroup.hpp>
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
    //
    // The tab is ordered by what its groups name: `Document` first, because reload is the way back out of an edit
    // whose result is not wanted, and `Mesh` after it, because `Mesh` names mesh algorithms and reload is not one
    // (`meshstudio-reload.md` 2.6).
    auto* document_group = vn::appfw::gui::buildCommandGroup(
        u8"meshstudio.document",
        vn::appfw::translate("meshstudio", "Document"),
        {
            { vn::appfw::translate("meshstudio", "Reload"), u8":/meshstudio/icons/reload.svg", u8"reload_document" },
        },
        policy);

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

    // THIS TAB IS EDITING ONLY. A camera metaphor is not an edit and not this product's: the shell states it as an
    // application preference (`CameraManipulator::preferredMode()`, app_shell's `Navigation` group), so a second
    // product with a 3D area gets the same statement instead of a copy of this one.

    auto tab = std::make_unique<vn::appfw::gui::RibbonTab>();
    tab->setId(u8"meshstudio.tab.mesh");
    tab->setRole(vn::appfw::gui::RibbonTabRole::Tools);
    tab->setTitle(vn::appfw::translate("meshstudio", "Edit"));
    if (document_group != nullptr) {
        tab->addGroup(document_group);
    }
    if (mesh_group != nullptr) {
        tab->addGroup(mesh_group);
    }
    if (tab->numGroups() == 0) {
        return;
    }

    // Content work belongs beside the shell's render page, before plugin management and help. A missing anchor
    // (a shell that built no render page) falls back to the end of the non-terminal block, which is still correct.
    bar->addTab(tab.release(), vn::appfw::gui::RibbonPlacement::after(u8"vine.tab.render"));
}

} // namespace meshstudio
