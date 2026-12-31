#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/models/LineMesh.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/PbrMaterial.hpp>
#include <vine/models/TriangleMesh.hpp>

#include "MeshRegionSelection.hpp"
#include "MeshScene.hpp"
#include "MeshSelectionPopulation.hpp"

namespace
{

using namespace meshstudio;

vn::sptr<vn::models::TriangleMesh> makeTwoTriangleMesh()
{
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ { 0.0F, 0.0F, 0.0F }, { 1.0F, 0.0F, 0.0F }, { 1.0F, 1.0F, 0.0F }, { 0.0F, 1.0F, 0.0F } });
    mesh->setIndices({ 0u, 1u, 2u, 0u, 2u, 3u });
    return mesh;
}

vn::sptr<vn::models::LineMesh> makeLineMesh()
{
    auto mesh = vn::make_shared<vn::models::LineMesh>();
    mesh->setPositions({ { 0.0F, 0.0F, 0.0F }, { 1.0F, 0.0F, 0.0F } });
    mesh->setIndices({ 0u, 1u });
    return mesh;
}

vn::graphics::RegionTriangleResult triangleHit(const std::size_t triangle, const bool contained,
                                               const std::uint32_t primitive = 0u,
                                               const std::uint32_t instance =
                                                 std::numeric_limits<std::uint32_t>::max())
{
    vn::graphics::RegionTriangleResult hit;
    hit.primitiveIndex = primitive;
    hit.instanceIndex  = instance;
    hit.triangleIndex  = triangle;
    hit.contained      = contained;
    return hit;
}

vn::graphics::RegionGeometryResult geometryHit(const MeshPlacement& placement, const bool fully_contained,
                                               std::vector<vn::graphics::RegionTriangleResult> triangles)
{
    vn::graphics::RegionGeometryResult hit;
    hit.geometry        = placement.geometry;
    hit.fullyContained  = fully_contained;
    hit.triangles       = std::move(triangles);
    return hit;
}

std::vector<vn::graphics::RegionGeometryResult> singleHit(const MeshPlacement& placement, const bool fully_contained,
                                                          std::vector<vn::graphics::RegionTriangleResult> triangles)
{
    return { geometryHit(placement, fully_contained, std::move(triangles)) };
}

/// Root with two children both placing the same two-triangle entry.
vn::sptr<vn::models::Model> makeSharedEntryModel()
{
    auto model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node root;
    root.children = { 1u, 2u };
    vn::models::Model::Node left;
    left.meshes = { 0u };
    vn::models::Model::Node right;
    right.meshes = { 0u };
    vn::models::Model::Entry entry;
    entry.mesh = makeTwoTriangleMesh();
    model->setNodes({ root, left, right });
    model->setMeshes({ entry });
    model->setRoot(0u);
    return model;
}

/// Root -> node 1 with two entries.
vn::sptr<vn::models::Model> makeMultiEntryNodeModel()
{
    auto model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node root;
    root.children = { 1u };
    vn::models::Model::Node node;
    node.meshes = { 0u, 1u };
    vn::models::Model::Entry first;
    first.mesh = makeTwoTriangleMesh();
    vn::models::Model::Entry second;
    second.mesh = makeTwoTriangleMesh();
    model->setNodes({ root, node });
    model->setMeshes({ first, second });
    model->setRoot(0u);
    return model;
}

/// Root -> parent 1 -> child 2, each owning one entry.
vn::sptr<vn::models::Model> makeParentChildModel()
{
    auto model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node root;
    root.children = { 1u };
    vn::models::Model::Node parent;
    parent.meshes   = { 0u };
    parent.children = { 2u };
    vn::models::Model::Node child;
    child.meshes = { 1u };
    vn::models::Model::Entry first;
    first.mesh = makeTwoTriangleMesh();
    vn::models::Model::Entry second;
    second.mesh = makeTwoTriangleMesh();
    model->setNodes({ root, parent, child });
    model->setMeshes({ first, second });
    model->setRoot(0u);
    return model;
}

/// Root -> two parents (1, 2), both carrying the shared node 3 with one entry.
vn::sptr<vn::models::Model> makeSharedNodeParentsModel()
{
    auto model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node root;
    root.children = { 1u, 2u };
    vn::models::Model::Node first_parent;
    first_parent.children = { 3u };
    vn::models::Model::Node second_parent;
    second_parent.children = { 3u };
    vn::models::Model::Node shared;
    shared.meshes = { 0u };
    vn::models::Model::Entry entry;
    entry.mesh = makeTwoTriangleMesh();
    model->setNodes({ root, first_parent, second_parent, shared });
    model->setMeshes({ entry });
    model->setRoot(0u);
    return model;
}

/// Root -> node 1 with an opaque triangle entry and/or a zero-opacity triangle entry.
vn::sptr<vn::models::Model> makeFadedModel(const bool include_opaque_entry)
{
    auto model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node root;
    root.children = { 1u };
    vn::models::Model::Node node;
    node.meshes = include_opaque_entry ? std::vector<std::uint32_t>{ 0u, 1u } : std::vector<std::uint32_t>{ 1u };
    vn::models::Model::Entry opaque_entry;
    opaque_entry.mesh = makeTwoTriangleMesh();
    vn::models::Model::Entry faded_entry;
    faded_entry.mesh    = makeTwoTriangleMesh();
    auto faded_material = vn::make_shared<vn::models::PbrMaterial>();
    faded_material->setOpacity(0.0F);
    faded_entry.material = faded_material;
    model->setNodes({ root, node });
    model->setMeshes({ opaque_entry, faded_entry });
    model->setRoot(0u);
    return model;
}

/// Root -> node 1 with one triangle entry and one line-only entry.
vn::sptr<vn::models::Model> makeTriangleAndLineModel()
{
    auto model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node root;
    root.children = { 1u };
    vn::models::Model::Node node;
    node.meshes = { 0u, 1u };
    vn::models::Model::Entry triangles;
    triangles.mesh = makeTwoTriangleMesh();
    vn::models::Model::Entry lines;
    lines.mesh = makeLineMesh();
    model->setNodes({ root, node });
    model->setMeshes({ triangles, lines });
    model->setRoot(0u);
    return model;
}

vn::sptr<vn::models::Model> makeLineOnlyModel()
{
    auto model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node root;
    root.children = { 1u };
    vn::models::Model::Node node;
    node.meshes = { 0u };
    vn::models::Model::Entry entry;
    entry.mesh = makeLineMesh();
    model->setNodes({ root, node });
    model->setMeshes({ entry });
    model->setRoot(0u);
    return model;
}

} // namespace

TEST(MeshRegionSelectionTest, TriangleCandidatesFilterRuleDeduplicateSharedEntriesAndRespectThePlacementContract)
{
    const auto model = makeSharedEntryModel();
    MeshScene scene;
    scene.build(*model);
    ASSERT_EQ(scene.placements().size(), 2u);
    const MeshPlacement& first  = scene.placements()[0];
    const MeshPlacement& second = scene.placements()[1];
    ASSERT_EQ(first.entry, 0u);
    ASSERT_EQ(second.entry, 0u);
    ASSERT_NE(first.geometry.get(), second.geometry.get());

    MeshVisibility visibility;
    const std::vector<vn::graphics::RegionGeometryResult> hits{
        geometryHit(first, false, { triangleHit(1u, false), triangleHit(0u, true) }),
        geometryHit(second, false, { triangleHit(0u, true) }),
    };
    const auto crossing =
      regionselection::regionTriangleCandidates(*model, scene, visibility, hits, MeshRegionRule::Crossing);
    EXPECT_EQ(crossing, (std::vector<kit::TriangleRef>{ { 0u, 0u }, { 0u, 1u } }))
      << "shared placements collapse to one (entry, triangle) address";
    const auto enclosed =
      regionselection::regionTriangleCandidates(*model, scene, visibility, hits, MeshRegionRule::Enclosed);
    EXPECT_EQ(enclosed, (std::vector<kit::TriangleRef>{ { 0u, 0u } }));

    // A placement's primitive/instance/triangle contract is enforced, not reinterpreted as a model ordinal.
    const std::vector<vn::graphics::RegionGeometryResult> wrong_primitive{
        geometryHit(first, false, { triangleHit(0u, true, 1u, std::numeric_limits<std::uint32_t>::max()) }),
    };
    EXPECT_TRUE(regionselection::regionTriangleCandidates(*model, scene, visibility, wrong_primitive,
                                                          MeshRegionRule::Crossing)
                  .empty());
    const std::vector<vn::graphics::RegionGeometryResult> instanced{
        geometryHit(first, false, { triangleHit(0u, true, 0u, 0u) }),
    };
    EXPECT_TRUE(regionselection::regionTriangleCandidates(*model, scene, visibility, instanced,
                                                          MeshRegionRule::Crossing)
                  .empty());
    const std::vector<vn::graphics::RegionGeometryResult> bad_ordinal{
        geometryHit(first, false, { triangleHit(99u, true) }),
    };
    EXPECT_TRUE(regionselection::regionTriangleCandidates(*model, scene, visibility, bad_ordinal,
                                                          MeshRegionRule::Crossing)
                  .empty());

    std::vector<vn::graphics::RegionGeometryResult> unknown_geometry{ hits[0] };
    const auto unrelated = vn::make_shared<vn::graphics::Geometry>();
    unknown_geometry.front().geometry = unrelated;
    EXPECT_TRUE(regionselection::regionTriangleCandidates(*model, scene, visibility, unknown_geometry,
                                                          MeshRegionRule::Crossing)
                  .empty());

    // Hiding node 1 removes its placement from the visible population.
    visibility.setVisible(1u, false);
    const std::vector<vn::graphics::RegionGeometryResult> first_hit{ hits[0] };
    const auto hidden_first =
      regionselection::regionTriangleCandidates(*model, scene, visibility, first_hit, MeshRegionRule::Crossing);
    EXPECT_TRUE(hidden_first.empty());
    const std::vector<vn::graphics::RegionGeometryResult> second_hit{ hits[1] };
    const auto visible_second =
      regionselection::regionTriangleCandidates(*model, scene, visibility, second_hit, MeshRegionRule::Crossing);
    EXPECT_EQ(visible_second, (std::vector<kit::TriangleRef>{ { 0u, 0u } }));
}

TEST(MeshRegionSelectionTest, ZeroOpacityPlacementsLeaveTheBoxSelectablePopulation)
{
    const auto mixed_model = makeFadedModel(true);
    MeshScene  mixed_scene;
    mixed_scene.build(*mixed_model);
    ASSERT_EQ(mixed_scene.placements().size(), 2u);
    const MeshPlacement* opaque = nullptr;
    const MeshPlacement* faded  = nullptr;
    for (const MeshPlacement& placement : mixed_scene.placements()) {
        (placement.entry == 0u ? opaque : faded) = &placement;
    }
    ASSERT_NE(opaque, nullptr);
    ASSERT_NE(faded, nullptr);
    MeshVisibility visibility;
    EXPECT_TRUE(mixed_scene.isPlacementVisible(*opaque, visibility));
    EXPECT_FALSE(mixed_scene.isPlacementVisible(*faded, visibility))
      << "folded opacity zero is a visibility gate for picking and selection";
    EXPECT_TRUE(mixed_scene.placementHasTriangles(*faded)) << "the faded placement still holds a triangle draw";
    const auto selectable = selectionpopulation::boxSelectablePlacements(mixed_scene, visibility);
    ASSERT_EQ(selectable.size(), 1u);
    EXPECT_EQ(selectable.front(), opaque);

    const auto opaque_hit = singleHit(*opaque, true, { triangleHit(0u, true) });
    EXPECT_EQ(regionselection::regionNodeCandidates(*mixed_model, mixed_scene, visibility, opaque_hit,
                                                    MeshRegionRule::Enclosed),
              (std::vector<std::uint32_t>{ 1u }))
      << "the zero-opacity placement neither contributes nor blocks an enclosed node";
    const auto faded_hit = singleHit(*faded, true, { triangleHit(0u, true) });
    EXPECT_TRUE(regionselection::regionTriangleCandidates(*mixed_model, mixed_scene, visibility, faded_hit,
                                                          MeshRegionRule::Crossing)
                  .empty())
      << "the triangle resolver uses the same faded-placement gate";

    // Ancestor opacity folds into the same visibility gate, not only the leaf's own opacity.
    opaque->scene_node->setOpacity(0.0F);
    EXPECT_FALSE(mixed_scene.isPlacementVisible(*opaque, visibility));
    EXPECT_FALSE(selectionpopulation::hasBoxSelectablePlacement(mixed_scene, visibility));

    const auto faded_only_model = makeFadedModel(false);
    MeshScene  faded_only_scene;
    faded_only_scene.build(*faded_only_model);
    ASSERT_EQ(faded_only_scene.placements().size(), 1u);
    EXPECT_FALSE(selectionpopulation::hasBoxSelectablePlacement(faded_only_scene, visibility));
    EXPECT_TRUE(selectionpopulation::boxSelectablePlacements(faded_only_scene, visibility).empty());
}

TEST(MeshRegionSelectionTest, PlacementMappingGateIsSharedWithAvailabilityAndResolution)
{
    const auto model = makeSharedEntryModel();
    MeshScene  scene;
    scene.build(*model);
    ASSERT_EQ(scene.placements().size(), 2u);
    const MeshPlacement& first  = scene.placements()[0];
    const MeshPlacement& second = scene.placements()[1];

    MeshVisibility visibility;
    ASSERT_TRUE(scene.placementMappingValid(first));
    const vn::graphics::Primitive duplicate = *first.geometry->primitive(0u);
    first.geometry->addPrimitive(duplicate);
    EXPECT_TRUE(scene.placementHasTriangles(first));
    EXPECT_FALSE(scene.placementMappingValid(first)) << "two primitives break the single-triangle placement contract";
    EXPECT_FALSE(selectionpopulation::placementIsBoxSelectable(scene, first, visibility));
    const auto selectable = selectionpopulation::boxSelectablePlacements(scene, visibility);
    ASSERT_EQ(selectable.size(), 1u);
    EXPECT_EQ(selectable.front(), &second) << "availability uses the same population as the resolver";
    EXPECT_TRUE(selectionpopulation::hasBoxSelectablePlacement(scene, visibility));

    const auto invalid_hit = singleHit(first, true, { triangleHit(0u, true) });
    EXPECT_TRUE(regionselection::regionTriangleCandidates(*model, scene, visibility, invalid_hit,
                                                         MeshRegionRule::Crossing)
                  .empty());
    EXPECT_TRUE(regionselection::regionNodeCandidates(*model, scene, visibility, invalid_hit,
                                                      MeshRegionRule::Enclosed)
                  .empty());

    const vn::graphics::Primitive duplicate_second = *second.geometry->primitive(0u);
    second.geometry->addPrimitive(duplicate_second);
    EXPECT_FALSE(selectionpopulation::hasBoxSelectablePlacement(scene, visibility));

    // Strip/fan topology has its own ordinal and winding rule, so the single-triangle-list mapping gate rejects it.
    const auto strip_model = makeSharedEntryModel();
    MeshScene  strip_scene;
    strip_scene.build(*strip_model);
    ASSERT_EQ(strip_scene.placements().size(), 2u);
    for (const MeshPlacement& placement : strip_scene.placements()) {
        vn::graphics::Primitive strip_primitive = *placement.geometry->primitive(0u);
        strip_primitive.topology                = vn::graphics::Topology::TriangleStrip;
        placement.geometry->setPrimitive(0u, std::move(strip_primitive));
        EXPECT_FALSE(strip_scene.placementMappingValid(placement));
    }
    EXPECT_FALSE(selectionpopulation::hasBoxSelectablePlacement(strip_scene, visibility));
}

TEST(MeshRegionSelectionTest, NodeCandidatesAggregateAnyOrAllVisibleTriangleBearingPlacements)
{
    const auto multi_entry_model = makeMultiEntryNodeModel();
    MeshScene  multi_entry_scene;
    multi_entry_scene.build(*multi_entry_model);
    ASSERT_EQ(multi_entry_scene.placements().size(), 2u);
    const MeshPlacement& first  = multi_entry_scene.placements()[0];
    const MeshPlacement& second = multi_entry_scene.placements()[1];

    MeshVisibility visibility;
    const std::vector<vn::graphics::RegionGeometryResult> partial{
        geometryHit(first, true, { triangleHit(0u, true) }),
        geometryHit(second, false, { triangleHit(0u, false) }),
    };
    EXPECT_EQ(regionselection::regionNodeCandidates(*multi_entry_model, multi_entry_scene, visibility, partial,
                                                    MeshRegionRule::Crossing),
              (std::vector<std::uint32_t>{ 1u }));
    EXPECT_TRUE(regionselection::regionNodeCandidates(*multi_entry_model, multi_entry_scene, visibility, partial,
                                                      MeshRegionRule::Enclosed)
                  .empty())
      << "one outside placement prevents an enclosed node";

    const std::vector<vn::graphics::RegionGeometryResult> complete{
        geometryHit(first, true, { triangleHit(0u, true) }),
        geometryHit(second, true, { triangleHit(1u, true) }),
    };
    EXPECT_EQ(regionselection::regionNodeCandidates(*multi_entry_model, multi_entry_scene, visibility, complete,
                                                    MeshRegionRule::Enclosed),
              (std::vector<std::uint32_t>{ 1u }));

    // Parent and child are independent nodes; a hit on the child does not select its parent.
    const auto parent_child_model = makeParentChildModel();
    MeshScene  parent_child_scene;
    parent_child_scene.build(*parent_child_model);
    ASSERT_EQ(parent_child_scene.placements().size(), 2u);
    const MeshPlacement& parent_placement = parent_child_scene.placements()[0];
    const MeshPlacement& child_placement  = parent_child_scene.placements()[1];
    ASSERT_EQ(parent_placement.node, 1u);
    ASSERT_EQ(child_placement.node, 2u);
    MeshVisibility fresh_visibility;
    const std::vector<vn::graphics::RegionGeometryResult> child_only{
        geometryHit(child_placement, true, { triangleHit(0u, true) }),
    };
    EXPECT_EQ(regionselection::regionNodeCandidates(*parent_child_model, parent_child_scene, fresh_visibility,
                                                    child_only, MeshRegionRule::Crossing),
              (std::vector<std::uint32_t>{ 2u }));
    EXPECT_EQ(regionselection::regionNodeCandidates(*parent_child_model, parent_child_scene, fresh_visibility,
                                                    child_only, MeshRegionRule::Enclosed),
              (std::vector<std::uint32_t>{ 2u }));

    // A shared model node has two placements with distinct scene-node identities; hiding one parent removes one
    // placement, and the hidden placement neither contributes nor blocks an enclosed result.
    const auto shared_node_model = makeSharedNodeParentsModel();
    MeshScene  shared_node_scene;
    shared_node_scene.build(*shared_node_model);
    ASSERT_EQ(shared_node_scene.placements().size(), 2u);
    const MeshPlacement& shared_first  = shared_node_scene.placements()[0];
    const MeshPlacement& shared_second = shared_node_scene.placements()[1];
    ASSERT_EQ(shared_first.node, 3u);
    ASSERT_EQ(shared_second.node, 3u);
    EXPECT_NE(shared_first.scene_node.get(), shared_second.scene_node.get());
    EXPECT_EQ(shared_node_scene.nodeOccurrences(3u).size(), 2u);
    EXPECT_TRUE(shared_node_scene.isModelNode(shared_first.scene_node.get()));
    EXPECT_TRUE(shared_node_scene.isModelNode(shared_second.scene_node.get()))
      << "every occurrence is a model-node boundary, not only the first table entry";
    MeshVisibility fresh_shared_visibility;
    shared_node_scene.setNodeVisible(1u, false);
    EXPECT_NE(shared_node_scene.isPlacementVisible(shared_first, fresh_shared_visibility),
              shared_node_scene.isPlacementVisible(shared_second, fresh_shared_visibility))
      << "hiding one parent scene occurrence makes only its placement invisible";
    shared_node_scene.setNodeVisible(1u, true);
    shared_node_scene.setNodeVisible(3u, false);
    EXPECT_FALSE(shared_node_scene.isPlacementVisible(shared_first, fresh_shared_visibility));
    EXPECT_FALSE(shared_node_scene.isPlacementVisible(shared_second, fresh_shared_visibility))
      << "hiding a shared model node hides every scene-node occurrence of it";
    shared_node_scene.setNodeVisible(3u, true);

    MeshVisibility    parent_visibility;
    parent_visibility.setVisible(1u, false);
    EXPECT_NE(shared_node_scene.isPlacementVisible(shared_first, parent_visibility),
              shared_node_scene.isPlacementVisible(shared_second, parent_visibility));
    ASSERT_EQ(selectionpopulation::boxSelectablePlacements(shared_node_scene, parent_visibility).size(), 1u);
    const MeshPlacement& visible_shared =
      *selectionpopulation::boxSelectablePlacements(shared_node_scene, parent_visibility).front();
    const MeshPlacement& hidden_shared =
      &visible_shared == &shared_first ? shared_second : shared_first;
    const auto visible_shared_hit =
      singleHit(visible_shared, true, { triangleHit(0u, true) });
    EXPECT_EQ(regionselection::regionNodeCandidates(*shared_node_model, shared_node_scene, parent_visibility,
                                                    visible_shared_hit, MeshRegionRule::Enclosed),
              (std::vector<std::uint32_t>{ 3u }));
    const auto hidden_shared_hit =
      singleHit(hidden_shared, true, { triangleHit(0u, true) });
    EXPECT_TRUE(regionselection::regionNodeCandidates(*shared_node_model, shared_node_scene, parent_visibility,
                                                      hidden_shared_hit, MeshRegionRule::Enclosed)
                  .empty());
    parent_visibility.setVisible(3u, false);
    EXPECT_FALSE(selectionpopulation::hasBoxSelectablePlacement(shared_node_scene, parent_visibility));

    // A line-only entry on the same node is outside the population and does not block Enclosed.
    const auto line_model = makeTriangleAndLineModel();
    MeshScene  line_scene;
    line_scene.build(*line_model);
    ASSERT_EQ(line_scene.placements().size(), 2u);
    const MeshPlacement* triangle_placement = nullptr;
    for (const MeshPlacement& placement : line_scene.placements()) {
        if (line_scene.placementHasTriangles(placement)) {
            triangle_placement = &placement;
        }
        else {
            EXPECT_FALSE(line_scene.placementHasTriangles(placement));
        }
    }
    ASSERT_NE(triangle_placement, nullptr);
    const auto triangle_hit = singleHit(*triangle_placement, true, { triangleHit(0u, true) });
    EXPECT_EQ(regionselection::regionNodeCandidates(*line_model, line_scene, fresh_visibility, triangle_hit,
                                                    MeshRegionRule::Enclosed),
              (std::vector<std::uint32_t>{ 1u }));

    const auto line_only_model = makeLineOnlyModel();
    MeshScene  line_only_scene;
    line_only_scene.build(*line_only_model);
    ASSERT_EQ(line_only_scene.placements().size(), 1u);
    EXPECT_FALSE(selectionpopulation::hasBoxSelectablePlacement(line_only_scene, fresh_visibility));
    EXPECT_TRUE(selectionpopulation::boxSelectablePlacements(line_only_scene, fresh_visibility).empty());
    const auto line_only_hit = singleHit(line_only_scene.placements()[0], true, { triangleHit(0u, true) });
    EXPECT_TRUE(regionselection::regionNodeCandidates(*line_only_model, line_only_scene, fresh_visibility,
                                                      line_only_hit, MeshRegionRule::Crossing)
                  .empty());
}

TEST(MeshRegionSelectionTest, ResolutionIsDeterministicAndNeverMutatesItsInputs)
{
    const auto model = makeSharedEntryModel();
    MeshScene scene;
    scene.build(*model);
    ASSERT_EQ(scene.placements().size(), 2u);
    MeshVisibility visibility;
    visibility.setVisible(2u, false);

    const std::vector<vn::graphics::RegionGeometryResult> hits{
        geometryHit(scene.placements()[0], true, { triangleHit(1u, true), triangleHit(0u, true), triangleHit(1u, true) }),
        geometryHit(scene.placements()[0], true, { triangleHit(0u, true) }),
    };
    const auto forward =
      regionselection::regionTriangleCandidates(*model, scene, visibility, hits, MeshRegionRule::Crossing);
    EXPECT_EQ(forward, (std::vector<kit::TriangleRef>{ { 0u, 0u }, { 0u, 1u } }));

    std::vector<vn::graphics::RegionGeometryResult> reversed(hits.rbegin(), hits.rend());
    EXPECT_EQ(regionselection::regionTriangleCandidates(*model, scene, visibility, reversed, MeshRegionRule::Crossing),
              forward);
    EXPECT_EQ(regionselection::regionNodeCandidates(*model, scene, visibility, hits, MeshRegionRule::Crossing),
              (std::vector<std::uint32_t>{ 1u }));
    EXPECT_EQ(regionselection::regionNodeCandidates(*model, scene, visibility, reversed, MeshRegionRule::Crossing),
              (std::vector<std::uint32_t>{ 1u }));

    EXPECT_EQ(scene.placements().size(), 2u);
    EXPECT_EQ(visibility.hiddenNodes().size(), 1u);
    EXPECT_EQ(model->nodes().size(), 3u);
    EXPECT_EQ(model->meshes().size(), 1u);
}
