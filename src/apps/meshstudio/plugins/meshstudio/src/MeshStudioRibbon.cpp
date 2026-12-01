#include "MeshStudioRibbon.hpp"

#include <vine/String.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/Icon.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonBar.hpp>
#include <vine/appfw/gui/RibbonButton.hpp>
#include <vine/appfw/gui/RibbonGroup.hpp>
#include <vine/appfw/gui/RibbonTab.hpp>

namespace vn::meshstudio
{

namespace
{

/**
 * @brief Adds one large command button to a ribbon group.
 *
 * @details
 * - The command name IS the button's identity: its enabled state, tooltip and click all follow the command
 *   registration, so a button cannot disagree with the command it names.
 *
 * @param group   Group that receives the button.
 * @param text    Button label (already translated).
 * @param icon    Icon resource path.
 * @param command Registered command name.
 */
void addCommandButton(vn::appfw::gui::RibbonGroup& group, const vn::String& text, const char8_t* icon, const char8_t* command)
{
    auto* button = new vn::appfw::gui::RibbonButton();
    button->setText(text);
    button->setIcon(vn::appfw::gui::Icon(vn::String(icon)));
    button->setButtonSize(vn::appfw::gui::RibbonItemSize::Large);
    button->setCommand(vn::String(command));
    group.addButton(button);
}

} // namespace

void installMeshStudioRibbon(vn::appfw::gui::MainWindow& window)
{
    auto* bar = window.ribbonBar();
    if (bar == nullptr) {
        return;
    }

    auto* tab = new vn::appfw::gui::RibbonTab();
    tab->setId(u8"meshstudio.tab.mesh");
    tab->setRole(vn::appfw::gui::RibbonTabRole::Tools);
    tab->setTitle(vn::appfw::translate("meshstudio", "Mesh"));

    auto* model_group = new vn::appfw::gui::RibbonGroup();
    model_group->setId(u8"meshstudio.model");
    model_group->setTitle(vn::appfw::translate("meshstudio", "Model"));
    tab->addGroup(model_group);

    auto* mesh_group = new vn::appfw::gui::RibbonGroup();
    mesh_group->setId(u8"meshstudio.mesh");
    mesh_group->setTitle(vn::appfw::translate("meshstudio", "Mesh"));
    tab->addGroup(mesh_group);

    addCommandButton(*model_group, vn::appfw::translate("meshstudio", "Open"), u8":/meshstudio/icons/open.svg", u8"open_mesh_file");
    addCommandButton(*model_group, vn::appfw::translate("meshstudio", "Export"), u8":/meshstudio/icons/export.svg", u8"export");
    addCommandButton(*mesh_group, vn::appfw::translate("meshstudio", "Simplify"), u8":/meshstudio/icons/simplify.svg", u8"simplify");
    addCommandButton(*mesh_group, vn::appfw::translate("meshstudio", "Normals"), u8":/meshstudio/icons/normals.svg", u8"generate_normals");
    addCommandButton(*mesh_group, vn::appfw::translate("meshstudio", "Frame"), u8":/meshstudio/icons/frame.svg", u8"frame_selection");

    // Content work belongs beside the shell's View tab, before plugin management and help. A missing anchor
    // (a shell that built no View tab) falls back to the end of the non-terminal block, which is still correct.
    bar->addTab(tab, vn::appfw::gui::RibbonPlacement::after(u8"vine.tab.view"));
}

} // namespace vn::meshstudio
