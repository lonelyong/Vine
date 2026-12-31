#include <gtest/gtest.h>

#include <cstdint>
#include <optional>

#include <vine/Ptr.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/TriangleMesh.hpp>

#include "MeshFraming.hpp"
#include "MeshScene.hpp"
#include "MeshSelection.hpp"

namespace
{

using namespace meshstudio;

vn::math::Mat4d translation(const double x, const double y, const double z)
{
    // Logical row-major layout: translation sits in the fourth column of the affine matrix.
    return vn::math::Mat4d(1.0, 0.0, 0.0, x, 0.0, 1.0, 0.0, y, 0.0, 0.0, 1.0, z, 0.0, 0.0, 0.0, 1.0);
}

/**
 * @brief Root with two children drawing the same triangle at x = -1 and x = +2.
 *
 * The triangle itself spans x [0, 1], y [0, 1].
 */
vn::sptr<vn::models::Model> makeTranslatedModel()
{
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f{ 0.0f, 0.0f, 0.0f }, vn::math::Vec3f{ 1.0f, 0.0f, 0.0f },
                         vn::math::Vec3f{ 0.0f, 1.0f, 0.0f } });
    mesh->setIndices({ 0u, 1u, 2u });

    auto model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node root;
    root.name     = u8"root";
    root.children = { 1u, 2u };
    vn::models::Model::Node left;
    left.name      = u8"left";
    left.transform = translation(-1.0, 0.0, 0.0);
    left.meshes    = { 0u };
    vn::models::Model::Node right;
    right.name      = u8"right";
    right.transform = translation(2.0, 0.0, 0.0);
    right.meshes    = { 0u };
    vn::models::Model::Entry entry;
    entry.mesh = mesh;
    model->setNodes({ root, left, right });
    model->setMeshes({ entry });
    model->setRoot(0u);
    return model;
}

/**
 * @brief Root with two parents sharing node 3 at x = -1 and x = +2.
 *
 * The shared triangle spans x [0, 1] locally, so its two occurrences span [-1, 0] and [2, 3].
 */
vn::sptr<vn::models::Model> makeSharedNodeModel()
{
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f{ 0.0f, 0.0f, 0.0f }, vn::math::Vec3f{ 1.0f, 0.0f, 0.0f },
                         vn::math::Vec3f{ 0.0f, 1.0f, 0.0f } });
    mesh->setIndices({ 0u, 1u, 2u });

    auto model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node root;
    root.children = { 1u, 2u };
    vn::models::Model::Node left;
    left.transform = translation(-1.0, 0.0, 0.0);
    left.children  = { 3u };
    vn::models::Model::Node right;
    right.transform = translation(2.0, 0.0, 0.0);
    right.children  = { 3u };
    vn::models::Model::Node shared;
    shared.meshes = { 0u };
    vn::models::Model::Entry entry;
    entry.mesh = mesh;
    model->setNodes({ root, left, right, shared });
    model->setMeshes({ entry });
    model->setRoot(0u);
    return model;
}

} // namespace

TEST(MeshFramingTest, FramesEverySelectedNodeAndFallsBackToSelectedTriangles)
{
    const auto model = makeTranslatedModel();
    MeshScene  scene;
    scene.build(*model);
    ASSERT_TRUE(scene.hasRoot());

    MeshSelection selection;
    EXPECT_FALSE(selectionFrameBox(*model, scene, selection).has_value());

    selection.selectNode(1u);
    {
        const auto box = selectionFrameBox(*model, scene, selection);
        ASSERT_TRUE(box.has_value());
        EXPECT_NEAR(box->min().x, -1.0, 1.0e-6);
        EXPECT_NEAR(box->max().x, 0.0, 1.0e-6);
        EXPECT_NEAR(box->max().y, 1.0, 1.0e-6);
    }

    selection.selectNode(2u, SelectionMode::Add);
    {
        const auto box = selectionFrameBox(*model, scene, selection);
        ASSERT_TRUE(box.has_value());
        EXPECT_NEAR(box->min().x, -1.0, 1.0e-6);
        EXPECT_NEAR(box->max().x, 3.0, 1.0e-6) << "two children at -1 and +2 form the union box";
    }

    // With no node selected, the selected triangle is boxed in world space over every placement that draws it.
    selection.clearNodeSelection();
    selection.selectTriangle(0u, 0u, SelectionMode::Replace);
    const auto triangle_box = selectionFrameBox(*model, scene, selection);
    ASSERT_TRUE(triangle_box.has_value());
    EXPECT_NEAR(triangle_box->min().x, -1.0, 1.0e-6);
    EXPECT_NEAR(triangle_box->max().x, 3.0, 1.0e-6);
    EXPECT_NEAR(triangle_box->min().y, 0.0, 1.0e-6);
    EXPECT_NEAR(triangle_box->max().y, 1.0, 1.0e-6);

    selection.selectTriangle(0u, 99u, SelectionMode::Replace);
    EXPECT_FALSE(selectionFrameBox(*model, scene, selection).has_value());
}

TEST(MeshFramingTest, SharedNodeSelectionFramesEverySceneOccurrence)
{
    const auto model = makeSharedNodeModel();
    MeshScene  scene;
    scene.build(*model);
    ASSERT_EQ(scene.nodeOccurrences(3u).size(), 2u);

    MeshSelection selection;
    selection.selectNode(3u);
    const auto box = selectionFrameBox(*model, scene, selection);
    ASSERT_TRUE(box.has_value());
    EXPECT_NEAR(box->min().x, -1.0, 1.0e-6);
    EXPECT_NEAR(box->max().x, 3.0, 1.0e-6) << "framing a shared node covers both occurrence subtrees";
}
