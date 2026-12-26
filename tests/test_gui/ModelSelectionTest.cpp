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
    selection.setActiveKind(PickKind::Part);

    const SelectionChange node_selected = selection.selectNode(0u);
    EXPECT_TRUE(node_selected.node);
    EXPECT_EQ(selection.selectedNode(), std::optional<std::uint32_t>(0u));

    // Switching to an element domain drops the point selection and reports the kind change.
    const SelectionChange to_face = selection.setActiveKind(PickKind::Face);
    EXPECT_TRUE(to_face.active_kind);
    EXPECT_TRUE(to_face.node);
    EXPECT_FALSE(selection.selectedNode().has_value());
    EXPECT_EQ(selection.activeKind(), PickKind::Face);

    const SelectionChange face_selected = selection.selectElement(ElementAddress{ ElementKind::Face, 0u }, false);
    EXPECT_TRUE(face_selected.elements);
    EXPECT_EQ(selection.elements().faces().count(), 1u);

    // Face <-> Edge keeps both element bitsets; switching to an element kind has no point selection to clear.
    const SelectionChange to_edge = selection.setActiveKind(PickKind::Edge);
    EXPECT_TRUE(to_edge.active_kind);
    EXPECT_FALSE(to_edge.elements);
    EXPECT_EQ(selection.elements().faces().count(), 1u);
    EXPECT_TRUE(selection.elements().edges().empty());

    const SelectionChange edge_selected = selection.selectElement(ElementAddress{ ElementKind::Edge, 0u }, false);
    EXPECT_TRUE(edge_selected.elements);
    EXPECT_EQ(selection.elements().faces().count(), 1u);
    EXPECT_EQ(selection.elements().edges().count(), 1u);

    // Entering the point domain clears element selection; Triangle still holds a triangle set.
    const SelectionChange to_triangle = selection.setActiveKind(PickKind::Triangle);
    EXPECT_TRUE(to_triangle.active_kind);
    EXPECT_TRUE(to_triangle.elements);
    EXPECT_TRUE(selection.elements().empty());

    const SelectionChange triangle_selected = selection.selectTriangle(0u, 3u, false);
    EXPECT_TRUE(triangle_selected.triangles);
    ASSERT_EQ(selection.selectedTriangles().size(), 1u);
    EXPECT_EQ(selection.selectedTriangles()[0].triangle, 3u);

    // Replacing and toggling are one operation with different additive flags.
    const SelectionChange triangle_replaced = selection.selectTriangle(0u, 4u, false);
    EXPECT_TRUE(triangle_replaced.triangles);
    ASSERT_EQ(selection.selectedTriangles().size(), 1u);
    EXPECT_EQ(selection.selectedTriangles()[0].triangle, 4u);
    const SelectionChange triangle_toggled = selection.selectTriangle(0u, 5u, true);
    EXPECT_TRUE(triangle_toggled.triangles);
    EXPECT_EQ(selection.selectedTriangles().size(), 2u);
    selection.selectTriangle(0u, 5u, true);
    EXPECT_EQ(selection.selectedTriangles().size(), 1u);

    // Switching to Part keeps the triangle set cleared; selecting a node also makes Part active.
    const SelectionChange to_part = selection.setActiveKind(PickKind::Part);
    EXPECT_TRUE(to_part.active_kind);
    EXPECT_TRUE(to_part.triangles);
    EXPECT_TRUE(selection.selectedTriangles().empty());

    selection.setActiveKind(PickKind::Face);
    selection.selectElement(ElementAddress{ ElementKind::Face, 0u }, false);
    const SelectionChange node_again = selection.selectNode(1u);
    EXPECT_TRUE(node_again.node);
    EXPECT_TRUE(node_again.active_kind);
    EXPECT_TRUE(node_again.elements);
    EXPECT_EQ(selection.activeKind(), PickKind::Part);
    EXPECT_EQ(selection.selectedNode(), std::optional<std::uint32_t>(1u));
    EXPECT_TRUE(selection.elements().empty());

    // clearAll clears every selection fact but keeps the active kind.
    selection.setActiveKind(PickKind::Triangle);
    selection.selectTriangle(0u, 0u, false);
    selection.setActiveKind(PickKind::Face);
    selection.selectElement(ElementAddress{ ElementKind::Face, 0u }, false);
    selection.selectNode(1u);
    selection.setActiveKind(PickKind::Face);
    selection.selectElement(ElementAddress{ ElementKind::Face, 0u }, false);
    const SelectionChange cleared = selection.clearAll();
    EXPECT_TRUE(cleared.node || cleared.elements || cleared.triangles);
    EXPECT_FALSE(selection.selectedNode().has_value());
    EXPECT_TRUE(selection.selectedTriangles().empty());
    EXPECT_TRUE(selection.elements().empty());
    EXPECT_EQ(selection.activeKind(), PickKind::Face);
}

TEST(ModelSelectionTest, TopologySyncPairsSelectionAndAppliesTheOpeningKind)
{
    ModelSelection selection;
    const auto first  = makeTopology(3u, 2u);
    const auto second = makeTopology(3u, 2u);

    EXPECT_EQ(selection.activeKind(), PickKind::Part);
    const SelectionChange opened = selection.syncTopology(first);
    EXPECT_TRUE(opened.elements);
    EXPECT_TRUE(opened.active_kind);
    EXPECT_EQ(selection.activeKind(), PickKind::Face) << "a topology-backed document opens in Face mode";
    EXPECT_EQ(selection.topology(), first.get());
    EXPECT_EQ(selection.elements().faces().size(), 3u);
    EXPECT_EQ(selection.elements().edges().size(), 2u);

    // Syncing the same map instance is a no-op (a Preserve rebuild keeps the selection).
    selection.setActiveKind(PickKind::Edge);
    selection.selectElement(ElementAddress{ ElementKind::Edge, 1u }, false);
    const SelectionChange unchanged = selection.syncTopology(first);
    EXPECT_FALSE(unchanged.any());
    EXPECT_EQ(selection.elements().edges().count(), 1u);

    // Replacing the map instance resizes/clears the bitsets but keeps the current kind after the opening choice.
    const SelectionChange replaced = selection.syncTopology(second);
    EXPECT_TRUE(replaced.elements);
    EXPECT_FALSE(replaced.active_kind);
    EXPECT_TRUE(selection.elements().empty());
    EXPECT_EQ(selection.activeKind(), PickKind::Edge);

    // Losing the topology map returns an element mode to Part and clears the element selection.
    const SelectionChange lost = selection.syncTopology({});
    EXPECT_TRUE(lost.elements);
    EXPECT_TRUE(lost.active_kind);
    EXPECT_EQ(selection.activeKind(), PickKind::Part);
    EXPECT_TRUE(selection.elements().empty());

    // A later topology map applies the opening choice again because the default was reset while topology-less.
    const SelectionChange reopened = selection.syncTopology(first);
    EXPECT_TRUE(reopened.elements);
    EXPECT_TRUE(reopened.active_kind);
    EXPECT_EQ(selection.activeKind(), PickKind::Face);
}
