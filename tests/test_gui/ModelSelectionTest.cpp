#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/brep/TopologyMap.hpp>

#include "ModelSelection.hpp"

namespace
{

using namespace meshstudio;

vn::sptr<const vn::brep::TopologyMap> makeTopology(std::size_t faces, std::size_t edges)
{
    return vn::make_shared<vn::brep::TopologyMap>(std::vector<vn::brep::ElementRecord>(faces),
                                                  std::vector<vn::brep::ElementRecord>(edges));
}

} // namespace

TEST(ModelSelectionTest, PointAndElementDomainsStayExclusiveWhileFaceAndEdgeBitsetsRetain)
{
    ModelSelection selection;
    selection.syncTopology(makeTopology(4u, 4u));
    selection.setActiveDomain(SelectionDomain::Part);

    const SelectionChange node_selected = selection.selectNode(0u);
    EXPECT_TRUE(hasNodeSelectionChange(node_selected));
    EXPECT_EQ(selection.selectedNode(), std::optional<std::uint32_t>(0u));

    // Switching to an element domain drops the point selection and reports the domain change.
    const SelectionChange to_face = selection.setActiveDomain(SelectionDomain::Face);
    EXPECT_TRUE(to_face.activeDomainChanged());
    EXPECT_TRUE(hasNodeSelectionChange(to_face));
    EXPECT_FALSE(selection.selectedNode().has_value());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Face);

    const SelectionChange face_selected = selection.selectElement(ElementAddress{ ElementKind::Face, 0u }, SelectionMode::Replace);
    EXPECT_TRUE(hasElementSelectionChange(face_selected));
    EXPECT_EQ(selection.elements().faces().count(), 1u);

    // Face <-> Edge keeps both element bitsets; switching to an element kind has no point selection to clear.
    const SelectionChange to_edge = selection.setActiveDomain(SelectionDomain::Edge);
    EXPECT_TRUE(to_edge.activeDomainChanged());
    EXPECT_FALSE(hasElementSelectionChange(to_edge));
    EXPECT_EQ(selection.elements().faces().count(), 1u);
    EXPECT_TRUE(selection.elements().edges().empty());

    const SelectionChange edge_selected = selection.selectElement(ElementAddress{ ElementKind::Edge, 0u }, SelectionMode::Replace);
    EXPECT_TRUE(hasElementSelectionChange(edge_selected));
    EXPECT_EQ(selection.elements().faces().count(), 1u);
    EXPECT_EQ(selection.elements().edges().count(), 1u);

    // Entering the point domain clears element selection; Triangle still holds a triangle set.
    const SelectionChange to_triangle = selection.setActiveDomain(SelectionDomain::Triangle);
    EXPECT_TRUE(to_triangle.activeDomainChanged());
    EXPECT_TRUE(hasElementSelectionChange(to_triangle));
    EXPECT_TRUE(selection.elements().empty());

    const SelectionChange triangle_selected = selection.selectTriangle(0u, 3u, SelectionMode::Replace);
    EXPECT_TRUE(hasTriangleSelectionChange(triangle_selected));
    ASSERT_EQ(selection.selectedTriangles().size(), 1u);
    EXPECT_EQ(selection.selectedTriangles()[0].triangle, 3u);

    // Replace and Toggle are explicit selection modes.
    const SelectionChange triangle_replaced = selection.selectTriangle(0u, 4u, SelectionMode::Replace);
    EXPECT_TRUE(hasTriangleSelectionChange(triangle_replaced));
    ASSERT_EQ(selection.selectedTriangles().size(), 1u);
    EXPECT_EQ(selection.selectedTriangles()[0].triangle, 4u);
    const SelectionChange triangle_toggled = selection.selectTriangle(0u, 5u, SelectionMode::Toggle);
    EXPECT_TRUE(hasTriangleSelectionChange(triangle_toggled));
    EXPECT_EQ(selection.selectedTriangles().size(), 2u);
    (void)selection.selectTriangle(0u, 5u, SelectionMode::Toggle);
    EXPECT_EQ(selection.selectedTriangles().size(), 1u);

    // Switching to Part keeps the triangle set cleared; selecting a node also makes Part active.
    const SelectionChange to_part = selection.setActiveDomain(SelectionDomain::Part);
    EXPECT_TRUE(to_part.activeDomainChanged());
    EXPECT_TRUE(hasTriangleSelectionChange(to_part));
    EXPECT_TRUE(selection.selectedTriangles().empty());

    selection.setActiveDomain(SelectionDomain::Face);
    selection.selectElement(ElementAddress{ ElementKind::Face, 0u }, SelectionMode::Replace);
    const SelectionChange node_again = selection.selectNode(1u);
    EXPECT_TRUE(hasNodeSelectionChange(node_again));
    EXPECT_TRUE(node_again.activeDomainChanged());
    EXPECT_TRUE(hasElementSelectionChange(node_again));
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Part);
    EXPECT_EQ(selection.selectedNode(), std::optional<std::uint32_t>(1u));
    EXPECT_TRUE(selection.elements().empty());

    // clearAll clears every selection fact but keeps the active domain.
    selection.setActiveDomain(SelectionDomain::Triangle);
    selection.selectTriangle(0u, 0u, SelectionMode::Replace);
    selection.setActiveDomain(SelectionDomain::Face);
    selection.selectElement(ElementAddress{ ElementKind::Face, 0u }, SelectionMode::Replace);
    selection.selectNode(1u);
    selection.setActiveDomain(SelectionDomain::Face);
    selection.selectElement(ElementAddress{ ElementKind::Face, 0u }, SelectionMode::Replace);
    const SelectionChange cleared = selection.clearAll();
    EXPECT_TRUE(hasPointSelectionChange(cleared) || hasElementSelectionChange(cleared));
    EXPECT_FALSE(selection.selectedNode().has_value());
    EXPECT_TRUE(selection.selectedTriangles().empty());
    EXPECT_TRUE(selection.elements().empty());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Face);
}

TEST(ModelSelectionTest, TopologySyncPairsSelectionAndAppliesTheOpeningKind)
{
    ModelSelection selection;
    const auto first  = makeTopology(3u, 2u);
    const auto second = makeTopology(3u, 2u);

    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Part);
    const SelectionChange opened = selection.syncTopology(first);
    EXPECT_TRUE(hasElementSelectionChange(opened));
    EXPECT_TRUE(opened.activeDomainChanged());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Face) << "a topology-backed document opens in Face mode";
    EXPECT_EQ(selection.topology(), first.get());
    EXPECT_EQ(selection.elements().faces().size(), 3u);
    EXPECT_EQ(selection.elements().edges().size(), 2u);

    // Syncing the same map instance is a no-op (a Preserve rebuild keeps the selection).
    selection.setActiveDomain(SelectionDomain::Edge);
    selection.selectElement(ElementAddress{ ElementKind::Edge, 1u }, SelectionMode::Replace);
    const SelectionChange unchanged = selection.syncTopology(first);
    EXPECT_FALSE(unchanged.any());
    EXPECT_EQ(selection.elements().edges().count(), 1u);

    // Replacing the map instance resizes/clears the bitsets but keeps the current domain after the opening choice.
    const SelectionChange replaced = selection.syncTopology(second);
    EXPECT_TRUE(hasElementSelectionChange(replaced));
    EXPECT_FALSE(replaced.activeDomainChanged());
    EXPECT_TRUE(selection.elements().empty());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Edge);

    // Losing the topology map returns an element mode to Part and clears the element selection.
    const SelectionChange lost = selection.syncTopology({});
    EXPECT_TRUE(hasElementSelectionChange(lost));
    EXPECT_TRUE(lost.activeDomainChanged());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Part);
    EXPECT_TRUE(selection.elements().empty());

    // A later topology map applies the opening choice again because the default was reset while topology-less.
    const SelectionChange reopened = selection.syncTopology(first);
    EXPECT_TRUE(hasElementSelectionChange(reopened));
    EXPECT_TRUE(reopened.activeDomainChanged());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Face);
}

TEST(ModelSelectionTest, SelectionModesApplyWithoutSwitchingOnRemoveAndChordKeepsActiveDomain)
{
    ModelSelection selection;
    selection.syncTopology(makeTopology(2u, 1u));
    selection.setActiveDomain(SelectionDomain::Face);

    const ElementAddress face0{ ElementKind::Face, 0u };
    const ElementAddress face1{ ElementKind::Face, 1u };
    const ElementAddress edge0{ ElementKind::Edge, 0u };

    selection.selectElement(face0, SelectionMode::Replace);
    selection.selectElement(face1, SelectionMode::Add);
    EXPECT_EQ(selection.elements().faces().count(), 2u);

    // Toggle/Remove on another element domain act only on their own set; Remove never switches the active domain.
    const SelectionChange remove_absent = selection.selectElement(edge0, SelectionMode::Remove);
    EXPECT_FALSE(remove_absent.any());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Face);
    EXPECT_EQ(selection.elements().faces().count(), 2u);

    const SelectionChange add_edge = selection.selectElement(edge0, SelectionMode::Add);
    EXPECT_TRUE(add_edge.activeDomainChanged());
    EXPECT_TRUE(hasElementSelectionChange(add_edge));
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Edge);
    EXPECT_EQ(selection.elements().faces().count(), 2u);

    const SelectionChange remove_edge = selection.selectElement(edge0, SelectionMode::Remove);
    EXPECT_FALSE(remove_edge.activeDomainChanged());
    EXPECT_TRUE(hasElementSelectionChange(remove_edge));
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Edge);
    EXPECT_TRUE(selection.elements().edges().empty());
    EXPECT_EQ(selection.elements().faces().count(), 2u)
      << "removing from Edge must not clear the retained Face set";

    // A Part-mode triangle chord clears non-triangle domains but keeps Part active.
    selection.setActiveDomain(SelectionDomain::Part);
    selection.selectNode(0u);
    const SelectionChange chord = selection.selectTriangleChord(0u, 3u, SelectionMode::Toggle);
    EXPECT_FALSE(chord.activeDomainChanged());
    EXPECT_TRUE(hasNodeSelectionChange(chord));
    EXPECT_TRUE(hasTriangleSelectionChange(chord));
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Part);
    EXPECT_FALSE(selection.selectedNode().has_value());
    ASSERT_EQ(selection.selectedTriangles().size(), 1u);
    EXPECT_EQ(selection.selectedTriangles()[0].triangle, 3u);

    // A chord Toggle on the same triangle removes it without switching the active domain.
    const SelectionChange chord_off = selection.selectTriangleChord(0u, 3u, SelectionMode::Toggle);
    EXPECT_FALSE(chord_off.activeDomainChanged());
    EXPECT_TRUE(selection.selectedTriangles().empty());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Part);
}
