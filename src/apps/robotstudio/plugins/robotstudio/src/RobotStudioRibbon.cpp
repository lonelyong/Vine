#include "RobotStudioRibbon.hpp"

#include <memory>
#include <span>

#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CommandItems.hpp>
#include <vine/appfw/gui/DockPanel.hpp>
#include <vine/appfw/gui/DockPanelToggles.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonAction.hpp>
#include <vine/appfw/gui/RibbonBar.hpp>
#include <vine/appfw/gui/RibbonButton.hpp>
#include <vine/appfw/gui/RibbonGroup.hpp>
#include <vine/appfw/gui/RibbonTab.hpp>
#include <robotstudio/kit/DeviceKinds.hpp>

#include "commands/CreateDocumentSupport.hpp"

namespace robotstudio
{

namespace
{

/**
 * @brief Builds the New menu: one entry per buildable device kind, and one for an empty scene.
 *
 * @details
 * - THE ENTRIES COME FROM THE CATALOGUE (`kit::deviceKinds()`), so a kind the product can build is one row in the
 *   kit and one entry here, with nothing else to edit (`G9`). The kit carries no UI text, so the title and the
 *   kind id each row sends are read from one switch (`detail::deviceKindTitle`).
 * - AN ENTRY IS ONE CALL: it binds `create_device` together with the kind it means, so a click creates that kind
 *   without a form. The same command still opens its declared form when it is invoked from the palette.
 * - The entry obeys the command policy exactly like a generated group: a hidden command contributes no entry, and a
 *   group with no entry is not returned (`2.8`).
 *
 * @param policy Product command policy.
 * @return The group, or nullptr when neither creation command is shown.
 */
vn::appfw::gui::RibbonGroup* buildNewGroup(const vn::appfw::CommandPolicy& policy)
{
    const bool shows_device = policy.isShown(u8"create_device");
    const bool shows_scene  = policy.isShown(u8"create_scene");
    if (!shows_device && !shows_scene) {
        return nullptr;
    }

    auto* group = new vn::appfw::gui::RibbonGroup();
    group->setId(u8"robotstudio.new");
    group->setTitle(vn::appfw::translate("robotstudio", "New"));

    auto* button = new vn::appfw::gui::RibbonButton();
    button->setText(vn::appfw::translate("robotstudio", "New"));
    button->setButtonSize(vn::appfw::gui::RibbonItemSize::Large);

    if (shows_device) {
        for (const robotstudio::kit::DeviceKindInfo& row : robotstudio::kit::deviceKinds()) {
            const vn::String title = detail::deviceKindTitle(row.id);
            if (title.empty()) {
                continue; // a row this surface has no words for is not offered; a test keeps that from happening
            }
            auto* item = new vn::appfw::gui::RibbonAction();
            item->setText(title);
            item->setCommand(u8"create_device",
                             vn::appfw::CommandArguments::fromValues(
                               { { vn::String(u8"kind"), vn::appfw::CommandValue(row.id) } }));
            button->addDropDownItem(item);
        }
    }
    if (shows_device && shows_scene) {
        button->addSeparator();
    }
    if (shows_scene) {
        auto* item = new vn::appfw::gui::RibbonAction();
        item->setText(vn::appfw::translate("robotstudio", "New Scene"));
        item->setCommand(u8"create_scene");
        button->addDropDownItem(item);
    }

    group->addButton(button);
    return group;
}

} // namespace

std::unique_ptr<vn::appfw::gui::DockPanelToggles>
installRobotStudioRibbon(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy,
                         std::span<vn::appfw::gui::DockPanel* const> panels)
{
    auto* bar = window.ribbonBar();
    if (bar == nullptr) {
        return nullptr;
    }

    auto* document_group = vn::appfw::gui::buildCommandGroup(
        u8"robotstudio.document",
        vn::appfw::translate("robotstudio", "Document"),
        {
            { vn::appfw::translate("robotstudio", "Save"), u8"", u8"save_document" },
            { vn::appfw::translate("robotstudio", "Save as…"), u8"", u8"save_document_as" },
            vn::appfw::gui::divider(),
            { vn::appfw::translate("robotstudio", "Reload"), u8"", u8"reload_document" },
        },
        policy);

    // The builder's own actions: binding a name opens the declared parameter form or acts on the selection, so the
    // ribbon carries no field and no edit logic of its own (C8).
    auto* link_group = vn::appfw::gui::buildCommandGroup(
        u8"robotstudio.link",
        vn::appfw::translate("robotstudio", "Link"),
        {
            { vn::appfw::translate("robotstudio", "Add link"), u8"", u8"add_link" },
            { vn::appfw::translate("robotstudio", "Remove link"), u8"", u8"remove_link" },
        },
        policy);

    // THE PANELS GROUP IS THE WAY BACK FROM HIDDEN: every product panel starts collapsed (2.26), so the one surface that
    // shows a panel has to name every panel the product docks.
    std::unique_ptr<vn::appfw::gui::DockPanelToggles> toggles;
    vn::appfw::gui::RibbonGroup*                     panels_group = nullptr;
    if (!panels.empty()) {
        panels_group = new vn::appfw::gui::RibbonGroup();
        panels_group->setId(u8"robotstudio.panels");
        panels_group->setTitle(vn::appfw::translate("robotstudio", "Panels"));
        toggles = std::make_unique<vn::appfw::gui::DockPanelToggles>(*panels_group, panels);
    }

    auto tab = std::make_unique<vn::appfw::gui::RibbonTab>();
    tab->setId(u8"robotstudio.tab.robot");
    tab->setRole(vn::appfw::gui::RibbonTabRole::Tools);
    tab->setTitle(vn::appfw::translate("robotstudio", "Robot"));
    if (auto* new_group = buildNewGroup(policy); new_group != nullptr) {
        tab->addGroup(new_group);
    }
    if (document_group != nullptr) {
        tab->addGroup(document_group);
    }
    if (link_group != nullptr) {
        tab->addGroup(link_group);
    }
    if (panels_group != nullptr) {
        tab->addGroup(panels_group);
    }
    if (tab->numGroups() == 0) {
        return nullptr;
    }

    bar->addTab(tab.release(), vn::appfw::gui::RibbonPlacement::after(u8"vine.tab.view"));

    return toggles;
}

} // namespace robotstudio
