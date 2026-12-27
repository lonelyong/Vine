#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <memory>

#include <vine/Ptr.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/TriangleMesh.hpp>

#include "ModelScene.hpp"

namespace
{

using namespace meshstudio;

vn::sptr<vn::models::Model> makeSceneModel()
{
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f } });
    mesh->setIndices({ 0u, 1u, 2u });
    mesh->setName(u8"triangle");

    auto model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node root;
    root.name     = u8"root";
    root.children = { 1u };
    vn::models::Model::Node child;
    child.name   = u8"child";
    child.meshes = { 0u };
    vn::models::Model::Entry entry;
    entry.mesh = mesh;
    model->setNodes({ root, child });
    model->setMeshes({ entry });
    model->setRoot(0u);
    return model;
}

} // namespace

TEST(ModelSceneTest, BuildsNodesPlacementsAndDefaultMaterialFromTheGenericModel)
{
    const auto model = makeSceneModel();
    ModelScene scene;
    scene.build(*model);

    ASSERT_TRUE(scene.hasRoots());
    EXPECT_NE(scene.mainRoot(), nullptr);
    EXPECT_EQ(scene.nodeCount(), 2u);
    EXPECT_TRUE(scene.hasNode(0u));
    EXPECT_TRUE(scene.hasNode(1u));
    EXPECT_FALSE(scene.hasNode(99u));
    EXPECT_NE(scene.nodeAt(0u), nullptr);
    EXPECT_NE(scene.nodeAt(1u), nullptr);
    EXPECT_EQ(scene.nodeAt(99u), nullptr);
    EXPECT_TRUE(scene.modelNodes().contains(scene.nodeAt(1u).get()));

    ASSERT_EQ(scene.placements().size(), 1u);
    const ModelPlacement& placement = scene.placements()[0];
    ASSERT_NE(placement.geometry, nullptr);
    EXPECT_EQ(placement.node, 1u);
    EXPECT_EQ(placement.entry, 0u);
    EXPECT_EQ(scene.placementOf(placement.geometry.get()), &placement);
    EXPECT_EQ(scene.placementOf(nullptr), nullptr);
    vn::graphics::Geometry unknown;
    EXPECT_EQ(scene.placementOf(&unknown), nullptr);
    EXPECT_FALSE(placement.geometry->material().empty()) << "the scene applies its neutral material to leaves without one";
}

TEST(ModelSceneTest, VisibilityAndFramingAddressModelNodesById)
{
    const auto model = makeSceneModel();
    ModelScene scene;
    scene.build(*model);

    ASSERT_NE(scene.nodeAt(1u), nullptr);
    EXPECT_TRUE(scene.nodeAt(1u)->isVisible());
    scene.setNodeVisible(1u, false);
    EXPECT_FALSE(scene.nodeAt(1u)->isVisible());
    scene.setNodeVisible(1u, true);
    EXPECT_TRUE(scene.nodeAt(1u)->isVisible());

    EXPECT_NE(scene.nodeForFrame(1u), nullptr);
    EXPECT_EQ(scene.nodeForFrame(99u), nullptr);

    scene.clear();
    EXPECT_FALSE(scene.hasRoots());
    EXPECT_EQ(scene.nodeCount(), 0u);
    EXPECT_TRUE(scene.placements().empty());
    EXPECT_EQ(scene.placementOf(nullptr), nullptr);
}
