#pragma once

/**
 * @brief The picture each of MeshStudio's panels offers the surface that names it.
 *
 * @details
 * - `DockPanel::setIcon()` is where a panel states its own picture, and `DockPanelToggles` shows it; these constants
 *   are that statement's only spelling, so the plugin's install and the suite that requires each file to resolve read
 *   the same paths instead of two copies that can drift (`G1`).
 * - Addressed by resource path: `res/res.qrc` holds them under `/meshstudio/icons`, next to the command icons, in the
 *   repository's one icon palette (`scripts/check_icons.py`).
 */
namespace meshstudio
{

/// The Information panel: the current document's type, title and geometry counts.
inline constexpr const char8_t* kInfoPanelIcon = u8":/meshstudio/icons/info.svg";

/// The Structure panel: the document's node tree.
inline constexpr const char8_t* kStructurePanelIcon = u8":/meshstudio/icons/structure.svg";

/// The Properties panel: the selected node's transform and mesh entries.
inline constexpr const char8_t* kPropertiesPanelIcon = u8":/meshstudio/icons/properties.svg";

} // namespace meshstudio
