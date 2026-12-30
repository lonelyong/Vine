#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <optional>
#include <unordered_set>
#include <utility>
#include <vector>

#include <vine/Colorf.hpp>
#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/brep/Assembly.hpp>
#include <vine/brep/Body.hpp>
#include <vine/brep/Construction.hpp>
#include <vine/brep/Part.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/MaterialBinding.hpp>
#include <vine/graphics/MaterialInstance.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/models/Box.hpp>
#include <vine/models/BrepShape.hpp>

#include "BrepDisplayMap.hpp"
#include "BrepHighlight.hpp"
#include "BrepScene.hpp"
#include "BrepSelection.hpp"

namespace
{

using brepstudio::BrepDisplayMap;
using brepstudio::BrepDisplayPlacement;
using brepstudio::BrepHighlight;
using brepstudio::BrepHighlightContext;
using brepstudio::BrepScene;
using brepstudio::BrepSelection;
using brepstudio::ElementAddress;
using brepstudio::ElementKind;
using vn::brep::Assembly;
using vn::brep::AssemblyDefinition;
using vn::brep::AssemblyId;
using vn::brep::Body;
using vn::brep::BodyId;
using vn::brep::Occurrence;
using vn::brep::OccurrenceId;
using vn::brep::Part;
using vn::brep::PartId;
using vn::brep::TessellatedAssembly;
using vn::brep::TessellationOptions;

struct HighlightScene {
    vn::sptr<const Assembly>            assembly;
    vn::sptr<TessellatedAssembly>       display;
    vn::sptr<vn::graphics::Scene>       face_scene;
    vn::sptr<vn::graphics::Scene>       edge_scene;
    BrepScene                           scene;
};

vn::sptr<const Assembly> makeBoxAssembly(const int occurrence_count)
{
    vn::models::Box box(2.0f, 2.0f, 2.0f);
    box.setName(vn::String::fromUtf8("box body"));
    const vn::sptr<vn::models::BrepShape> shape = vn::brep::makeBrep(box);
    if (shape == nullptr) {
        return {};
    }
    const vn::sptr<const Body> body = vn::brep::makeBody(BodyId(1u), shape);
    if (body == nullptr) {
        return {};
    }
    const auto part = vn::make_shared<Part>(PartId(1u), vn::String::fromUtf8("part"),
                                            std::vector<vn::sptr<const Body>>{ body });
    std::vector<Occurrence> occurrences;
    occurrences.reserve(static_cast<std::size_t>(occurrence_count));
    for (int index = 0; index < occurrence_count; ++index) {
        Occurrence occurrence;
        occurrence.id     = OccurrenceId(static_cast<std::uint64_t>(index + 1));
        occurrence.name   = vn::String::fromUtf8(index == 0 ? "first" : "instance");
        occurrence.target = part->id();
        occurrence.transform.element(0, 3) = static_cast<double>(index) * 4.0;
        occurrences.push_back(std::move(occurrence));
    }
    const auto root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String::fromUtf8("assembly"), std::move(occurrences));
    std::vector<vn::sptr<const Part>> parts{ part };
    std::vector<vn::sptr<const AssemblyDefinition>> definitions{ root };
    return vn::make_shared<Assembly>(root->id(), std::move(definitions), std::move(parts));
}

HighlightScene buildHighlightScene(const int occurrence_count, const bool with_edges)
{
    HighlightScene built;
    built.assembly = makeBoxAssembly(occurrence_count);
    if (built.assembly == nullptr) {
        return {};
    }
    TessellationOptions options;
    options.edges = with_edges;
    built.display = vn::brep::tessellateToAssembly(*built.assembly, options);
    if (built.display == nullptr) {
        return {};
    }
    built.scene.build(built.assembly, built.display);
    if (!built.scene.hasRoots()) {
        return {};
    }
    built.face_scene = vn::make_shared<vn::graphics::Scene>();
    built.face_scene->setRoot(built.scene.mainRoot());
    if (built.scene.splitEdgeScene()) {
        built.edge_scene = vn::make_shared<vn::graphics::Scene>();
        built.edge_scene->setRoot(built.scene.edgeRoot());
    }
    return built;
}

void selectAllDisplayed(BrepSelection& selection, const BrepDisplayMap& map)
{
    (void)selection.selectAllVisible(ElementKind::Face, map, [](std::uint32_t) { return true; });
    (void)selection.selectAllVisible(ElementKind::Edge, map, [](std::uint32_t) { return true; });
}

BrepHighlightContext makeContext(const HighlightScene& scene, const BrepSelection& selection,
                                 std::function<bool(std::uint32_t)> visible = {})
{
    BrepHighlightContext context;
    context.selection         = &selection;
    context.display_map       = &scene.scene.displayMap();
    context.face_nodes        = scene.scene.faceNodes();
    context.edge_nodes        = scene.scene.edgeNodes();
    context.edge_scene_active = scene.scene.splitEdgeScene();
    context.face_scene        = scene.face_scene.get();
    context.edge_scene        = scene.edge_scene.get();
    context.placement_visible = std::move(visible);
    return context;
}

std::vector<vn::sptr<vn::graphics::Geometry>> placementsOfKind(const BrepDisplayMap& map, const ElementKind kind)
{
    std::vector<vn::sptr<vn::graphics::Geometry>> geometries;
    for (const BrepDisplayPlacement& placement : map.placements()) {
        if (placement.kind == kind && placement.geometry != nullptr) {
            geometries.push_back(placement.geometry);
        }
    }
    return geometries;
}

} // namespace

TEST(BrepHighlightTest, BaseInstancePropertiesArePreservedByTheHighlightBinding)
{
    HighlightScene scene = buildHighlightScene(2, true);
    if (scene.assembly == nullptr || scene.display == nullptr || scene.face_scene == nullptr) {
        GTEST_SKIP() << "a solid highlight scene needs the backend";
    }
    ASSERT_TRUE(scene.scene.splitEdgeScene());
    ASSERT_NE(scene.edge_scene.get(), nullptr);

    const auto asset = vn::make_shared<vn::graphics::Material>();
    asset->setBaseColor(vn::Colorf(0.3f, 0.4f, 0.5f, 0.9f));
    asset->setMetallic(0.65f);
    asset->setOcclusion(0.25f);
    asset->setRoughness(0.9f);
    const auto base_instance = vn::make_shared<vn::graphics::MaterialInstance>(asset);
    base_instance->setBaseColor(vn::Colorf(0.2f, 0.3f, 0.4f, 0.4f));
    base_instance->setMetallic(0.15f);
    base_instance->setAlphaMode(vn::graphics::AlphaMode::Blend);
    base_instance->setAlphaCutoff(0.25f);
    base_instance->setDoubleSided(true);

    const BrepDisplayMap&              map           = scene.scene.displayMap();
    const std::vector<vn::sptr<vn::graphics::Geometry>> face_leaves = placementsOfKind(map, ElementKind::Face);
    ASSERT_GE(face_leaves.size(), 2u);
    for (const vn::sptr<vn::graphics::Geometry>& leaf : face_leaves) {
        leaf->setMaterial(vn::graphics::MaterialBinding(base_instance));
    }

    BrepSelection selection;
    selectAllDisplayed(selection, map);
    BrepHighlight           highlight;
    const BrepHighlightContext context = makeContext(scene, selection, [](std::uint32_t) { return true; });
    highlight.apply(context);

    for (const vn::sptr<vn::graphics::Geometry>& leaf : face_leaves) {
        const vn::graphics::MaterialBinding binding = leaf->material();
        ASSERT_TRUE(binding.isInstance()) << "highlight keeps an instance binding over the base asset";
        const auto instance = binding.instance();
        ASSERT_NE(instance.get(), nullptr);
        EXPECT_NE(instance.get(), base_instance.get()) << "the base instance itself is never mutated";
        EXPECT_EQ(binding.asset().get(), asset.get());
        const vn::graphics::MaterialParameters& resolved = binding.resolved();
        EXPECT_NEAR(resolved.base_color.r, 1.0f, 1e-6f);
        EXPECT_NEAR(resolved.base_color.g, 0.55f, 1e-6f);
        EXPECT_NEAR(resolved.base_color.b, 0.12f, 1e-6f);
        EXPECT_FLOAT_EQ(resolved.base_color.a, 0.4f) << "the base material alpha survives the highlight";
        EXPECT_FLOAT_EQ(resolved.roughness, 0.333f);
        EXPECT_FLOAT_EQ(resolved.metallic, 0.15f) << "the base instance metallic override survives";
        EXPECT_FLOAT_EQ(resolved.occlusion, 0.25f) << "the base asset's non-highlight shading survives";
        EXPECT_EQ(resolved.alpha_mode, vn::graphics::AlphaMode::Blend);
        EXPECT_FLOAT_EQ(resolved.alpha_cutoff, 0.25f);
        ASSERT_TRUE(resolved.double_sided.has_value());
        EXPECT_TRUE(*resolved.double_sided) << "the base instance culling override survives";
    }
    EXPECT_EQ(base_instance->resolved().base_color.r, 0.2f) << "the source instance is left unchanged";
    EXPECT_EQ(base_instance->resolved().alpha_mode, vn::graphics::AlphaMode::Blend);
}

TEST(BrepHighlightTest, OverlappingSelectedOccurrencesKeepOneHighlightBindingPerBaseMaterial)
{
    HighlightScene scene = buildHighlightScene(2, true);
    if (scene.assembly == nullptr || scene.display == nullptr || scene.face_scene == nullptr) {
        GTEST_SKIP() << "a solid highlight scene needs the backend";
    }
    ASSERT_TRUE(scene.scene.splitEdgeScene());
    const BrepDisplayMap& map = scene.scene.displayMap();
    const vn::rptr<const vn::brep::AssemblyTopology> topology = map.topology();
    ASSERT_NE(topology, nullptr);

    BrepSelection selection;
    (void)selection.selectOccurrence(vn::brep::OccurrencePath(), brepstudio::SelectionMode::Replace);
    (void)selection.selectOccurrence(vn::brep::OccurrencePath({ vn::brep::OccurrenceId(1u) }),
                                     brepstudio::SelectionMode::Add);
    ASSERT_EQ(selection.occurrenceCount(), 2u);

    std::vector<std::uint32_t> selected_nodes;
    for (const vn::brep::OccurrencePath& path :
         { vn::brep::OccurrencePath(), vn::brep::OccurrencePath({ vn::brep::OccurrenceId(1u) }) }) {
        const std::optional<std::uint32_t> node = topology->nodeIndex(path);
        ASSERT_TRUE(node.has_value());
        selected_nodes.push_back(*node);
    }
    BrepHighlightContext context = makeContext(scene, selection, [](std::uint32_t) { return true; });
    context.selected_node_indices    = selected_nodes;

    BrepHighlight highlight;
    highlight.apply(context);
    for (const ElementKind kind : { ElementKind::Face, ElementKind::Edge }) {
        const std::vector<vn::sptr<vn::graphics::Geometry>> leaves = placementsOfKind(map, kind);
        ASSERT_FALSE(leaves.empty());
        std::unordered_set<const vn::graphics::MaterialInstance*> instances;
        for (const vn::sptr<vn::graphics::Geometry>& leaf : leaves) {
            ASSERT_TRUE(leaf->material().isInstance());
            instances.insert(leaf->material().instance().get());
        }
        EXPECT_EQ(instances.size(), 1u)
          << "overlapping selected ancestor/descendant occurrences reuse one highlight binding per base material";
    }
}

TEST(BrepHighlightTest, HighlightBindingCountIsBoundedByCompleteBaseMaterials)
{
    HighlightScene scene = buildHighlightScene(4, false);
    if (scene.assembly == nullptr || scene.display == nullptr || scene.face_scene == nullptr) {
        GTEST_SKIP() << "a solid highlight scene needs the backend";
    }
    const auto asset_a = vn::make_shared<vn::graphics::Material>();
    asset_a->setBaseColor(vn::Colorf(0.3f, 0.4f, 0.5f, 1.0f));
    const auto asset_b = vn::make_shared<vn::graphics::Material>();
    asset_b->setBaseColor(vn::Colorf(0.5f, 0.3f, 0.2f, 1.0f));
    const auto base_instance = vn::make_shared<vn::graphics::MaterialInstance>(asset_a);
    base_instance->setDoubleSided(true);

    const BrepDisplayMap&                              map         = scene.scene.displayMap();
    const std::vector<vn::sptr<vn::graphics::Geometry>> face_leaves = placementsOfKind(map, ElementKind::Face);
    ASSERT_EQ(face_leaves.size(), 4u);
    face_leaves[0]->setMaterial(vn::graphics::MaterialBinding(asset_a));
    face_leaves[1]->setMaterial(vn::graphics::MaterialBinding(asset_a));
    face_leaves[2]->setMaterial(vn::graphics::MaterialBinding(base_instance));
    face_leaves[3]->setMaterial(vn::graphics::MaterialBinding(asset_b));

    BrepSelection selection;
    (void)selection.selectAllVisible(ElementKind::Face, map, [](std::uint32_t) { return true; });
    BrepHighlight           highlight;
    const BrepHighlightContext context = makeContext(scene, selection, [](std::uint32_t) { return true; });
    highlight.apply(context);

    const auto highlight_instance = [](const vn::sptr<vn::graphics::Geometry>& leaf) {
        return leaf->material().instance();
    };
    std::unordered_set<const vn::graphics::MaterialInstance*> distinct;
    for (const vn::sptr<vn::graphics::Geometry>& leaf : face_leaves) {
        const auto instance = highlight_instance(leaf);
        ASSERT_NE(instance.get(), nullptr);
        distinct.insert(instance.get());
    }
    EXPECT_EQ(distinct.size(), 3u) << "one highlight binding per complete base material, not per leaf";
    EXPECT_EQ(highlight_instance(face_leaves[0]).get(), highlight_instance(face_leaves[1]).get());
    EXPECT_NE(highlight_instance(face_leaves[0]).get(), highlight_instance(face_leaves[2]).get());
    EXPECT_NE(highlight_instance(face_leaves[2]).get(), highlight_instance(face_leaves[3]).get());

    const vn::sptr<vn::graphics::MaterialInstance> shared_asset_binding = highlight_instance(face_leaves[0]);
    const vn::sptr<vn::graphics::MaterialInstance> instance_binding   = highlight_instance(face_leaves[2]);
    const vn::sptr<vn::graphics::MaterialInstance> other_asset_binding = highlight_instance(face_leaves[3]);

    base_instance->setAlphaMode(vn::graphics::AlphaMode::Blend);
    asset_a->setRoughness(0.8f);
    highlight.apply(context);

    EXPECT_NE(highlight_instance(face_leaves[0]).get(), shared_asset_binding.get())
      << "an asset revision invalidates the cached highlight binding";
    EXPECT_EQ(highlight_instance(face_leaves[0]).get(), highlight_instance(face_leaves[1]).get())
      << "leaves of the same revised base material still share one binding";
    EXPECT_NE(highlight_instance(face_leaves[2]).get(), instance_binding.get())
      << "an instance revision or override change invalidates the cached highlight binding";
    EXPECT_EQ(highlight_instance(face_leaves[3]).get(), other_asset_binding.get())
      << "an unaffected base material keeps its highlight binding";
    std::unordered_set<const vn::graphics::MaterialInstance*> revised_distinct;
    for (const vn::sptr<vn::graphics::Geometry>& leaf : face_leaves) {
        revised_distinct.insert(highlight_instance(leaf).get());
    }
    EXPECT_EQ(revised_distinct.size(), 3u) << "the cache stays bounded by the current base materials";
}

TEST(BrepHighlightTest, PartialOverlayPreservesLeafOpacity)
{
    HighlightScene scene = buildHighlightScene(1, false);
    if (scene.assembly == nullptr || scene.display == nullptr || scene.face_scene == nullptr) {
        GTEST_SKIP() << "a solid highlight scene needs the backend";
    }
    const BrepDisplayMap& map = scene.scene.displayMap();
    std::uint32_t         placement = map.placements().size();
    std::optional<ElementAddress> face;
    for (std::uint32_t index = 0u; index < map.placements().size(); ++index) {
        if (map.placements()[index].kind == ElementKind::Face && !map.placementRanges(index).empty()) {
            placement = index;
            face      = map.addressAt(index, 0u);
            break;
        }
    }
    ASSERT_LT(placement, map.placements().size());
    ASSERT_TRUE(face.has_value());
    const vn::sptr<vn::graphics::Geometry>& leaf = map.placements()[placement].geometry;
    ASSERT_NE(leaf.get(), nullptr);
    leaf->setOpacity(0.4F);

    BrepSelection selection;
    (void)selection.selectElement(*face, brepstudio::SelectionMode::Replace);
    BrepHighlight           highlight;
    const BrepHighlightContext context = makeContext(scene, selection, [](std::uint32_t) { return true; });
    highlight.apply(context);

    std::vector<vn::sptr<vn::graphics::Geometry>> geometries;
    const auto                                    collect = [&](auto&& self, const vn::sptr<vn::graphics::Node>& node) -> void {
        if (node == nullptr) {
            return;
        }
        if (const auto geometry = vn::dynamic_pointer_cast<vn::graphics::Geometry>(node); geometry != nullptr) {
            geometries.push_back(geometry);
            return;
        }
        if (const auto* group = dynamic_cast<const vn::graphics::Group*>(node.get()); group != nullptr) {
            for (const auto& child : group->children()) {
                self(self, child);
            }
        }
    };
    collect(collect, scene.face_scene->root());
    const auto overlay = std::find_if(geometries.begin(), geometries.end(),
                                      [&](const vn::sptr<vn::graphics::Geometry>& geometry) {
                                          return geometry.get() != leaf.get();
                                      });
    ASSERT_NE(overlay, geometries.end()) << "one partially selected face creates one overlay";
    EXPECT_FLOAT_EQ((*overlay)->opacity(), 0.4F) << "the overlay preserves the base leaf's opacity";
}

TEST(BrepHighlightTest, TwoHighlightViewsKeepIndependentBindingCaches)
{
    const vn::sptr<const Assembly> assembly = makeBoxAssembly(2);
    if (assembly == nullptr) {
        GTEST_SKIP() << "a solid highlight scene needs the backend";
    }
    TessellationOptions options;
    options.edges = false;
    const auto display = vn::brep::tessellateToAssembly(*assembly, options);
    ASSERT_NE(display.get(), nullptr);

    const auto shared_asset = vn::make_shared<vn::graphics::Material>();
    shared_asset->setBaseColor(vn::Colorf(0.35f, 0.45f, 0.55f, 1.0f));

    struct View {
        BrepScene                     scene;
        vn::sptr<vn::graphics::Scene> graphics_scene;
        BrepSelection                 selection;
        BrepHighlight                 highlight;
    };
    View first;
    View second;
    for (View* view : { &first, &second }) {
        view->scene.build(assembly, display);
        ASSERT_TRUE(view->scene.hasRoots());
        view->graphics_scene = vn::make_shared<vn::graphics::Scene>();
        view->graphics_scene->setRoot(view->scene.mainRoot());
        for (const BrepDisplayPlacement& placement : view->scene.displayMap().placements()) {
            if (placement.kind == ElementKind::Face && placement.geometry != nullptr) {
                placement.geometry->setMaterial(vn::graphics::MaterialBinding(shared_asset));
            }
        }
        (void)view->selection.selectAllVisible(ElementKind::Face, view->scene.displayMap(),
                                                [](std::uint32_t) { return true; });
        BrepHighlightContext context;
        context.selection         = &view->selection;
        context.display_map       = &view->scene.displayMap();
        context.face_nodes        = view->scene.faceNodes();
        context.edge_nodes        = view->scene.edgeNodes();
        context.face_scene        = view->graphics_scene.get();
        context.placement_visible = [](std::uint32_t) { return true; };
        view->highlight.apply(context);
    }

    const auto first_leaves  = placementsOfKind(first.scene.displayMap(), ElementKind::Face);
    const auto second_leaves = placementsOfKind(second.scene.displayMap(), ElementKind::Face);
    ASSERT_FALSE(first_leaves.empty());
    ASSERT_EQ(first_leaves.size(), second_leaves.size());
    const vn::sptr<vn::graphics::MaterialInstance> first_binding  = first_leaves[0]->material().instance();
    const vn::sptr<vn::graphics::MaterialInstance> second_binding = second_leaves[0]->material().instance();
    ASSERT_NE(first_binding.get(), nullptr);
    ASSERT_NE(second_binding.get(), nullptr);
    EXPECT_NE(first_binding.get(), second_binding.get()) << "two views never share one highlight instance";

    first_binding->setBaseColor(vn::Colorf(0.05f, 0.15f, 0.95f, 1.0f));
    EXPECT_NEAR(second_binding->resolved().base_color.r, 1.0f, 1e-6f)
      << "editing one view's highlight binding does not recolour the other view";
    EXPECT_NEAR(second_binding->resolved().base_color.b, 0.12f, 1e-6f);
    EXPECT_NEAR(first_binding->resolved().base_color.b, 0.95f, 1e-6f);
}

TEST(BrepHighlightTest, SplitFaceAndEdgeScenesPublishOneBatchPerSelectionChange)
{
    HighlightScene scene = buildHighlightScene(1, true);
    if (scene.assembly == nullptr || scene.display == nullptr || scene.face_scene == nullptr) {
        GTEST_SKIP() << "a solid highlight scene needs the backend";
    }
    ASSERT_TRUE(scene.scene.splitEdgeScene());
    ASSERT_NE(scene.edge_scene.get(), nullptr);
    ASSERT_TRUE(scene.face_scene->publish().posted());
    ASSERT_TRUE(scene.edge_scene->publish().posted());

    BrepSelection selection;
    selectAllDisplayed(selection, scene.scene.displayMap());
    std::size_t visibility_calls = 0u;
    bool        saw_face_batch   = false;
    bool        saw_edge_batch   = false;
    const BrepHighlightContext context = makeContext(scene, selection, [&](std::uint32_t) {
        ++visibility_calls;
        saw_face_batch = saw_face_batch ||
                         scene.face_scene->publish().status == vn::graphics::ScenePublishStatus::InsideBatch;
        saw_edge_batch = saw_edge_batch ||
                         scene.edge_scene->publish().status == vn::graphics::ScenePublishStatus::InsideBatch;
        return true;
    });
    BrepHighlight highlight;
    highlight.apply(context);
    EXPECT_GT(visibility_calls, 0u);
    EXPECT_TRUE(saw_face_batch) << "the face scene is batched for the whole highlight change";
    EXPECT_TRUE(saw_edge_batch) << "the split edge scene is batched for the whole highlight change";

    EXPECT_EQ(scene.face_scene->publish().status, vn::graphics::ScenePublishStatus::Posted)
      << "the face scene publishes the selection change once after the batch closes";
    EXPECT_EQ(scene.edge_scene->publish().status, vn::graphics::ScenePublishStatus::Posted)
      << "the edge scene publishes the same selection change once after the batch closes";
    for (const BrepDisplayPlacement& placement : scene.scene.displayMap().placements()) {
        if (placement.geometry != nullptr) {
            EXPECT_FALSE(placement.geometry->material().empty());
            EXPECT_TRUE(placement.geometry->material().isInstance())
              << "every affected face and edge placement is rebound inside the batch";
        }
    }
}
