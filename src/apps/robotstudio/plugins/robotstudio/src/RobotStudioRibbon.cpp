#include "RobotStudioRibbon.hpp"

#include <memory>

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CommandItems.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonBar.hpp>
#include <vine/appfw/gui/RibbonGroup.hpp>
#include <vine/appfw/gui/RibbonTab.hpp>

namespace robotstudio
{

void installRobotStudioRibbon(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy)
{
    auto* bar = window.ribbonBar();
    if (bar == nullptr) {
        return;
    }

    auto* document_group = vn::appfw::gui::buildCommandGroup(
        u8"robotstudio.document",
        vn::appfw::translate("robotstudio", "Document"),
        {
            { vn::appfw::translate("robotstudio", "Reload"), u8"", u8"reload_document" },
        },
        policy);

    auto tab = std::make_unique<vn::appfw::gui::RibbonTab>();
    tab->setId(u8"robotstudio.tab.robot");
    tab->setRole(vn::appfw::gui::RibbonTabRole::Tools);
    tab->setTitle(vn::appfw::translate("robotstudio", "Robot"));
    if (document_group != nullptr) {
        tab->addGroup(document_group);
    }
    if (tab->numGroups() == 0) {
        return;
    }

    bar->addTab(tab.release(), vn::appfw::gui::RibbonPlacement::after(u8"vine.tab.view"));
}

} // namespace robotstudio
