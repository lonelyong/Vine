#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <vine/brep/Assembly.hpp>
#include <vine/brep/Body.hpp>
#include <vine/brep/Edit.hpp>
#include <vine/brep/Part.hpp>
#include <vine/brep/Topology.hpp>

#include "BrepSelection.hpp"

namespace
{

using namespace brepstudio;

using vn::brep::BodyId;
using vn::brep::ElementId;
using vn::brep::ElementKind;
using vn::brep::ElementMap;
using vn::brep::OccurrenceId;
using vn::brep::OccurrencePath;
using vn::brep::PartId;

OccurrencePath path(const std::uint64_t occurrence)
{
    return OccurrencePath({ OccurrenceId(occurrence) });
}

ElementAddress address(const std::uint64_t occurrence, const ElementKind kind, const std::uint64_t element)
{
    return ElementAddress{ PlacedBody{ path(occurrence), PartId(1u), BodyId(1u) }, kind,
                               ElementId(element) };
}

} // namespace

TEST(BrepSelectionModelTest, OccurrenceSelectionAppliesModesAndClearsElementDomain)
{
    BrepSelection selection;
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Occurrence);
    EXPECT_TRUE(selection.empty());

    SelectionChange change = selection.selectOccurrence(path(2u), SelectionMode::Replace);
    EXPECT_TRUE(occurrenceSelectionChanged(change));
    EXPECT_FALSE(change.activeDomainChanged());
    EXPECT_EQ(selection.occurrenceCount(), 1u);
    EXPECT_EQ(selection.selectedOccurrences().front(), path(2u));

    change = selection.selectOccurrence(path(1u), SelectionMode::Add);
    EXPECT_TRUE(occurrenceSelectionChanged(change));
    ASSERT_EQ(selection.occurrenceCount(), 2u);
    EXPECT_EQ(selection.selectedOccurrences()[0], path(1u)) << "occurrence selection is stored in path order";
    EXPECT_EQ(selection.selectedOccurrences()[1], path(2u));

    change = selection.selectOccurrence(path(1u), SelectionMode::Add);
    EXPECT_FALSE(change.any()) << "adding an already selected occurrence is a no-op";

    change = selection.selectOccurrence(path(1u), SelectionMode::Toggle);
    EXPECT_TRUE(occurrenceSelectionChanged(change));
    ASSERT_EQ(selection.occurrenceCount(), 1u);
    EXPECT_EQ(selection.selectedOccurrences().front(), path(2u));
    EXPECT_TRUE(selection.containsOccurrence(path(2u)));
    EXPECT_FALSE(selection.containsOccurrence(path(1u)));

    change = selection.selectOccurrence(path(2u), SelectionMode::Remove);
    EXPECT_TRUE(occurrenceSelectionChanged(change));
    EXPECT_TRUE(selection.empty());

    change = selection.selectElement(address(1u, ElementKind::Face, 4u), SelectionMode::Replace);
    EXPECT_TRUE(change.activeDomainChanged());
    EXPECT_TRUE(elementSelectionChanged(change));
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Face);
    EXPECT_EQ(selection.count(ElementKind::Face), 1u);

    change = selection.selectOccurrence(path(1u), SelectionMode::Add);
    EXPECT_TRUE(occurrenceSelectionChanged(change));
    EXPECT_TRUE(elementSelectionChanged(change));
    EXPECT_TRUE(change.activeDomainChanged());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Occurrence);
    EXPECT_EQ(selection.count(ElementKind::Face), 0u);
    EXPECT_TRUE(selection.elementsEmpty());

    selection.selectElement(address(1u, ElementKind::Face, 4u), SelectionMode::Replace);
    change = selection.setActiveDomain(SelectionDomain::Occurrence);
    EXPECT_TRUE(change.activeDomainChanged());
    EXPECT_TRUE(elementSelectionChanged(change));
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Occurrence);
    EXPECT_TRUE(selection.elementsEmpty());
}

TEST(BrepSelectionModelTest, ElementSelectionModesRetainOtherKindsAndDomainRules)
{
    BrepSelection selection;
    selection.setActiveDomain(SelectionDomain::Face);

    const ElementAddress face_a = address(1u, ElementKind::Face, 1u);
    const ElementAddress face_b = address(1u, ElementKind::Face, 2u);
    const ElementAddress edge_c = address(1u, ElementKind::Edge, 3u);

    SelectionChange change = selection.selectElement(face_a, SelectionMode::Replace);
    EXPECT_TRUE(elementSelectionChanged(change));
    EXPECT_EQ(selection.count(ElementKind::Face), 1u);
    EXPECT_TRUE(selection.contains(face_a));

    change = selection.selectElement(face_a, SelectionMode::Replace);
    EXPECT_FALSE(change.any()) << "replacing a single-address set with the same address is a no-op";

    change = selection.selectElement(face_a, SelectionMode::Remove);
    EXPECT_TRUE(elementSelectionChanged(change));
    EXPECT_TRUE(selection.elementsEmpty());

    selection.selectElement(face_a, SelectionMode::Replace);
    change = selection.selectElement(face_b, SelectionMode::Add);
    EXPECT_TRUE(elementSelectionChanged(change));
    EXPECT_EQ(selection.count(ElementKind::Face), 2u);
    EXPECT_TRUE(selection.contains(face_a));
    EXPECT_TRUE(selection.contains(face_b));

    change = selection.selectElement(face_b, SelectionMode::Remove);
    EXPECT_TRUE(elementSelectionChanged(change));
    EXPECT_EQ(selection.count(ElementKind::Face), 1u);
    EXPECT_FALSE(selection.contains(face_b));

    change = selection.selectElement(face_b, SelectionMode::Toggle);
    EXPECT_TRUE(elementSelectionChanged(change));
    EXPECT_EQ(selection.count(ElementKind::Face), 2u);

    change = selection.selectElement(edge_c, SelectionMode::Add);
    EXPECT_TRUE(change.activeDomainChanged());
    EXPECT_TRUE(elementSelectionChanged(change));
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Edge);
    EXPECT_EQ(selection.count(ElementKind::Edge), 1u);
    EXPECT_EQ(selection.count(ElementKind::Face), 2u) << "switching element domains retains both sets";

    change = selection.setActiveDomain(SelectionDomain::Face);
    EXPECT_TRUE(change.activeDomainChanged());
    EXPECT_FALSE(elementSelectionChanged(change));
    EXPECT_EQ(selection.count(ElementKind::Edge), 1u);
    EXPECT_EQ(selection.count(ElementKind::Face), 2u);

    change = selection.clearActiveDomainSelection();
    EXPECT_TRUE(elementSelectionChanged(change));
    EXPECT_EQ(selection.count(ElementKind::Face), 0u);
    EXPECT_EQ(selection.count(ElementKind::Edge), 1u)
      << "clearing the active domain leaves the retained other-kind set";

    change = selection.clearElementSelection(ElementKind::Edge);
    EXPECT_TRUE(elementSelectionChanged(change));
    EXPECT_TRUE(selection.elementsEmpty());
    EXPECT_TRUE(selection.empty());

    selection.selectElement(face_a, SelectionMode::Replace);
    selection.setActiveDomain(SelectionDomain::Edge);
    selection.selectElement(edge_c, SelectionMode::Add);
    change = selection.clearAll();
    EXPECT_TRUE(elementSelectionChanged(change));
    EXPECT_FALSE(change.activeDomainChanged());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Edge);
    EXPECT_EQ(selection.count(ElementKind::Face), 0u);
    EXPECT_EQ(selection.count(ElementKind::Edge), 0u);
}

TEST(BrepSelectionModelTest, RemoveNeverSwitchesDomainsOrClearsRetainedSets)
{
    BrepSelection selection;
    const ElementAddress face = address(1u, ElementKind::Face, 1u);
    const ElementAddress edge = address(1u, ElementKind::Edge, 2u);

    selection.selectOccurrence(path(1u), SelectionMode::Replace);
    const SelectionChange absent = selection.selectElement(face, SelectionMode::Remove);
    EXPECT_FALSE(absent.any());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Occurrence);
    EXPECT_TRUE(selection.containsOccurrence(path(1u)));

    selection.selectElement(face, SelectionMode::Replace);
    selection.selectElement(edge, SelectionMode::Add);
    ASSERT_EQ(selection.activeDomain(), SelectionDomain::Edge);
    ASSERT_EQ(selection.count(ElementKind::Face), 1u);
    ASSERT_EQ(selection.count(ElementKind::Edge), 1u);

    const SelectionChange removed = selection.selectElement(edge, SelectionMode::Remove);
    EXPECT_FALSE(removed.activeDomainChanged());
    EXPECT_TRUE(removed.domainChanged(SelectionDomain::Edge));
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Edge);
    EXPECT_EQ(selection.count(ElementKind::Face), 1u) << "removing an Edge keeps the retained Face set";
    EXPECT_EQ(selection.count(ElementKind::Edge), 0u);
}

TEST(BrepSelectionModelTest, ElementStorageIsDeterministicAndRetargetsOnlyEditedBody)
{
    BrepSelection selection;
    selection.setActiveDomain(SelectionDomain::Face);

    selection.selectElement(address(2u, ElementKind::Face, 5u), SelectionMode::Replace);
    selection.selectElement(address(1u, ElementKind::Face, 5u), SelectionMode::Add);
    selection.selectElement(address(1u, ElementKind::Face, 1u), SelectionMode::Add);
    selection.selectElement(address(1u, ElementKind::Face, 7u), SelectionMode::Add);
    selection.selectElement(ElementAddress{ PlacedBody{ path(2u), PartId(2u), BodyId(1u) }, ElementKind::Face, ElementId(5u) },
                            SelectionMode::Add);
    ASSERT_EQ(selection.count(ElementKind::Face), 5u);

    const std::vector<ElementAddress> before = selection.selectedElements(ElementKind::Face);
    ASSERT_EQ(before.size(), 5u);
    EXPECT_EQ(before[0].owner.occurrence, path(1u));
    EXPECT_EQ(before[0].element, ElementId(1u));
    EXPECT_EQ(before[1].element, ElementId(5u));
    EXPECT_EQ(before[2].element, ElementId(7u));
    EXPECT_EQ(before[3].owner.occurrence, path(2u));
    EXPECT_EQ(before[3].element, ElementId(5u));
    EXPECT_EQ(before[4].owner.part, PartId(2u));
    EXPECT_EQ(before[4].element, ElementId(5u));

    const ElementMap map(
      std::vector<std::pair<ElementId, ElementId>>{ { ElementId(1u), ElementId(1u) },
                                                    { ElementId(5u), ElementId(6u) } },
      std::vector<ElementId>{ ElementId(7u) }, std::vector<ElementId>{ ElementId(8u) });
    const SelectionChange change = selection.retarget(
      &map, PartId(1u), BodyId(1u), [](const ElementAddress&) { return true; });
    EXPECT_TRUE(elementSelectionChanged(change));
    EXPECT_EQ(selection.count(ElementKind::Face), 4u);

    const std::vector<ElementAddress> after = selection.selectedElements(ElementKind::Face);
    ASSERT_EQ(after.size(), 4u);
    EXPECT_EQ(after[0].owner.occurrence, path(1u));
    EXPECT_EQ(after[0].element, ElementId(1u));
    EXPECT_EQ(after[1].owner.occurrence, path(1u));
    EXPECT_EQ(after[1].element, ElementId(6u));
    EXPECT_EQ(after[2].owner.occurrence, path(2u));
    EXPECT_EQ(after[2].owner.part, PartId(1u));
    EXPECT_EQ(after[2].element, ElementId(6u))
      << "the shared definition's id transition applies to every selected occurrence path";
    EXPECT_EQ(after[3].owner.part, PartId(2u));
    EXPECT_EQ(after[3].element, ElementId(5u)) << "another part definition is not remapped";

    const SelectionChange pruned = selection.retarget(
      nullptr, PartId(1u), BodyId(1u),
      [](const ElementAddress& candidate) { return candidate.owner.part == PartId(2u); });
    EXPECT_TRUE(elementSelectionChanged(pruned));
    ASSERT_EQ(selection.count(ElementKind::Face), 1u);
    const ElementAddress remaining = selection.selectedElements(ElementKind::Face).front();
    EXPECT_EQ(remaining.owner.part, PartId(2u));
    EXPECT_EQ(remaining.element, ElementId(5u));
}

TEST(BrepSelectionModelTest, PerOwnerCountsAndVisitsReadTheSelectedStorage)
{
    BrepSelection selection;
    const PlacedBody owner{ path(1u), PartId(1u), BodyId(1u) };
    const PlacedBody other{ path(2u), PartId(1u), BodyId(1u) };
    selection.selectElement(ElementAddress{ owner, ElementKind::Face, ElementId(7u) }, SelectionMode::Replace);
    selection.selectElement(ElementAddress{ owner, ElementKind::Face, ElementId(2u) }, SelectionMode::Add);
    selection.selectElement(ElementAddress{ other, ElementKind::Face, ElementId(3u) }, SelectionMode::Add);

    EXPECT_EQ(selection.count(owner, ElementKind::Face), 2u);
    EXPECT_EQ(selection.count(other, ElementKind::Face), 1u);
    EXPECT_EQ(selection.count(owner, ElementKind::Edge), 0u);
    EXPECT_EQ(selection.count(PlacedBody{ path(3u), PartId(1u), BodyId(1u) }, ElementKind::Face), 0u);
    std::vector<vn::brep::ElementId> visited;
    selection.forEachSelectedElement(owner, ElementKind::Face, [&](const vn::brep::ElementId id) {
        visited.push_back(id);
    });
    EXPECT_EQ(visited, (std::vector<vn::brep::ElementId>{ ElementId(2u), ElementId(7u) }));
    const std::span<const vn::brep::ElementId> stored = selection.selectedElementIds(owner, ElementKind::Face);
    ASSERT_EQ(stored.size(), 2u);
    EXPECT_EQ(stored[0], ElementId(2u));
    EXPECT_EQ(stored[1], ElementId(7u));
    EXPECT_TRUE(selection.selectedElementIds(owner, ElementKind::Edge).empty());
    EXPECT_TRUE(selection.selectedElementIds(PlacedBody{ path(3u), PartId(1u), BodyId(1u) }, ElementKind::Face).empty());
    std::vector<vn::brep::ElementId> none;
    selection.forEachSelectedElement(owner, ElementKind::Edge, [&](const vn::brep::ElementId id) {
        none.push_back(id);
    });
    EXPECT_TRUE(none.empty());
}

TEST(BrepSelectionModelTest, BodySelectionIsExclusiveAndRemoveIsPure)
{
    BrepSelection selection;
    const PlacedBody first{ path(1u), PartId(1u), BodyId(1u) };
    const PlacedBody second{ path(2u), PartId(1u), BodyId(1u) };

    selection.selectOccurrence(path(1u), SelectionMode::Replace);
    SelectionChange change = selection.selectBody(first, SelectionMode::Replace);
    EXPECT_TRUE(bodySelectionChanged(change));
    EXPECT_TRUE(change.activeDomainChanged());
    EXPECT_TRUE(change.domainChanged(SelectionDomain::Occurrence));
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Body);
    EXPECT_EQ(selection.bodyCount(), 1u);
    EXPECT_TRUE(selection.containsBody(first));
    EXPECT_TRUE(selection.selectedOccurrences().empty()) << "body and occurrence are exclusive groups";

    change = selection.selectBody(second, SelectionMode::Add);
    EXPECT_TRUE(bodySelectionChanged(change));
    ASSERT_EQ(selection.bodyCount(), 2u);
    EXPECT_EQ(selection.selectedBodies()[0], first);
    EXPECT_EQ(selection.selectedBodies()[1], second);

    change = selection.selectBody(first, SelectionMode::Remove);
    EXPECT_TRUE(bodySelectionChanged(change));
    EXPECT_FALSE(change.activeDomainChanged());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Body);
    EXPECT_EQ(selection.bodyCount(), 1u);
    EXPECT_TRUE(selection.containsBody(second)) << "Remove never clears another domain";

    change = selection.selectElement(address(1u, ElementKind::Face, 1u), SelectionMode::Replace);
    EXPECT_TRUE(elementSelectionChanged(change));
    EXPECT_TRUE(change.domainChanged(SelectionDomain::Body));
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Face);
    EXPECT_EQ(selection.bodyCount(), 0u);
    EXPECT_TRUE(selection.selectedOccurrences().empty());

    change = selection.selectBody(first, SelectionMode::Replace);
    EXPECT_TRUE(bodySelectionChanged(change));
    EXPECT_TRUE(elementSelectionChanged(change));
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Body);
    EXPECT_EQ(selection.bodyCount(), 1u);
    EXPECT_TRUE(selection.elementsEmpty());

    change = selection.selectOccurrence(path(1u), SelectionMode::Replace);
    EXPECT_TRUE(occurrenceSelectionChanged(change));
    EXPECT_TRUE(bodySelectionChanged(change));
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Occurrence);
    EXPECT_EQ(selection.bodyCount(), 0u);
    EXPECT_TRUE(selection.containsOccurrence(path(1u)));

    change = selection.clearAll();
    EXPECT_TRUE(occurrenceSelectionChanged(change));
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Occurrence);
    EXPECT_TRUE(selection.empty());
}
