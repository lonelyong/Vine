#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include <vine/Buffer.hpp>
#include <vine/Colorf.hpp>
#include <vine/Ptr.hpp>
#include <vine/math/Transform3.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/models/TriangleMesh.hpp>

#include <vine/graphics/Capabilities.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/MatrixTransform.hpp>
#include <vine/graphics/Primitive.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/StateNode.hpp>
#include <vine/graphics/StateResolution.hpp>
#include <vine/graphics/View.hpp>

#include "DrawBatchSelection.hpp"
#include "FrameExpand.hpp"
#include "PublicationStore.hpp"
#include "SceneRows.hpp"
#include "SnapshotSource.hpp"

using vn::sptr;
using vn::graphics::DrawBatch;
using vn::graphics::DrawBatchRecipe;
using vn::graphics::DrawBatchList;
using vn::graphics::DrawBatchRecord;
using vn::graphics::DrawItem;
using vn::graphics::DrawKind;
using vn::graphics::DrawPacket;
using vn::graphics::FrameDescription;
using vn::graphics::Geometry;
using vn::graphics::Group;
using vn::graphics::Material;
using vn::graphics::MatrixTransform;
using vn::graphics::PassDraw;
using vn::graphics::PassRenderState;
using vn::graphics::Primitive;
using vn::graphics::RenderState;
using vn::graphics::Scene;
using vn::graphics::Topology;
using vn::graphics::View;
using vn::graphics::detail::DrawBatchBake;
using vn::graphics::detail::expandPass;
using vn::graphics::detail::PublicationStore;
using vn::graphics::detail::SceneRows;
using vn::graphics::detail::selectSnapshot;
using vn::graphics::detail::SnapshotSource;
using vn::math::Vec3d;
using vn::math::Vec3f;

namespace
{

View clipBoxView()
{
    View view;
    view.camera.present = true;
    view.camera.eye     = Vec3d(0.0, 0.0, 10.0);
    return view;
}

sptr<Geometry> triangleGeometry()
{
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ Vec3f(0.0F, 0.0F, 0.0F), Vec3f(0.5F, 0.0F, 0.0F), Vec3f(0.0F, 0.5F, 0.0F) });
    mesh->bumpRevision();
    return vn::graphics::geometryFromShape(*mesh);
}

sptr<Geometry> instancedTriangleGeometry()
{
    auto geometry = vn::make_shared<Geometry>();
    geometry->setPositions(vn::make_shared<vn::Buffer<float>>(
      std::vector<float>{ 0.0F, 0.0F, 0.0F, 0.5F, 0.0F, 0.0F, 0.0F, 0.5F, 0.0F }));
    std::vector<float> instances(32U);
    for (std::size_t index = 0U; index < 32U; ++index) {
        instances[index] = index % 5U == 0U ? 1.0F : 0.0F;
    }
    geometry->clearPrimitives();
    Primitive primitive;
    primitive.topology            = Topology::Triangles;
    primitive.instance_transforms = vn::BufferSlice<float>::whole(vn::make_shared<vn::Buffer<float>>(instances));
    primitive.instance_count      = 2U;
    geometry->addPrimitive(primitive);
    geometry->bumpRevision();
    return geometry;
}

sptr<MatrixTransform> placed(const double x, const double y = 0.0, const double z = 0.0)
{
    auto node = vn::make_shared<MatrixTransform>();
    node->setMatrix(vn::math::translate(Vec3d(x, y, z)));
    return node;
}

std::vector<DrawItem> legacyList(Scene& scene, const View& view)
{
    return *scene.collectDrawItems(view);
}

void expectRecordMatchesDrawItem(const DrawBatchList& batches, const DrawBatchRecord& record, const DrawItem& item)
{
    EXPECT_EQ(batches.geometryDescription(record.geometry_slot).get(), item.geometryDescription().get());
    EXPECT_EQ(record.primitive_index, item.primitive_index);
    EXPECT_FLOAT_EQ(record.opacity, item.opacity);
    EXPECT_EQ(record.reverses_winding, item.reversesWinding());
    for (int row = 0; row < 4; ++row) {
        for (int column = 0; column < 4; ++column) {
            EXPECT_DOUBLE_EQ(record.model_matrix(row, column), item.model_matrix(row, column));
        }
    }
}

} // namespace

TEST(DrawBatchTest, OneSameRecipeSceneSelectsOneBatchAndExpandsOnlyOnce)
{
    Scene scene;
    auto  root = vn::make_shared<Group>();
    scene.setRoot(root);
    for (int index = 0; index < 20; ++index) {
        auto node = placed((static_cast<double>(index % 5) - 2.0) * 0.15,
                           (static_cast<double>(index / 5) - 2.0) * 0.15);
        node->addChild(triangleGeometry());
        root->addChild(node);
    }
    ASSERT_TRUE(scene.publish().posted());

    PublicationStore store;
    store.beginFrame(1U);
    SnapshotSource* const source = store.sourceFor(scene, store.publicationFor(scene));
    ASSERT_NE(source, nullptr);

    const View view = clipBoxView();
    const std::shared_ptr<const std::vector<DrawItem>> legacy = scene.collectDrawItems(view);
    ASSERT_EQ(legacy->size(), 20U);

    const std::shared_ptr<const DrawBatchList> batches = source->collectDrawBatches(view);
    ASSERT_NE(batches, nullptr);
    ASSERT_EQ(batches->selectionRevision(), SceneRows::snapshot(scene)->selection_revision);
    ASSERT_EQ(batches->contentRevision(), SceneRows::snapshot(scene)->content_revision);
    ASSERT_EQ(batches->batches().size(), 1U);
    ASSERT_EQ(batches->records().size(), 20U);

    const DrawBatch& batch = batches->batches().front();
    EXPECT_EQ(batch.recipe.program_slot, 0U);
    EXPECT_EQ(batch.recipe.material_slot, 0U);
    EXPECT_EQ(batch.recipe.topology, Topology::Triangles);
    EXPECT_FALSE(batch.recipe.transparent);
    EXPECT_FALSE(batch.recipe.instanced);
    ASSERT_EQ(batch.recipe.vertex_layout.attributes.size(), 1U);
    EXPECT_EQ(batch.recipe.vertex_layout.attributes[0].location, 0U);
    EXPECT_EQ(batch.recipe.vertex_layout.attributes[0].components, 3U);
    ASSERT_EQ(batch.records.size(), 20U);
    for (std::size_t index = 0U; index < batch.records.size(); ++index) {
        expectRecordMatchesDrawItem(*batches, batch.records[index], (*legacy)[index]);
    }

    // Expansion asks the source for batches when the backend advertised the capability, and fills only that payload.
    DrawPacket draw;
    draw.kind        = DrawKind::Scene;
    draw.view        = view;
    draw.content     = source;
    PassDraw pass;
    pass.packets.push_back(draw);
    expandPass(pass, true);
    ASSERT_NE(pass.packets.front().batches, nullptr);
    EXPECT_EQ(pass.packets.front().commands, nullptr) << "exactly one payload";
    EXPECT_EQ(pass.packets.front().batches.get(), batches.get()) << "the memo shares the list";
    EXPECT_TRUE(vn::graphics::packetDraws(pass.packets.front()));
    EXPECT_EQ(vn::graphics::drawItemsOf(pass.packets.front()), 20U);
    EXPECT_GE(store.memoStores(), 1U) << "batch selection builds are part of the host collection metrics";
    EXPECT_GE(store.memoHits(), 1U) << "batch selection reuse is part of the host collection metrics";

    // The legacy path is still selected when the capability is absent.
    DrawPacket legacy_draw = draw;
    PassDraw   legacy_pass;
    legacy_pass.packets.push_back(legacy_draw);
    expandPass(legacy_pass, false);
    ASSERT_NE(legacy_pass.packets.front().commands, nullptr);
    EXPECT_EQ(legacy_pass.packets.front().batches, nullptr);
    EXPECT_EQ(legacy_pass.packets.front().commands->size(), 20U);
}

TEST(DrawBatchTest, RecipesGroupOpaqueSegmentsAndKeepOrderSensitiveDrawsExact)
{
    Scene scene;
    auto  root = vn::make_shared<Group>();
    scene.setRoot(root);

    auto red   = vn::make_shared<Material>();
    auto blue  = vn::make_shared<Material>();
    auto clear = vn::make_shared<Material>();
    red->setBaseColor(vn::Colorf{ 1.0F, 0.0F, 0.0F, 1.0F });
    blue->setBaseColor(vn::Colorf{ 0.0F, 0.0F, 1.0F, 1.0F });
    clear->setAlphaMode(vn::graphics::AlphaMode::Blend);

    // Opaque interleaved materials at different depths: one batch per recipe, within-recipe tie order preserved.
    const std::array<sptr<Material>, 6> opaque_materials{ red, blue, red, blue, red, blue };
    for (int index = 0; index < 6; ++index) {
        auto geometry = triangleGeometry();
        geometry->setMaterial(opaque_materials[static_cast<std::size_t>(index)]);
        auto node = placed(0.1 * index, 0.0, -0.1 * index);
        node->addChild(geometry);
        root->addChild(node);
    }
    // Transparent order is exact even when recipes repeat non-consecutively.
    for (int index = 0; index < 4; ++index) {
        auto geometry = triangleGeometry();
        geometry->setMaterial(clear);
        auto node = placed(0.1 * index, 0.2, -0.05 * index);
        node->addChild(geometry);
        root->addChild(node);
    }
    // Same recipe on another drawOrder is a hard segment boundary.
    auto separated = placed(0.0, -0.2, -1.0);
    separated->setDrawOrder(1);
    auto separated_geometry = triangleGeometry();
    separated_geometry->setMaterial(red);
    separated->addChild(separated_geometry);
    root->addChild(separated);

    ASSERT_TRUE(scene.publish().posted());
    const View view = clipBoxView();
    const auto snapshot = SceneRows::snapshot(scene);
    const auto payload  = vn::graphics::detail::buildDrawBatchPayload(*snapshot, view);
    ASSERT_NE(payload, nullptr);
    ASSERT_FALSE(payload->batches.empty());
    ASSERT_EQ(payload->records.size(), 11U);

    const std::shared_ptr<const DrawBatchList> list = DrawBatchBake::build(*snapshot, view);
    ASSERT_NE(list, nullptr);

    // Opaque segment batches: each recipe appears exactly once within one (drawOrder, layer, opaque) segment.
    std::uint32_t opaque_batches = 0U;
    for (const DrawBatch& batch : list->batches()) {
        if (!batch.recipe.transparent) {
            ++opaque_batches;
            EXPECT_EQ(batch.recipe.topology, Topology::Triangles);
            EXPECT_EQ(batch.recipe.vertex_layout.attributes.size(), 1U);
        }
    }
    EXPECT_EQ(opaque_batches, 3U) << "two opaque recipes plus the separate drawOrder";
    EXPECT_GT(list->batches().size(), opaque_batches) << "the transparent draws stay in their own batches";

    // Compare transparent order through the model matrices (unique per placement in this fixture).
    const std::vector<DrawItem> legacy = legacyList(scene, view);
    std::vector<double> legacy_x;
    std::vector<double> batch_x;
    for (const DrawItem& item : legacy) {
        if (item.isTransparent()) {
            legacy_x.push_back(item.model_matrix.element(0, 3));
        }
    }
    for (const DrawBatch& batch : list->batches()) {
        if (batch.recipe.transparent) {
            for (const DrawBatchRecord& record : batch.records) {
                batch_x.push_back(record.model_matrix.element(0, 3));
            }
        }
    }
    EXPECT_EQ(batch_x, legacy_x) << "transparent draws keep the exact SortKey order";
}

TEST(DrawBatchTest, OrderIndependentPredicateMatchesTheOpaqueDepthRules)
{
    {
        const RenderState empty;
        EXPECT_TRUE(vn::graphics::isOpaqueOrderIndependent(empty, PassRenderState{}, Topology::Triangles, false));
    }
    {
        RenderState blend;
        blend.blend = vn::graphics::BlendState{ true };
        EXPECT_FALSE(vn::graphics::isOpaqueOrderIndependent(blend, PassRenderState{}, Topology::Triangles, false));
    }
    {
        RenderState no_write;
        vn::graphics::DepthState depth;
        depth.write = false;
        no_write.depth = depth;
        EXPECT_FALSE(vn::graphics::isOpaqueOrderIndependent(no_write, PassRenderState{}, Topology::Triangles, false));
    }
    {
        RenderState loose;
        vn::graphics::DepthState depth;
        depth.compare = vn::graphics::CompareOp::LessEqual;
        loose.depth = depth;
        EXPECT_FALSE(vn::graphics::isOpaqueOrderIndependent(loose, PassRenderState{}, Topology::Triangles, false));
    }
    {
        const RenderState empty;
        PassRenderState pass;
        pass.depth = vn::graphics::DepthPolicy::Disabled;
        EXPECT_FALSE(vn::graphics::isOpaqueOrderIndependent(empty, pass, Topology::Triangles, false));
        pass.depth = vn::graphics::DepthPolicy::TestOnly;
        EXPECT_FALSE(vn::graphics::isOpaqueOrderIndependent(empty, pass, Topology::Triangles, false));
        pass.depth = vn::graphics::DepthPolicy::TestAndWrite;
        EXPECT_TRUE(vn::graphics::isOpaqueOrderIndependent(empty, pass, Topology::Triangles, false));
        pass.depth = vn::graphics::DepthPolicy::Disabled;
        RenderState authored_depth;
        authored_depth.depth = vn::graphics::DepthState{};
        EXPECT_TRUE(vn::graphics::isOpaqueOrderIndependent(authored_depth, pass, Topology::Triangles, false));
    }
    {
        const RenderState empty;
        EXPECT_FALSE(vn::graphics::isOpaqueOrderIndependent(empty, PassRenderState{}, Topology::Triangles, true));
    }
}

TEST(DrawBatchTest, InstancedViewFallsBackToLegacyCommandsBeforeExpansion)
{
    Scene scene;
    auto  root = vn::make_shared<Group>();
    scene.setRoot(root);
    auto node = placed(0.0, 0.0, -0.2);
    node->addChild(instancedTriangleGeometry());
    root->addChild(node);
    ASSERT_TRUE(scene.publish().posted());

    PublicationStore store;
    store.beginFrame(1U);
    SnapshotSource* const source = store.sourceFor(scene, store.publicationFor(scene));
    const View view = clipBoxView();
    EXPECT_EQ(source->collectDrawBatches(view), nullptr);

    DrawPacket draw;
    draw.kind    = DrawKind::Scene;
    draw.view    = view;
    draw.content = source;
    PassDraw pass;
    pass.packets.push_back(draw);
    expandPass(pass, true);
    ASSERT_NE(pass.packets.front().commands, nullptr);
    EXPECT_EQ(pass.packets.front().batches, nullptr);
    EXPECT_EQ(pass.packets.front().commands->size(), 1U);
    EXPECT_EQ((*pass.packets.front().commands)[0].instance_count, 2U);
}

TEST(DrawBatchTest, ValueOnlyPublicationRebindsContentWithoutReselecting)
{
    Scene scene;
    auto  root = vn::make_shared<Group>();
    scene.setRoot(root);
    auto material = vn::make_shared<Material>();
    material->setBaseColor(vn::Colorf{ 1.0F, 0.0F, 0.0F, 1.0F });
    auto geometry = triangleGeometry();
    geometry->setMaterial(material);
    root->addChild(geometry);
    ASSERT_TRUE(scene.publish().posted());

    PublicationStore store;
    store.beginFrame(1U);
    SnapshotSource* const first_source = store.sourceFor(scene, store.publicationFor(scene));
    ASSERT_NE(first_source, nullptr);
    const View view = clipBoxView();
    const std::shared_ptr<const DrawBatchList> first = first_source->collectDrawBatches(view);
    ASSERT_NE(first, nullptr);
    ASSERT_NE(first->materialDescription(1U), nullptr);
    const float old_red = first->materialDescription(1U)->values().base_color.r;
    EXPECT_FLOAT_EQ(old_red, 1.0F);

    material->setBaseColor(vn::Colorf{ 0.0F, 1.0F, 0.0F, 1.0F });
    const vn::graphics::ScenePublishResult second_publication = scene.publish();
    ASSERT_TRUE(second_publication.posted());

    store.beginFrame(2U);
    SnapshotSource* const second_source = store.sourceFor(scene, store.publicationFor(scene));
    ASSERT_NE(second_source, nullptr);
    const std::shared_ptr<const DrawBatchList> second = second_source->collectDrawBatches(view);
    ASSERT_NE(second, nullptr);
    EXPECT_EQ(second->selectionRevision(), first->selectionRevision()) << "values do not move selection";
    EXPECT_NE(second->contentRevision(), first->contentRevision()) << "the content table moved";
    EXPECT_EQ(second_source->batchMemoStores(), 0U) << "the selection payload was reused";
    EXPECT_GE(second_source->batchMemoHits(), 1U);
    ASSERT_NE(second->materialDescription(1U), nullptr);
    EXPECT_FLOAT_EQ(second->materialDescription(1U)->values().base_color.r, 0.0F);
    EXPECT_FLOAT_EQ(second->materialDescription(1U)->values().base_color.g, 1.0F);
    // The old list still binds the old immutable material value.
    EXPECT_FLOAT_EQ(first->materialDescription(1U)->values().base_color.r, 1.0F);
}

TEST(DrawBatchTest, MaterialAlphaModeChangeInvalidatesBatchSelection)
{
    Scene scene;
    auto  root = vn::make_shared<Group>();
    scene.setRoot(root);
    auto material = vn::make_shared<Material>();
    material->setBaseColor(vn::Colorf{ 1.0F, 0.0F, 0.0F, 1.0F });
    auto geometry = triangleGeometry();
    geometry->setMaterial(material);
    root->addChild(geometry);
    ASSERT_TRUE(scene.publish().posted());

    PublicationStore store;
    store.beginFrame(1U);
    SnapshotSource* const first_source = store.sourceFor(scene, store.publicationFor(scene));
    ASSERT_NE(first_source, nullptr);
    const View view = clipBoxView();
    const std::shared_ptr<const DrawBatchList> first = first_source->collectDrawBatches(view);
    ASSERT_NE(first, nullptr);
    ASSERT_EQ(first->batches().size(), 1U);
    EXPECT_FALSE(first->batches().front().recipe.transparent);

    material->setAlphaMode(vn::graphics::AlphaMode::Blend);
    ASSERT_TRUE(scene.publish().posted());
    store.beginFrame(2U);
    SnapshotSource* const second_source = store.sourceFor(scene, store.publicationFor(scene));
    ASSERT_NE(second_source, nullptr);
    const std::shared_ptr<const DrawBatchList> second = second_source->collectDrawBatches(view);
    ASSERT_NE(second, nullptr);
    EXPECT_NE(second->selectionRevision(), first->selectionRevision())
        << "an alpha-mode change moves a draw across the transparent/opaque sort boundary";
    EXPECT_EQ(second_source->batchMemoStores(), 1U) << "the old selection cannot be reused for new transparency";
    ASSERT_EQ(second->batches().size(), 1U);
    EXPECT_TRUE(second->batches().front().recipe.transparent);
}

TEST(DrawBatchTest, ExpansionFallsBackWithoutCapabilityAndNeverCarriesBothPayloads)
{
    Scene scene;
    auto  root = vn::make_shared<Group>();
    scene.setRoot(root);
    root->addChild(triangleGeometry());
    ASSERT_TRUE(scene.publish().posted());

    PublicationStore store;
    store.beginFrame(1U);
    SnapshotSource* const source = store.sourceFor(scene, store.publicationFor(scene));
    const View view = clipBoxView();

    DrawPacket draw;
    draw.kind    = DrawKind::Scene;
    draw.view    = view;
    draw.content = source;
    PassDraw pass;
    pass.packets.push_back(draw);
    expandPass(pass, true);
    ASSERT_NE(pass.packets.front().batches, nullptr);
    EXPECT_EQ(pass.packets.front().commands, nullptr);

    // A second expansion of the same pass keeps the payload it already has.
    expandPass(pass, true);
    EXPECT_EQ(pass.packets.front().commands, nullptr);
    EXPECT_EQ(pass.packets.front().batches->records().size(), 1U);

    // A hand-built packet that carries batches stays untouched by expansion.
    DrawPacket hand_built;
    hand_built.kind    = DrawKind::Scene;
    hand_built.view    = view;
    hand_built.batches = pass.packets.front().batches;
    PassDraw hand_pass;
    hand_pass.packets.push_back(hand_built);
    expandPass(hand_pass, true);
    EXPECT_EQ(hand_pass.packets.front().commands, nullptr);
    EXPECT_NE(hand_pass.packets.front().batches, nullptr);
}

TEST(DrawBatchTest, OnlyTheTestAndWriteDepthPolicyUsesBatchesBeforeExpansion)
{
    // A pass that tests depth without writing it (or disables depth) depends on opaque draw order just like a
    // blended pass. Batch derivation assumes the opaque order-independence rule under TestAndWrite, so expansion must
    // negotiate legacy commands for those two policies before it asks a source for batches.
    Scene scene;
    auto  root = vn::make_shared<Group>();
    scene.setRoot(root);
    root->addChild(triangleGeometry());
    ASSERT_TRUE(scene.publish().posted());

    PublicationStore store;
    store.beginFrame(1U);
    SnapshotSource* const source = store.sourceFor(scene, store.publicationFor(scene));
    const View view = clipBoxView();

    for (const vn::graphics::DepthPolicy policy : { vn::graphics::DepthPolicy::Disabled, vn::graphics::DepthPolicy::TestOnly }) {
        DrawPacket draw;
        draw.kind    = DrawKind::Scene;
        draw.view    = view;
        draw.content = source;
        PassDraw pass;
        pass.state.depth = policy;
        pass.packets.push_back(draw);
        expandPass(pass, true);
        ASSERT_NE(pass.packets.front().commands, nullptr) << "policy " << static_cast<int>(policy);
        EXPECT_EQ(pass.packets.front().batches, nullptr) << "policy " << static_cast<int>(policy);
        EXPECT_EQ(pass.packets.front().commands->size(), 1U);
    }

    DrawPacket draw;
    draw.kind    = DrawKind::Scene;
    draw.view    = view;
    draw.content = source;
    PassDraw pass;
    pass.state.depth = vn::graphics::DepthPolicy::TestAndWrite;
    pass.packets.push_back(draw);
    expandPass(pass, true);
    EXPECT_NE(pass.packets.front().batches, nullptr);
    EXPECT_EQ(pass.packets.front().commands, nullptr);
}

TEST(DrawBatchTest, SignedZeroRenderStateValuesCompareAndHashEqual)
{
    DrawBatchRecipe negative;
    negative.authored_state.pointSize  = -0.0F;
    negative.authored_state.lineWidth  = -0.0F;
    negative.authored_state.polygonOffset = vn::graphics::PolygonOffset{ -0.0F, -0.0F };

    DrawBatchRecipe positive;
    positive.authored_state.pointSize  = 0.0F;
    positive.authored_state.lineWidth  = 0.0F;
    positive.authored_state.polygonOffset = vn::graphics::PolygonOffset{ 0.0F, 0.0F };

    EXPECT_TRUE(negative == positive) << "C++ float equality treats signed zero as equal";
    EXPECT_EQ(negative.hash(), positive.hash()) << "equal recipes must hash identically";
}

TEST(DrawBatchTest, OpaqueGroupingReportsWhenItReliesOnTheDefaultDepthPolicy)
{
    const auto build_scene = [](const bool authored_depth) {
        struct Fixture {
            Scene scene;
            sptr<Group> root;
        };
        auto fixture = std::make_shared<Fixture>();
        fixture->root = vn::make_shared<Group>();
        fixture->scene.setRoot(fixture->root);
        auto red  = vn::make_shared<Material>();
        auto blue = vn::make_shared<Material>();
        red->setBaseColor(vn::Colorf{ 1.0F, 0.0F, 0.0F, 1.0F });
        blue->setBaseColor(vn::Colorf{ 0.0F, 0.0F, 1.0F, 1.0F });
        auto group = vn::make_shared<Group>();
        if (authored_depth) {
            auto state = vn::make_shared<vn::graphics::StateNode>();
            state->setDepth(vn::graphics::DepthState{});
            group = state;
        }
        for (int index = 0; index < 4; ++index) {
            auto geometry = triangleGeometry();
            geometry->setMaterial(index % 2 == 0 ? red : blue);
            group->addChild(geometry);
        }
        fixture->root->addChild(group);
        fixture->scene.publish();
        return fixture;
    };

    const auto default_depth_fixture = build_scene(false);
    const auto default_list = default_depth_fixture->scene.collectDrawBatches(clipBoxView());
    ASSERT_NE(default_list, nullptr);
    ASSERT_GT(default_list->batches().size(), 1U);
    EXPECT_TRUE(default_list->requiresDepthTestAndWrite())
        << "interleaved opaque recipes were regrouped using the pass' default TestAndWrite depth";

    const auto authored_fixture = build_scene(true);
    const auto authored_list = authored_fixture->scene.collectDrawBatches(clipBoxView());
    ASSERT_NE(authored_list, nullptr);
    ASSERT_GT(authored_list->batches().size(), 1U);
    EXPECT_FALSE(authored_list->requiresDepthTestAndWrite())
        << "explicit authored depth makes the grouping independent of the pass depth policy";
}

TEST(DrawBatchTest, HidingOrClearingASceneNeverReusesThePreviousBatchSelection)
{
    const auto verify = [](const bool hide) {
        Scene scene;
        auto  root = vn::make_shared<Group>();
        scene.setRoot(root);
        root->addChild(triangleGeometry());
        ASSERT_TRUE(scene.publish().posted());

        PublicationStore store;
        store.beginFrame(1U);
        SnapshotSource* const first_source = store.sourceFor(scene, store.publicationFor(scene));
        ASSERT_NE(first_source, nullptr);
        const View view = clipBoxView();
        const auto first = first_source->collectDrawBatches(view);
        ASSERT_NE(first, nullptr);
        ASSERT_EQ(first->records().size(), 1U);
        const std::uint64_t old_selection = first->selectionRevision();
        const std::uint64_t old_content   = first->contentRevision();
        const auto          before        = SceneRows::snapshot(scene);

        if (hide) {
            scene.setVisible(false);
        }
        else {
            scene.clear();
        }
        ASSERT_TRUE(scene.publish().posted());

        const auto empty_snapshot = SceneRows::snapshot(scene);
        ASSERT_NE(empty_snapshot, nullptr);
        EXPECT_EQ(empty_snapshot->row_count, 0U);
        EXPECT_NE(empty_snapshot->version.table, before->version.table) << "a reset is a new table generation";
        EXPECT_NE(empty_snapshot->selection_revision, old_selection);
        EXPECT_NE(empty_snapshot->content_revision, old_content);

        // Frame 2 is still inside the shared cache's one-frame grace: an empty publication that reused the old
        // selection revision would hand the old records to this empty content table.
        store.beginFrame(2U);
        SnapshotSource* const second_source = store.sourceFor(scene, store.publicationFor(scene));
        ASSERT_NE(second_source, nullptr);
        const auto second = second_source->collectDrawBatches(view);
        ASSERT_NE(second, nullptr);
        EXPECT_TRUE(second->empty());
        EXPECT_TRUE(second->batches().empty());
        EXPECT_EQ(second->records().size(), 0U);
        EXPECT_NE(second->selectionRevision(), old_selection);
    };
    verify(true);
    verify(false);
}

TEST(DrawBatchTest, IdleFramesKeepTheSharedBatchSelectionAlive)
{
    Scene scene;
    auto  root = vn::make_shared<Group>();
    scene.setRoot(root);
    auto material = vn::make_shared<Material>();
    material->setBaseColor(vn::Colorf{ 1.0F, 0.0F, 0.0F, 1.0F });
    auto geometry = triangleGeometry();
    geometry->setMaterial(material);
    root->addChild(geometry);
    ASSERT_TRUE(scene.publish().posted());

    PublicationStore store;
    store.beginFrame(1U);
    SnapshotSource* const source = store.sourceFor(scene, store.publicationFor(scene));
    ASSERT_NE(source, nullptr);
    const View view = clipBoxView();
    const auto first = source->collectDrawBatches(view);
    ASSERT_NE(first, nullptr);

    // Frame 2 answers from the source's own memo; that hit must refresh the shared payload's retirement stamp.
    store.beginFrame(2U);
    const auto second = source->collectDrawBatches(view);
    ASSERT_EQ(second.get(), first.get());
    EXPECT_GE(source->batchMemoHits(), 1U);

    material->setBaseColor(vn::Colorf{ 0.0F, 1.0F, 0.0F, 1.0F });
    ASSERT_TRUE(scene.publish().posted());

    // Frame 3 is a new value-only publication: its shared payload must still be resident after the idle frame.
    store.beginFrame(3U);
    SnapshotSource* const next_source = store.sourceFor(scene, store.publicationFor(scene));
    ASSERT_NE(next_source, nullptr);
    const auto next = next_source->collectDrawBatches(view);
    ASSERT_NE(next, nullptr);
    EXPECT_EQ(next_source->batchMemoStores(), 0U)
        << "an idle frame must not let the shared batch selection be evicted";
    EXPECT_EQ(next->selectionRevision(), first->selectionRevision());
    EXPECT_NE(next->contentRevision(), first->contentRevision());
    ASSERT_NE(next->materialDescription(1U), nullptr);
    EXPECT_FLOAT_EQ(next->materialDescription(1U)->values().base_color.g, 1.0F);
}
