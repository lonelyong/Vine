#include "SceneSelection.hpp"

#include <vector>

namespace robotstudio
{

SelectionChange SceneSelection::setActiveDomain(const SelectionDomain domain)
{
    return domains_.activate(domain, [this](const SelectionDomain other) { return clearDomainStorage(other); });
}

SelectionChange SceneSelection::selectObject(const ObjectKey object, const SelectionMode mode)
{
    SelectionChange change = domains_.prepareSelection(
      SelectionDomain::Object, mode, [this](const SelectionDomain other) { return clearDomainStorage(other); });
    if (objects_.apply(mode, object)) {
        change.markDomainChanged(SelectionDomain::Object);
    }
    return change;
}

SelectionChange SceneSelection::selectLink(const LinkAddress link, const SelectionMode mode)
{
    SelectionChange change = domains_.prepareSelection(
      SelectionDomain::Link, mode, [this](const SelectionDomain other) { return clearDomainStorage(other); });
    if (links_.apply(mode, link)) {
        change.markDomainChanged(SelectionDomain::Link);
    }
    return change;
}

SelectionChange SceneSelection::clearAll()
{
    SelectionChange change;
    if (clearDomainStorage(SelectionDomain::Object)) {
        change.markDomainChanged(SelectionDomain::Object);
    }
    if (clearDomainStorage(SelectionDomain::Link)) {
        change.markDomainChanged(SelectionDomain::Link);
    }
    return change;
}

SelectionChange SceneSelection::prune(const std::function<bool(ObjectKey)>&          keep_object,
                                      const std::function<bool(const LinkAddress&)>& keep_link)
{
    SelectionChange change;

    // Collect the stale keys before erasing: mutating a set invalidates the span it returned.
    std::vector<ObjectKey>   stale_objects;
    std::vector<LinkAddress> stale_links;
    for (const ObjectKey object : objects_.values()) {
        if (!keep_object(object)) {
            stale_objects.push_back(object);
        }
    }
    for (const LinkAddress& link : links_.values()) {
        if (!keep_link(link)) {
            stale_links.push_back(link);
        }
    }

    for (const ObjectKey object : stale_objects) {
        if (objects_.erase(object)) {
            change.markDomainChanged(SelectionDomain::Object);
        }
    }
    for (const LinkAddress& link : stale_links) {
        if (links_.erase(link)) {
            change.markDomainChanged(SelectionDomain::Link);
        }
    }
    return change;
}

bool SceneSelection::clearDomainStorage(const SelectionDomain domain)
{
    switch (domain) {
        case SelectionDomain::Object:
            return objects_.clear();
        case SelectionDomain::Link:
            return links_.clear();
    }
    return false;
}

} // namespace robotstudio
