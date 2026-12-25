#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/Buffer.hpp>
#include <vine/math/Transform3.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/models/TriangleMesh.hpp>

#include <vine/graphics/View.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/MatrixTransform.hpp>
#include <vine/graphics/DrawItem.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/ShaderProgram.hpp>

#include "DrawListDiff.hpp"
#include "SceneRows.hpp"
#include "SceneSnapshot.hpp"
#include "SnapshotSource.hpp"

using vn::graphics::View;
using vn::graphics::Geometry;
using vn::graphics::Group;
using vn::graphics::Material;
using vn::graphics::MatrixTransform;
using vn::graphics::Scene;
using vn::graphics::ScenePublishStatus;
using vn::graphics::detail::diffDrawLists;
using vn::graphics::detail::DrawListDiff;
using vn::graphics::detail::SceneRows;
using vn::graphics::detail::selectSnapshot;
using vn::graphics::detail::SnapshotSource;
using vn::sptr;
using vn::math::Vec3d;
using vn::math::Vec3f;

namespace
{

/**
 * @brief The clip box [-1, 1]^3, eye on +Z: the view both the source and the Scene are asked with.
 */
View clipBoxView()
{
    View view;
    view.camera.eye = Vec3d(0.0, 0.0, 10.0);
    return view;
}

/**
 * @brief One triangle-list draw (positions only, one primitive).
 */
sptr<Geometry> triangle()
{
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ Vec3f(0.0F, 0.0F, 0.0F), Vec3f(0.5F, 0.0F, 0.0F), Vec3f(0.0F, 0.5F, 0.0F) });
    mesh->bumpRevision();
    return vn::graphics::geometryFromShape(*mesh);
}

/**
 * @brief A transform node at @p x, @p y, @p z.
 */
sptr<MatrixTransform> placed(double x, double y, double z)
{
    auto node = vn::make_shared<MatrixTransform>();
    node->setMatrix(vn::math::translate(x, y, z));
    return node;
}

/**
 * @brief A small articulated assembly whose edits cover every shadow-relevant row field.
 */
struct Assembly {
    sptr<Group>           root;
    sptr<MatrixTransform> arm;
    sptr<MatrixTransform> link;
    sptr<MatrixTransform> loose;
    sptr<Geometry>                 link_geometry;
    sptr<Material>                 material;
};

Assembly makeAssembly()
{
    Assembly assembly;
    assembly.root          = vn::make_shared<Group>();
    assembly.arm           = placed(0.2, 0.0, 0.0);
    assembly.link          = placed(0.1, 0.0, 0.0);
    assembly.loose         = placed(-0.6, 0.1, 0.0);
    assembly.link_geometry = triangle();
    assembly.material      = vn::make_shared<vn::graphics::Material>();
    assembly.material->setMetallic(0.0F);
    assembly.link_geometry->setMaterial(assembly.material);
    assembly.root->addChild(assembly.arm);
    assembly.arm->addChild(assembly.link);
    assembly.link->addChild(assembly.link_geometry);
    assembly.loose->addChild(triangle());
    assembly.root->addChild(assembly.loose);
    return assembly;
}

/**
 * @brief Asserts the published source's list and the Scene's direct list are field-exact for @p view.
 */
void expectSourceAgrees(SnapshotSource& source, const Scene& scene, const View& view, const char* what)
{
    const auto actual   = source.collectDrawItems(view);
    const auto expected = scene.collectDrawItems(view);
    ASSERT_TRUE(actual != nullptr);
    ASSERT_TRUE(expected != nullptr);

    const DrawListDiff diff = diffDrawLists(*actual, *expected);
    EXPECT_TRUE(diff.same) << what << ": " << (diff.field != nullptr ? diff.field : "?") << " differs at draw "
                           << diff.index << " (source " << actual->size() << " draws, Scene " << expected->size() << ")";
}

} // namespace

TEST(SnapshotSourceTest, ThePublishedSourceMatchesTheSceneAcrossSixHundredFrames)
{
    // T34 / 5b-2a. The production answer is the published snapshot: for the same view, `SnapshotSource` and the
    // Scene's direct collection must produce one list, field for field. Six hundred frames is far longer than the
    // three in-flight slots and exercises transform, state, material and placement edits in the same run.
    Assembly assembly = makeAssembly();
    Scene    scene;
    scene.setRoot(assembly.root);

    const View view = clipBoxView();
    for (std::uint64_t frame = 1; frame <= 600U; ++frame) {
        const double phase = static_cast<double>(frame) * 0.01;
        assembly.arm->setMatrix(vn::math::translate(0.2 * std::sin(phase), 0.1 * std::cos(phase), 0.0));
        if (frame % 10U == 0U) {
            assembly.link_geometry->setOpacity(0.5F + 0.001F * static_cast<float>(frame % 50U));
        }
        if (frame % 25U == 0U) {
            assembly.material->setMetallic(0.1F + 0.01F * static_cast<float>(frame % 80U));
        }
        if (frame % 40U == 0U) {
            assembly.loose->setMatrix(vn::math::translate(-0.6, 0.1 * std::sin(phase), 0.0));
        }

        EXPECT_NE(scene.publish().status, ScenePublishStatus::InsideBatch) << "frame " << frame;
        SnapshotSource source{ SceneRows::snapshot(scene) };
        source.beginFrame(frame);
        ASSERT_NE(source.snapshot(), nullptr) << "frame " << frame << " has no published snapshot";
        expectSourceAgrees(source, scene, view, "animated frame");
    }
}

TEST(SnapshotSourceTest, AnEditBatchKeepsTheSourceOnTheOldPicture)
{
    // The batch's whole point is that the published answer keeps the picture the batch started from (T31). The source
    // is fed only by `publish`, so inside the batch it must stay on the previous snapshot and move with the batch's
    // one publication after endEdit().
    Assembly assembly = makeAssembly();
    Scene    scene;
    scene.setRoot(assembly.root);

    ASSERT_NE(scene.publish().status, ScenePublishStatus::InsideBatch);
    SnapshotSource source{ SceneRows::snapshot(scene) };
    source.beginFrame(1U);

    const View view = clipBoxView();
    const auto        before = source.collectDrawItems(view);
    ASSERT_FALSE(before->empty());

    scene.beginEdit();
    assembly.arm->setMatrix(vn::math::translate(0.4, 0.0, 0.0));
    assembly.link_geometry->setOpacity(0.25F);
    EXPECT_EQ(scene.publish().status, ScenePublishStatus::InsideBatch);
    // A frame inside the batch still draws its source's snapshot - the batch publishes nothing, so the source the
    // frame built from is the same immutable publication.
    source.beginFrame(2U);
    const auto inside = source.collectDrawItems(view);
    EXPECT_TRUE(diffDrawLists(*inside, *before).same) << "a frame inside the batch keeps the batch's starting picture";

    scene.endEdit();
    EXPECT_EQ(scene.publish().status, ScenePublishStatus::Posted);
    SnapshotSource after{ SceneRows::snapshot(scene) };
    after.beginFrame(3U);
    expectSourceAgrees(after, scene, view, "after the batch");
}

TEST(SnapshotSourceTest, AnOlderSnapshotKeepsTheShapeAndProgramItWasPublishedWith)
{
    // T17 ON THE SNAPSHOT SIDE. A frame in flight must keep the material VALUES, the geometry DESCRIPTION and the
    // resolved PROGRAM it was published with, even though all three are edited through live objects. The old snapshot
    // holds immutable values; the fresh one must carry the new pointers.
    auto root = vn::make_shared<Group>();
    auto leaf = triangle();

    auto material = vn::make_shared<vn::graphics::Material>();
    material->setMetallic(0.0F);
    leaf->setMaterial(material);
    root->addChild(leaf);

    Scene scene;
    scene.setRoot(root);
    const View view = clipBoxView();

    const auto old_snapshot = SceneRows::snapshot(scene);
    const std::vector<vn::graphics::DrawItem> old_commands = selectSnapshot(*old_snapshot, view).commands;
    ASSERT_EQ(old_commands.size(), 1U);
    const auto old_description = old_commands.front().description;
    const auto old_material    = old_commands.front().material_description;
    const auto old_program     = old_commands.front().program;
    ASSERT_NE(old_description, nullptr);
    ASSERT_NE(old_material, nullptr);
    EXPECT_EQ(old_program, nullptr);

    // Three edits through live objects: a material value, a geometry buffer, and the leaf's program.
    material->setMetallic(0.75F);
    std::vector<float> positions{ 0.0F, 0.0F, 0.0F, 0.5F, 0.0F, 0.0F, 0.0F, 0.5F, 0.0F };
    leaf->setPositions(vn::make_shared<vn::Buffer<float>>(std::move(positions)));
    leaf->bumpRevision();
    auto program = vn::make_shared<vn::graphics::ShaderProgram>();
    program->setName(u8"snapshot-t17");
    leaf->setProgram(program);

    const auto fresh_snapshot = SceneRows::snapshot(scene);
    const std::vector<vn::graphics::DrawItem> fresh_commands = selectSnapshot(*fresh_snapshot, view).commands;
    ASSERT_EQ(fresh_commands.size(), 1U);
    EXPECT_NE(fresh_commands.front().description.get(), old_description.get()) << "a geometry revision is a new value";
    EXPECT_NE(fresh_commands.front().material_description.get(), old_material.get())
        << "a material revision is a new value";
    EXPECT_EQ(fresh_commands.front().program.get(), program.get()) << "the leaf's new program is what the row resolves";

    // The old snapshot is still the old picture after all three edits.
    const std::vector<vn::graphics::DrawItem> old_again = selectSnapshot(*old_snapshot, view).commands;
    ASSERT_EQ(old_again.size(), 1U);
    EXPECT_EQ(old_again.front().description.get(), old_description.get());
    EXPECT_EQ(old_again.front().material_description.get(), old_material.get());
    EXPECT_EQ(old_again.front().program.get(), old_program.get());
}

TEST(SnapshotSourceTest, SelectingAnOlderSnapshotDoesNotDescribeLiveContent)
{
    auto leaf     = triangle();
    auto material = vn::make_shared<vn::graphics::Material>();
    material->setMetallic(0.0F);
    leaf->setMaterial(material);
    auto root = vn::make_shared<Group>();
    root->addChild(leaf);

    Scene scene;
    scene.setRoot(root);
    const View view = clipBoxView();

    const auto old_snapshot             = SceneRows::snapshot(scene);
    const auto old_material_description = material->cachedDescription();
    const auto old_geometry_description = leaf->cachedDescription();
    ASSERT_NE(old_material_description, nullptr);
    ASSERT_NE(old_geometry_description, nullptr);

    // Move both live revisions past the values the snapshot carries.
    material->setMetallic(0.75F);
    leaf->bumpRevision();
    ASSERT_EQ(material->cachedDescription(), nullptr);
    ASSERT_EQ(leaf->cachedDescription(), nullptr);

    const std::vector<vn::graphics::DrawItem> commands = selectSnapshot(*old_snapshot, view).commands;
    ASSERT_EQ(commands.size(), 1U);
    EXPECT_EQ(commands.front().material_description, old_material_description);
    EXPECT_EQ(commands.front().description, old_geometry_description);
    EXPECT_EQ(material->cachedDescription(), nullptr)
        << "selection must read the published material value, not describe the live revision";
    EXPECT_EQ(leaf->cachedDescription(), nullptr)
        << "selection must read the published geometry value, not describe the live revision";
}

TEST(SnapshotSourceTest, ADifferentSnapshotIsReportedAsADifference)
{
    // A gate that cannot fail is not a gate. Clearing the source's snapshot makes the two answers differ in size, and
    // the diff must say so - this is the mutation that proves the comparison is live.
    Assembly assembly = makeAssembly();
    Scene    scene;
    scene.setRoot(assembly.root);

    ASSERT_NE(scene.publish().status, ScenePublishStatus::InsideBatch);
    SnapshotSource source{ SceneRows::snapshot(scene) };
    source.beginFrame(1U);

    const View view = clipBoxView();
    const auto        scene_list = scene.collectDrawItems(view);
    ASSERT_FALSE(scene_list->empty());

    // An empty publication (zero rows) is the "nothing published" answer, and a source of its own.
    SnapshotSource empty_source{ std::make_shared<const vn::graphics::detail::SceneSnapshot>() };
    const auto     empty = empty_source.collectDrawItems(view);
    const DrawListDiff diff = diffDrawLists(*scene_list, *empty);
    EXPECT_FALSE(diff.same);
    EXPECT_STREQ(diff.field, "count");
}
