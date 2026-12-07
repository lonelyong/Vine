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
    for (int i = 0; i < manager.paneCount(); ++i) {
        auto* group = qobject_cast<DockingPaneTabbedContainer*>(manager.pane(i));
        if (group == nullptr) {
            continue;
        }
        for (int j = 0; j < group->getPaneCount(); ++j) {
            if (group->getPane(j) == member) {
                return group;
            }
        }
    }
    return member;
}

} // namespace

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

DockAreas rememberedDockArea(DockingPaneContainer* pane)
{
    if (pane == nullptr) {
        return DockAreas::None;
    }

    const QVariant area = pane->property(kDockAreaProperty);
    if (!area.isValid()) {
        return DockAreas::None;
    }
    return static_cast<DockAreas>(area.toInt());
}

void rememberDockArea(DockingPaneContainer* pane)
{
    if (pane == nullptr) {
        return;
    }

    auto* manager = pane->dockingManager();
    if (manager == nullptr) {
        return;
    }

    DockAreas area = DockAreas::None;
    switch (manager->dockPositionOf(pane)) {
    case DockingPaneManager::dockLeft: area = DockAreas::Left; break;
    case DockingPaneManager::dockRight: area = DockAreas::Right; break;
    case DockingPaneManager::dockTop: area = DockAreas::Top; break;
    case DockingPaneManager::dockBottom: area = DockAreas::Bottom; break;
    default: return; // not docked (floating/hidden): keep what is already recorded
    }

    pane->setProperty(kDockAreaProperty, static_cast<int>(area));
}

DockingPaneBase* dockNeighbourFor(DockingPaneManager& manager, DockAreas area, DockingPaneBase* exclude)
{
    if (area == DockAreas::None) {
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
        if (rememberedDockArea(container) != area) {
            continue;
        }

        return tabGroupOf(manager, container);
    }

    return nullptr;
}

VN_APPFWGUI_NS_END
