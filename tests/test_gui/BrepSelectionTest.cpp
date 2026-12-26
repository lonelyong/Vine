#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

#include <QString>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/gui/CentralDocumentHost.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <vine/appfw/gui/DocumentViewRegistry.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/brep/Construction.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/brep/TopologyMap.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/StateNode.hpp>
#include <vine/io/IoError.hpp>
#include <vine/meshio/MeshLoader.hpp>
#include <vine/models/Box.hpp>
#include <vine/windowing/InputEvent.hpp>

#include "ModelDocumentOpeners.hpp"
#include "ModelDocument.hpp"
#include "ModelPayloads.hpp"
#include "ModelRenderView.hpp"
#include "ModelStructurePanel.hpp"
#include "commands/ExportCommand.hpp"

namespace
{

using namespace meshstudio;

constexpr const char8_t* kModelType = ModelDocument::kTypeId;

class BrepViewFixture {
  public:
    BrepViewFixture()
      : host_(documents_, views_, *window_.dockPanelManager())
    {
        vn::appfw::DocumentTypeRegistration type;
        type.type_id = ModelDocument::kTypeId;
        EXPECT_TRUE(documents_.registerType(type));
        EXPECT_TRUE(documents_.registerOpener<LoadedModelPayload>({
          .type_id = ModelDocument::kTypeId,
          .open    = [](const LoadedModelPayload& payload) -> std::unique_ptr<vn::appfw::Document> {
              return openLoadedModelPayload(payload);
          },
        }));
        EXPECT_TRUE(views_.registerView(kModelType, createRenderView));
    }

    void openBox()
    {
        auto solid = vn::brep::makeBrep(vn::models::Box(2.0f, 2.0f, 2.0f));
        EXPECT_NE(solid.get(), nullptr);
        vn::brep::TessellationOptions options;
        options.edges = true;
        auto tessellated = vn::brep::tessellateToModel(*solid, options);
        EXPECT_NE(tessellated.get(), nullptr);
        if (tessellated == nullptr) {
            return;
        }
        LoadedModelPayload payload;
        payload.display_name = u8"box";
        payload.model        = tessellated->model;
        payload.topology_map = tessellated->topology_map;
        document_            = dynamic_cast<ModelDocument*>(documents_.open(&payload));
        ASSERT_NE(document_, nullptr);
        ASSERT_TRUE(documents_.setCurrent(document_));
        view_ = dynamic_cast<ModelRenderView*>(host_.currentView());
        ASSERT_NE(view_, nullptr);
        view_->activate();

        scene_view_ = view_->renderControl()->view();
        ASSERT_NE(scene_view_, nullptr);
        const auto camera = scene_view_->camera();
        ASSERT_NE(camera, nullptr);
        camera->lookAt(vn::math::Vec3d(0.0, 0.0, 10.0), vn::math::Vec3d(0.0, 0.0, 0.0), vn::math::Vec3d(0.0, 1.0, 0.0));
        camera->setPerspective(30.0, 0.1, 100.0);
        camera->setAspect(1.0);
        scene_view_->resize(400, 400, 1.0);
    }

    static void click(ModelRenderView& view, double x, double y, vn::windowing::ModifierKey modifiers = vn::windowing::ModifierKey::None)
    {
        auto scene_view = view.renderControl()->view();
        vn::windowing::MouseEvent press;
        press.button    = vn::windowing::MouseButton::Left;
        press.modifiers = modifiers;
        press.x         = x;
        press.y         = y;
        press.pressed   = true;
        scene_view->pushEvent(press);
        vn::windowing::MouseEvent release = press;
        release.pressed                   = false;
        scene_view->pushEvent(release);
    }

    static void selectAll(ModelRenderView& view)
    {
        auto scene_view = view.renderControl()->view();
        vn::windowing::KeyEvent key;
        key.code      = vn::windowing::KeyCode::A;
        key.modifiers = vn::windowing::ModifierKey::Control;
        key.pressed   = true;
        scene_view->pushEvent(key);
    }

    static void pressKey(ModelRenderView& view, vn::windowing::KeyCode code,
                         vn::windowing::ModifierKey modifiers = vn::windowing::ModifierKey::None)
    {
        auto                     scene_view = view.renderControl()->view();
        vn::windowing::KeyEvent key;
        key.code      = code;
        key.modifiers = modifiers;
        key.pressed   = true;
        scene_view->pushEvent(key);
    }

    static void collectGeometries(const vn::graphics::Node& node, std::vector<const vn::graphics::Geometry*>& out)
    {
        if (const auto* geometry = dynamic_cast<const vn::graphics::Geometry*>(&node)) {
            out.push_back(geometry);
            return;
        }
        if (const auto* group = dynamic_cast<const vn::graphics::Group*>(&node)) {
            for (const auto& child : group->children()) {
                if (child != nullptr) {
                    collectGeometries(*child, out);
                }
            }
        }
    }

    static int warmGeometries(const vn::graphics::Scene& scene)
    {
        if (scene.root() == nullptr) {
            return 0;
        }
        std::vector<const vn::graphics::Geometry*> geometries;
        collectGeometries(*scene.root(), geometries);
        int warm = 0;
        for (const vn::graphics::Geometry* geometry : geometries) {
            if (!geometry->material().empty() && geometry->material().resolved().base_color.r > geometry->material().resolved().base_color.b) {
                ++warm;
            }
        }
        return warm;
    }

    static std::size_t geometryCount(const vn::graphics::Scene& scene)
    {
        if (scene.root() == nullptr) {
            return 0u;
        }
        std::vector<const vn::graphics::Geometry*> geometries;
        collectGeometries(*scene.root(), geometries);
        return geometries.size();
    }

  public:
    vn::appfw::DocumentManager           documents_;
    vn::appfw::gui::DocumentViewRegistry views_;
    vn::appfw::gui::MainWindow           window_;
    vn::appfw::gui::CentralDocumentHost  host_;
    ModelDocument*                       document_   = nullptr;
    ModelRenderView*                     view_       = nullptr;
    vn::sptr<vn::graphics::SceneView>    scene_view_ = nullptr;
};

TEST(BrepSelectionTest, AClickPicksAFaceAndCtrlASelectsAllVisibleFacesByMaterialSwitch)
{
    BrepViewFixture fixture;
    fixture.openBox();
    ASSERT_NE(fixture.view_, nullptr);
    const auto* topology = fixture.document_->topologyMap();
    ASSERT_NE(topology, nullptr);
    ASSERT_EQ(topology->faceCount(), 6u);

    fixture.view_->setActiveSelectionDomain(SelectionDomain::Face);
    BrepViewFixture::click(*fixture.view_, 200.0, 200.0);
    EXPECT_EQ(fixture.view_->elementSelection().faces().count(), 1u);

    // One selected face makes the single face-chunk placement Partial: base stays grey, one overlay is warm.
    const auto scene = fixture.scene_view_->scene();
    ASSERT_NE(scene, nullptr);
    EXPECT_EQ(BrepViewFixture::warmGeometries(*scene), 1) << "the partial selection overlay is the warm geometry";
    EXPECT_EQ(BrepViewFixture::geometryCount(*scene), 2u) << "base leaf plus one overlay";

    BrepViewFixture::selectAll(*fixture.view_);
    EXPECT_EQ(fixture.view_->elementSelection().faces().count(), topology->faceCount());
    EXPECT_EQ(BrepViewFixture::geometryCount(*scene), 1u) << "Ctrl+A creates no per-element overlay";
    EXPECT_EQ(BrepViewFixture::warmGeometries(*scene), 1) << "the all-selected placement switches material";
}

TEST(BrepSelectionTest, EdgeSelectionUsesTheLineSceneAndCtrlASwitchesItsMaterial)
{
    BrepViewFixture fixture;
    fixture.openBox();
    ASSERT_NE(fixture.view_, nullptr);
    const auto* topology = fixture.document_->topologyMap();
    ASSERT_NE(topology, nullptr);
    ASSERT_EQ(topology->edgeCount(), 12u);
    ASSERT_NE(fixture.scene_view_->chain(), nullptr);

    fixture.view_->setActiveSelectionDomain(SelectionDomain::Edge);
    // Click the screen projection of the front-left vertical box edge (x = -1, z = 1).
    BrepViewFixture::click(*fixture.view_, 117.0, 200.0);
    EXPECT_EQ(fixture.view_->elementSelection().edges().count(), 1u)
      << "edge picking uses the generic line query on the product edge scene";
    EXPECT_TRUE(fixture.view_->elementSelection().faces().empty());

    // The edge scene is the recipe's transparent content scene and has its own placement/overlay pair.
    const auto edge_scene = fixture.view_->renderControl()->viewerOptions().recipe.transparent;
    ASSERT_NE(edge_scene, nullptr);
    EXPECT_EQ(BrepViewFixture::geometryCount(*edge_scene), 2u) << "base line leaf plus one partial overlay";
    EXPECT_EQ(BrepViewFixture::warmGeometries(*edge_scene), 1);

    BrepViewFixture::selectAll(*fixture.view_);
    EXPECT_EQ(fixture.view_->elementSelection().edges().count(), topology->edgeCount());
    EXPECT_EQ(BrepViewFixture::geometryCount(*edge_scene), 1u) << "Ctrl+A on edges adds no per-edge overlays";
    EXPECT_EQ(BrepViewFixture::warmGeometries(*edge_scene), 1);
}

TEST(BrepSelectionTest, ARevisionPreservingEditKeepsSelectionWhileInvalidationDropsIt)
{
    BrepViewFixture fixture;
    fixture.openBox();
    ASSERT_NE(fixture.view_, nullptr);
    fixture.view_->setActiveSelectionDomain(SelectionDomain::Face);
    BrepViewFixture::selectAll(*fixture.view_);
    const std::size_t faces = fixture.view_->elementSelection().faces().count();
    ASSERT_GT(faces, 0u);
    const std::uint64_t revision = fixture.document_->revision();

    fixture.document_->commitChange(ModelDocument::TopologyUpdate::Preserve);
    EXPECT_GT(fixture.document_->revision(), revision);
    ASSERT_NE(fixture.document_->topologyMap(), nullptr);
    EXPECT_EQ(fixture.view_->elementSelection().faces().count(), faces) << "normal-only edits keep face selection";

    fixture.document_->commitChange();
    EXPECT_EQ(fixture.document_->topologyMap(), nullptr);
    EXPECT_TRUE(fixture.view_->elementSelection().faces().empty()) << "an invalidated topology map drops element selection";
    EXPECT_TRUE(fixture.view_->elementDisplayMap().empty());
    EXPECT_EQ(fixture.document_->partCount(), 1u);
}

TEST(BrepSelectionTest, SelectionDomainChordsSwitchTheActiveDomainAndKeepFaceAndEdgeSetsTogether)
{
    BrepViewFixture fixture;
    fixture.openBox();
    ASSERT_NE(fixture.view_, nullptr);

    // A B-rep document opens in Face mode: a plain click selects one face, not the solid node.
    EXPECT_EQ(fixture.view_->activeSelectionDomain(), SelectionDomain::Face);
    BrepViewFixture::click(*fixture.view_, 200.0, 200.0);
    ASSERT_EQ(fixture.view_->elementSelection().faces().count(), 1u);
    EXPECT_FALSE(fixture.view_->selectedNode().has_value());

    // `1` switches to Part mode and drops the element selection; clicking selects the solid node.
    BrepViewFixture::pressKey(*fixture.view_, vn::windowing::KeyCode::D1);
    EXPECT_EQ(fixture.view_->activeSelectionDomain(), SelectionDomain::Part);
    EXPECT_TRUE(fixture.view_->elementSelection().empty());
    BrepViewFixture::click(*fixture.view_, 200.0, 200.0);
    ASSERT_TRUE(fixture.view_->selectedNode().has_value());

    // `2` switches back to Face mode and drops the point selection; clicking the face selects one face.
    BrepViewFixture::pressKey(*fixture.view_, vn::windowing::KeyCode::D2);
    EXPECT_EQ(fixture.view_->activeSelectionDomain(), SelectionDomain::Face);
    EXPECT_FALSE(fixture.view_->selectedNode().has_value());
    BrepViewFixture::click(*fixture.view_, 200.0, 200.0);
    ASSERT_EQ(fixture.view_->elementSelection().faces().count(), 1u);

    // `3` switches to Edge mode; the face bitset is retained while the edge set fills independently.
    BrepViewFixture::pressKey(*fixture.view_, vn::windowing::KeyCode::D3);
    EXPECT_EQ(fixture.view_->activeSelectionDomain(), SelectionDomain::Edge);
    EXPECT_EQ(fixture.view_->elementSelection().faces().count(), 1u);
    BrepViewFixture::click(*fixture.view_, 117.0, 200.0);
    ASSERT_EQ(fixture.view_->elementSelection().edges().count(), 1u);
    EXPECT_EQ(fixture.view_->elementSelection().faces().count(), 1u);

    // Point and element domains are exclusive: `4` drops the element selection, and `1` drops the triangle set.
    BrepViewFixture::pressKey(*fixture.view_, vn::windowing::KeyCode::D4);
    EXPECT_EQ(fixture.view_->activeSelectionDomain(), SelectionDomain::Triangle);
    EXPECT_TRUE(fixture.view_->elementSelection().empty());
    fixture.view_->selectTriangle(0u, 0u, SelectionMode::Replace);
    fixture.view_->selectTriangle(0u, 1u, SelectionMode::Toggle);
    fixture.view_->selectTriangle(0u, 2u, SelectionMode::Toggle);
    ASSERT_EQ(fixture.view_->selectedTriangles().size(), 3u);
    BrepViewFixture::click(*fixture.view_, 200.0, 200.0);
    ASSERT_EQ(fixture.view_->selectedTriangles().size(), 1u) << "a plain click in Triangle mode replaces the set";
    BrepViewFixture::click(*fixture.view_, 200.0, 200.0, vn::windowing::ModifierKey::Control);
    EXPECT_TRUE(fixture.view_->selectedTriangles().empty()) << "Ctrl+click toggles the hit triangle";
    BrepViewFixture::pressKey(*fixture.view_, vn::windowing::KeyCode::D1);
    EXPECT_EQ(fixture.view_->activeSelectionDomain(), SelectionDomain::Part);
    EXPECT_TRUE(fixture.view_->selectedTriangles().empty());
    EXPECT_FALSE(fixture.view_->selectedNode().has_value());
}

TEST(BrepSelectionTest, TheStructurePanelShowsAndSwitchesTheSelectionDomainAndReadout)
{
    BrepViewFixture fixture;
    fixture.openBox();
    ASSERT_NE(fixture.view_, nullptr);

    ModelStructurePanel panel;
    panel.follow(fixture.documents_, fixture.window_);
    EXPECT_EQ(panel.selectionDomainText(), QStringLiteral("Face"));

    panel.setSelectionDomain(SelectionDomain::Part);
    EXPECT_EQ(fixture.view_->activeSelectionDomain(), SelectionDomain::Part);
    EXPECT_EQ(panel.selectionDomainText(), QStringLiteral("Part"));

    panel.setSelectionDomain(SelectionDomain::Face);
    EXPECT_EQ(fixture.view_->activeSelectionDomain(), SelectionDomain::Face);
    EXPECT_EQ(panel.selectionDomainText(), QStringLiteral("Face"));

    BrepViewFixture::click(*fixture.view_, 200.0, 200.0);
    ASSERT_EQ(fixture.view_->elementSelection().faces().count(), 1u);
    EXPECT_TRUE(panel.selectedText().contains(QStringLiteral("1 / 6 faces selected"))) << panel.selectedText().toStdString();

    BrepViewFixture::selectAll(*fixture.view_);
    EXPECT_TRUE(panel.selectedText().contains(QStringLiteral("6 / 6 faces selected"))) << panel.selectedText().toStdString();

    panel.setSelectionDomain(SelectionDomain::Part);
    EXPECT_EQ(fixture.view_->activeSelectionDomain(), SelectionDomain::Part);
    EXPECT_TRUE(fixture.view_->elementSelection().empty());
    EXPECT_EQ(panel.selectedText(), QStringLiteral("— (nothing selected)"));
}

TEST(BrepSelectionTest, ATopologyBackedModelOpensInFaceAndLosingTheMapReturnsToPart)
{
    BrepViewFixture fixture;
    fixture.openBox();
    ASSERT_NE(fixture.view_, nullptr);
    ASSERT_NE(fixture.document_->topologyMap(), nullptr);
    EXPECT_EQ(fixture.view_->activeSelectionDomain(), SelectionDomain::Face)
      << "a B-rep solid is one node, so opening it must allow selecting an individual face directly";

    BrepViewFixture::click(*fixture.view_, 200.0, 200.0);
    ASSERT_EQ(fixture.view_->elementSelection().faces().count(), 1u);

    fixture.document_->commitChange(ModelDocument::TopologyUpdate::Preserve);
    EXPECT_EQ(fixture.view_->activeSelectionDomain(), SelectionDomain::Face);
    EXPECT_EQ(fixture.view_->elementSelection().faces().count(), 1u);

    fixture.document_->commitChange(); // drops the topology map
    ASSERT_EQ(fixture.document_->topologyMap(), nullptr);
    EXPECT_EQ(fixture.view_->activeSelectionDomain(), SelectionDomain::Part)
      << "face selection is unavailable once the topology map is gone";
    EXPECT_TRUE(fixture.view_->elementSelection().empty());
}

TEST(BrepSelectionTest, VisibleEdgesDrawOverFacesWhileHiddenEdgesStayOccluded)
{
    BrepViewFixture fixture;
    fixture.openBox();
    ASSERT_NE(fixture.view_, nullptr);
    const auto scene = fixture.scene_view_->scene();
    const auto edge_scene = fixture.view_->renderControl()->viewerOptions().recipe.transparent;
    ASSERT_NE(scene, nullptr);
    ASSERT_NE(edge_scene, nullptr);

    // Faces are pushed back (reverse-Z: negative offset moves away), so a coincident edge wins the depth test.
    const auto* face_state = dynamic_cast<const vn::graphics::StateNode*>(scene->root().get());
    ASSERT_NE(face_state, nullptr) << "the face scene root is a view-owned state wrapper";
    ASSERT_TRUE(face_state->polygonOffset().has_value());
    EXPECT_LT(face_state->polygonOffset()->factor, 0.0f);
    EXPECT_LT(face_state->polygonOffset()->units, 0.0f);

    // Edges keep the depth test (hidden edges behind the solid stay occluded), never write depth in the transparent
    // pass, and accept equal depth so a boundary line is not dropped.
    const auto* edge_state = dynamic_cast<const vn::graphics::StateNode*>(edge_scene->root().get());
    ASSERT_NE(edge_state, nullptr) << "the edge scene root is a view-owned state wrapper";
    ASSERT_TRUE(edge_state->depth().has_value());
    EXPECT_TRUE(edge_state->depth()->test);
    EXPECT_FALSE(edge_state->depth()->write);
    EXPECT_EQ(edge_state->depth()->compare, vn::graphics::CompareOp::LessEqual);
    ASSERT_TRUE(edge_state->lineWidth().has_value());
    EXPECT_GE(*edge_state->lineWidth(), 1.0f);

    // A partial face overlay sits between the pushed-back base face and the zero-offset edge line.
    BrepViewFixture::click(*fixture.view_, 200.0, 200.0);
    ASSERT_EQ(fixture.view_->elementSelection().faces().count(), 1u);
    ASSERT_EQ(face_state->children().size(), 1u);
    const auto* face_group = dynamic_cast<const vn::graphics::Group*>(face_state->children()[0].get());
    ASSERT_NE(face_group, nullptr);
    const vn::graphics::StateNode* overlay_state = nullptr;
    for (const auto& child : face_group->children()) {
        if (const auto* state = dynamic_cast<const vn::graphics::StateNode*>(child.get()); state != nullptr) {
            overlay_state = state;
        }
    }
    ASSERT_NE(overlay_state, nullptr);
    ASSERT_TRUE(overlay_state->polygonOffset().has_value());
    EXPECT_FLOAT_EQ(overlay_state->polygonOffset()->factor, -1.0f);
    EXPECT_FLOAT_EQ(overlay_state->polygonOffset()->units, -1.0f);
}

TEST(BrepSelectionTest, SelectingAnElementAndASelectedPartAreMutuallyExclusive)
{
    BrepViewFixture fixture;
    fixture.openBox();
    ASSERT_NE(fixture.view_, nullptr);

    fixture.view_->selectNode(0u);
    ASSERT_TRUE(fixture.view_->selectedNode().has_value());

    fixture.view_->setActiveSelectionDomain(SelectionDomain::Face);
    fixture.view_->selectElement(ElementAddress{ ElementKind::Face, 0u }, SelectionMode::Replace);
    EXPECT_FALSE(fixture.view_->selectedNode().has_value());
    EXPECT_EQ(fixture.view_->elementSelection().faces().count(), 1u);

    fixture.view_->selectNode(0u);
    EXPECT_TRUE(fixture.view_->selectedNode().has_value());
    EXPECT_EQ(fixture.view_->activeSelectionDomain(), SelectionDomain::Part) << "selecting a node makes Part the active kind";
    EXPECT_TRUE(fixture.view_->elementSelection().empty());
}

TEST(BrepSelectionTest, AStructuralMismatchDiscardsTheTopologyMapAtTheDocumentDoor)
{
    BrepViewFixture fixture;
    fixture.openBox();
    ASSERT_NE(fixture.document_, nullptr);

    std::vector<vn::brep::ElementRecord> faces(1u);
    faces[0].span = vn::brep::ElementSpan{ 99u, 0u, 1u, vn::geom::spatial::Aabbf(0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f) };
    auto bad_map = vn::make_shared<vn::brep::TopologyMap>(std::move(faces), std::vector<vn::brep::ElementRecord>{});

    ModelDocument document(u8"bad pair", fixture.document_->sharedModel(), bad_map);
    EXPECT_EQ(document.topologyMap(), nullptr) << "a map whose spans do not fit the paired model is not installed";
    EXPECT_EQ(document.partCount(), 1u) << "the chunked model keeps its node-based part definition";
    EXPECT_EQ(document.triangleCount(), fixture.document_->triangleCount());
}

} // namespace

TEST(BrepSelectionTest, ExportCommandExportsSelectedFaceAndRefusesEdgeSelection)
{
    BrepViewFixture fixture;
    fixture.openBox();
    ASSERT_NE(fixture.view_, nullptr);

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<meshstudio::ExportCommand>(vn::String(u8"export")));
    const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&fixture.window_);
    ASSERT_EQ(vn::appfw::gui::targetView(target), fixture.view_);

    const std::filesystem::path path =
      std::filesystem::temp_directory_path() / "vine_meshstudio_export_face.stl";
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    const vn::String line = vn::String(u8"stl ") + vn::String(path.u8string()) + vn::String(u8" --scope selected");
    const auto export_selected = [&]() {
        return commands.executeCommandAndWait(vn::String(u8"export"),
                                              vn::appfw::CommandArguments(vn::appfw::tokenizeCommandLine(line)), target);
    };

    fixture.view_->setActiveSelectionDomain(SelectionDomain::Face);
    fixture.view_->selectElement(ElementAddress{ ElementKind::Face, 0u }, SelectionMode::Replace);
    const auto face_result = export_selected();
    EXPECT_EQ(face_result.status(), vn::appfw::CommandStatus::Success) << face_result.message().as_std_str();
    vn::meshio::MeshLoader::Options options;
    options.scale_mode = vn::meshio::MeshLoader::ScaleMode::Disabled;
    vn::meshio::MeshLoader loader(options);
    auto                   loaded = loader.loadMerged(path);
    ASSERT_TRUE(loaded) << vn::io::ioErrorName(loaded.error());
    EXPECT_EQ(loaded.value()->triangleCount(), 2u) << "one box face is two triangles";

    fixture.view_->clearSelection();
    fixture.view_->setActiveSelectionDomain(SelectionDomain::Edge);
    fixture.view_->selectElement(ElementAddress{ ElementKind::Edge, 0u }, SelectionMode::Replace);
    const auto edge_result = export_selected();
    EXPECT_EQ(edge_result.status(), vn::appfw::CommandStatus::NotApplicable)
      << "edge selection is not mesh geometry";

    std::filesystem::remove(path, ignored);
}
