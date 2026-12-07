#pragma once

#include <DockingPaneContainer.h>
#include <DockingPaneManager.h>

#include <vine/appfw/gui/Gui.hpp>

class DockingPaneTabbedContainer;

VN_APPFWGUI_NS_BEGIN

/**
 * @brief Maps the docking library's position back onto the side it names.
 *
 * @details
 * - The inverse of the side-to-position mapping this module places with, used wherever the library's answer has to be
 *   read as a side: the side a pane occupies now, and the side it is remembered on.
 * - Anything that is not a side - floating, a tab group, or a position the library could not resolve - answers `None`.
 *
 * @param position Position to translate.
 * @return The side, or `DockAreas::None`.
 */
DockAreas dockAreaFor(DockingPaneManager::DockPosition position);

/**
 * @brief Reports whether a `DockAreas` value names exactly one side.
 *
 * @details
 * - A panel is placed on one side; `None` and a multi-side value have no placement, so a host that passes one is
 *   answered "refused" rather than given a guess.
 *
 * @param area Value to test.
 * @return true when @p area is one of `Left`, `Top`, `Right` or `Bottom`.
 */
bool isSingleDockSide(DockAreas area);

/**
 * @brief Answers the tab group that holds a pane.
 *
 * @details
 * - The ONE definition of "which group holds this member": the neighbour rule needs it (a tab neighbour has to be the
 *   group, never a member) and `DockPanel::setContent()` needs it (a tab member's page lives in that group's stack, so
 *   only the group can replace it).
 *
 * @param manager Docking manager to search.
 * @param pane    Pane to look for; nullptr answers nullptr.
 * @return The group, or nullptr when @p pane is not a tab member.
 */
DockingPaneTabbedContainer* tabGroupHolding(DockingPaneManager& manager, DockingPaneContainer* pane);

/**
 * @brief Where a pane is placed: the two values the docking library is given together.
 *
 * @details
 * - One decision, not two. The library takes a position AND a neighbour, and they are not independent: a tab position
 *   without a neighbour is ignored, and a neighbour paired with a side docks BESIDE it instead of tabbing into it.
 *   `slotFor()` answers both, so no caller can pair them wrongly.
 */
struct DockSlot
{
    DockingPaneManager::DockPosition position = DockingPaneManager::dockRight; ///< Side to open, or `dockTab` when a neighbour is named.
    DockingPaneBase*                 neighbour = nullptr; ///< Group or pane to tab into; nullptr opens the side itself.
};

/**
 * @brief Decides where a pane goes on a side: the one placement rule.
 *
 * @details
 * - The first pane the LIVE tree (`dockPositionOf()`) puts on that side answers the neighbour, expressed as the tab
 *   group that holds it: the library only accepts a group as a tab neighbour, and a member would build a second group
 *   and drop the original tabs. Nothing is remembered, so a pane the user dragged to another side is found where it
 *   IS.
 * - `DockPanelManager::addDockPanel()` asks BEFORE the pane exists, because `createPane()` takes the answer, and
 *   `dockIntoGroup()` asks when a pane returns to the tree. Both get the same rule, so a window rebuilt panel by
 *   panel rebuilds the groups it started with.
 * - A side with nothing on it - or a value that is not one side - answers a side slot with no neighbour, the position
 *   falling back to `dockRight`, the default a newly added panel receives.
 *
 * @param manager Docking manager whose tree answers.
 * @param area    Side the pane belongs on.
 * @param exclude Pane to leave out of the search (the one being placed), or nullptr.
 * @return The position and neighbour to place with.
 */
DockSlot slotFor(DockingPaneManager& manager, DockAreas area, DockingPaneBase* exclude);

/**
 * @brief Shows a pane that was created or placed in the dock tree.
 *
 * @details
 * - A pane that was never shown stays hidden once its splitter is laid out, and `createPane()` only shows a floating
 *   one, so every path that puts a pane into the tree ends here.
 * - A tab member is the exception: its page is the group's stack widget, and showing its container would pop the
 *   container out as a top-level window.
 *
 * @param pane Pane to show; nullptr is ignored.
 */
void revealPane(DockingPaneContainer* pane);

/**
 * @brief Places a pane on its side - the group that side holds, or alone - and shows it.
 *
 * @details
 * - THE ONE RETURN RECIPE. `DockPanel::restore()` and `DockPanel::setFloating(false)` both mean "this pane belongs
 *   on its side again" and have to answer with the same rule; a caller that paired `slotFor()` with `dockPane()`
 *   itself would be a second copy that can drift.
 *
 * @param manager Docking manager to dock into.
 * @param pane    Pane to place; it must not be in the dock tree (a collapsed or floating pane).
 * @param area    Side it belongs on.
 */
void dockIntoGroup(DockingPaneManager& manager, DockingPaneContainer* pane, DockAreas area);

VN_APPFWGUI_NS_END
