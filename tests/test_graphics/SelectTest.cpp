#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <random>
#include <thread>
#include <vector>

#include <vine/math/Point3.hpp>
#include <vine/math/Transform3.hpp>

#include <vine/models/TriangleMesh.hpp>

#include <vine/graphics/Camera.hpp>
#include <vine/graphics/CameraSnapshot.hpp>
#include <vine/graphics/View.hpp>
#include <vine/graphics/ViewPlacement.hpp>
#include <vine/graphics/AutoTransform.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/MatrixTransform.hpp>
#include <vine/graphics/DrawItem.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/Viewport.hpp>

#include "DrawListBake.hpp"
#include "DrawListDiff.hpp"
#include "Frustum.hpp"
#include "SceneRows.hpp"
#include "SceneSnapshot.hpp"
#include "SnapshotSource.hpp"

using vn::geom::spatial::Aabbd;
using vn::graphics::View;
using vn::graphics::Geometry;
using vn::graphics::Material;
using vn::graphics::MatrixTransform;
using vn::graphics::DrawItem;
using vn::graphics::Scene;
using vn::graphics::Viewport;
using vn::graphics::detail::diffDrawLists;
using vn::graphics::detail::Frustum;
using vn::graphics::detail::makeSortKey;
using vn::graphics::detail::Row;
using vn::graphics::detail::SceneRows;
using vn::graphics::detail::selectSnapshot;
using vn::graphics::detail::sortCollected;
using vn::graphics::detail::SnapshotSource;
using vn::graphics::detail::SortKey;
using vn::sptr;
using vn::math::Mat4d;
using vn::math::Point3d;
using vn::math::Vec3d;
using vn::math::Vec3f;

namespace
{

/** @brief A key by intent (field order: draw order, layer, transparency, depth, tie). */
SortKey key(std::int32_t order, std::uint32_t layer, bool transparent, std::int64_t depth, std::uint64_t tie)
{
    return SortKey{ order, layer, transparent, depth, tie };
}

/** @brief One triangle geometry (positions only, one primitive). */
sptr<Geometry> triangleGeometry()
{
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ Vec3f(0.0F, 0.0F, 0.0F), Vec3f(0.6F, 0.0F, 0.0F), Vec3f(0.0F, 0.6F, 0.0F) });
    mesh->bumpRevision();
    return vn::graphics::geometryFromShape(*mesh);
}

/**
 * @brief Builds a scene whose rows exercise every part of the order (draw order, layer, transparency, depth).
 *
 * Varied content is what makes "the same input answers the same list" meaningful: an order that depends on anything
 * the list does not control would show up as a different sequence between two runs.
 */
void buildSelectScene(Scene& scene)
{
    auto root = vn::make_shared<vn::graphics::Group>();
    scene.setRoot(root);

    auto transparent = vn::make_shared<Material>();
    transparent->setAlphaMode(vn::graphics::AlphaMode::Blend);

    for (int index = 0; index < 40; ++index) {
        auto node     = vn::make_shared<MatrixTransform>();
        auto geometry = triangleGeometry();
        if (index % 5 == 0) {
            geometry->setMaterial(transparent);
        }
        if (index % 7 == 0) {
            node->setDrawOrder(1);
        }
        if (index % 6 == 0) {
            node->setLayers(1U << 1);
        }
        node->setMatrix(vn::math::translate(Vec3d((index % 8) * 0.4 - 1.6, (index / 8) * 0.4 - 1.0, -3.0 - (index % 5))));
        node->addChild(geometry);
        root->addChild(node);
    }
}

/** @brief A view value looking at @p target from @p eye, with a stated device-pixel rectangle. */
View viewFrom(const Vec3d& eye, const Vec3d& target, const Viewport& viewport)
{
    auto camera = vn::make_shared<vn::graphics::Camera>();
    camera->lookAt(eye, target, Vec3d(0.0, 1.0, 0.0));
    camera->setPerspective(60.0, 0.1, 100.0);

    const vn::graphics::CameraSnapshot value = vn::graphics::CameraSnapshot::of(*camera);
    View                             view;
    view.camera.projection = value.projection;
    view.camera.view       = value.view;
    view.camera.eye        = value.eye;
    view.camera.up         = value.up;
    view.viewport   = viewport;
    return view;
}

/**
 * @brief A placement that visibly reads the viewport's ORIGIN (its x) as well as its extent.
 *
 * Used to prove the memo keys on the whole viewport: a list built for one same-sized rectangle at another origin
 * must not be served from the first one.
 */
class ViewportOriginPlacement final : public vn::graphics::ViewPlacement {
  public:
    vn::graphics::ViewDependence declaredDependence() const noexcept override
    {
        return vn::graphics::ViewDependence::ViewAndViewport;
    }

    vn::graphics::ViewDependence dependence(const View& view) const noexcept override
    {
        return view.hasViewport() ? vn::graphics::ViewDependence::ViewAndViewport : vn::graphics::ViewDependence::None;
    }

    Mat4d localMatrix(const Mat4d& parent_world, const View& view) const override
    {
        (void)parent_world;
        return vn::math::translate(static_cast<double>(view.viewport.x), 0.0, -3.0);
    }

    Aabbd conservativeParentBox(const Aabbd& own_box) const override
    {
        (void)own_box;
        Aabbd box = Aabbd::empty();
        box.expandBy(Point3d(-10.0, -10.0, -5.0));
        box.expandBy(Point3d(100.0, 10.0, -1.0));
        return box;
    }

    bool isBounded() const noexcept override
    {
        return true;
    }
};

/// A group whose per-view placement is @ref ViewportOriginPlacement.
class ViewportOriginNode final : public vn::graphics::Group {
  public:
    ViewportOriginNode()
      : placement_(vn::make_shared<ViewportOriginPlacement>())
    {}

    sptr<const vn::graphics::ViewPlacement> viewPlacement() const override
    {
        return placement_;
    }

  private:
    sptr<const vn::graphics::ViewPlacement> placement_;
};

} // namespace

/*
 * @brief T9: the sort key is a TOTAL order - any permutation of the same commands answers the same list.
 *
 * This is what a stable sort does NOT give: with equal keys, the result would be the input order, so two producers (or
 * two machines) that walk the same content in a different order would draw it differently. The tie field is what
 * makes the order a property of the commands instead (see SortKey).
 */
TEST(SelectTest, TheSortKeyIsATotalOrder)
{
    const std::vector<SortKey> keys{
        key(0, 0, false, 5, 1),
        key(0, 0, false, 10, 2),
        key(0, 0, true, 10, 3),
        key(0, 0, true, 5, 4),
        key(0, 1, false, 1, 5),
        key(1, 0, false, 1, 6),
        key(0, 0, false, 5, 7), // same place in the order as key 0, a different command
        key(-1, 3, true, 0, 8),
    };

    std::vector<SortKey> expected = keys;
    std::sort(expected.begin(), expected.end());
    ASSERT_EQ(std::adjacent_find(expected.begin(), expected.end()) == expected.end(), true)
        << "no two keys compare equal: the tie field is unique per command";

    std::mt19937 rng(20261113U);
    for (int round = 0; round < 64; ++round) {
        std::vector<SortKey> shuffled = keys;
        std::shuffle(shuffled.begin(), shuffled.end(), rng);
        std::sort(shuffled.begin(), shuffled.end());
        EXPECT_EQ(shuffled, expected) << "round " << round << ": a permutation is not a different picture";
    }
}

TEST(SelectTest, SortCollectedAppliesItsPermutationInPlace)
{
    // The in-place cycle walk must produce the same order as sorting keys then copying commands out: a key sequence
    // with fixed points, a two-cycle, a longer cycle and the last-swap edge exercises every branch.
    std::vector<DrawItem> commands(8);
    for (std::uint32_t index = 0; index < commands.size(); ++index) {
        commands[index].draw_order = static_cast<std::int32_t>(index);
    }
    const std::vector<SortKey> keys{
        key(0, 0, false, 5, 0),
        key(0, 0, false, 1, 1),
        key(0, 0, false, 7, 2),
        key(0, 0, false, 0, 3),
        key(0, 0, false, 4, 4),
        key(0, 0, false, 2, 5),
        key(0, 0, false, 6, 6),
        key(0, 0, false, 3, 7),
    };
    std::vector<std::uint32_t> expected(keys.size());
    for (std::uint32_t index = 0; index < expected.size(); ++index) {
        expected[index] = index;
    }
    std::sort(expected.begin(), expected.end(), [&keys](std::uint32_t lhs, std::uint32_t rhs) { return keys[lhs] < keys[rhs]; });

    sortCollected(commands, keys);
    for (std::size_t index = 0; index < commands.size(); ++index) {
        EXPECT_EQ(commands[index].draw_order, static_cast<std::int32_t>(expected[index])) << "position " << index;
    }
}

/*
 * @brief The field order the key documents: draw order, then layer, then the segment, then depth, then the tie.
 */
TEST(SelectTest, TheKeyReadsDrawOrderThenLayerThenSegmentThenDepth)
{
    EXPECT_LT(key(0, 9, true, 100, 1), key(1, 0, false, 0, 2)) << "the declared draw order dominates everything";
    EXPECT_LT(key(0, 0, true, 100, 1), key(0, 1, false, 0, 2)) << "the layer dominates the segment and the depth";
    EXPECT_LT(key(0, 0, false, 100, 1), key(0, 0, true, 0, 2)) << "opaque is drawn before transparent";
    EXPECT_LT(key(0, 0, false, 5, 2), key(0, 0, false, 6, 1)) << "opaque front-to-back (closer first)";
    EXPECT_LT(key(0, 0, true, 6, 2), key(0, 0, true, 5, 1)) << "transparent back-to-front (farther first)";
    EXPECT_LT(key(0, 0, false, 5, 1), key(0, 0, false, 5, 2)) << "the tie breaks two otherwise equal commands";
    EXPECT_FALSE(key(0, 0, false, 5, 1) < key(0, 0, false, 5, 1)) << "a key is not less than itself";
}

/*
 * @brief The representative point is the world box CENTRE, not the node's origin.
 *
 * A CAD part that keeps its original coordinates has its local origin far from the geometry, and a key taken there
 * orders the part by a point that is not on it - the defect `.ai/bugs/graphics-transparent-sort-uses-origin.md`
 * records. Here the NEAR object's node origin is farther than the far object's, so an origin-based key would answer
 * the opposite of this expectation.
 */
TEST(SelectTest, TheKeySortsByTheBoxCentreNotTheNodeOrigin)
{
    const Mat4d view; // identity: the camera sits at the origin and looks down its own -Z

    DrawItem near_command;
    near_command.model_matrix = vn::math::translate(0.0, 0.0, -100.0); // its origin is the FARTHEST point in the test
    DrawItem far_command;
    far_command.model_matrix = vn::math::translate(0.0, 0.0, 0.0);

    const Aabbd near_box(Point3d(-1.0, -1.0, -6.0), Point3d(1.0, 1.0, -4.0)); // centre z = -5
    const Aabbd far_box(Point3d(-1.0, -1.0, -11.0), Point3d(1.0, 1.0, -9.0)); // centre z = -10

    const SortKey near_key = makeSortKey(near_command, 1U, near_box, view, 1U);
    const SortKey far_key  = makeSortKey(far_command, 1U, far_box, view, 2U);

    EXPECT_LT(near_key.depth, far_key.depth) << "camera-space depth grows away from the eye";
    EXPECT_LT(near_key, far_key) << "the box centre decides; the node origin does not";
}

/*
 * @brief A row with no box falls back to its own origin: an approximation, but a defined one.
 */
TEST(SelectTest, ACommandWithNoBoxFallsBackToItsOrigin)
{
    const Mat4d view;

    DrawItem command;
    command.model_matrix = vn::math::translate(0.0, 0.0, -7.0);

    const SortKey keyed = makeSortKey(command, 1U, Aabbd::empty(), view, 1U);
    EXPECT_EQ(keyed.depth, static_cast<std::int64_t>(std::llround(7.0 * SortKey::kDepthStep))) << "origin z = -7 is 7 in front";
}

/*
 * @brief T8: select is a PURE function of (snapshot, view, mask) - same input, same list, in any order, from any
 * thread, and after the live content it came from is gone.
 *
 * Two properties are proved here, and they are what "the derivation can run in parallel" (design 2.9 / R14) rests on:
 *   - REPEATABLE: the same snapshot and view answer the same list, and another view in between is not state;
 *   - INDEPENDENT OF THE CONTENT: the rows are values, so emptying the scene changes no answer - if select touched a
 *     Scene / Node / material, this would draw a different (or no) picture.
 * The parallel half is the point of the test: eight callers share one immutable snapshot, each with its own output, and
 * every answer must equal the serial one. It deliberately calls detail::selectSnapshot directly - SnapshotSource's
 * per-view memo is the ENGINE thread's, and testing it here would measure the memo's model, not the pure function.
 */
TEST(SelectTest, SameInputSameList)
{
    Scene scene;
    buildSelectScene(scene);
    const vn::graphics::detail::SceneSnapshotPtr snapshot = SceneRows::snapshot(scene);
    ASSERT_GT(snapshot->row_count, 0U);

    const View view_a = viewFrom(Vec3d(0.0, 0.0, 10.0), Vec3d(0.0, 0.0, -3.0), Viewport{ 0, 0, 800, 600 });
    const View view_b = viewFrom(Vec3d(7.0, 5.0, 12.0), Vec3d(0.0, 0.0, 0.0), Viewport{ 0, 0, 320, 240 });

    const std::vector<DrawItem> first = selectSnapshot(*snapshot, view_a).commands;
    ASSERT_FALSE(first.empty()) << "the fixture is in view: an empty list would make 'same' trivial";

    const std::vector<DrawItem> again = selectSnapshot(*snapshot, view_a).commands;
    const auto repeated = diffDrawLists(again, first);
    EXPECT_TRUE(repeated.same) << "same snapshot, same view: a different list at index " << repeated.index << " ("
                               << repeated.field << ")";

    const std::vector<DrawItem> other_view = selectSnapshot(*snapshot, view_b).commands;
    const std::vector<DrawItem> back_to_a  = selectSnapshot(*snapshot, view_a).commands;
    const auto interleaved = diffDrawLists(back_to_a, first);
    EXPECT_TRUE(interleaved.same) << "a different view in between is not state (index " << interleaved.index << ")";

    // THE LIVE TREE IS NOT AN INPUT: after the scene stops drawing everything, the snapshot still answers its own
    // picture. Its rows hold shares, and select never asks a Scene, a Node or a material for a value.
    scene.setRoot(nullptr);
    const std::vector<DrawItem> from_the_value = selectSnapshot(*snapshot, view_a).commands;
    const auto detached = diffDrawLists(from_the_value, first);
    EXPECT_TRUE(detached.same) << "select reads the publication, not the content it was published from (index "
                               << detached.index << ")";

    // PARALLEL: eight callers share the snapshot, each with its own output, all compared with the SERIAL answer. No
    // assertion runs on a worker thread (a gtest expectation is not a cross-thread channel): failures are counted and
    // the first offending thread is named on this one.
    constexpr int            kThreads = 8;
    constexpr int            kRounds  = 32;
    std::atomic<int>         mismatches{ 0 };
    std::atomic<int>         first_bad_thread{ -1 };
    std::vector<std::thread> workers;
    workers.reserve(kThreads);
    for (int thread = 0; thread < kThreads; ++thread) {
        workers.emplace_back([&, thread] {
            for (int round = 0; round < kRounds; ++round) {
                const View&                 view     = (round % 2 == 0) ? view_a : view_b;
                const std::vector<DrawItem>& expected = (round % 2 == 0) ? first : other_view;
                const auto                  answer   = selectSnapshot(*snapshot, view);
                if (!diffDrawLists(answer.commands, expected).same) {
                    int none = -1;
                    first_bad_thread.compare_exchange_strong(none, thread);
                    mismatches.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });
    }
    for (std::thread& worker : workers) {
        worker.join();
    }
    EXPECT_EQ(mismatches.load(), 0) << "thread " << first_bad_thread.load()
                                    << " answered a different list than the serial select";
}

/*
 * @brief: the memo's key is what a placement DECLARES, not what one view happened to resolve.
 *
 * An auto-scaled billboard collected for a view WITHOUT a device-pixel rectangle resolves at its authored scale, so
 * the old key (built from the resolved dependence) omitted the rectangle - and a later view with the same camera and
 * a 640x480 viewport hit that entry and drew the billboard at the authored scale, silently. The declaration says
 * `ViewAndViewport` whenever auto-scale is on, which is what the key must cover. The second half pins the other side:
 * a billboard that only ROTATES declares `View` and still shares one list across two rectangles.
 */
TEST(SelectTest, AViewportlessCollectionIsNotReusedForAViewportView)
{
    const auto billboardHeight = [](const DrawItem& command) {
        return (command.model_matrix * Point3d(0.0, 1.0, 0.0) - command.model_matrix * Point3d(0.0, 0.0, 0.0)).length();
    };
    const auto collect = [](bool auto_scale) {
        Scene scene;
        auto  root = vn::make_shared<vn::graphics::Group>();
        scene.setRoot(root);
        auto billboard = vn::make_shared<vn::graphics::AutoTransform>();
        billboard->setAutoRotateMode(vn::graphics::AutoTransform::AutoRotateMode::RotateToScreen);
        billboard->setAutoScaleToScreen(auto_scale);
        billboard->addChild(triangleGeometry());
        root->addChild(billboard);
        return SceneRows::snapshot(scene);
    };

    const View without_viewport = viewFrom(Vec3d(0.0, 0.0, 10.0), Vec3d(0.0, 0.0, 0.0), Viewport{});
    const View with_viewport    = viewFrom(Vec3d(0.0, 0.0, 10.0), Vec3d(0.0, 0.0, 0.0), Viewport{ 0, 0, 640, 480 });
    ASSERT_FALSE(without_viewport.hasViewport());
    ASSERT_TRUE(with_viewport.hasViewport());

    {
        SnapshotSource source{ collect(/*auto_scale*/ true) };

        source.beginFrame(1U);
        const auto first = source.collectDrawItems(without_viewport);
        ASSERT_EQ(first->size(), 1U);
        const double authored_height = billboardHeight(first->front());

        source.beginFrame(2U);
        const auto second = source.collectDrawItems(with_viewport);
        ASSERT_EQ(second->size(), 1U);
        EXPECT_EQ(source.memoHits(), 0U) << "a viewport may not reuse a list whose placement declares the viewport";
        EXPECT_EQ(source.memoStores(), 2U);
        EXPECT_NE(billboardHeight(second->front()), authored_height)
            << "the viewport view must resolve the billboard's screen scale, not the authored one";
    }

    {
        SnapshotSource source{ collect(/*auto_scale*/ false) };

        source.beginFrame(1U);
        ASSERT_EQ(source.collectDrawItems(without_viewport)->size(), 1U);
        source.beginFrame(2U);
        ASSERT_EQ(source.collectDrawItems(with_viewport)->size(), 1U);
        EXPECT_EQ(source.memoHits(), 1U) << "a rotation-only placement declares View: the rectangle is not part of its key";
        EXPECT_EQ(source.memoStores(), 1U);
    }
}

/*
 * @brief A viewport-sensitive placement that reads the rectangle's ORIGIN is not shared with a same-sized rectangle
 *        at another origin.
 *
 * The memo compared only width/height for a viewport-sensitive list, so two 640x480 rectangles at x=0 and x=20 shared
 * one entry and the placement read the wrong origin. The whole Viewport is the key.
 */
TEST(SelectTest, AViewportSensitivePlacementDistinguishesTheViewportOrigin)
{
    Scene scene;
    auto  root   = vn::make_shared<vn::graphics::Group>();
    scene.setRoot(root);
    auto marker = vn::make_shared<ViewportOriginNode>();
    marker->addChild(triangleGeometry());
    root->addChild(marker);
    const vn::graphics::detail::SceneSnapshotPtr snapshot = SceneRows::snapshot(scene);

    const View base    = viewFrom(Vec3d(0.0, 0.0, 10.0), Vec3d(0.0, 0.0, 0.0), Viewport{ 0, 0, 640, 480 });
    View       shifted = base;
    shifted.viewport   = Viewport{ 1, 0, 640, 480 };
    ASSERT_EQ(base.viewport.width, shifted.viewport.width);
    ASSERT_EQ(base.viewport.height, shifted.viewport.height);

    SnapshotSource source{ snapshot };

    source.beginFrame(1U);
    const auto first = source.collectDrawItems(base);
    ASSERT_EQ(first->size(), 1U);
    EXPECT_NEAR((*first)[0].model_matrix.element(0, 3), 0.0, 1e-9);
    EXPECT_EQ(source.memoStores(), 1U);

    source.beginFrame(2U);
    const auto same = source.collectDrawItems(base);
    EXPECT_EQ(same.get(), first.get()) << "the same rectangle is still a hit";
    EXPECT_EQ(source.memoHits(), 1U);

    const auto second = source.collectDrawItems(shifted);
    ASSERT_EQ(second->size(), 1U);
    EXPECT_EQ(source.memoHits(), 1U) << "a different origin with the same extent must miss";
    EXPECT_EQ(source.memoStores(), 2U);
    EXPECT_NEAR((*second)[0].model_matrix.element(0, 3), 1.0, 1e-9)
        << "the placement reads viewport.x, so the second rectangle's list has its own placement";
}

/*
 * @brief The shadow comparison is field-exact for the program description too.
 *
 * A live program edit that changes its description value while the program pointer stays the same has to read as a
 * difference; omitting the field let a shadow check call two different frames the same picture.
 */
TEST(SelectTest, TheDrawListDiffSeesAChangedProgramDescription)
{
    const auto first = vn::make_shared<vn::graphics::ShaderProgramDescription>(
        vn::graphics::ProgramId{}, 0U, vn::String(u8"first"), std::vector<vn::graphics::ShaderStage>{});
    const auto second = vn::make_shared<vn::graphics::ShaderProgramDescription>(
        vn::graphics::ProgramId{}, 0U, vn::String(u8"second"), std::vector<vn::graphics::ShaderStage>{});

    DrawItem a;
    a.program_description = first;
    DrawItem b = a;
    EXPECT_TRUE(diffDrawLists(std::vector<DrawItem>{ a }, std::vector<DrawItem>{ b }).same);

    b.program_description = second;
    const vn::graphics::detail::DrawListDiff diff = diffDrawLists(std::vector<DrawItem>{ b }, std::vector<DrawItem>{ a });
    EXPECT_FALSE(diff.same);
    EXPECT_EQ(diff.index, 0U);
    ASSERT_NE(diff.field, nullptr);
    EXPECT_STREQ(diff.field, "program_description");
}

/*
 * @brief The memo key is the WHOLE camera value: a product of two of its fields has a hole.
 *
 * A key built from `projection * view` plus the eye cannot tell apart two views whose products agree while their VIEW
 * BASIS differs, and `RotateToScreen` resolves from `view` itself - so the second view reused the first one's billboard.
 * The fixture is the dangerous pair by construction rather than by luck: with F = diag(-1, -1, 1) (a 180-degree turn
 * about Z, whose entries are exact), view B = F * view A and projection B = projection A * F multiply out to bitwise
 * the same product, and F is its own inverse. The second half is the same hole on another field: one view with a
 * different `up`, which `RotateToCamera` reads and the product does not carry.
 */
TEST(SelectTest, AViewWhoseProductAgreesButWhoseBasisDiffersIsNotReused)
{
    const auto collect = [](vn::graphics::AutoTransform::AutoRotateMode mode) {
        Scene scene;
        auto  root = vn::make_shared<vn::graphics::Group>();
        scene.setRoot(root);
        auto billboard = vn::make_shared<vn::graphics::AutoTransform>();
        billboard->setAutoRotateMode(mode);
        billboard->addChild(triangleGeometry());
        root->addChild(billboard);
        return SceneRows::snapshot(scene);
    };

    {
        const View base = viewFrom(Vec3d(0.0, 0.0, 10.0), Vec3d(0.0, 0.0, 0.0), Viewport{ 0, 0, 800, 600 });
        Mat4d      flip; // identity, then an exact 180-degree turn about Z
        flip.element(0, 0)       = -1.0;
        flip.element(1, 1)       = -1.0;
        View turned              = base;
        turned.camera.view       = flip * base.camera.view;
        turned.camera.projection = base.camera.projection * flip; // flip is its own inverse
        ASSERT_EQ(base.viewProjection(), turned.viewProjection()) << "the fixture must be the dangerous pair";
        ASSERT_FALSE(base.camera.view == turned.camera.view) << "the basis is what the product does not carry";

        const auto snapshot   = collect(vn::graphics::AutoTransform::AutoRotateMode::RotateToScreen);
        const auto expected_a = selectSnapshot(*snapshot, base).commands;
        const auto expected_b = selectSnapshot(*snapshot, turned).commands;
        ASSERT_EQ(expected_a.size(), 1U);
        ASSERT_EQ(expected_b.size(), 1U);
        ASSERT_FALSE(expected_a.front().model_matrix == expected_b.front().model_matrix)
            << "the two views must draw the billboard differently, or the case proves nothing";

        SnapshotSource source{ snapshot };
        source.beginFrame(1U);
        ASSERT_EQ(source.collectDrawItems(base)->size(), 1U);
        source.beginFrame(2U);
        const auto second = source.collectDrawItems(turned);
        ASSERT_EQ(second->size(), 1U);
        EXPECT_EQ(source.memoHits(), 0U) << "an equal product is not an equal view";
        EXPECT_EQ(source.memoStores(), 2U);
        const auto diff = diffDrawLists(*second, expected_b);
        EXPECT_TRUE(diff.same) << "the second view must resolve its own billboard (index " << diff.index << ": " << diff.field << ")";
    }

    {
        const View same_view = viewFrom(Vec3d(0.0, 0.0, 10.0), Vec3d(0.0, 0.0, 0.0), Viewport{ 0, 0, 800, 600 });
        View       rolled    = same_view;
        rolled.camera.up     = Vec3d(1.0, 0.0, 0.0); // the eye and the product do not carry it
        ASSERT_EQ(same_view.viewProjection(), rolled.viewProjection());
        ASSERT_FALSE(same_view.camera.up == rolled.camera.up);

        const auto snapshot = collect(vn::graphics::AutoTransform::AutoRotateMode::RotateToCamera);
        const auto expected = selectSnapshot(*snapshot, rolled).commands;
        ASSERT_EQ(expected.size(), 1U);

        SnapshotSource source{ snapshot };
        source.beginFrame(1U);
        ASSERT_EQ(source.collectDrawItems(same_view)->size(), 1U);
        source.beginFrame(2U);
        const auto second = source.collectDrawItems(rolled);
        ASSERT_EQ(second->size(), 1U);
        EXPECT_EQ(source.memoHits(), 0U) << "RotateToCamera reads the up, so the up is part of the key";
        EXPECT_EQ(source.memoStores(), 2U);
        const auto diff = diffDrawLists(*second, expected);
        EXPECT_TRUE(diff.same) << "the rolled view must resolve its own billboard (index " << diff.index << ": " << diff.field << ")";
    }
}

/*
 * @brief T24: culling is decided PER ROW, never per block - one chunk may hold segments under different parents.
 *
 * `SceneSnapshot` shares its rows in fixed-size chunks (`kRowsPerChunk`), and a chunk is a SHARING unit, not a culling
 * unit: two rows that happen to sit in one have nothing in common but their position in the walk. The fixture puts
 * the OUT-OF-VIEW segment FIRST in walk order on purpose - a block-level skip whose bound came from the block's first
 * row (the `chain[0]` shortcut the hot-path research rejected) would answer an empty list here while the camera looks
 * straight at the second segment. The last half turns the camera around and expects the other segment, so "culling
 * switched off" does not pass either.
 */
TEST(SelectTest, OneChunkCullsEachRowOnItsOwnBox)
{
    Scene scene;
    auto  root = vn::make_shared<vn::graphics::Group>();
    scene.setRoot(root);

    const sptr<Geometry> outside_geometry = triangleGeometry();
    auto              outside_parent   = vn::make_shared<MatrixTransform>();
    outside_parent->setMatrix(vn::math::translate(Vec3d(1000.0, 0.0, -3.0)));
    outside_parent->addChild(outside_geometry);
    root->addChild(outside_parent); // first in walk order: the block's first segment is the one OUT of view

    const sptr<Geometry> inside_geometry = triangleGeometry();
    auto              inside_parent   = vn::make_shared<MatrixTransform>();
    inside_parent->setMatrix(vn::math::translate(Vec3d(0.0, 0.0, -3.0)));
    inside_parent->addChild(inside_geometry);
    root->addChild(inside_parent);

    const vn::graphics::detail::SceneSnapshotPtr snapshot = SceneRows::snapshot(scene);
    ASSERT_LT(snapshot->row_count, vn::graphics::detail::SceneSnapshot::kRowsPerChunk) << "the fixture is ONE block";

    std::size_t outside_index = snapshot->row_count;
    std::size_t inside_index  = snapshot->row_count;
    for (std::size_t index = 0; index < snapshot->row_count; ++index) {
        const Row& row = snapshot->row(index);
        if (row.identity == outside_geometry->id()) {
            outside_index = index;
        }
        else if (row.identity == inside_geometry->id()) {
            inside_index = index;
        }
    }
    ASSERT_LT(outside_index, snapshot->row_count) << "the out-of-view segment is a row";
    ASSERT_LT(inside_index, snapshot->row_count) << "the in-view segment is a row";
    EXPECT_EQ(outside_index / vn::graphics::detail::SceneSnapshot::kRowsPerChunk,
              inside_index / vn::graphics::detail::SceneSnapshot::kRowsPerChunk)
        << "one chunk, two segments - the two rows this test is about share their block";

    const Row& outside_row = snapshot->row(outside_index);
    const Row& inside_row  = snapshot->row(inside_index);
    EXPECT_NE(outside_row.resolved.parent_world.element(0, 3), inside_row.resolved.parent_world.element(0, 3))
        << "the segments sit under different parent transforms (x = 1000 vs x = 0)";

    const View looking_at_inside = viewFrom(Vec3d(0.0, 0.0, 10.0), Vec3d(0.0, 0.0, -3.0), Viewport{ 0, 0, 800, 600 });
    const Frustum     frustum           = Frustum::fromViewProjection(looking_at_inside.viewProjection());
    EXPECT_TRUE(frustum.isOutside(outside_row.resolved.world_box)) << "the block's FIRST row is the one out of view";
    EXPECT_FALSE(frustum.isOutside(inside_row.resolved.world_box)) << "the second row is in view - it must not be culled";

    const std::vector<DrawItem> visible = selectSnapshot(*snapshot, looking_at_inside).commands;
    ASSERT_EQ(visible.size(), 1U) << "one segment per parent and one of them in view: a whole-block skip answers none";
    EXPECT_EQ(visible.front().node, inside_geometry->id());

    const View                  looking_at_outside = viewFrom(Vec3d(1000.0, 0.0, 10.0), Vec3d(1000.0, 0.0, -3.0), Viewport{ 0, 0, 800, 600 });
    const std::vector<DrawItem> other              = selectSnapshot(*snapshot, looking_at_outside).commands;
    ASSERT_EQ(other.size(), 1U) << "the other camera answers the other segment - culling is still ON";
    EXPECT_EQ(other.front().node, outside_geometry->id());
}

/*
 * @brief T24's remeasure (backlog graphics section 2.2): what one select costs when the camera moves.
 *
 * The old figure (1597 us @2000 drawables) timed the DIRECT collector, `Scene::collectDrawItems`; since W9b a
 * frame selects from a published snapshot instead, where the world boxes were folded at publish time and F11 gave the
 * sort a documented key. This recipe measures that path alone at the two sizes the backlog's trigger names - 2000 for
 * continuity with the old table, 10000 for the trigger - with a view that moves before every call, so no answer may
 * come from a memo.
 *
 * It prints the pure select (`detail::selectSnapshot`, the miss path) and the production miss
 * (`SnapshotSource::collectDrawItems`: memo lookup + select + the shared list's allocation), because the trigger
 * ("select > 4 ms at 10k", "> 2 ms in a 60 fps budget") is judged on the frame's path, not on the helper alone. It
 * asserts the answers (every drawable selected, every moved view a miss); the times are the record, not a CI gate.
 *
 * Run it where the numbers matter:
 *   ./build-rel/bin/test_graphics --gtest_filter='*MeasureWhatOneSelectCosts*'
 */
TEST(SelectTest, MeasureWhatOneSelectCostsWithAMovingCamera)
{
    std::printf("\n");
    constexpr int kRepetitions = 10;
    for (const std::size_t drawables : { std::size_t{ 2000 }, std::size_t{ 10000 } }) {
        constexpr std::size_t kColumns = 100U;
        const std::size_t     rows     = drawables / kColumns;

        Scene scene;
        auto  root = vn::make_shared<vn::graphics::Group>();
        scene.setRoot(root);
        // A grid that FILLS the view (a culled grid would time the prune), with per-node depth variation so the sort
        // has real work. The geometry is one triangle per node, each under its own placement.
        for (std::size_t index = 0; index < drawables; ++index) {
            const double x = (static_cast<double>(index % kColumns) - 0.5 * static_cast<double>(kColumns)) * 0.05;
            const double y = (static_cast<double>(index / kColumns) - 0.5 * static_cast<double>(rows)) * 0.05;
            const double z = -4.0 - static_cast<double>((index / 7U) % 5U) * 0.25;
            auto         node = vn::make_shared<MatrixTransform>();
            node->setMatrix(vn::math::translate(Vec3d(x, y, z)));
            node->addChild(triangleGeometry());
            root->addChild(node);
        }

        const vn::graphics::detail::SceneSnapshotPtr snapshot = SceneRows::snapshot(scene);
        ASSERT_EQ(snapshot->row_count, 1U + 2U * drawables) << "the root row, then one placement and one leaf per drawable";

        // Pre-built views: the recipe times SELECT, not camera construction. Each moves the eye a little, so no two
        // share a view-projection and nothing may be answered from a memo.
        std::vector<View> views;
        views.reserve(kRepetitions);
        for (int step = 0; step < kRepetitions; ++step) {
            views.push_back(viewFrom(Vec3d(0.001 * static_cast<double>(step), 0.0, 10.0), Vec3d(0.0, 0.0, -3.0), Viewport{ 0, 0, 800, 600 }));
        }

        std::vector<DrawItem> selected = selectSnapshot(*snapshot, views.front()).commands; // warm
        ASSERT_EQ(selected.size(), drawables) << "the fixture fills the view; a culled grid would time the prune";

        const auto select_began = std::chrono::steady_clock::now();
        for (const View& view : views) {
            selected = selectSnapshot(*snapshot, view).commands;
        }
        const long long select_us =
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - select_began).count() / kRepetitions;
        EXPECT_EQ(selected.size(), drawables);

        SnapshotSource source{ snapshot };
        const auto source_began = std::chrono::steady_clock::now();
        for (int step = 0; step < kRepetitions; ++step) {
            source.beginFrame(static_cast<std::uint64_t>(step) + 1U);
            const auto list = source.collectDrawItems(views[static_cast<std::size_t>(step)]);
            ASSERT_NE(list, nullptr);
            ASSERT_EQ(list->size(), drawables);
        }
        const long long source_us =
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - source_began).count() / kRepetitions;
        EXPECT_EQ(source.memoHits(), 0U) << "a moved view cannot hit the per-view memo";
        EXPECT_EQ(source.memoStores(), static_cast<std::uint64_t>(kRepetitions));

        std::printf("[measure] select rows=%zu drawables=%zu moving=%lld us source_miss=%lld us\n",
                    snapshot->row_count,
                    drawables,
                    select_us,
                    source_us);
        std::fflush(stdout);
    }
}
