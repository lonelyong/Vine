#include "DockPlacement.hpp"

#include <DockingPaneBase.h>
#include <DockingPaneTabbedContainer.h>

VN_APPFWGUI_NS_BEGIN

namespace
{

/**
 * @brief Answers the tab group that holds a pane.
 *
 * @param manager Docking manager to search.
 * @param member  Pane to look for.
 * @return The group container, or the pane itself when it is not part of a group.
 */
DockingPaneBase* tabGroupOf(DockingPaneManager& manager, DockingPaneContainer* member)
{
    if (auto* group = tabGroupHolding(manager, member)) {
        return group;
    }
    return member;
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

bool isSingleDockSide(DockAreas area)
{
    // A position that is not a side is what the mapping answers for None and for a multi-side value, so the check and
    // the translation cannot disagree about which values name a side.
    return dockPositionFor(area, DockingPaneManager::dockFloat) != DockingPaneManager::dockFloat;
}

DockingPaneBase* dockNeighbourFor(DockingPaneManager& manager, DockAreas area, DockingPaneBase* exclude)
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

        // The live tree is the answer: a pane that is in it knows its side, and the library resolves a tab child
        // through its group. Nothing is remembered, so nothing can be stale, and a pane the user dragged to another
        // side is found where it IS.
        if (manager.dockPositionOf(container) != side) {
            continue;
        }

        return tabGroupOf(manager, container);
    }

    return nullptr;
}

void dockIntoGroup(DockingPaneManager& manager, DockingPaneContainer* pane, DockAreas area)
{
    if (pane == nullptr) {
        return;
    }

    DockingPaneBase* neighbour = dockNeighbourFor(manager, area, pane);
    manager.dockPane(pane,
                     neighbour != nullptr ? DockingPaneManager::dockTab
                                          : dockPositionFor(area, DockingPaneManager::dockRight),
                     neighbour);
}

VN_APPFWGUI_NS_END
