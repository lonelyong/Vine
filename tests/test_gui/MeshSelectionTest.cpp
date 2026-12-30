#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>

#include <vector>

#include <vine/appfw/Selection.hpp>

#include "MeshSelection.hpp"

namespace
{

using namespace meshstudio;

std::vector<std::uint32_t> nodesOf(const MeshSelection& selection)
{
    const std::span<const std::uint32_t> nodes = selection.selectedNodes();
    return { nodes.begin(), nodes.end() };
}

std::vector<kit::TriangleRef> trianglesOf(const MeshSelection& selection)
{
    const std::span<const kit::TriangleRef> triangles = selection.selectedTriangles();
    return { triangles.begin(), triangles.end() };
}

} // namespace

TEST(MeshSelectionTest, NodeAndTriangleDomainsStayExclusive)
{
    MeshSelection selection;
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Node);

    const SelectionChange node_selected = selection.selectNode(0u);
    EXPECT_TRUE(hasNodeSelectionChange(node_selected));
    EXPECT_EQ(nodesOf(selection), std::vector<std::uint32_t>{ 0u });

    // Switching to Triangle drops the node selection and reports the domain change.
    const SelectionChange to_triangle = selection.setActiveDomain(SelectionDomain::Triangle);
    EXPECT_TRUE(to_triangle.activeDomainChanged());
    EXPECT_TRUE(hasNodeSelectionChange(to_triangle));
    EXPECT_TRUE(selection.selectedNodes().empty());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Triangle);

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

    // Selecting a node clears the triangle set and makes Node active again.
    const SelectionChange node_again = selection.selectNode(1u);
    EXPECT_TRUE(hasNodeSelectionChange(node_again));
    EXPECT_TRUE(node_again.activeDomainChanged());
    EXPECT_TRUE(hasTriangleSelectionChange(node_again));
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Node);
    EXPECT_EQ(nodesOf(selection), std::vector<std::uint32_t>{ 1u });
    EXPECT_TRUE(selection.selectedTriangles().empty());

    // clearAll clears every selection fact but keeps the active domain.
    selection.setActiveDomain(SelectionDomain::Triangle);
    selection.selectTriangle(0u, 0u, SelectionMode::Replace);
    const SelectionChange cleared = selection.clearAll();
    EXPECT_TRUE(hasNodeSelectionChange(cleared) || hasTriangleSelectionChange(cleared));
    EXPECT_TRUE(selection.selectedNodes().empty());
    EXPECT_TRUE(selection.selectedTriangles().empty());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Triangle);
}

TEST(MeshSelectionTest, RemoveIsPureAndTheTriangleChordKeepsTheActiveDomain)
{
    MeshSelection selection;

    // Remove of an absent triangle reports no change and keeps Node active.
    const SelectionChange remove_absent = selection.selectTriangle(0u, 7u, SelectionMode::Remove);
    EXPECT_FALSE(remove_absent.any());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Node);

    // A Part-mode Ctrl-click chord clears the node selection, edits the triangle set and keeps Node active.
    selection.selectNode(0u);
    const SelectionChange chord = selection.selectTriangleChord(0u, 4u, SelectionMode::Toggle);
    EXPECT_FALSE(chord.activeDomainChanged());
    EXPECT_TRUE(hasNodeSelectionChange(chord));
    EXPECT_TRUE(hasTriangleSelectionChange(chord));
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Node);
    EXPECT_TRUE(selection.selectedNodes().empty());
    EXPECT_EQ(selection.selectedTriangles().size(), 1u);

    const SelectionChange chord_add = selection.selectTriangleChord(0u, 5u, SelectionMode::Add);
    EXPECT_FALSE(chord_add.activeDomainChanged());
    EXPECT_TRUE(hasTriangleSelectionChange(chord_add));
    EXPECT_EQ(selection.selectedTriangles().size(), 2u);

    // A Remove chord only removes that triangle and does not touch the active domain.
    const SelectionChange remove_chord = selection.selectTriangleChord(0u, 4u, SelectionMode::Remove);
    EXPECT_FALSE(remove_chord.activeDomainChanged());
    EXPECT_FALSE(hasNodeSelectionChange(remove_chord));
    EXPECT_TRUE(hasTriangleSelectionChange(remove_chord));
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Node);
    EXPECT_EQ(selection.selectedTriangles().size(), 1u);
}

TEST(MeshSelectionTest, NodesFormADeterministicSetWithTheSharedModes)
{
    MeshSelection selection;

    const std::uint32_t first[] = { 3u, 1u, 3u };
    const SelectionChange replaced  = selection.selectNodes(first, SelectionMode::Replace);
    EXPECT_TRUE(hasNodeSelectionChange(replaced));
    EXPECT_EQ(nodesOf(selection), (std::vector<std::uint32_t>{ 1u, 3u }));

    const std::uint32_t extra[] = { 0u, 3u };
    const SelectionChange added = selection.selectNodes(extra, SelectionMode::Add);
    EXPECT_TRUE(hasNodeSelectionChange(added));
    EXPECT_EQ(nodesOf(selection), (std::vector<std::uint32_t>{ 0u, 1u, 3u }));

    const std::uint32_t remove[] = { 1u };
    EXPECT_FALSE(selection.selectNodes(remove, SelectionMode::Remove).activeDomainChanged());
    EXPECT_EQ(nodesOf(selection), (std::vector<std::uint32_t>{ 0u, 3u }));

    const std::uint32_t toggle[] = { 2u, 3u };
    EXPECT_TRUE(hasNodeSelectionChange(selection.selectNodes(toggle, SelectionMode::Toggle)));
    EXPECT_EQ(nodesOf(selection), (std::vector<std::uint32_t>{ 0u, 2u }));

    // Selecting a triangle clears the node set and switches the active domain.
    selection.selectTriangle(0u, 0u, SelectionMode::Replace);
    EXPECT_TRUE(selection.selectedNodes().empty());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Triangle);

    // Node selection returns to the Node domain and clears the triangle set.
    const SelectionChange node_back = selection.selectNode(2u);
    EXPECT_TRUE(node_back.activeDomainChanged());
    EXPECT_TRUE(hasTriangleSelectionChange(node_back));
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Node);
    EXPECT_EQ(nodesOf(selection), (std::vector<std::uint32_t>{ 2u }));
    EXPECT_TRUE(selection.selectedTriangles().empty());

    // An empty replacement clears the node set in the Node domain.
    const SelectionChange cleared = selection.selectNodes({}, SelectionMode::Replace);
    EXPECT_TRUE(hasNodeSelectionChange(cleared));
    EXPECT_TRUE(selection.selectedNodes().empty());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Node);
}

TEST(MeshSelectionTest, TrianglesFormADeterministicSetWithTheSharedModes)
{
    MeshSelection selection;

    const kit::TriangleRef first[] = { kit::TriangleRef{ 1u, 2u }, kit::TriangleRef{ 0u, 5u }, kit::TriangleRef{ 1u, 2u } };
    const SelectionChange replaced  = selection.selectTriangles(first, SelectionMode::Replace);
    EXPECT_TRUE(hasTriangleSelectionChange(replaced));
    EXPECT_TRUE(replaced.activeDomainChanged());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Triangle);
    EXPECT_TRUE(selection.selectedNodes().empty());
    EXPECT_EQ(trianglesOf(selection), (std::vector<kit::TriangleRef>{ { 0u, 5u }, { 1u, 2u } }));

    const kit::TriangleRef extra[] = { kit::TriangleRef{ 0u, 1u }, kit::TriangleRef{ 1u, 2u } };
    const SelectionChange added    = selection.selectTriangles(extra, SelectionMode::Add);
    EXPECT_TRUE(hasTriangleSelectionChange(added));
    EXPECT_EQ(trianglesOf(selection), (std::vector<kit::TriangleRef>{ { 0u, 1u }, { 0u, 5u }, { 1u, 2u } }));

    const kit::TriangleRef remove[] = { kit::TriangleRef{ 0u, 5u } };
    EXPECT_FALSE(selection.selectTriangles(remove, SelectionMode::Remove).activeDomainChanged());
    EXPECT_EQ(trianglesOf(selection), (std::vector<kit::TriangleRef>{ { 0u, 1u }, { 1u, 2u } }));

    const kit::TriangleRef toggle[] = { kit::TriangleRef{ 1u, 0u }, kit::TriangleRef{ 1u, 2u } };
    EXPECT_TRUE(hasTriangleSelectionChange(selection.selectTriangles(toggle, SelectionMode::Toggle)));
    EXPECT_EQ(trianglesOf(selection), (std::vector<kit::TriangleRef>{ { 0u, 1u }, { 1u, 0u } }));

    // Selecting nodes replaces the active domain and clears the triangle set.
    const SelectionChange node_back = selection.selectNode(2u);
    EXPECT_TRUE(node_back.activeDomainChanged());
    EXPECT_TRUE(hasNodeSelectionChange(node_back));
    EXPECT_TRUE(hasTriangleSelectionChange(node_back));
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Node);
    EXPECT_TRUE(selection.selectedTriangles().empty());

    // An empty replacement clears the triangle set in the Triangle domain.
    selection.setActiveDomain(SelectionDomain::Triangle);
    selection.selectTriangles(first, SelectionMode::Replace);
    const SelectionChange cleared = selection.selectTriangles({}, SelectionMode::Replace);
    EXPECT_TRUE(hasTriangleSelectionChange(cleared));
    EXPECT_TRUE(selection.selectedTriangles().empty());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Triangle);
}
