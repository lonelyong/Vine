#include <gtest/gtest.h>

#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/brep/TopologyMap.hpp>
#include <vine/geom/spatial/Aabb.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/models/LineMesh.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/TriangleMesh.hpp>

#include "ModelDisplay.hpp"
#include "ModelElements.hpp"

namespace
{

using namespace meshstudio;

vn::sptr<const vn::brep::TopologyMap> makeTopology(std::vector<vn::brep::ElementRecord> faces,
                                                   std::vector<vn::brep::ElementRecord> edges = {})
{
    return vn::make_shared<vn::brep::TopologyMap>(std::move(faces), std::move(edges));
}

vn::brep::ElementRecord spanned(std::uint32_t entry, std::uint32_t first, std::uint32_t count)
{
    vn::brep::ElementRecord record;
    record.span = vn::brep::ElementSpan{ entry, first, count, vn::geom::spatial::Aabbf(0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f) };
    return record;
}

vn::sptr<vn::graphics::Geometry> dummyGeometry()
{
    return vn::make_shared<vn::graphics::Geometry>();
}

} // namespace

TEST(ModelElementsTest, DisplayMapResolvesHitsAndSharedPlacements)
{
    auto topology = makeTopology({ spanned(0u, 0u, 2u), spanned(1u, 0u, 2u) }, { spanned(2u, 0u, 1u) });
    auto g0 = dummyGeometry();
    auto g1 = dummyGeometry();
    auto g2 = dummyGeometry();

    ElementDisplayMap map;
    map.build(topology, { ElementPlacement{ g0, 0u, 0u, ElementKind::Face },
                          ElementPlacement{ g1, 1u, 0u, ElementKind::Face },
                          ElementPlacement{ g2, 0u, 2u, ElementKind::Edge } });

    ASSERT_EQ(map.placements().size(), 3u);
    EXPECT_NE(map.topology(), nullptr);
    EXPECT_FALSE(map.empty());

    EXPECT_EQ(map.resolve(0u, 0u, 1u), (ElementAddress{ ElementKind::Face, 0u }));
    EXPECT_EQ(map.resolve(1u, 0u, 1u), (ElementAddress{ ElementKind::Face, 0u }));
    EXPECT_EQ(map.resolve(2u, 0u, 0u), (ElementAddress{ ElementKind::Edge, 0u }));
    EXPECT_FALSE(map.resolve(0u, 1u, 0u).has_value()) << "a chunk entry has only primitive 0 mapped";
    EXPECT_FALSE(map.resolve(0u, 0u, 2u).has_value()) << "ordinal past the span is not mapped";
    EXPECT_EQ(map.resolve(g0.get(), 0u, 1u), (ElementAddress{ ElementKind::Face, 0u }));
    EXPECT_FALSE(map.resolve(g0.get(), 0u, 2u).has_value());

    const std::span<const std::uint32_t> shared = map.placementsOf(ElementAddress{ ElementKind::Face, 0u });
    ASSERT_EQ(shared.size(), 2u);
    EXPECT_EQ(shared[0], 0u);
    EXPECT_EQ(shared[1], 1u);
    const std::span<const std::uint32_t> edge = map.placementsOf(ElementAddress{ ElementKind::Edge, 0u });
    ASSERT_EQ(edge.size(), 1u);
    EXPECT_EQ(edge[0], 2u);
    EXPECT_TRUE(map.placementsOf(ElementAddress{ ElementKind::Face, 1u }).empty());
    ASSERT_NE(map.placementOf(g0.get()), nullptr);
    EXPECT_EQ(map.placementOf(g0.get())->node, 0u);
    EXPECT_EQ(map.placementOf(g0.get())->entry, 0u);
    EXPECT_EQ(map.placementOf(nullptr), nullptr);

    ASSERT_EQ(map.placementRanges(0u).size(), 1u);
    EXPECT_EQ(map.placementRanges(0u)[0].first_ordinal, 0u);
    EXPECT_EQ(map.placementRanges(0u)[0].count, 2u);
    EXPECT_TRUE(map.placementRanges(99u).empty());
}

TEST(ModelElementsTest, SelectionAndHighlightPlanKeepSharedPlacementsIndependent)
{
    auto topology = makeTopology({ spanned(0u, 0u, 2u), spanned(0u, 2u, 2u), spanned(0u, 4u, 2u) });
    ElementDisplayMap map;
    map.build(topology, { ElementPlacement{ dummyGeometry(), 0u, 0u, ElementKind::Face },
                          ElementPlacement{ dummyGeometry(), 1u, 0u, ElementKind::Face } });

    ElementSelection selection;
    selection.resize(3u, 0u);
    selection.setActiveKind(PickKind::Face);
    EXPECT_EQ(selection.activeKind(), PickKind::Face);

    selection.setSelected(ElementAddress{ ElementKind::Face, 1u });
    EXPECT_TRUE(selection.isSelected(ElementAddress{ ElementKind::Face, 1u }));

    const auto visible_all = [](std::uint32_t) { return true; };
    std::vector<PlacementHighlight> partial = planPlacementHighlights(selection, map, visible_all);
    ASSERT_EQ(partial.size(), 2u) << "a shared entry highlights every placement of the element";
    for (const PlacementHighlight& highlight : partial) {
        EXPECT_EQ(highlight.state, HighlightState::Partial);
        ASSERT_EQ(highlight.spans.size(), 1u);
        EXPECT_EQ(highlight.spans[0].first_ordinal, 2u);
        EXPECT_EQ(highlight.spans[0].count, 2u);
    }

    for (std::uint32_t ordinal = 0u; ordinal < 3u; ++ordinal) {
        selection.setSelected(ElementAddress{ ElementKind::Face, ordinal }, true);
    }
    const std::vector<PlacementHighlight> all = planPlacementHighlights(selection, map, visible_all);
    ASSERT_EQ(all.size(), 2u);
    for (const PlacementHighlight& highlight : all) {
        EXPECT_EQ(highlight.state, HighlightState::All);
        EXPECT_TRUE(highlight.spans.empty());
    }

    // One hidden placement keeps the element selected through the other; hiding both prunes it.
    selection.clear();
    selection.setSelected(ElementAddress{ ElementKind::Face, 0u });
    selection.pruneHidden(map, [](std::uint32_t placement) { return placement == 0u; });
    EXPECT_TRUE(selection.isSelected(ElementAddress{ ElementKind::Face, 0u }));
    selection.pruneHidden(map, [](std::uint32_t) { return false; });
    EXPECT_FALSE(selection.isSelected(ElementAddress{ ElementKind::Face, 0u }));

    // Ctrl+A fills only the active kind's visible elements.
    selection.setSelected(ElementAddress{ ElementKind::Edge, 0u });
    selection.selectAllVisible(ElementKind::Face, map, [](std::uint32_t placement) { return placement == 1u; });
    EXPECT_EQ(selection.faces().count(), 3u);
    EXPECT_TRUE(selection.edges().empty());
    selection.selectAllVisible(ElementKind::Face, map, [](std::uint32_t) { return false; });
    EXPECT_TRUE(selection.faces().empty());

    // Bitset tail bits stay outside count() and ordinal range.
    ElementBitset bits;
    bits.resize(3u);
    bits.setAll();
    EXPECT_EQ(bits.count(), 3u);
    EXPECT_FALSE(bits.test(3u));
    bits.toggle(1u);
    EXPECT_EQ(bits.count(), 2u);
}

TEST(ModelElementsTest, DisplayBuilderPartitionsFaceAndEdgeEntriesSharingBuffers)
{
    auto triangle = vn::make_shared<vn::models::TriangleMesh>();
    triangle->setPositions({ { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f } });
    triangle->setIndices({ 0u, 1u, 2u });
    auto line = vn::make_shared<vn::models::LineMesh>();
    line->setPositions({ { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f } });
    line->setIndices({ 0u, 1u, 1u, 2u });

    vn::models::Model model;
    vn::models::Model::Node node;
    node.name   = u8"solid";
    node.meshes = { 0u, 1u };
    vn::models::Model::Entry face_entry;
    face_entry.mesh = triangle;
    vn::models::Model::Entry edge_entry;
    edge_entry.mesh = line;
    model.setRoot(0u);
    model.setNodes({ node });
    model.setMeshes({ face_entry, edge_entry });

    const ModelDisplay display = buildModelDisplay(model);
    ASSERT_NE(display.faces.root, nullptr);
    ASSERT_NE(display.edges.root, nullptr);
    EXPECT_EQ(display.faces.geometries, 1u);
    EXPECT_EQ(display.edges.geometries, 1u);
    EXPECT_TRUE(display.hasEdges());
    ASSERT_EQ(display.placements.size(), 2u);
    EXPECT_EQ(display.placements[0].kind, ElementKind::Face);
    EXPECT_EQ(display.placements[0].node, 0u);
    EXPECT_EQ(display.placements[0].entry, 0u);
    EXPECT_EQ(display.placements[1].kind, ElementKind::Edge);
    EXPECT_EQ(display.placements[1].node, 0u);
    EXPECT_EQ(display.placements[1].entry, 1u);

    ASSERT_NE(display.placements[0].geometry, nullptr);
    ASSERT_NE(display.placements[1].geometry, nullptr);
    EXPECT_EQ(display.placements[0].geometry->buffer(0)->values.get(), triangle->positionsBuffer().get());
    EXPECT_EQ(display.placements[1].geometry->buffer(0)->values.get(), line->positionsBuffer().get());
    ASSERT_NE(display.placements[0].geometry->primitive(0u), nullptr);
    ASSERT_NE(display.placements[1].geometry->primitive(0u), nullptr);
    EXPECT_EQ(display.placements[0].geometry->primitive(0u)->topology, vn::graphics::Topology::Triangles);
    EXPECT_EQ(display.placements[1].geometry->primitive(0u)->topology, vn::graphics::Topology::Lines);
}

TEST(ModelElementsTest, APlacementIsVisibleOnlyThroughItsSceneRootAndVisibleAncestors)
{
    vn::graphics::Scene scene;
    auto root = vn::make_shared<vn::graphics::Group>();
    auto leaf = dummyGeometry();
    root->addChild(leaf);
    scene.setRoot(root);
    EXPECT_TRUE(placementVisible(leaf.get(), scene));

    root->setVisible(false);
    EXPECT_FALSE(placementVisible(leaf.get(), scene));
    root->setVisible(true);
    scene.setVisible(false);
    EXPECT_FALSE(placementVisible(leaf.get(), scene));
}

TEST(ModelElementsTest, TwoHundredThousandFacesAndEdgesSelectAndPlanByPlacement)
{
    // The target B-rep scale as a headless structural check: 200,000 faces and 200,000 edges share two chunk
    // placements, so select-all, pruning and the highlight plan stay placement-bounded rather than element-bounded.
    constexpr std::uint32_t kFaces = 200'000u;
    constexpr std::uint32_t kEdges = 200'000u;
    std::vector<vn::brep::ElementRecord> faces(kFaces);
    std::vector<vn::brep::ElementRecord> edges(kEdges);
    for (std::uint32_t ordinal = 0u; ordinal < kFaces; ++ordinal) {
        faces[ordinal].span = vn::brep::ElementSpan{ 0u, ordinal, 1u, vn::geom::spatial::Aabbf(0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f) };
    }
    for (std::uint32_t ordinal = 0u; ordinal < kEdges; ++ordinal) {
        edges[ordinal].span = vn::brep::ElementSpan{ 1u, ordinal, 1u, vn::geom::spatial::Aabbf(0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f) };
    }
    auto topology = makeTopology(std::move(faces), std::move(edges));
    auto face_geometry = dummyGeometry();
    auto edge_geometry = dummyGeometry();

    ElementDisplayMap map;
    map.build(topology, { ElementPlacement{ face_geometry, 0u, 0u, ElementKind::Face },
                          ElementPlacement{ edge_geometry, 0u, 1u, ElementKind::Edge } });
    ASSERT_EQ(map.placements().size(), 2u);
    EXPECT_EQ(map.resolve(0u, 0u, kFaces - 1u), (ElementAddress{ ElementKind::Face, kFaces - 1u }));
    EXPECT_FALSE(map.resolve(0u, 0u, kFaces).has_value());
    EXPECT_EQ(map.resolve(1u, 0u, kEdges - 1u), (ElementAddress{ ElementKind::Edge, kEdges - 1u }));

    ElementSelection selection;
    selection.resize(topology->faceCount(), topology->edgeCount());
    const auto visible = [](std::uint32_t) { return true; };

    selection.selectAllVisible(ElementKind::Face, map, visible);
    EXPECT_EQ(selection.faces().count(), kFaces);
    EXPECT_TRUE(selection.edges().empty());
    selection.selectAllVisible(ElementKind::Edge, map, visible);
    EXPECT_EQ(selection.faces().count(), kFaces);
    EXPECT_EQ(selection.edges().count(), kEdges);

    const std::vector<PlacementHighlight> all = planPlacementHighlights(selection, map, visible);
    ASSERT_EQ(all.size(), 2u);
    EXPECT_EQ(all[0].state, HighlightState::All);
    EXPECT_EQ(all[1].state, HighlightState::All);
    EXPECT_TRUE(all[0].spans.empty());
    EXPECT_TRUE(all[1].spans.empty());

    // One unselected face makes that placement partial with one selected span; the edge placement stays All.
    selection.setSelected(ElementAddress{ ElementKind::Face, 12345u }, false);
    const std::vector<PlacementHighlight> partial = planPlacementHighlights(selection, map, visible);
    ASSERT_EQ(partial.size(), 2u);
    EXPECT_EQ(partial[0].state, HighlightState::Partial);
    ASSERT_EQ(partial[0].spans.size(), 2u) << "the hole splits the selected run into two contiguous spans";
    EXPECT_EQ(partial[0].spans[0].first_ordinal, 0u);
    EXPECT_EQ(partial[0].spans[0].count, 12345u);
    EXPECT_EQ(partial[0].spans[1].first_ordinal, 12346u);
    EXPECT_EQ(partial[0].spans[1].count, kFaces - 12346u);
    EXPECT_EQ(partial[1].state, HighlightState::All);
}
