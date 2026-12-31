#pragma once

#include <cstdint>

namespace meshstudio
{

/**
 * @brief What the left pointer button does in the 3D view: the view's active selection tool.
 *
 * @details
 * - `Click` is the default: a release inside the click slop selects, and a drag past the slop orbits the camera.
 * - `Box`: a press starts the box gesture - a drag previews and commits the rectangle, a release inside the click
 *   slop runs the ordinary click pick - and the tool stays active after every gesture; an Alt+left press is declined
 *   so the camera manipulator still orbits while the tool owns the bare left button.
 * - The tool is per-view interaction state, never document content: changing it mutates no selection, dirties no
 *   document and records no history. `SelectionDomain` (what gets selected) and `appfw::SelectionMode` (how one
 *   action combines with the current set) are separate axes.
 */
enum class SelectionTool : std::uint8_t
{
    Click = 0, ///< Click selects; a drag beyond the click slop orbits.
    Box   = 1, ///< Press-drag boxes; a click still selects; Alt+left orbits.
};

/**
 * @brief One offered selection tool's presentation facts: its stable id, typed value, icon and label source text.
 *
 * @details
 * - The table below is the one ordered tool list: the ribbon's checkable entries, the status-bar menu and the
 *   checked states derive from it, so no presentation can disagree with the tool it switches to.
 * - `id` is the stable ASCII identity used by menu actions and tests; `label` is translation source text
 *   (translated at use); `icon` is a product resource path.
 */
struct SelectionToolOption
{
    const char8_t* id;    ///< Stable ASCII option id (`click`, `box`).
    SelectionTool  tool;  ///< The tool the option activates.
    const char8_t* icon;  ///< Product resource icon path.
    const char8_t* label; ///< Translation source text for the button, menu entry and tooltip.
};

/// The product's one ordered selection-tool table (`Click`, then `Box`).
inline constexpr SelectionToolOption kSelectionToolOptions[] = {
    { u8"click", SelectionTool::Click, u8":/meshstudio/icons/click_select.svg", u8"Click" },
    { u8"box", SelectionTool::Box, u8":/meshstudio/icons/box_select.svg", u8"Box Select" },
};

} // namespace meshstudio
