#pragma once

#include <DockingPaneContainer.h>
#include <DockingPaneManager.h>

#include <vine/appfw/gui/Gui.hpp>

class DockingPaneTabbedContainer;

VN_APPFWGUI_NS_BEGIN

/**
 * @brief Maps a side onto the docking library's position.
 *
 * @details
 * - The two vocabularies are not the same: `DockAreas` names a side of the window and is what a host states, while
 *   `DockingPaneManager::DockPosition` also names floating and tab groups, which are not sides. This is the one
 *   direction a side is translated into the library's spelling.
 *
 * @param area     Side to translate.
 * @param fallback Position answered when the value is not one side (`None` or several).
 * @return The matching dock position, or @p fallback.
 */
DockingPaneManager::DockPosition dockPositionFor(DockAreas area, DockingPaneManager::DockPosition fallback);

/**
 * @brief Maps the docking library's position back onto the side it names.
 *
 * @details
 * - The inverse of `dockPositionFor()`, used wherever the library's answer has to be read as a side: the side a pane
 *   occupies now, and the side it is remembered on.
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
 * @brief Answers the pane a panel joins on one side: the tab group that side already holds.
 *
 * @details
 * - One rule for both paths that put a panel on a side (`DockPanelManager::addDockPanel()` and
 *   `DockPanel::restore()`): the first pane that is in the dock tree on that side, expressed as the TAB GROUP that
 *   holds it - the library only accepts a group as a tab neighbour, and handing it a member would build a second group
 *   and drop the original tabs.
 * - "On that side" is read from the LIVE tree (`dockPositionOf()`), which resolves a tab child through its group: no
 *   remembered copy can disagree with it, and a pane the user dragged to another side is found where it is.
 *
 * @param manager Docking manager to search.
 * @param area    Side whose group the panel joins.
 * @param exclude Pane to leave out of the search (the one being placed), or nullptr.
 * @return The neighbour to dock as a tab with, or nullptr when nothing is docked on that side yet.
 */
DockingPaneBase* dockNeighbourFor(DockingPaneManager& manager, DockAreas area, DockingPaneBase* exclude);

/**
 * @brief Docks a pane into the tab group its side holds, or alone on that side when it holds none.
 *
 * @details
 * - THE ONE PLACEMENT RECIPE. `DockPanel::restore()` and `DockPanel::setFloating(false)` both mean "this pane
 *   belongs on its side again", and both have to answer the same question with the same rule; a caller that rebuilt it
 *   from `dockNeighbourFor()` and `dockPositionFor()` would be a second copy of this function that can drift.
 * - A pane whose side is `None` docks on the right, the same default a newly added panel receives.
 *
 * @param manager Docking manager to dock into.
 * @param pane    Pane to place; it must not be in the dock tree (a hidden or floating pane).
 * @param area    Side it belongs on.
 */
void dockIntoGroup(DockingPaneManager& manager, DockingPaneContainer* pane, DockAreas area);

VN_APPFWGUI_NS_END
