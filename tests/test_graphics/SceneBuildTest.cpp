/**
 * @brief The model -> scene bridge (see `.ai/backlog/graphics.md` §2 G1).
 *
 * `models::Model` keeps what a flat mesh loses (the node tree, per-node transforms, per-entry materials), but
 * nothing in the renderer consumed it: the only product path flattened the file into one mesh with one grey
 * material. These cases pin the conversion the renderer needs - the tree shape, the ONE-allocation rule for a mesh
 * reused in two places, and the three source material kinds.
 */

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/brep/Assembly.hpp>
#include <vine/brep/Body.hpp>
#include <vine/brep/Construction.hpp>
#include <vine/brep/Part.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/models/Box.hpp>
#include <vine/models/BrepShape.hpp>
#include <vine/models/ColorMaterial.hpp>
#include <vine/models/QuadMesh.hpp>
#include <vine/models/TriangleMesh.hpp>
#include <vine/models/Material.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/PbrMaterial.hpp>
#include <vine/models/PhongMaterial.hpp>
#include <vine/math/Transform3.hpp>

#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/MatrixTransform.hpp>
#include <vine/graphics/SceneBuild.hpp>
#include <vine/graphics/StateNode.hpp>

using vn::models::ColorMaterial;
using vn::models::TriangleMesh;
using vn::models::Model;
using vn::models::PbrMaterial;
using vn::models::PhongMaterial;
using vn::graphics::Geometry;
using vn::graphics::Group;
using vn::graphics::Material;
using vn::graphics::MatrixTransform;
using vn::graphics::sceneFromModel;

namespace
{

/**
 * @brief One triangle, named, ready to be put in a model entry.
 */
vn::sptr<TriangleMesh> makeTriangle(const char8_t* name)
{
    auto mesh = vn::make_shared<TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f{ 0.0F, 0.0F, 0.0F }, vn::math::Vec3f{ 1.0F, 0.0F, 0.0F }, vn::math::Vec3f{ 0.0F, 1.0F, 0.0F } });
    mesh->setIndices({ 0u, 1u, 2u });
    mesh->setName(name);
    return mesh;
}

/**
 * @brief The first Geometry under @p node (the conversion attaches a node's own parts before its children).
 */
const Geometry* firstGeometry(const Group& group)
{
    for (const auto& child : group.children()) {
        if (const auto* geometry = dynamic_cast<const Geometry*>(child.get())) {
            return geometry;
        }
    }
    return nullptr;
}

} // namespace

TEST(SceneBuildTest, TheTreeShapeNamesAndTransformsComeFromTheModel)
{
    Model       model;
    Model::Node root;
    root.name     = u8"world";
    root.children = { 1U };
    Model::Node child;
    child.name      = u8"link";
    child.transform = vn::math::translate<double>(1.0, 2.0, 3.0);
    child.meshes    = { 0U };
    model.setNodes({ root, child });
    model.setRoot(0U);

    Model::Entry entry;
    entry.mesh = makeTriangle(u8"body");
    model.setMeshes({ entry });

    const vn::graphics::SceneBuild scene = sceneFromModel(model);
    ASSERT_NE(scene.root, nullptr);
    EXPECT_EQ(scene.geometries, 1U);

    // The identity root stays a plain Group (no matrix multiply for nothing), named after the node.
    const auto* converted_root = dynamic_cast<const Group*>(scene.root.get());
    ASSERT_NE(converted_root, nullptr);
    EXPECT_EQ(converted_root->name(), vn::String(u8"world"));
    ASSERT_EQ(converted_root->children().size(), 1U);

    // The child carries a transform, so it is a MatrixTransform - and its geometry is named after the MESH.
    const auto* converted_child = dynamic_cast<const MatrixTransform*>(converted_root->children()[0].get());
    ASSERT_NE(converted_child, nullptr);
    EXPECT_EQ(converted_child->name(), vn::String(u8"link"));
    EXPECT_DOUBLE_EQ(converted_child->matrix()(0, 3), 1.0);
    EXPECT_DOUBLE_EQ(converted_child->matrix()(1, 3), 2.0);
    EXPECT_DOUBLE_EQ(converted_child->matrix()(2, 3), 3.0);

    const Geometry* leaf = firstGeometry(*converted_child);
    ASSERT_NE(leaf, nullptr);
    EXPECT_EQ(leaf->name(), vn::String(u8"body"));
    EXPECT_EQ(leaf->positionCount(), 3U);
    ASSERT_EQ(leaf->primitiveCount(), 1U);
    EXPECT_EQ(leaf->primitive(0)->indexCount(), 3U);
}

TEST(SceneBuildTest, TheTableNamesTheSceneNodeOfEveryModelNode)
{
    // A panel row or a selection says "part 1", and needs the scene node that model node became. The table is the
    // conversion's own answer (one slot per model node, in the model's order).
    auto        mesh = makeTriangle(u8"part");
    Model       model;
    Model::Node root;
    root.name     = u8"world";
    root.children = { 1U, 2U };
    Model::Node left;
    left.name   = u8"left";
    left.meshes = { 0U };
    Model::Node right;
    right.name      = u8"right";
    right.transform = vn::math::translate<double>(5.0, 0.0, 0.0);
    right.meshes    = { 0U };
    model.setNodes({ root, left, right });
    model.setRoot(0U);
    Model::Entry entry;
    entry.mesh = mesh;
    model.setMeshes({ entry });

    const vn::graphics::SceneBuild scene = sceneFromModel(model);
    ASSERT_EQ(scene.nodes.size(), 3U);
    EXPECT_EQ(scene.nodes[0].get(), scene.root.get()) << "the root's slot is the root";
    ASSERT_NE(scene.nodes[1], nullptr);
    ASSERT_NE(scene.nodes[2], nullptr);
    EXPECT_NE(scene.nodes[1].get(), scene.nodes[2].get());

    const auto* converted_root = dynamic_cast<const Group*>(scene.root.get());
    ASSERT_NE(converted_root, nullptr);
    ASSERT_EQ(converted_root->children().size(), 2U);
    EXPECT_EQ(converted_root->children()[0].get(), scene.nodes[1].get()) << "slot 1 is the scene node the tree holds";
    EXPECT_EQ(converted_root->children()[1].get(), scene.nodes[2].get());
    EXPECT_EQ(scene.nodes[2]->name(), vn::String(u8"right"));
}

TEST(SceneBuildTest, ANodeTheWalkNeverReachesHasNoSceneNodeInTheTable)
{
    // A slot stays null when its model node was not converted: an unreachable node (here) or the second visit of a
    // cycle. Callers read \"null means no part\", which is what keeps a panel row from pointing at nothing.
    Model       model;
    Model::Node root;
    root.name = u8"world";
    Model::Node orphan;
    orphan.name   = u8"orphan";
    orphan.meshes = { 0U };
    model.setNodes({ root, orphan });
    model.setRoot(0U);
    Model::Entry entry;
    entry.mesh = makeTriangle(u8"unused");
    model.setMeshes({ entry });

    const vn::graphics::SceneBuild scene = sceneFromModel(model);
    ASSERT_EQ(scene.nodes.size(), 2U);
    ASSERT_NE(scene.nodes[0], nullptr);
    EXPECT_EQ(scene.nodes[1], nullptr) << "not reachable from the root: no scene node";
    EXPECT_EQ(scene.geometries, 0U);
}

TEST(SceneBuildTest, AMeshUsedTwiceIsOneAllocationBehindTwoLeaves)
{
    // Scene graphs (OSG and the like) share a drawable under several transforms; this graph is a strict tree, so the LEAF is
    // copied and the DATA is not: both geometries must read the same position buffer.
    auto        mesh = makeTriangle(u8"shared");
    Model       model;
    Model::Node left;
    left.name   = u8"left";
    left.meshes = { 0U };
    Model::Node right;
    right.name      = u8"right";
    right.transform = vn::math::translate<double>(5.0, 0.0, 0.0);
    right.meshes    = { 0U };
    Model::Node root;
    root.name     = u8"root";
    root.children = { 1U, 2U };
    model.setNodes({ root, left, right });
    model.setRoot(0U);
    Model::Entry entry;
    entry.mesh = mesh;
    model.setMeshes({ entry });

    const vn::graphics::SceneBuild scene = sceneFromModel(model);
    ASSERT_NE(scene.root, nullptr);
    EXPECT_EQ(scene.geometries, 2U);

    const auto* converted_root = dynamic_cast<const Group*>(scene.root.get());
    ASSERT_NE(converted_root, nullptr);
    ASSERT_EQ(converted_root->children().size(), 2U);
    const Geometry* first  = firstGeometry(*dynamic_cast<const Group*>(converted_root->children()[0].get()));
    const Geometry* second = firstGeometry(*dynamic_cast<const Group*>(converted_root->children()[1].get()));
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    EXPECT_NE(first, second) << "the leaves are separate nodes (the graph is a tree)";
    const vn::graphics::AttributeChannel* first_positions  = first->buffer(0U);
    const vn::graphics::AttributeChannel* second_positions = second->buffer(0U);
    ASSERT_NE(first_positions, nullptr);
    ASSERT_NE(second_positions, nullptr);
    EXPECT_EQ(first_positions->values.get(), second_positions->values.get()) << "the vertex data is ONE allocation, shared by both leaves";
}

TEST(SceneBuildTest, ASharedEntryIsConvertedOnceAndClonedForEachPlacement)
{
    // A node referenced twice has two leaves over the same entry. The entry's streams are converted once (a polygon
    // mesh's triangulation is new data, so sharing it proves the clone came from one template rather than from two
    // conversions), and the two leaves still share every buffer.
    auto quad = vn::make_shared<vn::models::QuadMesh>();
    quad->setPositions({ vn::math::Vec3f{ 0.0F, 0.0F, 0.0F }, vn::math::Vec3f{ 1.0F, 0.0F, 0.0F },
                         vn::math::Vec3f{ 1.0F, 1.0F, 0.0F }, vn::math::Vec3f{ 0.0F, 1.0F, 0.0F } });
    quad->setName(u8"quad");
    auto material = vn::make_shared<PbrMaterial>(vn::Colorf(0.8F, 0.3F, 0.2F, 1.0F), 0.0F, 0.4F, 0.35F);
    material->setName(u8"paint");

    Model       model;
    Model::Node root;
    root.name     = u8"root";
    root.children = { 1U, 2U };
    Model::Node left;
    left.name   = u8"left";
    left.meshes = { 0U };
    Model::Node right;
    right.name      = u8"right";
    right.transform = vn::math::translate<double>(5.0, 0.0, 0.0);
    right.meshes    = { 0U };
    model.setNodes({ root, left, right });
    model.setRoot(0U);
    Model::Entry entry;
    entry.mesh     = quad;
    entry.material = material;
    model.setMeshes({ entry });

    const vn::graphics::SceneBuild scene = sceneFromModel(model);
    ASSERT_NE(scene.root, nullptr);
    ASSERT_EQ(scene.geometries, 2U);
    const auto* group = dynamic_cast<const Group*>(scene.root.get());
    ASSERT_NE(group, nullptr);
    ASSERT_EQ(group->children().size(), 2U);
    const Geometry* first  = firstGeometry(*dynamic_cast<const Group*>(group->children()[0].get()));
    const Geometry* second = firstGeometry(*dynamic_cast<const Group*>(group->children()[1].get()));
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    EXPECT_NE(first, second);
    ASSERT_NE(first->buffer(0U), nullptr);
    ASSERT_NE(second->buffer(0U), nullptr);
    EXPECT_EQ(first->buffer(0U)->values.get(), second->buffer(0U)->values.get());
    ASSERT_TRUE(first->primitive(0U)->isIndexed());
    ASSERT_TRUE(second->primitive(0U)->isIndexed());
    EXPECT_EQ(first->primitive(0U)->indices.span().data(), second->primitive(0U)->indices.span().data())
      << "one triangulation behind both placements";
    EXPECT_EQ(first->name(), vn::String(u8"quad"));
    EXPECT_EQ(second->name(), vn::String(u8"quad"));
    EXPECT_EQ(first->material(), second->material());
    EXPECT_EQ(second->material().name(), vn::String(u8"paint"));
    EXPECT_FLOAT_EQ(first->opacity(), 0.35F);
    EXPECT_FLOAT_EQ(second->opacity(), 0.35F);
}

TEST(SceneBuildTest, ASharedRefusedEntryIsCountedForEveryPlacement)
{
    auto        invalid = vn::make_shared<TriangleMesh>(); // no positions/indices: refused by the converter
    Model       model;
    Model::Node root;
    root.children = { 1U, 2U };
    Model::Node first;
    first.meshes = { 0U };
    Model::Node second;
    second.meshes = { 0U };
    model.setNodes({ root, first, second });
    model.setRoot(0U);
    Model::Entry entry;
    entry.mesh = invalid;
    model.setMeshes({ entry });

    const vn::graphics::SceneBuild scene = sceneFromModel(model);
    EXPECT_EQ(scene.geometries, 0U);
    EXPECT_EQ(scene.skipped_meshes, 2U) << "both placements still report the refused entry";
}

TEST(SceneBuildTest, TheThreeSourceMaterialsBecomePbrFactorsAndPbrOpacityBecomesLeafOpacity)
{
    auto color_material = vn::make_shared<ColorMaterial>(vn::Colorf(1.0F, 0.0F, 0.0F, 1.0F));
    color_material->setName(u8"red");
    auto phong_material =
        vn::make_shared<PhongMaterial>(vn::Colorf(0.1F, 0.1F, 0.1F, 1.0F), vn::Colorf(0.2F, 0.4F, 0.6F, 1.0F), vn::Colorf(0.9F, 0.9F, 0.9F, 1.0F), 64.0F);
    phong_material->setName(u8"phong");
    auto pbr_material = vn::make_shared<PbrMaterial>(vn::Colorf(0.8F, 0.8F, 0.8F, 1.0F), 1.0F, 0.25F, 0.4F);
    pbr_material->setName(u8"pbr");

    Model       model;
    Model::Node root;
    root.name   = u8"root";
    root.meshes = { 0U, 1U, 2U, 3U };
    model.setNodes({ root });
    model.setRoot(0U);
    Model::Entry color_entry;
    color_entry.mesh     = makeTriangle(u8"a");
    color_entry.material = color_material;
    Model::Entry phong_entry;
    phong_entry.mesh     = makeTriangle(u8"b");
    phong_entry.material = phong_material;
    Model::Entry pbr_entry;
    pbr_entry.mesh     = makeTriangle(u8"c");
    pbr_entry.material = pbr_material;
    Model::Entry missing_entry; // no mesh: counted, not fatal
    model.setMeshes({ color_entry, phong_entry, pbr_entry, missing_entry });

    const vn::graphics::SceneBuild scene = sceneFromModel(model);
    ASSERT_NE(scene.root, nullptr);
    EXPECT_EQ(scene.geometries, 3U);
    EXPECT_EQ(scene.skipped_meshes, 1U) << "a null entry is skipped and counted, the rest still converts";

    const auto* converted_root = dynamic_cast<const Group*>(scene.root.get());
    ASSERT_NE(converted_root, nullptr);
    ASSERT_EQ(converted_root->children().size(), 3U);

    const auto* red = dynamic_cast<const Geometry*>(converted_root->children()[0].get());
    ASSERT_NE(red, nullptr);
    ASSERT_FALSE(red->material().empty());
    EXPECT_EQ(red->material().name(), vn::String(u8"red"));
    EXPECT_FLOAT_EQ(red->material().resolved().base_color.r, 1.0F);
    EXPECT_FLOAT_EQ(red->material().resolved().base_color.g, 0.0F);
    EXPECT_FLOAT_EQ(red->material().resolved().metallic, 0.0F) << "a flat colour states no reflectance";
    EXPECT_FLOAT_EQ(red->material().resolved().roughness, 1.0F) << "and authors no gloss";
    EXPECT_FLOAT_EQ(red->opacity(), 1.0F);

    const auto* phong = dynamic_cast<const Geometry*>(converted_root->children()[1].get());
    ASSERT_NE(phong, nullptr);
    ASSERT_FALSE(phong->material().empty());
    EXPECT_FLOAT_EQ(phong->material().resolved().base_color.b, 0.6F) << "the diffuse reflectance is the base colour";
    EXPECT_FLOAT_EQ(phong->material().resolved().metallic, 0.9F) << "the specular colour's peak becomes metallic (the strongest channel, intensity 1)";
    EXPECT_FLOAT_EQ(phong->material().resolved().roughness, std::sqrt(2.0F / (64.0F + 2.0F)))
        << "the exponent becomes the roughness by the standard Blinn-Phong -> GGX mapping";

    const auto* pbr = dynamic_cast<const Geometry*>(converted_root->children()[2].get());
    ASSERT_NE(pbr, nullptr);
    ASSERT_FALSE(pbr->material().empty());
    EXPECT_FLOAT_EQ(pbr->material().resolved().base_color.r, 0.8F) << "PBR is translated field for field, not approximated";
    EXPECT_FLOAT_EQ(pbr->material().resolved().metallic, 1.0F);
    EXPECT_FLOAT_EQ(pbr->material().resolved().roughness, 0.25F);
    EXPECT_FLOAT_EQ(pbr->opacity(), 0.4F) << "a PBR material's opacity is the LEAF's, not the shared material's";
}

TEST(SceneBuildTest, AnEmptyModelBuildsNothingAndSaysSoInItsCounts)
{
    // "No nodes" is not an error and not a root with nothing under it: there is nothing to place, so the answer is
    // a null root and zero counts (a caller can tell "empty" from "built, drew nothing").
    const vn::graphics::SceneBuild scene = sceneFromModel(Model{});
    EXPECT_EQ(scene.root, nullptr);
    EXPECT_EQ(scene.geometries, 0U);
    EXPECT_EQ(scene.skipped_meshes, 0U);
    EXPECT_EQ(scene.skipped_nodes, 0U);
}

TEST(SceneBuildTest, ARootIndexOutsideTheNodeTableIsReportedNotGuessed)
{
    // A malformed model is not silently repaired: the caller sees a null root and one skipped node, instead of a
    // tree built from an index nobody declared.
    Model       model;
    Model::Node node;
    node.name = u8"only";
    model.setNodes({ node });
    model.setRoot(3U);

    const vn::graphics::SceneBuild scene = sceneFromModel(model);
    EXPECT_EQ(scene.root, nullptr);
    EXPECT_EQ(scene.skipped_nodes, 1U);
}

TEST(SceneBuildTest, ACyclicNodeReferenceIsCutInsteadOfRecursingForever)
{
    // The model is data, so its references can form a loop (a hand-built or corrupted file). The scene graph it is
    // converted into forbids cycles anyway (Group::addChild rejects a re-parent that would close one), so the walk
    // cuts the second visit, counts it, and still answers a usable tree.
    Model       model;
    Model::Node root;
    root.name     = u8"root";
    root.children = { 0U, 1U }; // 0 is the node itself
    Model::Node child;
    child.name     = u8"child";
    child.children = { 0U }; // and it points back at the root
    model.setNodes({ root, child });
    model.setRoot(0U);

    const vn::graphics::SceneBuild scene = sceneFromModel(model);
    ASSERT_NE(scene.root, nullptr);
    EXPECT_EQ(scene.skipped_nodes, 2U) << "the self reference and the back reference are both cut";
    EXPECT_EQ(scene.geometries, 0U);

    const auto* group = dynamic_cast<const Group*>(scene.root.get());
    ASSERT_NE(group, nullptr);
    ASSERT_EQ(group->children().size(), 1U) << "only the child that was not on the path is attached";
}

TEST(SceneBuildTest, ASourceThatStatesItsSidesCullsTheOtherOne)
{
    // glTF's `material.doubleSided` defaults to false, so a single-sided surface is the format's DEFAULT -
    // and the importer carries the statement (models::Material) to the one place that turns it into render state.
    // THREE ANSWERS, and "nothing" is not "false": true -> both sides, false -> back faces gone, unstated -> the engine
    // default (no culling), which is what a tessellated sheet needs and what an unstated MTL keeps.
    auto two_sided = vn::make_shared<ColorMaterial>(vn::Colorf(1.0F, 1.0F, 1.0F, 1.0F));
    auto one_sided  = vn::make_shared<ColorMaterial>(vn::Colorf(1.0F, 1.0F, 1.0F, 1.0F));
    auto unstated   = vn::make_shared<ColorMaterial>(vn::Colorf(1.0F, 1.0F, 1.0F, 1.0F));
    ASSERT_FALSE(two_sided->hasDoubleSided()) << "a material states nothing until a source says so";
    two_sided->setDoubleSided(true);
    one_sided->setDoubleSided(false);

    Model       model;
    Model::Node root;
    root.name   = u8"root";
    root.meshes = { 0U, 1U, 2U };
    model.setNodes({ root });
    model.setRoot(0U);
    Model::Entry entries[3];
    entries[0].mesh     = makeTriangle(u8"both");
    entries[0].material = two_sided;
    entries[1].mesh      = makeTriangle(u8"one");
    entries[1].material  = one_sided;
    entries[2].mesh     = makeTriangle(u8"unstated");
    entries[2].material = unstated;
    model.setMeshes({ entries[0], entries[1], entries[2] });

    const vn::graphics::SceneBuild scene = sceneFromModel(model);
    ASSERT_NE(scene.root, nullptr);
    ASSERT_EQ(scene.geometries, 3U);
    const auto* group = dynamic_cast<const Group*>(scene.root.get());
    ASSERT_NE(group, nullptr);
    ASSERT_EQ(group->children().size(), 3U);

    // Two-sidedness is a MATERIAL fact now: the leaf stays a Geometry and its material carries the statement.
    const auto* both = dynamic_cast<const Geometry*>(group->children()[0].get());
    ASSERT_NE(both, nullptr) << "two-sidedness adds no state node";
    ASSERT_FALSE(both->material().empty());
    ASSERT_TRUE(both->material().resolved().double_sided.has_value());
    EXPECT_TRUE(*both->material().resolved().double_sided);

    const auto* one = dynamic_cast<const Geometry*>(group->children()[1].get());
    ASSERT_NE(one, nullptr);
    ASSERT_FALSE(one->material().empty());
    ASSERT_TRUE(one->material().resolved().double_sided.has_value());
    EXPECT_FALSE(*one->material().resolved().double_sided);

    const auto* unstated_leaf = dynamic_cast<const Geometry*>(group->children()[2].get());
    ASSERT_NE(unstated_leaf, nullptr);
    ASSERT_FALSE(unstated_leaf->material().empty());
    EXPECT_FALSE(unstated_leaf->material().resolved().double_sided.has_value())
        << "a source that stated nothing leaves the engine default (no culling) in force";
}

TEST(SceneBuildTest, OneSourceMaterialIsOneGraphicsMaterial)
{
    // A material referenced by two entries must reach the backend as ONE object: two objects would each get their
    // own material slot, and the draws that share a material would stop being one batch. The cache is keyed by the
    // source object, not by its values.
    auto shared = vn::make_shared<ColorMaterial>(vn::Colorf(0.2F, 0.4F, 0.8F, 1.0F));
    shared->setName(u8"shared");

    Model       model;
    Model::Node root;
    root.name   = u8"root";
    root.meshes = { 0U, 1U };
    model.setNodes({ root });
    model.setRoot(0U);
    Model::Entry first;
    first.mesh     = makeTriangle(u8"a");
    first.material = shared;
    Model::Entry second;
    second.mesh     = makeTriangle(u8"b");
    second.material = shared;
    model.setMeshes({ first, second });

    const vn::graphics::SceneBuild scene = sceneFromModel(model);
    ASSERT_NE(scene.root, nullptr);
    ASSERT_EQ(scene.geometries, 2U);
    const auto* group = dynamic_cast<const Group*>(scene.root.get());
    ASSERT_NE(group, nullptr);
    ASSERT_EQ(group->children().size(), 2U);

    const auto* left  = dynamic_cast<const Geometry*>(group->children()[0].get());
    const auto* right = dynamic_cast<const Geometry*>(group->children()[1].get());
    ASSERT_NE(left, nullptr);
    ASSERT_NE(right, nullptr);
    ASSERT_FALSE(left->material().empty());
    EXPECT_EQ(left->material(), right->material()) << "one source material, one graphics material";
    EXPECT_EQ(left->material().name(), vn::String(u8"shared"));
}

TEST(SceneBuildTest, AnEntryIndexOutsideTheTableIsCountedNotDereferenced)
{
    // The node's mesh list is an index list too: a stale index must be skipped like any other bad reference, not
    // read out of the array.
    Model       model;
    Model::Node node;
    node.name   = u8"root";
    node.meshes = { 5U }; // no such entry
    model.setNodes({ node });
    model.setRoot(0U);

    const vn::graphics::SceneBuild scene = sceneFromModel(model);
    ASSERT_NE(scene.root, nullptr) << "the tree itself is still usable";
    EXPECT_EQ(scene.geometries, 0U);
    EXPECT_EQ(scene.skipped_meshes, 1U);
}

TEST(SceneBuildTest, EachLeafCarriesTheModelNodeAndEntryItDraws)
{
    Model       model;
    Model::Node root;
    root.children = { 1U, 2U };
    Model::Node left;
    left.meshes = { 0U };
    Model::Node right;
    right.meshes = { 1U };
    model.setNodes({ root, left, right });
    Model::Entry first;
    first.mesh = makeTriangle(u8"left");
    Model::Entry second;
    second.mesh = makeTriangle(u8"right");
    model.setMeshes({ first, second });
    model.setRoot(0U);

    const vn::graphics::SceneBuild scene = sceneFromModel(model);
    ASSERT_NE(scene.root, nullptr);
    ASSERT_EQ(scene.leaf_entries.size(), 2U);
    EXPECT_EQ(scene.leaf_entries[0].node, 1U);
    EXPECT_EQ(scene.leaf_entries[0].entry, 0U);
    EXPECT_EQ(scene.leaf_entries[1].node, 2U);
    EXPECT_EQ(scene.leaf_entries[1].entry, 1U);

    // A node referenced twice contributes two leaves with the same ENTRY: the placement is not the data.
    Model       reused;
    Model::Node reused_root;
    reused_root.children = { 1U, 1U };
    Model::Node part;
    part.meshes = { 0U };
    reused.setNodes({ reused_root, part });
    reused.setRoot(0U);
    Model::Entry entry;
    entry.mesh = makeTriangle(u8"once");
    reused.setMeshes({ entry });

    const vn::graphics::SceneBuild twice = sceneFromModel(reused);
    ASSERT_EQ(twice.leaf_entries.size(), 2U);
    EXPECT_EQ(twice.leaf_entries[0].node, 1U);
    EXPECT_EQ(twice.leaf_entries[1].node, 1U);
    EXPECT_EQ(twice.leaf_entries[0].entry, 0U);
    EXPECT_EQ(twice.leaf_entries[1].entry, 0U);
}

TEST(SceneBuildTest, FilteredBuildKeepsTheTreeAndAllocatesOnlyIncludedEntries)
{
    Model       model;
    Model::Node root;
    root.name     = u8"assembly";
    root.children = { 1U };
    Model::Node part;
    part.name   = u8"part";
    part.meshes = { 0U, 1U, 2U };
    model.setNodes({ root, part });
    model.setRoot(0U);
    std::vector<Model::Entry> entries;
    for (const char8_t* name : { u8"first", u8"second", u8"third" }) {
        Model::Entry entry;
        entry.mesh = makeTriangle(name);
        entries.push_back(entry);
    }
    model.setMeshes(entries);

    const std::uint32_t included[] = { 2U, 0U, 99U };
    const vn::graphics::SceneBuild scene = sceneFromModel(model, included);
    ASSERT_NE(scene.root, nullptr);
    ASSERT_EQ(scene.nodes.size(), 2U);
    ASSERT_NE(scene.nodes[1], nullptr);
    EXPECT_EQ(scene.nodes[1]->name(), vn::String(u8"part"));
    ASSERT_EQ(scene.leaves.size(), 2U);
    ASSERT_EQ(scene.leaf_entries.size(), 2U);
    EXPECT_EQ(scene.geometries, 2U);
    EXPECT_EQ(scene.skipped_meshes, 0U) << "an entry outside the filter is not a malformed reference";
    EXPECT_EQ(scene.leaf_entries[0].node, 1U);
    EXPECT_EQ(scene.leaf_entries[0].entry, 0U);
    EXPECT_EQ(scene.leaf_entries[1].entry, 2U);
    EXPECT_EQ(scene.leaves[0]->name(), vn::String(u8"first"));
    EXPECT_EQ(scene.leaves[1]->name(), vn::String(u8"third"));

    const vn::graphics::SceneBuild none = sceneFromModel(model, std::span<const std::uint32_t>{});
    ASSERT_NE(none.root, nullptr);
    EXPECT_EQ(none.geometries, 0U);
    EXPECT_TRUE(none.leaves.empty());
    EXPECT_TRUE(none.leaf_entries.empty());
    EXPECT_EQ(none.nodes[1]->name(), vn::String(u8"part"));
}

TEST(SceneBuildTest, ABrepProjectionBecomesChunkedOrdinaryGeometryLeaves)
{
    if (!vn::brep::hasBackend()) {
        GTEST_SKIP() << "a B-rep has no triangles without the OpenCASCADE backend";
    }

    const auto solid = vn::brep::makeBrep(vn::models::Box(2.0f, 4.0f, 6.0f));
    ASSERT_NE(solid.get(), nullptr);
    const auto body = vn::brep::makeBody(vn::brep::BodyId(1u), solid);
    ASSERT_NE(body.get(), nullptr);
    const auto part = vn::make_shared<vn::brep::Part>(vn::brep::PartId(1u), vn::String::fromUtf8("part"),
                                                       std::vector<vn::sptr<const vn::brep::Body>>{ body });
    vn::brep::Occurrence occurrence;
    occurrence.id     = vn::brep::OccurrenceId(1u);
    occurrence.name   = vn::String::fromUtf8("part");
    occurrence.target = part->id();
    const auto root = vn::make_shared<vn::brep::AssemblyDefinition>(
      vn::brep::AssemblyId(1u), vn::String::fromUtf8("root"), std::vector<vn::brep::Occurrence>{ occurrence });
    std::vector<vn::sptr<const vn::brep::Part>>               parts{ part };
    std::vector<vn::sptr<const vn::brep::AssemblyDefinition>> definitions{ root };
    const auto assembly = vn::make_shared<vn::brep::Assembly>(root->id(), std::move(definitions), std::move(parts));

    const auto projection = vn::brep::tessellateToAssembly(*assembly);
    ASSERT_NE(projection.get(), nullptr);
    ASSERT_NE(projection->model.get(), nullptr);
    const vn::models::Model& model = *projection->model;

    const vn::graphics::SceneBuild scene = sceneFromModel(model);
    ASSERT_NE(scene.root, nullptr);
    ASSERT_EQ(model.nodes().size(), 2u);
    EXPECT_EQ(scene.nodes.size(), 2u);
    EXPECT_GE(scene.geometries, 1u);
    EXPECT_LT(scene.geometries, 6u) << "faces are chunk placements, not one geometry per face";
    ASSERT_EQ(scene.leaf_entries.size(), scene.geometries);

    for (const vn::graphics::SceneBuild::LeafEntry& row : scene.leaf_entries) {
        EXPECT_EQ(row.node, 1u);
        ASSERT_LT(row.entry, model.meshes().size());
        const vn::models::Model::Entry& entry = model.meshes()[row.entry];
        ASSERT_NE(entry.mesh, nullptr);

        const auto* part_group = dynamic_cast<const Group*>(scene.nodes[row.node].get());
        ASSERT_NE(part_group, nullptr);
        ASSERT_GE(part_group->children().size(), scene.geometries);

        const auto* leaf = dynamic_cast<const Geometry*>(part_group->children()[row.entry].get());
        ASSERT_NE(leaf, nullptr);
        EXPECT_EQ(leaf->positionCount(), entry.mesh->vertexCount()) << "the leaf shares the chunk mesh's stream";

        const vn::graphics::AttributeChannel* positions = leaf->buffer(0);
        ASSERT_NE(positions, nullptr);
        EXPECT_EQ(positions->values.get(), entry.mesh->positionsBuffer().get())
            << "the chunk mesh's buffer is shared, not copied";
    }
}
