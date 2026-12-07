#pragma once

#include <DockingPaneContainer.h>
#include <DockingPaneManager.h>

#include <vine/appfw/gui/Gui.hpp>

VN_APPFWGUI_NS_BEGIN

/**
 * @brief Pane property that remembers the side a pane docks back to.
 *
 * @details A pane out of the dock tree (hidden, floating, auto-hidden) cannot be asked where it belongs:
 * `DockPanelManager::dockPositionOf()` answers nothing for it, so the side is recorded while the pane is still docked,
 * under this one key.
 */
inline constexpr const char* kDockAreaProperty = "_vn_dockarea";

/**
 * @brief Maps a remembered side onto the docking library's position.
 *
 * @param area     Remembered side.
 * @param fallback Position used when the value is not one of the four sides.
 * @return The matching dock position.
 */
DockingPaneManager::DockPosition dockPositionFor(DockAreas area, DockingPaneManager::DockPosition fallback);

/**
 * @brief Reads the side a pane remembers as its home.
 *
 * @param pane Pane to query; a pane that was never docked has none.
 * @return The remembered side, or DockAreas::None.
 */
DockAreas rememberedDockArea(DockingPaneContainer* pane);

/**
 * @brief Records the side a docked pane sits on, so docking it back later returns it there.
 *
 * @details The library never refreshes the remembered side and a pane can be dragged to another side, so this has to
 * run while the pane is still docked: at that moment `dockPositionOf()` is the only truth, and after detaching it is
 * gone. A pane that is already floating or hidden keeps the value it had.
 *
 * @param pane Pane to record.
 */
void rememberDockArea(DockingPaneContainer* pane);

/**
 * @brief Answers the pane a new or returning panel joins on one side.
 *
 * @details One rule for both paths that put a panel on a side (`addDockPanel()` and `DockPanel::restore()`): the
 * first other pane remembered on that side that is still in the dock tree, expressed as the TAB GROUP that holds it
 * when it is one — the library only accepts a group as a tab neighbour, and handing it a member would build a second
 * group and drop the original tabs.
 *
 * @param manager Docking manager to search.
 * @param area    Side whose group the panel joins.
 * @param exclude Pane to leave out of the search (the one being placed), or nullptr.
 * @return The neighbour to dock as a tab with, or nullptr when nothing is docked on that side yet.
 */
DockingPaneBase* dockNeighbourFor(DockingPaneManager& manager, DockAreas area, DockingPaneBase* exclude);

VN_APPFWGUI_NS_END
