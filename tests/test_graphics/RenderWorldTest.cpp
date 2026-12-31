#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

#if defined(__linux__)
#include <malloc.h>
#endif

#include <vine/Colorf.hpp>
#include <vine/Ptr.hpp>
#include <vine/Buffer.hpp>
#include <vine/math/Point3.hpp>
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
#include <vine/graphics/Primitive.hpp>
#include <vine/graphics/StateNode.hpp>
#include <vine/graphics/AutoTransform.hpp>
#include <vine/graphics/ViewPlacement.hpp>

#include "DrawListBake.hpp"
#include "SceneChangeFeed.hpp"
#include "SceneRows.hpp"
#include "SceneSnapshot.hpp"

using vn::graphics::Aabbd;
using vn::graphics::View;
using vn::graphics::Geometry;
using vn::graphics::Group;
using vn::graphics::MatrixTransform;
using vn::graphics::DrawItem;
using vn::graphics::Scene;
using vn::graphics::detail::buildRows;
using vn::graphics::detail::refreshBoxes;
using vn::graphics::detail::refreshRow;
using vn::graphics::detail::Row;
using vn::graphics::detail::RowRefresh;
using vn::graphics::detail::SceneBake;
using vn::sptr;
using vn::math::Vec3d;
using vn::math::Vec3f;

namespace
{

/**
 * @brief A view whose clip box is [-1, 1]^3 (identity projection and view), looking down -Z from z = 10.
 *
 * The test content is authored to sit inside that box, so "is it drawn" needs no camera object: the two sides are
 * compared on the same view value, which is exactly the input a frame passes both of them.
 */
View clipBoxView()
{
    View view;
    view.camera.eye = Vec3d(0.0, 0.0, 10.0);
    return view;
}

/**
 * @brief One triangle-list draw, authored directly (positions only, one primitive).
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
 * @brief Asserts @p actual is @p expected draw for draw, field for field.
 */
void expectSameDrawList(const std::vector<DrawItem>& actual, const std::shared_ptr<const std::vector<DrawItem>>& expected)
{
    ASSERT_TRUE(expected != nullptr);
    ASSERT_EQ(actual.size(), expected->size()) << "the two sides drew a different number of commands";
    for (std::size_t index = 0; index < actual.size(); ++index) {
        const DrawItem& lhs = actual[index];
        const DrawItem& rhs = (*expected)[index];
        EXPECT_EQ(lhs.geometry.get(), rhs.geometry.get()) << "command " << index << ": different geometry";
        EXPECT_EQ(lhs.primitive_index, rhs.primitive_index) << "command " << index << ": different primitive";
        EXPECT_EQ(lhs.program.get(), rhs.program.get()) << "command " << index << ": different program";
        EXPECT_EQ(lhs.material, rhs.material) << "command " << index << ": different material";
        EXPECT_FLOAT_EQ(lhs.opacity, rhs.opacity) << "command " << index << ": different opacity";
        EXPECT_EQ(lhs.draw_order, rhs.draw_order) << "command " << index << ": different draw order";
        for (int row = 0; row < 4; ++row) {
            for (int column = 0; column < 4; ++column) {
                EXPECT_DOUBLE_EQ(lhs.model_matrix(row, column), rhs.model_matrix(row, column))
                    << "command " << index << ": model matrix element (" << row << ", " << column << ")";
            }
        }
    }
}

/**
 * @brief A leaf the engine cannot see inside: it states its bound in WORLD space only, at a size the test sets.
 *
 * @details
 * - A Geometry subclass answers `subtreeBounds` with nullopt (see Node::subtreeBounds), so its row can only be built
 *   from the world-space answer `boundingBox()` gives. Driving that answer is how a test moves a box without touching
 *   a single vertex.
 */
class WorldAnswerLeaf : public Geometry {
  public:
    double half_extent{ 0.5 };

    /**
     * @brief Answers the world-space box the test set (this leaf states nothing in its own frame).
     *
     * @return The cube around the origin with the current half extent.
     */
    Aabbd boundingBox() const override
    {
        Aabbd box = Aabbd::empty();
        box.expandBy(vn::math::Point3d(-half_extent, -half_extent, -half_extent));
        box.expandBy(vn::math::Point3d(half_extent, half_extent, half_extent));
        return box;
    }
};

/**
 * @brief A world-only leaf whose world-space answer follows its world placement.
 *
 * @details
 * - It states nothing in its own frame (Geometry::subtreeBounds answers nullopt for a subclass), so the row keeps the
 *   box its boundingBox() gives; that box moves with worldMatrix(), which is why an ancestor placement edit must
 *   RE-READ the leaf instead of reusing the old world-space answer.
 */
class WorldTrackedLeaf : public Geometry {
  public:
    double half_extent{ 0.5 };

    Aabbd boundingBox() const override
    {
        const vn::math::Point3d centre = worldMatrix() * vn::math::Point3d(0.0, 0.0, 0.0);
        Aabbd box = Aabbd::empty();
        box.expandBy(vn::math::Point3d(centre.x - half_extent, centre.y - half_extent, centre.z - half_extent));
        box.expandBy(vn::math::Point3d(centre.x + half_extent, centre.y + half_extent, centre.z + half_extent));
        return box;
    }
};

/**
 * @brief A root with one two-deep chain and a second leaf beside it: a small articulated assembly.
 */
struct Assembly {
    sptr<Group>           root;
    sptr<MatrixTransform> arm;
    sptr<MatrixTransform> link;
    sptr<Geometry>                 link_geometry;
    sptr<Geometry>                 loose_geometry;
};

Assembly makeAssembly()
{
    Assembly assembly;
    assembly.root          = vn::make_shared<Group>();
    assembly.arm           = placed(0.2, 0.0, 0.0);
    assembly.link          = placed(0.1, 0.0, 0.0);
    assembly.link_geometry = triangle();
    assembly.loose_geometry = triangle();
    assembly.root->addChild(assembly.arm);
    assembly.arm->addChild(assembly.link);
    assembly.link->addChild(assembly.link_geometry);
    assembly.root->addChild(assembly.loose_geometry);
    return assembly;
}

} // namespace

TEST(SnapshotTest, ThePureSelectMatchesTheScene)
{
    // THE BOUNDARY STEP 2 IS ABOUT. A snapshot is a value: selecting from it never asks the Scene, a Node or a
    // material for anything. For the same view it must answer exactly what the content-side collector answers,
    // command for command - that is the equivalence the migration rides on.
    const Assembly assembly = makeAssembly();
    Scene          scene;
    scene.setRoot(assembly.root);

    const View view     = clipBoxView();
    const auto snapshot = vn::graphics::detail::SceneRows::snapshot(scene);
    ASSERT_NE(snapshot, nullptr);

    const std::vector<DrawItem> selected = vn::graphics::detail::selectSnapshot(*snapshot, view).commands;
    expectSameDrawList(selected, scene.collectDrawItems(view));
}

TEST(SnapshotTest, AnOlderSnapshotKeepsTheMaterialDescriptionItWasPublishedWith)
{
    // A material is edited through a live object, so nothing on the graph announces it. A snapshot
    // copied before the edit must keep the immutable MaterialDescription value it was published with; a snapshot
    // taken after the edit must carry the new revision. Without this, an in-flight frame would silently read the
    // new values and R9/I1 would be false.
    auto root = vn::make_shared<Group>();
    auto leaf = triangle();

    auto material = vn::make_shared<vn::graphics::Material>();
    material->setMetallic(0.0F);
    leaf->setMaterial(material);
    root->addChild(leaf);

    Scene scene;
    scene.setRoot(root);
    const View view = clipBoxView();

    const auto old_snapshot = vn::graphics::detail::SceneRows::snapshot(scene);
    const std::vector<DrawItem> old_commands = vn::graphics::detail::selectSnapshot(*old_snapshot, view).commands;
    ASSERT_EQ(old_commands.size(), 1U);
    const auto old_values = old_commands.front().material_description;
    ASSERT_NE(old_values, nullptr);
    EXPECT_FLOAT_EQ(old_values->values().metallic, 0.0F);

    material->setMetallic(0.75F);
    const auto fresh_snapshot = vn::graphics::detail::SceneRows::snapshot(scene);
    const std::vector<DrawItem> fresh_commands = vn::graphics::detail::selectSnapshot(*fresh_snapshot, view).commands;
    ASSERT_EQ(fresh_commands.size(), 1U);
    const auto fresh_values = fresh_commands.front().material_description;
    ASSERT_NE(fresh_values, nullptr);
    EXPECT_NE(fresh_values.get(), old_values.get()) << "a new material revision is a new immutable value";
    EXPECT_FLOAT_EQ(fresh_values->values().metallic, 0.75F);

    // The old snapshot is still the old picture after the edit.
    const std::vector<DrawItem> old_again = vn::graphics::detail::selectSnapshot(*old_snapshot, view).commands;
    ASSERT_EQ(old_again.size(), 1U);
    EXPECT_EQ(old_again.front().material_description.get(), old_values.get());
    EXPECT_FLOAT_EQ(old_again.front().material_description->values().metallic, 0.0F);
}

TEST(SnapshotTest, ARowOnlyPublicationSharesTheImmutableContentObject)
{
    auto root   = vn::make_shared<Group>();
    auto mover  = placed(0.0, 0.0, 0.0);
    auto leaf   = triangle();
    auto material = vn::make_shared<vn::graphics::Material>();
    material->setMetallic(0.0F);
    leaf->setMaterial(material);
    mover->addChild(leaf);
    root->addChild(mover);

    Scene scene;
    scene.setRoot(root);
    const auto first = vn::graphics::detail::SceneRows::snapshot(scene);
    ASSERT_NE(first, nullptr);
    ASSERT_NE(first->content, nullptr);

    mover->setMatrix(vn::math::translate(0.25, 0.0, 0.0));
    const auto second = vn::graphics::detail::SceneRows::snapshot(scene);
    ASSERT_NE(second, nullptr);
    EXPECT_EQ(second->content.get(), first->content.get())
        << "a row/transform publication shares the immutable content tables";

    material->setMetallic(0.5F);
    const auto third = vn::graphics::detail::SceneRows::snapshot(scene);
    ASSERT_NE(third, nullptr);
    EXPECT_NE(third->content.get(), first->content.get())
        << "a value edit publishes a new immutable content object (chunk-shared with the old one)";
    ASSERT_NE(first->content->materials.at(1U).description, nullptr);
    EXPECT_FLOAT_EQ(first->content->materials.at(1U).description->values().metallic, 0.0F)
        << "the old publication keeps its old material values";
}

TEST(SnapshotTest, MeasureWhatOneEditCostsToPublishAndSelect)
{
    // K1 / N2 FOR THE BRIDGE, OBSERVED AS A SHAPE RATHER THAN A CLOCK. The claim is "one edit publishes in
    // O(changed)": `SceneRows::snapshot` copies the 32-row chunks that moved and shares the rest. The chunk count is
    // how that is checked, and it means the same thing on a fast machine and a slow one; the microseconds are
    // printed as the record (`../memory/graphics.md`), because an absolute time is a property of the hardware - the
    // rule `SelectTest`'s measurement states as "the times are the record, not a CI gate".
    auto root = vn::make_shared<Group>();
    for (std::size_t index = 0; index < 2000U; ++index) {
        root->addChild(triangle());
    }
    Scene scene;
    scene.setRoot(root);

    const View view = clipBoxView();
    const auto warm_snapshot = vn::graphics::detail::SceneRows::snapshot(scene); // warm the bake
    std::vector<DrawItem> selected;

    constexpr int kRepetitions = 10;
    long long     publish_us   = 0;
    long long     select_us    = 0;
    vn::graphics::detail::SceneSnapshotPtr latest_snapshot;
    for (int step = 0; step < kRepetitions; ++step) {
        root->children().front()->setOpacity(0.5F + 0.001F * static_cast<float>(step));

        const auto before_publish = std::chrono::steady_clock::now();
        const auto snapshot       = vn::graphics::detail::SceneRows::snapshot(scene);
        const auto after_publish  = std::chrono::steady_clock::now();
        latest_snapshot           = snapshot;

        selected = vn::graphics::detail::selectSnapshot(*snapshot, view).commands;
        const auto after_select = std::chrono::steady_clock::now();

        publish_us += std::chrono::duration_cast<std::chrono::microseconds>(after_publish - before_publish).count();
        select_us += std::chrono::duration_cast<std::chrono::microseconds>(after_select - after_publish).count();
    }

    std::size_t shared_chunks = 0;
    for (std::size_t index = 0; index < warm_snapshot->chunks.size() && index < latest_snapshot->chunks.size(); ++index) {
        if (warm_snapshot->chunks[index] == latest_snapshot->chunks[index]) {
            ++shared_chunks;
        }
    }

    const long long publish_avg = publish_us / kRepetitions;
    const long long select_avg  = select_us / kRepetitions;
    std::printf("[measure] snapshot rows=%zu publish=%lld us select=%lld us shared=%zu/%zu\n",
                selected.size(),
                publish_avg,
                select_avg,
                shared_chunks,
                warm_snapshot->chunks.size());
    std::fflush(stdout);

    ASSERT_GT(warm_snapshot->chunks.size(), 1U) << "the fixture must span several chunks, or sharing says nothing";
    EXPECT_EQ(selected.size(), 2000U);
    EXPECT_NE(latest_snapshot.get(), warm_snapshot.get()) << "an edit is a new publication, never the cached value";
    EXPECT_EQ(shared_chunks, warm_snapshot->chunks.size() - 1U)
        << "one edit must share every chunk but the one it touched; K1 is that stopping, i.e. the whole table copied";
}

TEST(SnapshotTest, APlacementThatMovedOutsideTheFoldIsNotShared)
{
    // A chunk is shared only while the select would read the same row: the fold's answer deliberately
    // does not carry the per-view placement, because two placement values can fold to the same box - so the share test
    // compares the row's own Fold input beside it. This case builds a bake by hand, swaps ONE row's placement WITHOUT
    // moving its folded answer (what a node that forgot to announce would look like), and asks for a publication: the
    // chunk must be copied, not served from the previous one.
    class IdlePlacement final : public vn::graphics::ViewPlacement
    {
      public:
        ~IdlePlacement() override = default;

        vn::graphics::ViewDependence declaredDependence() const noexcept override
        {
            return vn::graphics::ViewDependence::None;
        }
        vn::graphics::ViewDependence dependence(const View&) const noexcept override
        {
            return vn::graphics::ViewDependence::None;
        }
        vn::math::Mat4d localMatrix(const vn::math::Mat4d&, const View&) const override
        {
            return vn::math::Mat4d{};
        }
        Aabbd conservativeParentBox(const Aabbd& own_box) const override
        {
            return own_box;
        }
        bool isBounded() const noexcept override
        {
            return true;
        }
    };

    auto billboard = vn::make_shared<vn::graphics::AutoTransform>();
    billboard->setAutoRotateMode(vn::graphics::AutoTransform::AutoRotateMode::RotateToScreen);
    billboard->setPosition(vn::math::Point3d(0.0, 0.0, -3.0));
    billboard->addChild(triangle());

    auto root = vn::make_shared<Group>();
    root->addChild(billboard);
    for (int index = 0; index < 40; ++index) {
        root->addChild(triangle());
    }

    SceneBake bake;
    buildRows(root, bake);
    const auto first =
        vn::graphics::detail::makeSceneSnapshot(bake, vn::graphics::detail::RowsVersion{ 1U, 1U, 0U, 0U }, nullptr);
    ASSERT_GE(first->chunks.size(), 2U) << "the fixture must span several chunks, or sharing says nothing";

    std::size_t billboard_row = 0U;
    for (; billboard_row < bake.rows.size(); ++billboard_row) {
        if (bake.rows[billboard_row].own.fold.placement != nullptr) {
            break;
        }
    }
    ASSERT_LT(billboard_row, bake.rows.size()) << "the bake read no per-view placement at all";
    ASSERT_LT(billboard_row, vn::graphics::detail::SceneSnapshot::kRowsPerChunk) << "the fixture puts the billboard in the first chunk";

    bake.rows[billboard_row].own.fold.placement = vn::make_shared<IdlePlacement>();
    const auto second =
        vn::graphics::detail::makeSceneSnapshot(bake, vn::graphics::detail::RowsVersion{ 1U, 2U, 0U, 0U }, first);

    EXPECT_EQ(second->row(billboard_row).own.fold.placement.get(), bake.rows[billboard_row].own.fold.placement.get())
        << "the publication shared a chunk whose select input moved: it would draw the previous placement";
    EXPECT_EQ(second->chunks.back(), first->chunks.back()) << "a chunk whose rows did not move is still shared";
}

TEST(SnapshotTest, AnEditedTransformRepublishesAndMatchesTheScene)
{
    // The incremental row refresh must handle the common container edit (a placement change) without falling back
    // to the whole-table build, and the resulting snapshot must still answer the same list as the Scene.
    const Assembly assembly = makeAssembly();
    Scene          scene;
    scene.setRoot(assembly.root);

    const View view   = clipBoxView();
    const auto        before = vn::graphics::detail::SceneRows::snapshot(scene);

    assembly.arm->setMatrix(vn::math::translate(0.25, 0.1, 0.0));
    const auto after = vn::graphics::detail::SceneRows::snapshot(scene);
    ASSERT_NE(after, nullptr);
    EXPECT_NE(before.get(), after.get()) << "an edit is a new publication";

    const std::vector<DrawItem> selected = vn::graphics::detail::selectSnapshot(*after, view).commands;
    expectSameDrawList(selected, scene.collectDrawItems(view));
}

TEST(SnapshotTest, AnEditRefoldsEveryDescendantAcrossChunkBoundaries)
{
    // An edit re-folds the edited node's WHOLE subtree, but only the edited node and its ANCESTORS
    // see their content epoch move (Node::announceContentChange climbs up, never down). A chunk holding nothing but
    // descendants therefore passed the share test and was served from the previous publication, so part of a moved
    // subtree was drawn where it used to be - and the staleness persisted across later publications.
    //
    // The expectation is computed from the EDIT, not from a snapshot: every leaf below the edited transform sits at
    // x = 0.5 once the edit landed, whatever any chunk happens to hold.
    auto root = vn::make_shared<Group>();
    auto arm  = placed(0.0, 0.0, 0.0);
    root->addChild(arm);

    std::vector<sptr<Geometry>> leaves;
    for (int index = 0; index < 40; ++index) { // arm + root + 40 leaves: the edited subtree spans more than one chunk
        sptr<Geometry> leaf = triangle();
        arm->addChild(leaf);
        leaves.push_back(leaf);
    }
    const sptr<Geometry> beside = triangle(); // the branch the edit does not touch, sharing the last chunk
    root->addChild(beside);

    Scene scene;
    scene.setRoot(root);
    const View view = clipBoxView();
    const auto before = vn::graphics::detail::SceneRows::snapshot(scene);
    ASSERT_GT(before->row_count, vn::graphics::detail::SceneSnapshot::kRowsPerChunk)
        << "a single-chunk fixture cannot see the share rule this test is about";

    arm->setMatrix(vn::math::translate(0.5, 0.0, 0.0));
    const auto after = vn::graphics::detail::SceneRows::snapshot(scene);
    ASSERT_NE(after, nullptr);

    const std::vector<DrawItem> selected = vn::graphics::detail::selectSnapshot(*after, view).commands;

    std::size_t under_the_arm = 0;
    for (const DrawItem& command : selected) {
        if (command.node == beside->id()) {
            EXPECT_NEAR(command.model_matrix.element(0, 3), 0.0, 1e-12) << "the untouched branch stayed where it was";
            continue;
        }
        ++under_the_arm;
        EXPECT_NEAR(command.model_matrix.element(0, 3), 0.5, 1e-12)
            << "a leaf BELOW the edited node was served from the previous publication";
    }
    EXPECT_EQ(under_the_arm, leaves.size()) << "every leaf below the edited transform is drawn from the new picture";
}

TEST(SnapshotTest, AnEditBelowAStateNodeKeepsWhatTheStateNodeContributes)
{
    // The fold used to store the inherited state / material / program only on rows that DRAW, so a
    // container row held nothing - while the incremental path reads the parent's row back as the seed of a re-fold.
    // Editing a transform under a StateNode therefore dropped everything the StateNode contributed for the whole
    // edited subtree, and the command lost the state, the material and the program it was drawn with.
    auto root = vn::make_shared<Group>();
    auto hud  = vn::make_shared<vn::graphics::StateNode>();
    auto arm  = placed(0.1, 0.0, 0.0);
    const sptr<Geometry> leaf = triangle();

    vn::graphics::DepthState depth;
    depth.test    = false;
    depth.write   = false;
    hud->setDepth(depth);
    auto material = vn::make_shared<vn::graphics::Material>();
    material->setMetallic(0.0F);
    hud->setMaterial(material);

    arm->addChild(leaf);
    hud->addChild(arm);
    root->addChild(hud);

    Scene scene;
    scene.setRoot(root);
    const View view = clipBoxView();

    const auto before = vn::graphics::detail::SceneRows::snapshot(scene);
    ASSERT_NE(before, nullptr);

    arm->setMatrix(vn::math::translate(0.2, 0.0, 0.0));
    const auto after = vn::graphics::detail::SceneRows::snapshot(scene);
    ASSERT_NE(after, nullptr);
    EXPECT_NE(before.get(), after.get()) << "the edit has to reach the publication path";

    const std::vector<DrawItem> selected = vn::graphics::detail::selectSnapshot(*after, view).commands;
    ASSERT_EQ(selected.size(), 1U);

    const DrawItem& command = selected.front();
    EXPECT_NEAR(command.model_matrix.element(0, 3), 0.2, 1e-12) << "the edit itself landed";
    ASSERT_TRUE(command.authored_state.depth.has_value())
        << "the StateNode's depth state was dropped by the re-fold (a container row stored nothing to inherit)";
    EXPECT_FALSE(command.authored_state.depth->test) << "the state the ancestor stated is the state the command carries";
    EXPECT_FALSE(command.authored_state.depth->write);
    ASSERT_FALSE(command.material.empty()) << "the StateNode's material was dropped by the re-fold";
    EXPECT_EQ(command.material.asset(), material);
}

TEST(SnapshotTest, AVisibleEditBesideAHiddenChildStaysIncremental)
{
    Scene scene;
    auto  root    = vn::make_shared<Group>();
    auto  visible = placed(0.0, 0.0, 0.0);
    auto  hidden  = placed(0.5, 0.0, 0.0);
    visible->addChild(triangle());
    hidden->setVisible(false);
    root->addChild(visible);
    root->addChild(hidden);
    scene.setRoot(root);
    ASSERT_TRUE(scene.publish().posted());

    const auto before = vn::graphics::detail::SceneRows::snapshot(scene);
    visible->setMatrix(vn::math::translate(0.25, 0.25, 0.0));
    ASSERT_TRUE(scene.publish().posted());
    const auto after = vn::graphics::detail::SceneRows::snapshot(scene);
    ASSERT_NE(before.get(), after.get());
    EXPECT_EQ(after->version.table, before->version.table)
        << "a hidden sibling states no row; it must not make an ordinary edit fall back to a full rebuild";
    EXPECT_NE(after->version.selection, before->version.selection);
}

TEST(SnapshotTest, AHiddenSubtreeEditNeitherRepublishesNorRebuilds)
{
    Scene scene;
    auto  root   = vn::make_shared<Group>();
    auto  hidden = placed(0.0, 0.0, 0.0);
    hidden->setVisible(false);
    hidden->addChild(triangle());
    root->addChild(hidden);
    scene.setRoot(root);
    ASSERT_TRUE(scene.publish().posted());

    const auto          before      = vn::graphics::detail::SceneRows::snapshot(scene);
    const std::uint64_t bakes_before = scene.contentBakeCount();
    hidden->setMatrix(vn::math::translate(1.0, 0.0, 0.0));
    const auto result = scene.publish();
    EXPECT_EQ(result.status, vn::graphics::ScenePublishStatus::Unchanged)
        << "an edit wholly inside a hidden subtree cannot change a published row";
    EXPECT_EQ(scene.contentBakeCount(), bakes_before) << "it must not rebuild the table either";
    EXPECT_EQ(vn::graphics::detail::SceneRows::snapshot(scene).get(), before.get())
        << "the publication the frame draws is the same immutable value";

    // Showing the subtree later is the visible transition: one rebuild brings the hidden edit in.
    hidden->setVisible(true);
    ASSERT_TRUE(scene.publish().posted());
    EXPECT_GT(scene.contentBakeCount(), bakes_before);
}

TEST(SnapshotTest, ARebuildDoesNotReplayTheEditsItAlreadyIncorporated)
{
    Scene scene;
    auto  root = vn::make_shared<Group>();
    root->addChild(placed(0.0, 0.0, 0.0));
    scene.setRoot(root);
    ASSERT_TRUE(scene.publish().posted());

    const std::uint64_t before = scene.contentBakeCount();
    root->addChild(placed(1.0, 0.0, 0.0)); // a child-list change: Group::addChild announces the root
    ASSERT_TRUE(scene.publish().posted());
    const std::uint64_t after_rebuild = scene.contentBakeCount();
    EXPECT_GT(after_rebuild, before) << "a structural edit rebuilds the row set";

    (void)scene.publish();
    EXPECT_EQ(scene.contentBakeCount(), after_rebuild)
        << "the rebuild already incorporated every pending edit; its inbox must be armed empty";
}

TEST(SnapshotTest, InvalidateContentRebuildsOnceAndReArmsItsSignal)
{
    Scene scene;
    auto  root   = vn::make_shared<Group>();
    auto  hidden = placed(0.5, 0.0, 0.0);
    hidden->setVisible(false);
    root->addChild(placed(0.0, 0.0, 0.0));
    root->addChild(hidden);
    scene.setRoot(root);
    ASSERT_TRUE(scene.publish().posted());
    const std::uint64_t before = scene.contentBakeCount();

    scene.invalidateContent();
    ASSERT_TRUE(scene.publish().posted());
    EXPECT_EQ(scene.contentBakeCount(), before + 1U) << "one whole-subtree invalidation is one rebuild";
    EXPECT_FALSE(scene.publish().posted()) << "the invalidation signal is consumed by that rebuild";
    EXPECT_EQ(scene.contentBakeCount(), before + 1U);
}

TEST(SnapshotTest, ACulledSelectionDoesNotReserveTheWholeScene)
{
    auto root = vn::make_shared<Group>();
    root->addChild(triangle());
    for (int index = 0; index < 2000; ++index) {
        root->addChild(placed(100.0 + static_cast<double>(index), 0.0, 0.0));
    }
    Scene scene;
    scene.setRoot(root);
    const auto snapshot = vn::graphics::detail::SceneRows::snapshot(scene);
    ASSERT_NE(snapshot, nullptr);
    ASSERT_GT(snapshot->row_count, 2000U);

    const vn::graphics::detail::Selection selection = vn::graphics::detail::selectSnapshot(*snapshot, clipBoxView());
    ASSERT_EQ(selection.commands.size(), 1U);
    EXPECT_LT(selection.commands.capacity(), snapshot->row_count)
        << "a culled view must not reserve and retain one DrawItem per row of the scene";
}

TEST(SnapshotTest, MeasureWhatASnapshotKeepsResident)
{
    // K2: the snapshot must not cost more than 3x the row table it copies (N3's target is 2x). The measured delta
    // covers the chunk vectors and the ResolvedDraw allocations; the row-table estimate uses the same capacities, so the
    // ratio is the comparison the audit asks for rather than a machine-specific absolute byte count.
#if defined(__GLIBC__)
    auto root = vn::make_shared<Group>();
    for (std::size_t index = 0; index < 2000U; ++index) {
        root->addChild(triangle());
    }
    Scene scene;
    scene.setRoot(root);

    const View view = clipBoxView();
    (void)scene.collectDrawItems(view); // build the rows (the baseline)

    const std::size_t before = mallinfo2().uordblks;
    const auto        snapshot = vn::graphics::detail::SceneRows::snapshot(scene);
    const std::size_t after = mallinfo2().uordblks;

    std::size_t row_bytes = 0U;
    for (const auto& chunk : snapshot->chunks) {
        row_bytes += chunk->capacity() * sizeof(vn::graphics::detail::Row);
    }

    const std::size_t snapshot_bytes = after >= before ? after - before : 0U;
    const double      ratio          = row_bytes == 0U ? 0.0 : static_cast<double>(snapshot_bytes) / static_cast<double>(row_bytes);
    std::printf("[measure] snapshot resident rows=%zu row_bytes=%zu snapshot_bytes=%zu ratio=%.2f\n",
                snapshot->row_count,
                row_bytes,
                snapshot_bytes,
                ratio);
    std::fflush(stdout);
    EXPECT_LT(ratio, 3.0) << "K2: the snapshot must stay below 3x the row table";
    EXPECT_LE(ratio, 2.0) << "N3: target is at most 2x the row table";
#else
    GTEST_SKIP() << "K2 needs mallinfo2 (glibc)";
#endif
}

TEST(DrawListBakeTest, ARefreshFoldsOnlyWhatChanged)
{
    // A box climbs, but only when it MOVED: a collection over unchanged boxes folds nothing, and one changed leaf
    // costs its own answer plus the chain above it. That is the content side of the same rule a published snapshot
    // follows on an edit, and it is what keeps a streaming buffer's per-frame cost at its chain instead of the table.
    auto root  = vn::make_shared<Group>();
    auto left  = placed(-0.6, 0.0, 0.0);
    auto right = placed(0.6, 0.0, 0.0);
    auto leaf  = vn::make_shared<WorldAnswerLeaf>();
    const sptr<Geometry> other = triangle(); // the engine's own leaf: answers in its own frame
    left->addChild(leaf);
    right->addChild(other);
    root->addChild(left);
    root->addChild(right);

    SceneBake bake;
    buildRows(root, bake);

    const auto row_of = [&bake](vn::graphics::NodeId identity) -> const Row* {
        for (const Row& row : bake.rows) {
            if (row.identity == identity) {
                return &row;
            }
        }
        return nullptr;
    };

    // Nothing announced since the build: a collection over unchanged boxes re-derives nothing at all.
    EXPECT_EQ(refreshBoxes(bake), 0U) << "an unchanged table folds nothing";

    const Row* other_row = row_of(other->id());
    ASSERT_NE(other_row, nullptr);
    const Aabbd other_box = other_row->resolved.world_box;

    // The leaf's bound moves. Only its row and the rows above it are re-derived, and the other branch is untouched.
    leaf->half_extent = 0.9;
    EXPECT_EQ(refreshBoxes(bake), 1U) << "one leaf moved, so one box was re-read";

    const Row* leaf_row = row_of(leaf->id());
    ASSERT_NE(leaf_row, nullptr);
    EXPECT_NEAR(leaf_row->resolved.world_box.max().x, 0.9, 1e-12) << "the world-space answer the leaf gave, and nothing else";
    const Row* left_row = row_of(left->id());
    ASSERT_NE(left_row, nullptr);
    EXPECT_NEAR(left_row->resolved.world_box.max().x, 0.9, 1e-12) << "the chain above the changed leaf followed it";
    EXPECT_TRUE(row_of(other->id())->resolved.world_box == other_box) << "the other branch was not re-derived";

    // ...and it settles: a second look at the same table finds nothing to do.
    EXPECT_EQ(refreshBoxes(bake), 0U) << "and the next look folds nothing";
}

TEST(DrawListBakeTest, ARefreshClassifiesWhatMoved)
{
    // `refreshRow` is the incremental edit path's one question: can the fold replay this change, or must the table be
    // rebuilt? The answer is derived from the two `RowOwn` groups (defaulted equality on `Fold` / `Body`), never from
    // a hand-written field list - which is what this test pins: a field added to `RowOwn` has to land on one side of
    // the line deliberately, not by being forgotten.
    auto              root = vn::make_shared<Group>();
    auto              arm  = placed(0.1, 0.0, 0.0);
    const sptr<Geometry> leaf = triangle();
    arm->addChild(leaf);
    root->addChild(arm);

    SceneBake bake;
    buildRows(root, bake);

    const auto index_of = [&bake](vn::graphics::NodeId identity) {
        for (std::size_t index = 0; index < bake.rows.size(); ++index) {
            if (bake.rows[index].identity == identity) {
                return static_cast<std::uint32_t>(index);
            }
        }
        return std::numeric_limits<std::uint32_t>::max();
    };
    const std::uint32_t arm_index  = index_of(arm->id());
    const std::uint32_t leaf_index = index_of(leaf->id());
    ASSERT_LT(arm_index, bake.rows.size());
    ASSERT_LT(leaf_index, bake.rows.size());

    // Nothing announced, nothing moved - and re-reading is what the table now holds.
    EXPECT_EQ(refreshRow(bake, arm_index), RowRefresh::NoChange) << "a row re-read from the same node is unchanged";

    // THE REPLAYABLE SET: placement, opacity, layers and draw order are what the fold re-derives from values.
    arm->setMatrix(vn::math::translate(0.25, 0.0, 0.0));
    EXPECT_EQ(refreshRow(bake, arm_index), RowRefresh::RefoldSubtree) << "a moved placement is a re-fold, not a rebuild";
    EXPECT_EQ(refreshRow(bake, arm_index), RowRefresh::NoChange) << "the row now holds the re-read value";

    arm->setOpacity(0.5F);
    EXPECT_EQ(refreshRow(bake, arm_index), RowRefresh::RefoldSubtree) << "opacity is part of the replayable set";

    leaf->setLayers(1U << 3U);
    EXPECT_EQ(refreshRow(bake, leaf_index), RowRefresh::RefoldSubtree) << "a layer declaration is part of it too";

    // A geometry material change rebinds the geometry's existing draw range copy-on-write: the row's range indices
    // stay put, so the row needs no re-fold, while the content-table changed flag moves content/selection revisions.
    auto material = vn::make_shared<vn::graphics::Material>();
    leaf->setMaterial(material);
    bool content_changed = false;
    EXPECT_EQ(refreshRow(bake, leaf_index, nullptr, &content_changed), RowRefresh::NoChange)
        << "a same-count geometry binding edit reuses the row's draw range";
    EXPECT_TRUE(content_changed) << "the content table changed even though the row indices did not";

    // An index that names no row cannot be refreshed: the conservative answer is the rebuild.
    EXPECT_EQ(refreshRow(bake, static_cast<std::uint32_t>(bake.rows.size())), RowRefresh::RebuildTable);
}

TEST(DrawListBakeTest, AContentSlotEditReusesItsDrawRangeAndKeepsOldSnapshots)
{
    auto root = vn::make_shared<Group>();
    const sptr<Geometry> leaf = triangle();
    root->addChild(leaf);

    SceneBake bake;
    buildRows(root, bake);

    std::uint32_t leaf_index = 0U;
    for (; leaf_index < bake.rows.size(); ++leaf_index) {
        if (bake.rows[leaf_index].identity == leaf->id()) {
            break;
        }
    }
    ASSERT_LT(leaf_index, bake.rows.size());
    const std::uint32_t geometry_slot = bake.rows[leaf_index].own.body.geometry_slot;
    ASSERT_NE(geometry_slot, vn::graphics::detail::kNoGeometrySlot);
    const std::uint32_t draw_begin = bake.rows[leaf_index].own.body.draw_begin;
    const std::size_t   draw_table_size = bake.content.draws.size();
    ASSERT_EQ(bake.content.geometries.at(geometry_slot).draw_begin, draw_begin);
    ASSERT_EQ(bake.content.geometries.at(geometry_slot).draw_count, 1U);
    ASSERT_EQ(bake.content.geometries.at(geometry_slot).draw_begin, 0U);

    const auto before = vn::graphics::detail::makeSceneSnapshot(bake, vn::graphics::detail::RowsVersion{ 1U, 1U, 0U, 0U }, nullptr);
    ASSERT_NE(before, nullptr);
    const std::uint32_t old_material_slot = before->content->draws.at(draw_begin).material_slot;

    // A material edit with the same primitive count rewrites the geometry's existing range copy-on-write: the table
    // does not grow, the row keeps its slot/range indices, and the published snapshot keeps its own old chunk.
    const auto material = vn::make_shared<vn::graphics::Material>();
    material->setBaseColor(vn::Colorf{ 1.0F, 0.0F, 0.0F, 1.0F });
    leaf->setMaterial(material);
    bool content_changed = false;
    EXPECT_EQ(refreshRow(bake, leaf_index, nullptr, &content_changed), RowRefresh::NoChange);
    EXPECT_TRUE(content_changed) << "the content table changed even though the row's range indices did not";
    EXPECT_EQ(bake.rows[leaf_index].own.body.draw_begin, draw_begin);
    EXPECT_EQ(bake.content.draws.size(), draw_table_size) << "the range was reused instead of appended";
    EXPECT_GT(bake.content.draws.at(draw_begin).material_slot, old_material_slot);
    EXPECT_EQ(before->content->draws.at(draw_begin).material_slot, old_material_slot)
        << "the old snapshot must keep the range it was published with";

    // A primitive-count change cannot keep the range length: the new range is appended, the old one is recorded as
    // wasted, and the live slot count follows the new geometry shape.
    const std::size_t live_before    = bake.live_draw_slots;
    const std::size_t wasted_before  = bake.wasted_draw_slots;
    vn::graphics::Primitive extra;
    extra.topology = vn::graphics::Topology::Triangles;
    leaf->addPrimitive(extra);
    leaf->bumpRevision();
    content_changed = false;
    EXPECT_EQ(refreshRow(bake, leaf_index, nullptr, &content_changed), RowRefresh::RefoldSubtree)
        << "the range indices changed, so the row's own body moved";
    EXPECT_TRUE(content_changed);
    EXPECT_EQ(bake.rows[leaf_index].own.body.draw_count, 2U);
    EXPECT_EQ(bake.live_draw_slots, live_before + 1U);
    EXPECT_EQ(bake.wasted_draw_slots, wasted_before + 1U) << "the orphaned one-draw range is now dead";
    EXPECT_GT(bake.content.draws.size(), draw_table_size + 1U);

    // Repeated same-count material edits keep reusing the new range; only the table bound can trigger compaction.
    const std::size_t grown_size = bake.content.draws.size();
    for (int index = 0; index < 8; ++index) {
        const auto next = vn::make_shared<vn::graphics::Material>();
        next->setBaseColor(vn::Colorf{ 0.0F, static_cast<float>(index) / 8.0F, 0.0F, 1.0F });
        leaf->setMaterial(next);
        (void)refreshRow(bake, leaf_index, nullptr, &content_changed);
        EXPECT_TRUE(content_changed);
    }
    EXPECT_EQ(bake.content.draws.size(), grown_size) << "same-count binding edits never grow the draw table";
}

TEST(DrawListBakeTest, ContentCompactionIsBoundedByLiveSlotsAndWaste)
{
    auto root = vn::make_shared<Group>();
    const sptr<Geometry> leaf = triangle();
    root->addChild(leaf);
    SceneBake bake;
    buildRows(root, bake);
    EXPECT_FALSE(vn::graphics::detail::contentCompactionNeeded(bake));

    // Toggle the primitive count enough times that orphaned draw ranges exceed the threshold.
    bool toggled = false;
    for (int step = 0; step < 6000 && !vn::graphics::detail::contentCompactionNeeded(bake); ++step) {
        leaf->clearPrimitives();
        vn::graphics::Primitive primitive;
        primitive.topology = vn::graphics::Topology::Triangles;
        leaf->addPrimitive(primitive);
        if (toggled) {
            leaf->addPrimitive(primitive);
        }
        leaf->bumpRevision();
        bool changed = false;
        (void)refreshRow(bake, 1U, nullptr, &changed);
        toggled = !toggled;
    }
    EXPECT_TRUE(vn::graphics::detail::contentCompactionNeeded(bake))
        << "the orphaned draw ranges must trigger a rebuild instead of growing without bound";

    // The material/program slot tables are bounded by the same live upper bound: a chain of distinct material
    // bindings on one geometry accumulates slots only until the compaction predicate answers true.
    auto                 root_materials = vn::make_shared<Group>();
    const sptr<Geometry> material_leaf  = triangle();
    root_materials->addChild(material_leaf);
    SceneBake material_bake;
    buildRows(root_materials, material_bake);
    EXPECT_FALSE(vn::graphics::detail::contentCompactionNeeded(material_bake));
    for (int step = 0; step < 6000 && !vn::graphics::detail::contentCompactionNeeded(material_bake); ++step) {
        const auto material = vn::make_shared<vn::graphics::Material>();
        material->setBaseColor(vn::Colorf{ 0.0F, static_cast<float>(step % 8) / 8.0F, 0.0F, 1.0F });
        material_leaf->setMaterial(material);
        bool changed = false;
        (void)refreshRow(material_bake, 1U, nullptr, &changed);
    }
    EXPECT_TRUE(vn::graphics::detail::contentCompactionNeeded(material_bake))
        << "the material slot table growth must trigger a rebuild past its bound";
}

TEST(SnapshotTest, MovingAnAncestorReReadsAWorldOnlyLeaf)
{
    auto                 root = vn::make_shared<Group>();
    auto                 arm  = placed(0.0, 0.0, 0.0);
    const auto           leaf = vn::make_shared<WorldTrackedLeaf>();
    arm->addChild(leaf);
    root->addChild(arm);

    Scene scene;
    scene.setRoot(root);
    const View view = clipBoxView();
    const auto before = vn::graphics::detail::SceneRows::snapshot(scene);
    ASSERT_NE(before, nullptr);

    // The leaf answers in world space and its answer follows the moved ancestor; the incremental path must re-read
    // that answer instead of carrying the old world box into the new ancestor transform.
    arm->setMatrix(vn::math::translate(2.0, 0.0, 0.0));
    const auto after = vn::graphics::detail::SceneRows::snapshot(scene);
    ASSERT_NE(after, nullptr);
    EXPECT_EQ(after->version.table, before->version.table) << "the edit stays on the incremental path";
    bool saw_leaf = false;
    for (std::size_t index = 0; index < after->row_count; ++index) {
        const Row& row = after->row(index);
        if (row.identity == leaf->id()) {
            saw_leaf = true;
            ASSERT_TRUE(row.resolved.world_box.isValid());
            EXPECT_NEAR(row.resolved.world_box.max().x, 2.5, 1e-12)
                << "the world-only leaf's answer was re-read after its ancestor moved";
            EXPECT_NEAR(row.resolved.local_box.max().x, 0.5, 1e-12)
                << "the re-read world box folds back into the leaf's local frame";
        }
    }
    EXPECT_TRUE(saw_leaf);
    const std::vector<DrawItem> selected = vn::graphics::detail::selectSnapshot(*after, view).commands;
    expectSameDrawList(selected, scene.collectDrawItems(view));
}

TEST(SnapshotTest, ABufferEditRefreshesOnlyDependentRowsAndSharesUntouchedChunks)
{
    auto positions = vn::make_shared<vn::Buffer<float>>(std::vector<float>{ 0.0F, 0.0F, 0.0F, 0.5F, 0.0F, 0.0F, 0.0F, 0.5F, 0.0F });
    auto streaming = [&positions]() {
        auto geometry = vn::make_shared<Geometry>();
        geometry->setPositions(positions);
        geometry->bumpRevision();
        return geometry;
    };
    const sptr<Geometry> first  = streaming();
    const sptr<Geometry> second = streaming();

    auto root = vn::make_shared<Group>();
    root->addChild(first);
    for (int index = 0; index < 70; ++index) {
        root->addChild(triangle());
    }
    root->addChild(second);

    Scene scene;
    scene.setRoot(root);
    const auto before = vn::graphics::detail::SceneRows::snapshot(scene);
    ASSERT_NE(before, nullptr);
    ASSERT_GE(before->chunks.size(), 3U) << "the two dependent rows sit in separate chunks with untouched rows between";
    const std::uint64_t bakes_before = scene.contentBakeCount();

    {
        auto edit = positions->edit();
        edit[0]   = 2.0F;
        edit[1]   = 2.0F;
        edit[2]   = 0.0F;
    }
    const auto after = vn::graphics::detail::SceneRows::snapshot(scene);
    ASSERT_NE(after, nullptr);
    EXPECT_EQ(scene.contentBakeCount(), bakes_before) << "a buffer edit refreshes rows, it does not rebuild the table";

    bool saw_first  = false;
    bool saw_second = false;
    for (std::size_t index = 0; index < after->row_count; ++index) {
        const Row& row = after->row(index);
        if (row.identity == first->id() || row.identity == second->id()) {
            ASSERT_TRUE(row.resolved.local_box.isValid());
            EXPECT_NEAR(row.resolved.local_box.max().x, 2.0, 1e-12)
                << "both rows sharing the edited buffer must be refreshed";
            saw_first  = saw_first || row.identity == first->id();
            saw_second = saw_second || row.identity == second->id();
        }
    }
    EXPECT_TRUE(saw_first);
    EXPECT_TRUE(saw_second);
    EXPECT_NE(after->chunks[0], before->chunks[0]) << "the first dependent row's chunk must be copied";
    EXPECT_EQ(after->chunks[1], before->chunks[1]) << "the untouched middle chunk stays shared";
    EXPECT_NE(after->chunks[2], before->chunks[2]) << "the second dependent row's chunk must be copied";
}

TEST(SceneChangeFeedTest, WatchesReportOnlyDependentRowsAndPruneOnUnwatch)
{
    auto positions_a = vn::make_shared<vn::Buffer<float>>(std::vector<float>{ 0.0F, 0.0F, 0.0F });
    auto positions_b = vn::make_shared<vn::Buffer<float>>(std::vector<float>{ 0.0F, 0.0F, 0.0F });
    auto geometry_a  = vn::make_shared<Geometry>();
    auto geometry_b  = vn::make_shared<Geometry>();
    geometry_a->setPositions(positions_a);
    geometry_a->bumpRevision();
    geometry_b->setPositions(positions_b);
    geometry_b->bumpRevision();
    const auto description_a = geometry_a->description();
    const auto description_b = geometry_b->description();

    vn::graphics::detail::SceneChangeFeed feed;
    feed.beginWatchingRows(3U);
    feed.watchRow(0U, *description_a);
    feed.watchRow(2U, *description_a);
    feed.watchRow(1U, *description_b);

    std::vector<std::uint32_t> moved;
    EXPECT_FALSE(feed.takeMovedRows(moved)) << "an untouched watch table reports nothing";

    positions_a->bumpRevision();
    EXPECT_TRUE(feed.takeMovedRows(moved));
    std::sort(moved.begin(), moved.end());
    EXPECT_EQ(moved, (std::vector<std::uint32_t>{ 0U, 2U })) << "the shared buffer reports every dependent row once";
    EXPECT_FALSE(feed.takeMovedRows(moved)) << "the shadow revision advanced, so a second look is quiet";

    positions_b->bumpRevision();
    feed.unwatchRow(1U);
    EXPECT_FALSE(feed.takeMovedRows(moved)) << "unwatching prunes the dependency instead of reporting a stale row";

    feed.watchRow(1U, *description_a);
    positions_a->bumpRevision();
    EXPECT_TRUE(feed.takeMovedRows(moved));
    ASSERT_EQ(moved.size(), 3U) << "the re-watched row joined the shared dependency";
    EXPECT_TRUE(std::find(moved.begin(), moved.end(), 1U) != moved.end());

    feed.clearWatches();
    positions_a->bumpRevision();
    EXPECT_FALSE(feed.takeMovedRows(moved)) << "a cleared watch table has no dependencies to report";
}
