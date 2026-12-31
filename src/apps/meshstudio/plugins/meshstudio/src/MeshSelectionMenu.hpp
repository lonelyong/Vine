#pragma once

#include <array>

#include <vine/String.hpp>
#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/Menu.hpp>
#include <vine/appfw/gui/RibbonAction.hpp>

namespace meshstudio
{

/**
 * @brief One selection-scoped menu command: the command policy key and its icon.
 *
 * @details
 * - The order is the display order; the labels stay as translate() literals in
 *   `populateMeshSelectionMenu()` so the translation tool extracts them.
 */
struct MeshSelectionMenuCommand {
    const char8_t* command;
    const char8_t* icon;
};

/// The four selection commands; each command string and icon has one home here.
inline constexpr MeshSelectionMenuCommand kFrameSelectionMenuCommand{ u8"frame_selection",
                                                                      u8":/meshstudio/icons/frame.svg" };
inline constexpr MeshSelectionMenuCommand kHideSelectedMenuCommand{ u8"hide_selected",
                                                                    u8":/meshstudio/icons/hide.svg" };
inline constexpr MeshSelectionMenuCommand kHideUnselectedMenuCommand{ u8"hide_unselected",
                                                                       u8":/meshstudio/icons/isolate.svg" };
inline constexpr MeshSelectionMenuCommand kShowAllMenuCommand{ u8"show_all", u8":/meshstudio/icons/show_all.svg" };

/// Selection-scoped commands in display order; the one list both the policy query and the menu builder read.
inline constexpr std::array<MeshSelectionMenuCommand, 4> kMeshSelectionMenuCommands = {
    kFrameSelectionMenuCommand, kHideSelectedMenuCommand, kHideUnselectedMenuCommand, kShowAllMenuCommand };

/**
 * @brief Reports whether the product command policy leaves any selection command in the menu.
 *
 * @param policy Product command policy; borrowed.
 * @return true when at least one selection command is shown.
 */
inline bool hasMeshSelectionMenuCommands(const vn::appfw::CommandPolicy& policy)
{
    for (const MeshSelectionMenuCommand& entry : kMeshSelectionMenuCommands) {
        if (policy.isShown(vn::String(entry.command))) {
            return true;
        }
    }
    return false;
}

/**
 * @brief Populates @p menu with the selection-scoped entries shared by the 3D viewport and the Structure panel.
 *
 * @details
 * - ONE MENU VOCABULARY FOR THE SELECTION: both surfaces call this function, so "select, then frame or hide" has the
 *   same commands, labels, icons and availability wherever the right click lands. Each entry is a generic
 *   `RibbonAction` bound to its canonical command through `setCommand()`, so enabled state, refusal reason in the
 *   tooltip and dispatch come from the command binding; the menu itself knows no command or product policy.
 * - The product command policy is applied here before an entry is created: a withheld command gets no action, and the
 *   menu trims the separators left with nothing on one side.
 *
 * @param menu   Menu receiving the selection entries; borrowed.
 * @param policy Product command policy; borrowed.
 */
inline void populateMeshSelectionMenu(vn::appfw::gui::Menu& menu, const vn::appfw::CommandPolicy& policy)
{
    const auto add_command = [&menu, &policy](const MeshSelectionMenuCommand& entry, const vn::String& text) {
        const vn::String command(entry.command);
        if (!policy.isShown(command)) {
            return;
        }
        menu.addAction(text, entry.icon).setCommand(command);
    };

    add_command(kFrameSelectionMenuCommand, vn::appfw::translate("meshstudio", "Frame Selection"));
    menu.addSeparator();
    add_command(kHideSelectedMenuCommand, vn::appfw::translate("meshstudio", "Hide Selected"));
    add_command(kHideUnselectedMenuCommand, vn::appfw::translate("meshstudio", "Hide Unselected"));
    add_command(kShowAllMenuCommand, vn::appfw::translate("meshstudio", "Show All"));
}

} // namespace meshstudio
