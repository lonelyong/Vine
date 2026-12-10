#pragma once

/**
 * @brief The picture each of the product's panels offers the surface that names it.
 *
 * @details
 * - `DockPanel::setIcon()` is where a panel states its own picture (`2.26`), and `DockPanelToggles` shows it; these
 *   constants are that statement's only spelling, so the plugin's install and the suite that requires each file to
 *   resolve read the same paths instead of two copies that can drift (`G1`).
 * - Addressed by resource path: `res/robotstudio.qrc` holds them under `/robotstudio/icons`, next to the command
 *   icons, in the repository's one icon palette (`scripts/check_icons.py`).
 */
namespace robotstudio
{

/// The scene object tree panel: the scene's object tree.
inline constexpr const char8_t* kStructurePanelIcon = u8":/robotstudio/icons/structure.svg";

/// The properties panel: the selected object's facts.
inline constexpr const char8_t* kPropertiesPanelIcon = u8":/robotstudio/icons/properties.svg";

/// The teaching panel: one joint's row, a slider and an exact value.
inline constexpr const char8_t* kTeachingPanelIcon = u8":/robotstudio/icons/teaching.svg";

/// The pose panel: the selected object's base frame in a reference frame.
inline constexpr const char8_t* kPosePanelIcon = u8":/robotstudio/icons/pose.svg";

/// The link list: the chain's links, one row each.
inline constexpr const char8_t* kLinkListPanelIcon = u8":/robotstudio/icons/link_list.svg";

/// The link information panel: one link's facts.
inline constexpr const char8_t* kLinkInfoPanelIcon = u8":/robotstudio/icons/link_info.svg";

/// The material library: named entries and the colours they state.
inline constexpr const char8_t* kMaterialListPanelIcon = u8":/robotstudio/icons/materials.svg";

/// The device information panel: one definition's identity, its solver preference and its misc parameters.
inline constexpr const char8_t* kDeviceMetadataPanelIcon = u8":/robotstudio/icons/device_info.svg";

} // namespace robotstudio
