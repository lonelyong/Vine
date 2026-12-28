#pragma once

/**
 * @brief The picture each of BrepStudio's panels offers the surface that names it.
 *
 * @details
 * - `DockPanel::setIcon()` is where a panel states its own picture, and `DockPanelToggles` shows it; these constants
 *   are that statement's only spelling, so the plugin's install and the suite that requires each file to resolve read
 *   the same paths instead of two copies that can drift (`G1`).
 * - Addressed by resource path: `res/brepstudio.qrc` holds them under `/brepstudio/icons`, next to the command icons,
 *   in the repository's one icon palette (`scripts/check_icons.py`).
 */
namespace brepstudio
{

/// The Information panel: the current document's type, title and geometry counts.
inline constexpr const char8_t* kInfoPanelIcon = u8":/brepstudio/icons/info.svg";

/// The Structure panel: the document's assembly/part/body tree.
inline constexpr const char8_t* kStructurePanelIcon = u8":/brepstudio/icons/structure.svg";

} // namespace brepstudio
