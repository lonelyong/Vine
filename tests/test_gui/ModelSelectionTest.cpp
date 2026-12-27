#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <optional>

#include <vine/appfw/Selection.hpp>

#include "ModelSelection.hpp"

namespace
{

using namespace meshstudio;

} // namespace

TEST(ModelSelectionTest, PartAndTriangleDomainsStayExclusive)
{
    ModelSelection selection;
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Part);

    const SelectionChange node_selected = selection.selectNode(0u);
    EXPECT_TRUE(hasNodeSelectionChange(node_selected));
    EXPECT_EQ(selection.selectedNode(), std::optional<std::uint32_t>(0u));

    // Switching to Triangle drops the node selection and reports the domain change.
    const SelectionChange to_triangle = selection.setActiveDomain(SelectionDomain::Triangle);
    EXPECT_TRUE(to_triangle.activeDomainChanged());
    EXPECT_TRUE(hasNodeSelectionChange(to_triangle));
    EXPECT_FALSE(selection.selectedNode().has_value());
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

    // Selecting a node clears the triangle set and makes Part active again.
    const SelectionChange node_again = selection.selectNode(1u);
    EXPECT_TRUE(hasNodeSelectionChange(node_again));
    EXPECT_TRUE(node_again.activeDomainChanged());
    EXPECT_TRUE(hasTriangleSelectionChange(node_again));
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Part);
    EXPECT_EQ(selection.selectedNode(), std::optional<std::uint32_t>(1u));
    EXPECT_TRUE(selection.selectedTriangles().empty());

    // clearAll clears every selection fact but keeps the active domain.
    selection.setActiveDomain(SelectionDomain::Triangle);
    selection.selectTriangle(0u, 0u, SelectionMode::Replace);
    const SelectionChange cleared = selection.clearAll();
    EXPECT_TRUE(hasNodeSelectionChange(cleared) || hasTriangleSelectionChange(cleared));
    EXPECT_FALSE(selection.selectedNode().has_value());
    EXPECT_TRUE(selection.selectedTriangles().empty());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Triangle);
}

TEST(ModelSelectionTest, RemoveIsPureAndTheTriangleChordKeepsTheActiveDomain)
{
    ModelSelection selection;

    // Remove of an absent triangle reports no change and keeps Part active.
    const SelectionChange remove_absent = selection.selectTriangle(0u, 7u, SelectionMode::Remove);
    EXPECT_FALSE(remove_absent.any());
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Part);

    // A Part-mode Ctrl-click chord clears the node selection, edits the triangle set and keeps Part active.
    selection.selectNode(0u);
    const SelectionChange chord = selection.selectTriangleChord(0u, 4u, SelectionMode::Toggle);
    EXPECT_FALSE(chord.activeDomainChanged());
    EXPECT_TRUE(hasNodeSelectionChange(chord));
    EXPECT_TRUE(hasTriangleSelectionChange(chord));
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Part);
    EXPECT_FALSE(selection.selectedNode().has_value());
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
    EXPECT_EQ(selection.activeDomain(), SelectionDomain::Part);
    EXPECT_EQ(selection.selectedTriangles().size(), 1u);
}
