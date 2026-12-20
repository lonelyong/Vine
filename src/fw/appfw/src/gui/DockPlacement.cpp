#include "DockPlacement.hpp"

#include <DockingPaneBase.h>
#include <DockingPaneTabbedContainer.h>

VN_APPFWGUI_NS_BEGIN

namespace
{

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
DockingPaneManager::DockPosition dockPositionFor(DockAreas area, DockingPaneManager::DockPosition fallback)
{
    switch (area) {
    case DockAreas::Top: return DockingPaneManager::dockTop;
    case DockAreas::Bottom: return DockingPaneManager::dockBottom;
    case DockAreas::Left: return DockingPaneManager::dockLeft;
    case DockAreas::Right: return DockingPaneManager::dockRight;
    default: return fallback;
    }
}

/**
 * @brief Answers the neighbour a pane joins on a side: the tab group that side already holds.
 *
 * @details
 * - The neighbour is a TAB GROUP, never a member: the library only accepts a group as a tab neighbour, and handing it
 *   a member would build a second group and drop the original tabs.
 * - "On that side" is read from the LIVE tree (`dockPositionOf()`), which resolves a tab child through its group: no
 *   remembered copy can disagree with it, and a pane the user dragged to another side is found where it IS.
 *
 * @param manager Docking manager to search.
 * @param area    Side whose neighbour is asked for; a value that is not one side has none.
 * @param exclude Pane to leave out of the search (the one being placed), or nullptr.
 * @return The neighbour to tab into, or nullptr when nothing is docked on that side.
 */
DockingPaneBase* tabNeighbourFor(DockingPaneManager& manager, DockAreas area, DockingPaneBase* exclude)
{
    const DockingPaneManager::DockPosition side = dockPositionFor(area, DockingPaneManager::dockFloat);
    if (side == DockingPaneManager::dockFloat) {
        return nullptr;
    }

    for (int i = 0; i < manager.paneCount(); ++i) {
        auto* pane = manager.pane(i);
        if (pane == exclude) {
            continue;
        }

        auto* container = qobject_cast<DockingPaneContainer*>(pane);
        if (container == nullptr) {
            continue;
        }

        const auto state = container->state();
        if (state != DockingPaneBase::Docked && state != DockingPaneBase::Tabbed) {
            continue;
        }

        if (manager.dockPositionOf(container) != side) {
            continue;
        }

        if (auto* group = tabGroupHolding(manager, container)) {
            return group;
        }
        return container;
    }

    return nullptr;
}

} // namespace

DockingPaneTabbedContainer* tabGroupHolding(DockingPaneManager& manager, DockingPaneContainer* pane)
{
    if (pane == nullptr) {
        return nullptr;
    }

    for (int i = 0; i < manager.paneCount(); ++i) {
        auto* group = qobject_cast<DockingPaneTabbedContainer*>(manager.pane(i));
        if (group == nullptr) {
            continue;
        }
        for (int j = 0; j < group->getPaneCount(); ++j) {
            if (group->getPane(j) == pane) {
                return group;
            }
        }
    }

    return nullptr;
}

DockAreas dockAreaFor(DockingPaneManager::DockPosition position)
{
    switch (position) {
    case DockingPaneManager::dockTop: return DockAreas::Top;
    case DockingPaneManager::dockBottom: return DockAreas::Bottom;
    case DockingPaneManager::dockLeft: return DockAreas::Left;
    case DockingPaneManager::dockRight: return DockAreas::Right;
    default: return DockAreas::None;
    }
}

bool isOneDockSide(DockAreas area)
{
    // A position that is not a side is what the mapping answers for None and for a multi-side value, so the check and
    // the translation cannot disagree about which values name a side.
    return dockPositionFor(area, DockingPaneManager::dockFloat) != DockingPaneManager::dockFloat;
}

DockPlacement dockPlacementFor(DockingPaneManager& manager, DockAreas area, DockingPaneBase* exclude)
{
    DockPlacement placement;
    placement.neighbour = tabNeighbourFor(manager, area, exclude);
    placement.position  = placement.neighbour != nullptr ? DockingPaneManager::dockTab
                                                         : dockPositionFor(area, DockingPaneManager::dockRight);
    return placement;
}

void revealPane(DockingPaneContainer* pane)
{
    if (pane == nullptr || pane->state() == DockingPaneBase::Tabbed) {
        return; // a tab member is shown by its group's page, never by showing the container
    }

    pane->show();
}

void dockIntoGroup(DockingPaneManager& manager, DockingPaneContainer* pane, DockAreas area)
{
    if (pane == nullptr) {
        return;
    }

    const DockPlacement placement = dockPlacementFor(manager, area, pane);
    manager.dockPane(pane, placement.position, placement.neighbour);
    revealPane(pane);
}

VN_APPFWGUI_NS_END
