#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <QAction>
#include <QColor>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QPalette>
#include <QString>
#include <QToolButton>
#include <QTreeWidget>
#include <QWidget>

#include <vine/Color.hpp>
#include <vine/Colorf.hpp>
#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/ConfigManager.hpp>
#include <vine/appfw/ConfigRegistry.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/gui/CentralDocumentHost.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <vine/appfw/gui/Control.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/DocumentViewRegistry.hpp>
#include <vine/appfw/gui/DockPanel.hpp>
#include <vine/appfw/gui/DockPanelManager.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/StatusBar.hpp>
#include <vine/appfw/gui/StatusBarItem.hpp>
#include <vine/brep/Assembly.hpp>
#include <vine/brep/Body.hpp>
#include <vine/brep/Construction.hpp>
#include <vine/brep/Edit.hpp>
#include <vine/brep/Part.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/brep/Topology.hpp>
#include <vine/brep/TopologyMap.hpp>
#include <vine/brepio/BrepExporter.hpp>
#include <vine/brepio/BrepFormat.hpp>
#include <vine/brepio/BrepLoader.hpp>
#include <vine/graphics/BuiltinPipeline.hpp>
#include <vine/graphics/Camera.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/io/IoError.hpp>
#include <vine/meshio/MeshLoader.hpp>
#include <vine/meshio/MeshFormat.hpp>
#include <vine/models/Box.hpp>
#include <vine/models/BrepShape.hpp>
#include <vine/models/ColorMaterial.hpp>
#include <vine/models/LineMesh.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/PbrMaterial.hpp>
#include <vine/models/TriangleMesh.hpp>
#include <vine/windowing/InputEvent.hpp>

#include "BrepCloseQuestion.hpp"
#include "BrepDisplayMap.hpp"
#include "BrepDisplayMode.hpp"
#include "BrepDisplayStatusPresenter.hpp"
#include "BrepDocument.hpp"
#include "BrepDocumentOpeners.hpp"
#include "BrepHighlight.hpp"
#include "BrepSelection.hpp"
#include "BrepInfoPanel.hpp"
#include "BrepRead.hpp"
#include "BrepRenderView.hpp"
#include "BrepScene.hpp"
#include "BrepStructurePanel.hpp"
#include "commands/DeleteFaceCommand.hpp"
#include "commands/ModifyFaceCommand.hpp"
#include "commands/BrepFrameSelectionCommand.hpp"
#include "commands/ExportMeshCommand.hpp"
#include "commands/RedoEditCommand.hpp"
#include "commands/BrepReloadDocumentCommand.hpp"
#include "commands/UndoEditCommand.hpp"

namespace
{

using namespace brepstudio;

QString summaryText(const BrepRenderView& view)
{
    const vn::String summary = view.selectionSummary();
    return QString::fromUtf8(reinterpret_cast<const char*>(summary.data()), static_cast<int>(summary.size()));
}

struct BoxScene {
    vn::sptr<const vn::brep::Assembly>            assembly;
    vn::sptr<const vn::brep::TessellatedAssembly> display;
    vn::brep::TessellationOptions                 options;
};

BoxScene makeBoxScene(const int instance_count, const double spacing = 4.0, const bool with_edges = true)
{
    vn::models::Box box(2.0f, 2.0f, 2.0f);
    box.setName(vn::String::fromUtf8("box body"));
    const vn::sptr<vn::models::BrepShape> shape = vn::brep::makeBrep(box);
    if (shape == nullptr) {
        return {};
    }
    const vn::sptr<const vn::brep::Body> body = vn::brep::makeBody(vn::brep::BodyId(1u), shape);
    if (body == nullptr) {
        return {};
    }
    const auto part = vn::make_shared<vn::brep::Part>(vn::brep::PartId(1u), vn::String::fromUtf8("part"),
                                                          std::vector<vn::sptr<const vn::brep::Body>>{ body });

    std::vector<vn::brep::Occurrence> occurrences;
    occurrences.reserve(static_cast<std::size_t>(instance_count));
    for (int index = 0; index < instance_count; ++index) {
        vn::brep::Occurrence occurrence;
        occurrence.id     = vn::brep::OccurrenceId(static_cast<std::uint64_t>(index + 1));
        occurrence.name   = vn::String::fromUtf8(index == 0 ? "first" : "second");
        occurrence.target = part->id();
        if (instance_count > 1) {
            occurrence.transform.element(0, 3) =
              (static_cast<double>(index) - (static_cast<double>(instance_count) - 1.0) / 2.0) * spacing;
        }
        occurrences.push_back(std::move(occurrence));
    }
    const auto root = vn::make_shared<vn::brep::AssemblyDefinition>(
      vn::brep::AssemblyId(1u), vn::String::fromUtf8("assembly"), std::move(occurrences));
    std::vector<vn::sptr<const vn::brep::Part>> parts{ part };
    std::vector<vn::sptr<const vn::brep::AssemblyDefinition>> definitions{ root };
    auto assembly = vn::make_shared<vn::brep::Assembly>(root->id(), std::move(definitions), std::move(parts));

    vn::brep::TessellationOptions options;
    options.edges = with_edges;
    auto display = vn::brep::tessellateToAssembly(*assembly, options);
    return BoxScene{ std::move(assembly), std::move(display), options };
}

vn::sptr<const vn::brep::Part> makeBoxPart(const vn::brep::PartId part_id, const vn::brep::BodyId body_id,
                                             const char* name)
{
    vn::models::Box box(2.0f, 2.0f, 2.0f);
    box.setName(vn::String::fromUtf8(name));
    const vn::sptr<vn::models::BrepShape> shape = vn::brep::makeBrep(box);
    if (shape == nullptr) {
        return {};
    }
    const vn::sptr<const vn::brep::Body> body = vn::brep::makeBody(body_id, shape);
    if (body == nullptr) {
        return {};
    }
    return vn::make_shared<vn::brep::Part>(part_id, vn::String::fromUtf8(name),
                                           std::vector<vn::sptr<const vn::brep::Body>>{ body });
}

BoxScene makeTwoPartBoxScene(const bool faces = true, const bool edges = true)
{
    const vn::sptr<const vn::brep::Part> first  = makeBoxPart(vn::brep::PartId(1u), vn::brep::BodyId(1u), "first part");
    const vn::sptr<const vn::brep::Part> second = makeBoxPart(vn::brep::PartId(2u), vn::brep::BodyId(1u), "second part");
    if (first == nullptr || second == nullptr) {
        return {};
    }
    std::vector<vn::brep::Occurrence> occurrences(2u);
    occurrences[0].id         = vn::brep::OccurrenceId(1u);
    occurrences[0].name       = vn::String::fromUtf8("first");
    occurrences[0].target     = first->id();
    occurrences[0].transform.element(0, 3) = -2.0;
    occurrences[1].id         = vn::brep::OccurrenceId(2u);
    occurrences[1].name       = vn::String::fromUtf8("second");
    occurrences[1].target     = second->id();
    occurrences[1].transform.element(0, 3) = 2.0;
    const auto root = vn::make_shared<vn::brep::AssemblyDefinition>(
      vn::brep::AssemblyId(1u), vn::String::fromUtf8("assembly"), std::move(occurrences));
    std::vector<vn::sptr<const vn::brep::Part>> parts{ first, second };
    std::vector<vn::sptr<const vn::brep::AssemblyDefinition>> definitions{ root };
    auto assembly = vn::make_shared<vn::brep::Assembly>(root->id(), std::move(definitions), std::move(parts));
    vn::brep::TessellationOptions options;
    options.faces = faces;
    options.edges = edges;
    auto display = vn::brep::tessellateToAssembly(*assembly, options);
    return BoxScene{ std::move(assembly), std::move(display), options };
}

BoxScene makeSharedSubassemblyScene()
{
    vn::models::Box box(2.0f, 2.0f, 2.0f);
    box.setName(vn::String::fromUtf8("leaf body"));
    const vn::sptr<vn::models::BrepShape> shape = vn::brep::makeBrep(box);
    if (shape == nullptr) {
        return {};
    }
    const vn::sptr<const vn::brep::Body> body = vn::brep::makeBody(vn::brep::BodyId(1u), shape);
    if (body == nullptr) {
        return {};
    }
    const auto part = vn::make_shared<vn::brep::Part>(vn::brep::PartId(1u), vn::String::fromUtf8("leaf part"),
                                                          std::vector<vn::sptr<const vn::brep::Body>>{ body });

    vn::brep::Occurrence leaf;
    leaf.id     = vn::brep::OccurrenceId(4u);
    leaf.name   = vn::String::fromUtf8("leaf");
    leaf.target = part->id();
    const auto sub = vn::make_shared<vn::brep::AssemblyDefinition>(
      vn::brep::AssemblyId(2u), vn::String::fromUtf8("subassembly"), std::vector<vn::brep::Occurrence>{ leaf });

    std::vector<vn::brep::Occurrence> root_occurrences(2u);
    root_occurrences[0].id       = vn::brep::OccurrenceId(1u);
    root_occurrences[0].name     = vn::String::fromUtf8("left");
    root_occurrences[0].target   = sub->id();
    root_occurrences[0].transform.element(0, 3) = -2.0;
    root_occurrences[1].id       = vn::brep::OccurrenceId(2u);
    root_occurrences[1].name     = vn::String::fromUtf8("right");
    root_occurrences[1].target   = sub->id();
    root_occurrences[1].transform.element(0, 3) = 2.0;
    const auto root = vn::make_shared<vn::brep::AssemblyDefinition>(
      vn::brep::AssemblyId(1u), vn::String::fromUtf8("assembly"), std::move(root_occurrences));

    std::vector<vn::sptr<const vn::brep::Part>> parts{ part };
    std::vector<vn::sptr<const vn::brep::AssemblyDefinition>> definitions{ sub, root };
    auto assembly = vn::make_shared<vn::brep::Assembly>(root->id(), std::move(definitions), std::move(parts));
    vn::brep::TessellationOptions options;
    options.edges = true;
    auto display = vn::brep::tessellateToAssembly(*assembly, options);
    return BoxScene{ std::move(assembly), std::move(display), options };
}

/// Clones a display mesh with new storage but the same geometry/attributes; used to force one entry to convert.
vn::sptr<vn::models::Mesh> cloneDisplayMesh(const vn::models::Mesh& source)
{
    vn::sptr<vn::models::Mesh> copy;
    if (source.shapeType() == vn::models::ShapeType::LineMesh) {
        copy = vn::make_shared<vn::models::LineMesh>();
    }
    else {
        copy = vn::make_shared<vn::models::TriangleMesh>();
    }
    const std::span<const vn::models::Mesh::Vec3> positions = source.positions();
    copy->setPositions(vn::models::Vec3fArray(positions.begin(), positions.end()));
    const std::span<const std::uint32_t> indices = source.indices();
    if (!indices.empty()) {
        copy->setIndices(vn::models::UInt32Array(indices.begin(), indices.end()));
    }
    const std::span<const vn::models::Mesh::Vec3> normals = source.normals();
    if (!normals.empty()) {
        copy->setNormals(vn::models::Vec3fArray(normals.begin(), normals.end()));
    }
    copy->setName(source.name());
    return copy;
}

class PlainDocument final : public vn::appfw::Document {
  public:
    vn::String typeId() const override
    {
        return vn::String(u8"plain");
    }

    vn::String title() const override
    {
        return vn::String(u8"plain");
    }

    bool isDirty() const override
    {
        return false;
    }
};

class PlainView final : public vn::appfw::gui::DocumentView {
  public:
    explicit PlainView(vn::appfw::Document& document)
      : DocumentView(document, new QWidget())
    {}

    vn::appfw::gui::UIElement* content() override
    {
        return this;
    }

    void activate() override {}
};

class BrepStudioFixture {
  public:
    BrepStudioFixture()
      : host_(documents_, views_, *window_.dockPanelManager())
    {
        vn::appfw::DocumentTypeRegistration type;
        type.type_id = BrepDocument::kTypeId;
        type.content = brepDocumentPayload;
        EXPECT_TRUE(documents_.registerType(type));
        EXPECT_TRUE(documents_.registerOpener<brepstudio::kit::BrepDocumentPayload>({
          .type_id = BrepDocument::kTypeId,
          .open    = [](const brepstudio::kit::BrepDocumentPayload& payload) -> std::unique_ptr<vn::appfw::Document> {
              return openBrepDocumentPayload(payload);
          },
        }));
        EXPECT_TRUE(views_.registerView(BrepDocument::kTypeId, &createBrepRenderView));
        for (vn::appfw::DocumentFormatRegistration& format :
             brepFormatRegistrations(vn::String(BrepDocument::kTypeId), &config_)) {
            EXPECT_TRUE(documents_.registerFormat(format));
        }
    }

    void attachView()
    {
        ASSERT_NE(document_, nullptr);
        ASSERT_TRUE(documents_.setCurrent(document_));
        view_ = dynamic_cast<BrepRenderView*>(host_.currentView());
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

    BrepDocument* open(BoxScene scene)
    {
        brepstudio::kit::BrepDocumentPayload payload;
        payload.display_name         = vn::String::fromUtf8("box scene");
        payload.assembly             = std::move(scene.assembly);
        payload.display              = std::move(scene.display);
        payload.tessellation_options = scene.options;
        document_            = dynamic_cast<BrepDocument*>(documents_.open(&payload));
        attachView();
        return document_;
    }

    BrepDocument* openFormat(const std::filesystem::path& path, const char8_t* format)
    {
        document_ = dynamic_cast<BrepDocument*>(
          documents_.openFormat(vn::String(BrepDocument::kTypeId), vn::String(format), vn::appfw::fileSource(path)));
        attachView();
        return document_;
    }

    BrepDocument* openFormat(const std::filesystem::path& path, const char8_t* format,
                             const vn::appfw::CommandArguments& supplied_values)
    {
        document_ = dynamic_cast<BrepDocument*>(documents_.openFormat(
          vn::String(BrepDocument::kTypeId), vn::String(format), vn::appfw::fileSource(path), supplied_values));
        attachView();
        return document_;
    }

    static std::pair<double, double> projectToPixels(const vn::graphics::Camera& camera, const vn::math::Vec3d& point,
                                                     const double width, const double height)
    {
        const vn::math::Vec3d eye      = camera.eye();
        const vn::math::Vec3d fwd      = (camera.target() - eye).normalized();
        const vn::math::Vec3d right    = fwd.cross(camera.up()).normalized();
        const vn::math::Vec3d up       = right.cross(fwd).normalized();
        const vn::math::Vec3d d        = point - eye;
        const double          depth    = d.dot(fwd);
        const double          tan_half = std::tan(*camera.fieldOfView() * vn::math::DEG_TO_RAD * 0.5);
        const double          aspect   = camera.aspect();
        const double          ndc_x    = d.dot(right) / (depth * tan_half * aspect);
        const double          ndc_y    = d.dot(up) / (depth * tan_half);
        return { (ndc_x * 0.5 + 0.5) * width, (0.5 - ndc_y * 0.5) * height };
    }

    static void click(BrepRenderView& view, const double x, const double y,
                      const vn::windowing::ModifierKey modifiers = vn::windowing::ModifierKey::None)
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

    static void selectAll(BrepRenderView& view)
    {
        auto scene_view = view.renderControl()->view();
        vn::windowing::KeyEvent key;
        key.code      = vn::windowing::KeyCode::A;
        key.modifiers = vn::windowing::ModifierKey::Control;
        key.pressed   = true;
        scene_view->pushEvent(key);
    }

    static void pressKey(BrepRenderView& view, const vn::windowing::KeyCode code)
    {
        auto                     scene_view = view.renderControl()->view();
        vn::windowing::KeyEvent key;
        key.code    = code;
        key.pressed = true;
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
            if (!geometry->material().empty() &&
                geometry->material().resolved().base_color.r > geometry->material().resolved().base_color.b) {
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

    static vn::brep::OccurrencePath nodePath(const std::uint32_t occurrence)
    {
        return vn::brep::OccurrencePath({ vn::brep::OccurrenceId(occurrence) });
    }

    static std::optional<ElementAddress> firstAddress(const BrepRenderView& view, ElementKind kind,
                                                          std::uint32_t node)
    {
        const BrepDisplayMap& map = view.displayMap();
        const auto placements     = map.placements();
        for (std::uint32_t index = 0u; index < placements.size(); ++index) {
            if (placements[index].kind != kind || placements[index].node != node) {
                continue;
            }
            const std::span<const BrepDisplayRange> ranges = map.placementRanges(index);
            for (std::uint32_t range = 0u; range < ranges.size(); ++range) {
                if (const std::optional<ElementAddress> address = map.addressAt(index, range);
                    address.has_value()) {
                    return address;
                }
            }
        }
        return std::nullopt;
    }

    static std::optional<ElementAddress> addressOf(const BrepRenderView& view, ElementKind kind,
                                                       std::uint32_t node, vn::brep::ElementId element)
    {
        const BrepDisplayMap& map = view.displayMap();
        const auto placements     = map.placements();
        for (std::uint32_t index = 0u; index < placements.size(); ++index) {
            if (placements[index].kind != kind || placements[index].node != node) {
                continue;
            }
            const std::span<const BrepDisplayRange> ranges = map.placementRanges(index);
            for (std::uint32_t range = 0u; range < ranges.size(); ++range) {
                if (ranges[range].element == element) {
                    return map.addressAt(index, range);
                }
            }
        }
        return std::nullopt;
    }

  public:
    vn::appfw::ConfigManager            config_;
    vn::appfw::DocumentManager          documents_;
    vn::appfw::gui::DocumentViewRegistry views_;
    vn::appfw::gui::MainWindow          window_;
    vn::appfw::gui::CentralDocumentHost host_;
    BrepDocument*                       document_   = nullptr;
    BrepRenderView*                     view_       = nullptr;
    vn::sptr<vn::graphics::SceneView>   scene_view_ = nullptr;
};

} // namespace

TEST(BrepStudioTest, AClickPicksAFaceAndCtrlASelectsAllVisibleFacesWithHighlight)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(1));
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);
    ASSERT_EQ(document->faceCount(), 6u);
    EXPECT_EQ(fixture.view_->activeDomain(), SelectionDomain::Face);

    BrepStudioFixture::click(*fixture.view_, 200.0, 200.0);
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Face), 1u);
    const auto scene = fixture.scene_view_->scene();
    ASSERT_NE(scene, nullptr);
    EXPECT_EQ(BrepStudioFixture::warmGeometries(*scene), 1) << "the partial selection overlay is the warm geometry";
    EXPECT_EQ(BrepStudioFixture::geometryCount(*scene), 2u) << "base leaf plus one overlay";

    BrepStudioFixture::selectAll(*fixture.view_);
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Face), document->faceCount());
    EXPECT_EQ(BrepStudioFixture::geometryCount(*scene), 1u) << "Ctrl+A creates no per-element overlay";
    EXPECT_EQ(BrepStudioFixture::warmGeometries(*scene), 1) << "the all-selected placement switches material";
}

TEST(BrepStudioTest, AssemblyOccurrenceHighlightCoversDescendantPlacements)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(2));
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);
    ASSERT_NE(fixture.scene_view_, nullptr);
    ASSERT_NE(fixture.scene_view_->scene(), nullptr);

    fixture.view_->setActiveDomain(SelectionDomain::Occurrence);
    fixture.view_->selectOccurrence(vn::brep::OccurrencePath{}, SelectionMode::Replace);
    ASSERT_EQ(fixture.view_->selectedOccurrences().size(), 1u);
    EXPECT_EQ(BrepStudioFixture::warmGeometries(*fixture.scene_view_->scene()), 2u)
      << "selecting the assembly occurrence highlights both descendant part placements";
}

TEST(BrepStudioTest, LeftDragRotatesAboutThePickedPoint)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(1));
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);
    ASSERT_NE(fixture.scene_view_, nullptr);
    const auto camera = fixture.scene_view_->camera();
    ASSERT_NE(camera, nullptr);
    auto* manipulator = dynamic_cast<vn::graphics::OrbitCameraManipulator*>(fixture.scene_view_->manipulator());
    ASSERT_NE(manipulator, nullptr);

    const std::optional<vn::math::Vec3d> hit = manipulator->pickAt(200.0, 200.0);
    ASSERT_TRUE(hit.has_value()) << "the box face must cover the centre pixel";
    const vn::math::Vec3d anchor = *hit;
    const auto            before = BrepStudioFixture::projectToPixels(*camera, anchor, 400.0, 400.0);
    const vn::math::Vec3d eye0   = camera->eye();

    vn::windowing::MouseEvent press;
    press.button  = vn::windowing::MouseButton::Left;
    press.x       = 200.0;
    press.y       = 200.0;
    press.pressed = true;
    fixture.scene_view_->pushEvent(press);

    vn::windowing::MouseEvent move;
    move.x = 260.0;
    move.y = 170.0;
    fixture.scene_view_->pushEvent(move);

    vn::windowing::MouseEvent release = press;
    release.x       = 260.0;
    release.y       = 170.0;
    release.pressed = false;
    fixture.scene_view_->pushEvent(release);

    const auto after = BrepStudioFixture::projectToPixels(*camera, anchor, 400.0, 400.0);
    EXPECT_NEAR(after.first, before.first, 1e-5) << "the grabbed face point stays under the cursor";
    EXPECT_NEAR(after.second, before.second, 1e-5) << "the grabbed face point stays under the cursor";
    EXPECT_GT((camera->eye() - eye0).length(), 0.1) << "the drag rotates the view";
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Face), 0u) << "a drag is navigation, not a click";
}

TEST(BrepStudioTest, HiddenPlacementsAreNotPickableAndBecomePickableWhenShown)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(1));
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);

    fixture.view_->setNodeVisible(BrepStudioFixture::nodePath(1u), false);
    BrepStudioFixture::click(*fixture.view_, 200.0, 200.0);
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Face), 0u)
      << "a hidden placement must not be pickable through the scene picker";
    EXPECT_TRUE(fixture.view_->selectedOccurrences().empty());

    fixture.view_->setNodeVisible(BrepStudioFixture::nodePath(1u), true);
    BrepStudioFixture::click(*fixture.view_, 200.0, 200.0);
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Face), 1u);
}

TEST(BrepStudioTest, ThePictureCarriesTheAxisGizmoViewCubeAndReadout)
{
    BrepStudioFixture fixture;
    ASSERT_NE(fixture.open(makeBoxScene(1)), nullptr);
    ASSERT_NE(fixture.view_, nullptr);
    const auto options = fixture.view_->renderControl()->viewerOptions();
    EXPECT_TRUE(options.recipe.gizmo_overlay) << "the bottom-left axis gizmo stays declared";
    EXPECT_TRUE(options.recipe.view_cube_overlay) << "the top-right ViewCube is declared too";
    EXPECT_TRUE(options.recipe.stats_overlay);
    EXPECT_TRUE(options.style.show_gizmo);
    EXPECT_TRUE(options.style.show_view_cube);
    EXPECT_TRUE(options.style.show_stats);
}

TEST(BrepStudioTest, TheViewBackgroundFollowsTheApplicationTheme)
{
    auto* app = dynamic_cast<vn::appfw::gui::GuiApplication*>(vn::appfw::Application::current());
    ASSERT_NE(app, nullptr);
    const vn::appfw::gui::Theme original = app->theme();
    struct RestoreTheme
    {
        vn::appfw::gui::GuiApplication* app;
        vn::appfw::gui::Theme           theme;
        ~RestoreTheme()
        {
            app->setTheme(theme);
        }
    } restore{ app, original };

    const auto window_background = [] {
        const QColor colour = QGuiApplication::palette().color(QPalette::Window);
        return vn::Color(static_cast<std::uint8_t>(colour.red()), static_cast<std::uint8_t>(colour.green()),
                         static_cast<std::uint8_t>(colour.blue()), static_cast<std::uint8_t>(colour.alpha()))
          .toLinear();
    };

    app->setTheme(vn::appfw::gui::Theme::Light);
    {
        BrepStudioFixture fixture;
        ASSERT_NE(fixture.open(makeBoxScene(1)), nullptr);
        ASSERT_NE(fixture.scene_view_, nullptr);
        const auto chain = fixture.scene_view_->chain();
        ASSERT_NE(chain, nullptr);
        const vn::Colorf expected = window_background();
        EXPECT_EQ(chain->style().background, expected) << "opening a model in the light theme uses the window background";
        const auto main = chain->passByRole(vn::String(vn::graphics::BuiltinPipeline::kMainRole));
        ASSERT_NE(main, nullptr);
        EXPECT_EQ(main->clearColor(0), expected) << "the pass that clears the picture carries the theme background";

        app->setTheme(vn::appfw::gui::Theme::Dark);
        EXPECT_EQ(chain->style().background, window_background()) << "a live theme switch updates the same chain";
        EXPECT_EQ(main->clearColor(0), window_background());
        app->setTheme(vn::appfw::gui::Theme::Light);
    }

    app->setTheme(vn::appfw::gui::Theme::Dark);
    {
        BrepStudioFixture fixture;
        ASSERT_NE(fixture.open(makeBoxScene(1)), nullptr);
        ASSERT_NE(fixture.scene_view_, nullptr);
        const auto chain = fixture.scene_view_->chain();
        ASSERT_NE(chain, nullptr);
        EXPECT_EQ(chain->style().background, window_background()) << "the dark theme keeps the dark window background";
    }
}

TEST(BrepStudioTest, EdgeSelectionUsesTheTransparentLineSceneAndChordsSwitchDomains)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(1));
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);

    fixture.view_->setActiveDomain(SelectionDomain::Edge);
    BrepStudioFixture::click(*fixture.view_, 117.0, 200.0);
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Edge), 1u)
      << "edge picking uses the generic line query on the edge scene";
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Face), 0u);

    const auto edge_scene = fixture.view_->renderControl()->viewerOptions().recipe.transparent;
    ASSERT_NE(edge_scene, nullptr);
    EXPECT_EQ(BrepStudioFixture::geometryCount(*edge_scene), 2u);
    EXPECT_EQ(BrepStudioFixture::warmGeometries(*edge_scene), 1);

    BrepStudioFixture::selectAll(*fixture.view_);
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Edge), document->edgeCount());
    EXPECT_EQ(BrepStudioFixture::geometryCount(*edge_scene), 1u);

    BrepStudioFixture::pressKey(*fixture.view_, vn::windowing::KeyCode::D2);
    EXPECT_EQ(fixture.view_->activeDomain(), SelectionDomain::Face);
    BrepStudioFixture::pressKey(*fixture.view_, vn::windowing::KeyCode::D1);
    EXPECT_EQ(fixture.view_->activeDomain(), SelectionDomain::Occurrence);
    EXPECT_TRUE(fixture.view_->selection().elementsEmpty());

    BrepStudioFixture::pressKey(*fixture.view_, vn::windowing::KeyCode::D3);
    EXPECT_EQ(fixture.view_->activeDomain(), SelectionDomain::Edge);
    fixture.view_->clearSelection();
    EXPECT_EQ(fixture.view_->activeDomain(), SelectionDomain::Edge) << "clearSelection keeps the active selection domain";
}

TEST(BrepStudioTest, DisplayModeGatesRenderedKindPickingAndSelection)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(1));
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);
    EXPECT_EQ(fixture.view_->displayMode(), BrepDisplayMode::EdgeAndFace);

    const auto main_scene = fixture.scene_view_->scene();
    ASSERT_NE(main_scene, nullptr);
    ASSERT_NE(main_scene->root(), nullptr);
    const auto edge_scene = fixture.view_->renderControl()->viewerOptions().recipe.transparent;
    ASSERT_NE(edge_scene, nullptr);
    ASSERT_NE(edge_scene->root(), nullptr);
    EXPECT_TRUE(main_scene->root()->isVisible());
    EXPECT_TRUE(edge_scene->root()->isVisible());

    std::vector<BrepDisplayMode> changes;
    auto connection = fixture.view_->displayModeChanged.connect(
      [&changes](BrepRenderView& view) { changes.push_back(view.displayMode()); });

    BrepStudioFixture::click(*fixture.view_, 200.0, 200.0);
    ASSERT_EQ(fixture.view_->selection().count(ElementKind::Face), 1u);

    fixture.view_->setDisplayMode(BrepDisplayMode::Edge);
    EXPECT_FALSE(main_scene->root()->isVisible()) << "Edge mode hides the face scene root";
    EXPECT_TRUE(edge_scene->root()->isVisible()) << "Edge mode keeps the edge scene root";
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Face), 0u)
      << "faces hidden by the display mode are pruned like hidden occurrences";
    ASSERT_EQ(changes.size(), 1u);
    EXPECT_EQ(changes.back(), BrepDisplayMode::Edge);
    EXPECT_FALSE(document->isDirty()) << "switching the display mode is temporary view state";
    BrepStudioFixture::click(*fixture.view_, 200.0, 200.0);
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Face), 0u) << "hidden faces are not pickable";

    fixture.view_->setActiveDomain(SelectionDomain::Edge);
    BrepStudioFixture::click(*fixture.view_, 117.0, 200.0);
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Edge), 1u) << "edges stay pickable in Edge mode";

    fixture.view_->setDisplayMode(BrepDisplayMode::Edge);
    EXPECT_EQ(changes.size(), 1u) << "setting the active mode again is a no-op";

    fixture.view_->setDisplayMode(BrepDisplayMode::Face);
    EXPECT_TRUE(main_scene->root()->isVisible()) << "Face mode shows the face scene root";
    EXPECT_FALSE(edge_scene->root()->isVisible()) << "Face mode hides the edge scene root";
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Edge), 0u)
      << "edges hidden by the display mode are pruned";
    ASSERT_EQ(changes.size(), 2u);
    EXPECT_EQ(changes.back(), BrepDisplayMode::Face);
    BrepStudioFixture::click(*fixture.view_, 117.0, 200.0);
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Edge), 0u) << "hidden edges are not pickable";

    fixture.view_->setActiveDomain(SelectionDomain::Face);
    BrepStudioFixture::click(*fixture.view_, 200.0, 200.0);
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Face), 1u);

    // A content edit rebuilds the scene and re-applies the view's display mode.
    const vn::sptr<const vn::brep::Body> body = document->assembly()->parts()[0]->bodies()[0];
    const vn::brep::ElementId removed = body->topology().element(vn::brep::ElementKind::Face, 0u);
    const kit::AssemblyEditResult edited = document->deleteFaces(
      vn::brep::PartId(1u), vn::brep::BodyId(1u), std::span<const vn::brep::ElementId>(&removed, 1u));
    ASSERT_TRUE(edited.ok) << edited.reason.as_std_str();
    EXPECT_EQ(fixture.view_->displayMode(), BrepDisplayMode::Face);
    const auto rebuilt_scene = fixture.scene_view_->scene();
    ASSERT_NE(rebuilt_scene, nullptr);
    ASSERT_NE(rebuilt_scene->root(), nullptr);
    const auto rebuilt_edges = fixture.view_->renderControl()->viewerOptions().recipe.transparent;
    ASSERT_NE(rebuilt_edges, nullptr);
    ASSERT_NE(rebuilt_edges->root(), nullptr);
    EXPECT_TRUE(rebuilt_scene->root()->isVisible());
    EXPECT_FALSE(rebuilt_edges->root()->isVisible());

    fixture.view_->setDisplayMode(BrepDisplayMode::EdgeAndFace);
    EXPECT_TRUE(rebuilt_scene->root()->isVisible());
    EXPECT_TRUE(rebuilt_edges->root()->isVisible());
    ASSERT_EQ(changes.size(), 3u);
    EXPECT_EQ(changes.back(), BrepDisplayMode::EdgeAndFace);
}

TEST(BrepStudioTest, OccurrenceAndBodyPickingUseTheVisibleEdgeSceneInEdgeMode)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(1));
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);
    fixture.view_->setDisplayMode(BrepDisplayMode::Edge);

    fixture.view_->setActiveDomain(SelectionDomain::Occurrence);
    BrepStudioFixture::click(*fixture.view_, 117.0, 200.0);
    EXPECT_EQ(fixture.view_->selectedOccurrences().size(), 1u)
      << "an edge hit in Edge mode selects the occurrence that owns the edge";
    EXPECT_EQ(fixture.view_->selectedOccurrences().front(), BrepStudioFixture::nodePath(1u));

    fixture.view_->clearSelection();
    fixture.view_->setActiveDomain(SelectionDomain::Body);
    BrepStudioFixture::click(*fixture.view_, 117.0, 200.0);
    EXPECT_EQ(fixture.view_->selection().bodyCount(), 1u)
      << "an edge hit in Edge mode also resolves a placed body";
    ASSERT_EQ(fixture.view_->selection().bodyCount(), 1u);
    EXPECT_EQ(fixture.view_->selection().selectedBodies().front().part, vn::brep::PartId(1u));
    EXPECT_EQ(fixture.view_->selection().selectedBodies().front().body, vn::brep::BodyId(1u));
}

TEST(BrepStudioTest, DisplayModePrunesOccurrenceWhenNoShownGeometryRemains)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(1, 4.0, false));
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);
    const vn::brep::OccurrencePath path = BrepStudioFixture::nodePath(1u);
    fixture.view_->setActiveDomain(SelectionDomain::Occurrence);
    fixture.view_->selectOccurrence(path, SelectionMode::Replace);
    ASSERT_EQ(fixture.view_->selectedOccurrences().size(), 1u);

    fixture.view_->setDisplayMode(BrepDisplayMode::Edge);
    EXPECT_FALSE(fixture.view_->isOccurrenceVisible(path))
      << "an edge-less projection shows no geometry in Edge mode";
    EXPECT_TRUE(fixture.view_->selectedOccurrences().empty())
      << "an occurrence with no visible placement is pruned like a hidden occurrence";
    fixture.view_->selectOccurrence(path, SelectionMode::Replace);
    EXPECT_TRUE(fixture.view_->selectedOccurrences().empty()) << "a fully hidden occurrence is not selectable";
    EXPECT_FALSE(fixture.view_->frameNode(path))
      << "hidden display-mode roots contribute no visible bounds to frame";

    fixture.view_->setDisplayMode(BrepDisplayMode::Face);
    EXPECT_TRUE(fixture.view_->isOccurrenceVisible(path));
    fixture.view_->selectOccurrence(path, SelectionMode::Replace);
    EXPECT_EQ(fixture.view_->selectedOccurrences().size(), 1u);
    EXPECT_TRUE(fixture.view_->frameNode(path));
}

TEST(BrepStudioTest, FaceOnlyDisplayModeDoesNotUnhideAHiddenRootNode)
{
    BoxScene scene = makeBoxScene(1, 4.0, false);
    if (scene.assembly == nullptr || scene.display == nullptr) {
        GTEST_SKIP() << "a face-only projection needs the backend";
    }
    BrepScene built;
    built.build(scene.assembly, scene.display, BrepDisplayMode::Face);
    ASSERT_TRUE(built.hasRoots());
    built.setNodeVisible(0u, false);
    EXPECT_FALSE(built.hasVisibleNode(0u));
    EXPECT_TRUE(built.visibleBounds(0u).isEmpty());
    built.setDisplayMode(BrepDisplayMode::EdgeAndFace);
    EXPECT_FALSE(built.hasVisibleNode(0u))
      << "switching display mode changes only the kind-root wrapper, never the hidden model root group";
    built.setDisplayMode(BrepDisplayMode::Face);
    EXPECT_FALSE(built.hasVisibleNode(0u));
    EXPECT_TRUE(built.visibleBounds(0u).isEmpty());
    built.setNodeVisible(0u, true);
    EXPECT_TRUE(built.hasVisibleNode(0u));
    EXPECT_FALSE(built.visibleBounds(0u).isEmpty());
}

TEST(BrepStudioTest, FrameSelectionUsesOnlyVisibleGeometry)
{
    BrepStudioFixture fixture;
    ASSERT_NE(fixture.open(makeBoxScene(2)), nullptr);
    ASSERT_NE(fixture.view_, nullptr);
    const auto camera = fixture.scene_view_->camera();
    ASSERT_NE(camera, nullptr);
    const vn::brep::OccurrencePath second = BrepStudioFixture::nodePath(2u);
    fixture.view_->setNodeVisible(second, false);

    ASSERT_TRUE(fixture.view_->frameNode(vn::brep::OccurrencePath{}))
      << "the root occurrence still has visible geometry";
    EXPECT_NEAR(camera->target().x, -2.0, 1e-6)
      << "framing excludes the hidden second occurrence's box instead of including the whole node bounding box";
    EXPECT_FALSE(fixture.view_->frameNode(second)) << "a fully hidden occurrence has no visible box to frame";
}

TEST(BrepStudioTest, OccurrenceVisibilityRequiresAVisiblePlacementInItsSubtree)
{
    BrepStudioFixture fixture;
    ASSERT_NE(fixture.open(makeBoxScene(2)), nullptr);
    ASSERT_NE(fixture.view_, nullptr);
    const vn::brep::OccurrencePath root_path;
    const vn::brep::OccurrencePath first  = BrepStudioFixture::nodePath(1u);
    const vn::brep::OccurrencePath second = BrepStudioFixture::nodePath(2u);

    fixture.view_->setActiveDomain(SelectionDomain::Occurrence);
    fixture.view_->selectOccurrence(root_path, SelectionMode::Replace);
    ASSERT_EQ(fixture.view_->selectedOccurrences().size(), 1u);

    fixture.view_->setNodeVisible(first, false);
    EXPECT_TRUE(fixture.view_->isOccurrenceVisible(root_path))
      << "the root occurrence still has another visible descendant placement";
    EXPECT_EQ(fixture.view_->selectedOccurrences().size(), 1u);

    fixture.view_->setNodeVisible(second, false);
    EXPECT_FALSE(fixture.view_->isOccurrenceVisible(root_path))
      << "hiding every descendant occurrence leaves no visible placement in the root subtree";
    EXPECT_TRUE(fixture.view_->selectedOccurrences().empty())
      << "an occurrence whose whole subtree is hidden is pruned like a directly hidden occurrence";
    fixture.view_->selectOccurrence(root_path, SelectionMode::Replace);
    EXPECT_TRUE(fixture.view_->selectedOccurrences().empty());

    fixture.view_->setNodeVisible(first, true);
    EXPECT_TRUE(fixture.view_->isOccurrenceVisible(root_path));
    fixture.view_->selectOccurrence(root_path, SelectionMode::Replace);
    EXPECT_EQ(fixture.view_->selectedOccurrences().size(), 1u);
}

TEST(BrepDisplayStatusPresenterTest, FollowsCurrentViewAndSyncsAcrossDocuments)
{
    BrepStudioFixture fixture;
    BrepDocument* first = fixture.open(makeBoxScene(1));
    ASSERT_NE(first, nullptr);
    BrepRenderView* first_view = fixture.view_;
    ASSERT_NE(first_view, nullptr);
    auto* bar = fixture.window_.statusBar();
    ASSERT_NE(bar, nullptr);

    auto presenter = std::make_unique<BrepDisplayStatusPresenter>(fixture.window_, &fixture.host_);
    auto* item = bar->findItem(vn::String(kBrepDisplayModeStatusItemId));
    ASSERT_NE(item, nullptr);
    EXPECT_EQ(item->title(), vn::appfw::translate("brepstudio", "Display mode"));
    EXPECT_EQ(item->role(), vn::appfw::gui::StatusBarItemRole::Document);
    EXPECT_EQ(item->side(), vn::appfw::gui::StatusBarSide::Right);
    EXPECT_EQ(item->provider(), vn::String(kBrepStudioStatusProvider));
    EXPECT_EQ(item->overflowPriority(), vn::appfw::gui::StatusBarItem::kOverflowPriorityAction);
    EXPECT_TRUE(bar->isItemVisible(item));

    auto* widget = item->content() != nullptr ? item->content()->impl<QWidget>() : nullptr;
    ASSERT_NE(widget, nullptr);
    auto* button = qobject_cast<QToolButton*>(widget);
    ASSERT_NE(button, nullptr);
    EXPECT_EQ(button->objectName(), QStringLiteral("displayModeButton"));
    EXPECT_TRUE(button->styleSheet().contains(QStringLiteral("::menu-indicator")));
    auto* menu = button->menu();
    ASSERT_NE(menu, nullptr);
    const auto text_of = [](const vn::String& text) {
        return QString::fromUtf8(reinterpret_cast<const char*>(text.data()), static_cast<int>(text.size()));
    };
    const auto action_for = [menu](const char8_t* id) -> QAction* {
        const QString wanted = QString::fromUtf8(reinterpret_cast<const char*>(id));
        for (QAction* action : menu->actions()) {
            if (action->data().toString() == wanted) {
                return action;
            }
        }
        return nullptr;
    };

    ASSERT_EQ(menu->actions().size(), 3);
    QAction* edge_action = action_for(u8"edge");
    QAction* face_action = action_for(u8"face");
    QAction* both_action = action_for(u8"edge_face");
    ASSERT_NE(edge_action, nullptr);
    ASSERT_NE(face_action, nullptr);
    ASSERT_NE(both_action, nullptr);
    EXPECT_EQ(edge_action->text(), text_of(vn::appfw::translate("brepstudio", "Edge")));
    EXPECT_EQ(face_action->text(), text_of(vn::appfw::translate("brepstudio", "TopoDS_Face")));
    EXPECT_EQ(both_action->text(), text_of(vn::appfw::translate("brepstudio", "Edge + Face")));
    EXPECT_FALSE(edge_action->icon().isNull());
    EXPECT_FALSE(face_action->icon().isNull());
    EXPECT_FALSE(both_action->icon().isNull());
    EXPECT_TRUE(both_action->isChecked()) << "a new view starts in the default Edge + Face mode";
    EXPECT_TRUE(button->toolTip().contains(text_of(vn::appfw::translate("brepstudio", "Edge + Face"))));

    // An external view change reaches the button/menu through the view's event.
    first_view->setDisplayMode(BrepDisplayMode::Edge);
    EXPECT_TRUE(edge_action->isChecked());
    EXPECT_FALSE(both_action->isChecked());

    // A user pick through the popup calls the view and mirrors the resulting state.
    face_action->trigger();
    EXPECT_EQ(first_view->displayMode(), BrepDisplayMode::Face);
    EXPECT_TRUE(face_action->isChecked());
    EXPECT_FALSE(first->isDirty()) << "the display-mode action changes view state only";

    // A second document opens in its own default mode and the status item follows the current view switch.
    BoxScene second_scene = makeBoxScene(1);
    brepstudio::kit::BrepDocumentPayload payload;
    payload.display_name         = vn::String::fromUtf8("second box scene");
    payload.assembly             = std::move(second_scene.assembly);
    payload.display              = std::move(second_scene.display);
    payload.tessellation_options = brepDisplayOptions();
    BrepDocument* second = dynamic_cast<BrepDocument*>(fixture.documents_.open(&payload));
    ASSERT_NE(second, nullptr);
    ASSERT_TRUE(fixture.documents_.setCurrent(second));
    auto* second_view = dynamic_cast<BrepRenderView*>(fixture.host_.currentView());
    ASSERT_NE(second_view, nullptr);
    ASSERT_NE(second_view, first_view);
    EXPECT_EQ(second_view->displayMode(), BrepDisplayMode::EdgeAndFace);
    EXPECT_TRUE(bar->isItemVisible(item));
    ASSERT_EQ(menu->actions().size(), 3);
    ASSERT_NE(action_for(u8"edge_face"), nullptr);
    EXPECT_TRUE(action_for(u8"edge_face")->isChecked());
    EXPECT_FALSE(action_for(u8"face")->isChecked());

    second_view->setDisplayMode(BrepDisplayMode::Edge);
    EXPECT_TRUE(action_for(u8"edge")->isChecked());

    // Switching back preserves and mirrors each open view's own mode.
    ASSERT_TRUE(fixture.documents_.setCurrent(first));
    ASSERT_EQ(menu->actions().size(), 3);
    ASSERT_NE(action_for(u8"face"), nullptr);
    EXPECT_TRUE(action_for(u8"face")->isChecked());
    EXPECT_FALSE(action_for(u8"edge")->isChecked());
    action_for(u8"edge_face")->trigger();
    EXPECT_EQ(first_view->displayMode(), BrepDisplayMode::EdgeAndFace);

    // No current document hides the registered item and clears the menu; returning restores it.
    ASSERT_TRUE(fixture.documents_.setCurrent(nullptr));
    EXPECT_FALSE(bar->isItemVisible(item));
    EXPECT_EQ(menu->actions().size(), 0);
    ASSERT_TRUE(fixture.documents_.setCurrent(first));
    EXPECT_TRUE(bar->isItemVisible(item));
    ASSERT_EQ(menu->actions().size(), 3);
    ASSERT_NE(action_for(u8"edge_face"), nullptr);
    EXPECT_TRUE(action_for(u8"edge_face")->isChecked());

    // A non-B-rep current document hides the action too, and returning to a B-rep document restores it.
    vn::appfw::DocumentTypeRegistration plain_type;
    plain_type.type_id = u8"plain";
    plain_type.create  = [](const vn::appfw::CommandArguments&) -> std::unique_ptr<vn::appfw::Document> {
        return std::make_unique<PlainDocument>();
    };
    ASSERT_TRUE(fixture.documents_.registerType(plain_type));
    ASSERT_TRUE(fixture.views_.registerView(
      u8"plain", [](vn::appfw::Document& document) -> std::unique_ptr<vn::appfw::gui::DocumentView> {
          return std::make_unique<PlainView>(document);
      }));
    auto* plain = fixture.documents_.create(vn::String(u8"plain"));
    ASSERT_NE(plain, nullptr);
    ASSERT_TRUE(fixture.documents_.setCurrent(plain));
    EXPECT_FALSE(bar->isItemVisible(item));
    EXPECT_EQ(menu->actions().size(), 0);
    ASSERT_TRUE(fixture.documents_.setCurrent(first));
    EXPECT_TRUE(bar->isItemVisible(item));
    ASSERT_EQ(menu->actions().size(), 3);

    // The plugin unload path withdraws the item by provider before releasing the presenter.
    EXPECT_EQ(bar->removeItems(vn::String(kBrepStudioStatusProvider)), 1);
    EXPECT_EQ(bar->findItem(vn::String(kBrepDisplayModeStatusItemId)), nullptr);
    presenter.reset();
    EXPECT_EQ(bar->numItems(), 0);
}

TEST(BrepDisplayStatusPresenterTest, OutlivesItsWindowAfterExternalRemoval)
{
    std::unique_ptr<BrepDisplayStatusPresenter> presenter;
    {
        auto window = std::make_unique<vn::appfw::gui::MainWindow>();
        presenter   = std::make_unique<BrepDisplayStatusPresenter>(*window, nullptr);
        ASSERT_NE(window->statusBar(), nullptr);
        EXPECT_EQ(window->statusBar()->removeItems(vn::String(kBrepStudioStatusProvider)), 1);
    }
    presenter.reset();
}

TEST(BrepDisplayStatusPresenterTest, PlacesItsActionAfterTheSelectionModeAction)
{
    BrepStudioFixture fixture;
    auto* bar = fixture.window_.statusBar();
    ASSERT_NE(bar, nullptr);

    vn::appfw::gui::Control anchor_content(new QLabel(QStringLiteral("selection mode")));
    auto anchor = std::make_unique<vn::appfw::gui::StatusBarItem>();
    anchor->setId(u8"app_shell.statusbar.selection_mode");
    anchor->setTitle(vn::appfw::translate("app_shell", "Selection mode"));
    anchor->setRole(vn::appfw::gui::StatusBarItemRole::Document);
    anchor->setSide(vn::appfw::gui::StatusBarSide::Right);
    anchor->setProvider(u8"app_shell");
    anchor->setOverflowPriority(vn::appfw::gui::StatusBarItem::kOverflowPriorityAction);
    ASSERT_TRUE(anchor->setContent(&anchor_content));
    ASSERT_EQ(bar->addItem(anchor.get(), vn::appfw::gui::StatusBarPlacement::append()).status,
              vn::appfw::gui::StatusBarPlaceStatus::Placed);

    auto presenter = std::make_unique<BrepDisplayStatusPresenter>(fixture.window_, &fixture.host_);
    auto* item = bar->findItem(vn::String(kBrepDisplayModeStatusItemId));
    ASSERT_NE(item, nullptr);

    int anchor_index = -1;
    int item_index   = -1;
    for (int index = 0; index < bar->numItems(); ++index) {
        if (bar->itemAt(index) == anchor.get()) {
            anchor_index = index;
        }
        if (bar->itemAt(index) == item) {
            item_index = index;
        }
    }
    EXPECT_GE(anchor_index, 0);
    EXPECT_EQ(item_index, anchor_index + 1) << "the display-mode action sits directly after the selection-mode action";

    EXPECT_EQ(bar->removeItems(vn::String(kBrepStudioStatusProvider)), 1);
    EXPECT_TRUE(bar->removeItem(anchor.get()));
    presenter.reset();
    EXPECT_EQ(bar->numItems(), 0);
}

TEST(BrepStudioTest, DisplayMapStoresOwnerPerPlacementAndStableElementPerRange)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(1));
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);

    const BrepDisplayMap& map = fixture.view_->displayMap();
    ASSERT_FALSE(map.empty());
    std::size_t face_ranges = 0u;
    std::size_t edge_ranges = 0u;
    for (std::uint32_t placement = 0u; placement < map.placements().size(); ++placement) {
        const BrepDisplayPlacement& row = map.placements()[placement];
        ASSERT_TRUE(row.owner.part.isValid());
        ASSERT_TRUE(row.owner.body.isValid());
        EXPECT_EQ(row.owner.occurrence, BrepStudioFixture::nodePath(1u));
        EXPECT_EQ(row.owner.part, vn::brep::PartId(1u));
        EXPECT_EQ(row.owner.body, vn::brep::BodyId(1u));
        const std::span<const BrepDisplayRange> ranges = map.placementRanges(placement);
        ASSERT_FALSE(ranges.empty());
        for (std::uint32_t range = 0u; range < ranges.size(); ++range) {
            EXPECT_TRUE(ranges[range].element.isValid());
            const std::optional<ElementAddress> address = map.addressAt(placement, range);
            ASSERT_TRUE(address.has_value());
            EXPECT_EQ(address->owner, row.owner);
            EXPECT_EQ(address->kind, row.kind);
            EXPECT_EQ(address->element, ranges[range].element);
            const std::vector<std::uint32_t> placements = map.placementsOf(*address);
            EXPECT_NE(std::find(placements.begin(), placements.end(), placement), placements.end());
            EXPECT_TRUE(map.anyPlacement(*address, [](std::uint32_t) { return true; }));
        }
        if (row.kind == ElementKind::Face) {
            face_ranges += ranges.size();
        }
        else if (row.kind == ElementKind::Edge) {
            edge_ranges += ranges.size();
        }
    }
    EXPECT_EQ(face_ranges, 6u);
    EXPECT_EQ(edge_ranges, 12u);
}

TEST(BrepStudioTest, DisplayMapSharesOneRangeTablePerBodyEntryAcrossOccurrences)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(2));
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);

    const BrepDisplayMap& map = fixture.view_->displayMap();
    std::map<std::pair<std::uint32_t, ElementKind>, const BrepDisplayRange*> first_range;
    std::size_t shared_entries = 0u;
    for (std::uint32_t placement = 0u; placement < map.placements().size(); ++placement) {
        const BrepDisplayPlacement& row = map.placements()[placement];
        const std::span<const BrepDisplayRange> ranges = map.placementRanges(placement);
        ASSERT_FALSE(ranges.empty());
        const auto key = std::make_pair(row.entry, row.kind);
        const auto found = first_range.find(key);
        if (found == first_range.end()) {
            first_range.emplace(key, ranges.data());
        }
        else {
            EXPECT_EQ(found->second, ranges.data())
              << "the same body entry's ranges are one shared table, not copied per occurrence";
            ++shared_entries;
        }
    }
    EXPECT_GT(shared_entries, 0u);

    // Address lookup still returns both occurrence-specific placements and their owners.
    const std::uint32_t face_placement = 0u;
    const BrepDisplayPlacement& face_row = map.placements()[face_placement];
    const std::span<const BrepDisplayRange> ranges = map.placementRanges(face_placement);
    ASSERT_FALSE(ranges.empty());
    const std::optional<ElementAddress> address = map.addressAt(face_placement, 0u);
    ASSERT_TRUE(address.has_value());
    const std::vector<std::uint32_t> same_address = map.placementsOf(*address);
    EXPECT_EQ(same_address, std::vector<std::uint32_t>{ face_placement })
      << "an occurrence-qualified address names only that occurrence's placement";
    EXPECT_EQ(address->owner, face_row.owner);
    EXPECT_NE(face_row.owner.occurrence, vn::brep::OccurrencePath{});
    const vn::brep::ElementId one[] = { address->element };
    std::vector<std::uint32_t> bulk_placements;
    map.forEachElementPlacements(face_row.owner, ElementKind::Face, one,
                                 [&](const std::uint32_t placement, const BrepDisplayRange& range) {
                                     bulk_placements.push_back(placement);
                                     EXPECT_EQ(range.element, address->element);
                                 });
    EXPECT_EQ(bulk_placements, same_address) << "the bulk lookup visits the same placement through the node-entry index";
}

TEST(BrepStudioTest, HighlightPlanMarksACompleteOwnerAllWithoutTouchingOtherOccurrences)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(2));
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);

    const BrepDisplayMap& map = fixture.view_->displayMap();
    BrepSelection          selection;
    std::vector<std::uint32_t> first_face_placements;
    for (std::uint32_t placement = 0u; placement < map.placements().size(); ++placement) {
        const BrepDisplayPlacement& row = map.placements()[placement];
        if (row.kind != ElementKind::Face) {
            continue;
        }
        if (row.owner.occurrence == BrepStudioFixture::nodePath(1u)) {
            first_face_placements.push_back(placement);
            for (std::uint32_t range = 0u; range < map.placementRanges(placement).size(); ++range) {
                const std::optional<ElementAddress> address = map.addressAt(placement, range);
                ASSERT_TRUE(address.has_value());
                selection.selectElement(*address, SelectionMode::Add);
            }
        }
    }
    ASSERT_FALSE(first_face_placements.empty());
    ASSERT_EQ(selection.count(ElementKind::Face), 6u);
    EXPECT_EQ(map.displayedElementCount(PlacedBody{ BrepStudioFixture::nodePath(1u), vn::brep::PartId(1u),
                                                   vn::brep::BodyId(1u) },
                                         ElementKind::Face),
              6u);

    const std::vector<PlacementHighlight> plan =
      planBrepPlacementHighlights(selection, map, [](std::uint32_t) { return true; });
    std::map<std::uint32_t, HighlightState> states;
    for (const PlacementHighlight& highlight : plan) {
        states.emplace(highlight.placement, highlight.state);
    }
    for (const std::uint32_t placement : first_face_placements) {
        const auto found = states.find(placement);
        ASSERT_NE(found, states.end());
        EXPECT_EQ(found->second, HighlightState::All);
    }
    for (const PlacementHighlight& highlight : plan) {
        if (std::find(first_face_placements.begin(), first_face_placements.end(), highlight.placement) ==
            first_face_placements.end()) {
            EXPECT_NE(map.placements()[highlight.placement].owner.occurrence,
                      BrepStudioFixture::nodePath(1u))
              << "only the selected occurrence is highlighted";
        }
    }
}

TEST(BrepStudioTest, PartialHighlightPlanVisitsSharedOccurrencePlacementsThroughTheBulkLookup)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(2));
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);

    const BrepDisplayMap& map = fixture.view_->displayMap();
    BrepSelection          selection;
    std::vector<vn::brep::OccurrencePath> selected_occurrences;
    std::vector<std::uint32_t>            selected_placements;
    for (std::uint32_t placement = 0u; placement < map.placements().size(); ++placement) {
        const BrepDisplayPlacement& row = map.placements()[placement];
        if (row.kind != ElementKind::Face || map.placementRanges(placement).empty()) {
            continue;
        }
        if (std::find(selected_occurrences.begin(), selected_occurrences.end(), row.owner.occurrence) !=
            selected_occurrences.end()) {
            continue;
        }
        const std::optional<ElementAddress> address = map.addressAt(placement, 0u);
        ASSERT_TRUE(address.has_value());
        selection.selectElement(*address, selected_placements.empty() ? SelectionMode::Replace : SelectionMode::Add);
        selected_occurrences.push_back(row.owner.occurrence);
        selected_placements.push_back(placement);
    }
    ASSERT_GE(selected_placements.size(), 2u) << "the fixture has two occurrences of the shared box";
    ASSERT_EQ(selection.activeDomain(), SelectionDomain::Face);

    const std::vector<PlacementHighlight> plan =
      planBrepPlacementHighlights(selection, map, [](std::uint32_t) { return true; });
    for (const std::uint32_t placement : selected_placements) {
        const auto found = std::find_if(plan.begin(), plan.end(), [placement](const PlacementHighlight& highlight) {
            return highlight.placement == placement;
        });
        ASSERT_NE(found, plan.end()) << "each selected occurrence keeps its own placement highlight";
        EXPECT_EQ(found->state, HighlightState::Partial)
          << "one face of the shared body is partial, not the whole owner";
        ASSERT_EQ(found->spans.size(), 1u);
        EXPECT_EQ(found->spans[0].first_ordinal, map.placementRanges(placement)[0].first_ordinal);
        EXPECT_EQ(found->spans[0].count, map.placementRanges(placement)[0].count);
    }
}

TEST(BrepStudioTest, HighlightPlanSamplesPlacementVisibilityOncePerPlacement)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(1));
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);

    const BrepDisplayMap& map = fixture.view_->displayMap();
    std::uint32_t         placement = map.placements().size();
    for (std::uint32_t index = 0u; index < map.placements().size(); ++index) {
        if (map.placements()[index].kind == ElementKind::Face && map.placementRanges(index).size() >= 2u) {
            placement = index;
            break;
        }
    }
    ASSERT_LT(placement, map.placements().size());
    BrepSelection selection;
    for (std::uint32_t range = 0u; range < 2u; ++range) {
        const std::optional<ElementAddress> address = map.addressAt(placement, range);
        ASSERT_TRUE(address.has_value());
        selection.selectElement(*address, range == 0u ? SelectionMode::Replace : SelectionMode::Add);
    }

    std::map<std::uint32_t, std::size_t> visibility_calls;
    const std::vector<PlacementHighlight> plan = planBrepPlacementHighlights(
      selection, map, [&](const std::uint32_t candidate) {
          ++visibility_calls[candidate];
          return true;
      });
    ASSERT_EQ(plan.size(), 1u);
    EXPECT_EQ(plan[0].placement, placement);
    EXPECT_EQ(plan[0].state, HighlightState::Partial);
    EXPECT_EQ(visibility_calls[placement], 1u)
      << "two elements on one placement ask the view's visibility walk once";
}

TEST(BrepStudioTest, PruneHiddenKeepsElementsWithAVisiblePlacementThroughTheBulkLookup)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(2));
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);

    const BrepDisplayMap&          map          = fixture.view_->displayMap();
    const vn::brep::OccurrencePath hidden_path  = BrepStudioFixture::nodePath(1u);
    const vn::brep::OccurrencePath visible_path = BrepStudioFixture::nodePath(2u);
    BrepSelection                  selection;
    for (std::uint32_t placement = 0u; placement < map.placements().size(); ++placement) {
        const BrepDisplayPlacement& row = map.placements()[placement];
        if (row.kind != ElementKind::Face ||
            (row.owner.occurrence != hidden_path && row.owner.occurrence != visible_path)) {
            continue;
        }
        for (std::uint32_t range = 0u; range < map.placementRanges(placement).size(); ++range) {
            const std::optional<ElementAddress> address = map.addressAt(placement, range);
            ASSERT_TRUE(address.has_value());
            selection.selectElement(*address, SelectionMode::Add);
        }
    }
    ASSERT_EQ(selection.count(ElementKind::Face), 12u);

    std::map<std::uint32_t, std::size_t> visibility_calls;
    const SelectionChange pruned = selection.pruneHidden(
      map,
      [&](const std::uint32_t placement) {
          ++visibility_calls[placement];
          return map.placements()[placement].owner.occurrence != hidden_path;
      },
      [](const vn::brep::OccurrencePath&) { return true; });
    EXPECT_TRUE(elementSelectionChanged(pruned));
    EXPECT_EQ(visibility_calls.size(), 2u) << "only the selected face placements are queried, not every edge placement";
    for (const auto& [placement, calls] : visibility_calls) {
        EXPECT_EQ(map.placements()[placement].kind, ElementKind::Face);
        EXPECT_EQ(calls, 1u) << "each affected placement's visibility is sampled once";
    }
    EXPECT_FALSE(occurrenceSelectionChanged(pruned));
    EXPECT_FALSE(bodySelectionChanged(pruned));
    EXPECT_EQ(selection.count(ElementKind::Face), 6u);
    const std::vector<ElementAddress> remaining = selection.selectedElements(ElementKind::Face);
    ASSERT_EQ(remaining.size(), 6u);
    for (const ElementAddress& address : remaining) {
        EXPECT_EQ(address.owner.occurrence, visible_path);
    }

    const SelectionChange removed = selection.pruneHidden(
      map, [](const std::uint32_t) { return false; }, [](const vn::brep::OccurrencePath&) { return false; });
    EXPECT_TRUE(elementSelectionChanged(removed));
    EXPECT_EQ(selection.count(ElementKind::Face), 0u);
    EXPECT_TRUE(selection.elementsEmpty());
}

TEST(BrepStudioTest, SelectionModesAndModifiersApplyReplaceAddToggleRemove)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(1));
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);
    ASSERT_EQ(fixture.view_->activeDomain(), SelectionDomain::Face);

    BrepStudioFixture::click(*fixture.view_, 200.0, 200.0);
    ASSERT_EQ(fixture.view_->selection().count(ElementKind::Face), 1u);

    BrepStudioFixture::click(*fixture.view_, 200.0, 200.0, vn::windowing::ModifierKey::Control);
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Face), 0u) << "Ctrl+click toggles the hit face off";

    BrepStudioFixture::click(*fixture.view_, 200.0, 200.0, vn::windowing::ModifierKey::Shift);
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Face), 1u) << "Shift+click adds the hit face";

    BrepStudioFixture::click(*fixture.view_, 200.0, 200.0, vn::windowing::ModifierKey::Shift);
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Face), 1u)
      << "Shift+click adding an already selected face is idempotent";

    BrepStudioFixture::click(*fixture.view_, 200.0, 200.0,
                             vn::windowing::ModifierKey::Control | vn::windowing::ModifierKey::Shift);
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Face), 0u)
      << "Ctrl+Shift+click removes the hit face";

    BrepStudioFixture::click(*fixture.view_, 200.0, 200.0);
    ASSERT_EQ(fixture.view_->selection().count(ElementKind::Face), 1u);
    BrepStudioFixture::click(*fixture.view_, 5.0, 5.0);
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Face), 0u)
      << "a plain click on empty space clears the active element domain";

    BrepStudioFixture::click(*fixture.view_, 200.0, 200.0);
    ASSERT_EQ(fixture.view_->selection().count(ElementKind::Face), 1u);
    BrepStudioFixture::click(*fixture.view_, 5.0, 5.0, vn::windowing::ModifierKey::Control);
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Face), 1u)
      << "a modified click on empty space is a no-op";

    BrepStudioFixture::pressKey(*fixture.view_, vn::windowing::KeyCode::Escape);
    EXPECT_TRUE(fixture.view_->selection().empty());
    EXPECT_EQ(fixture.view_->activeDomain(), SelectionDomain::Face)
      << "Escape clears selection and keeps the active selection domain";
}

TEST(BrepStudioTest, MultipleOccurrencesSelectIndependentlyAndPanelReflectsTheSet)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(2));
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);
    EXPECT_EQ(document->partCount(), 2u);

    BrepStructurePanel panel;
    panel.follow(fixture.documents_, fixture.window_);
    ASSERT_EQ(panel.rowCount(), 5);

    const vn::brep::OccurrencePath first  = BrepStudioFixture::nodePath(1u);
    const vn::brep::OccurrencePath second = BrepStudioFixture::nodePath(2u);
    fixture.view_->setActiveDomain(SelectionDomain::Occurrence);
    fixture.view_->selectOccurrence(second, SelectionMode::Replace);
    fixture.view_->selectOccurrence(first, SelectionMode::Add);
    ASSERT_EQ(fixture.view_->selectedOccurrences().size(), 2u);
    EXPECT_EQ(fixture.view_->selectedOccurrences()[0], first);
    EXPECT_EQ(fixture.view_->selectedOccurrences()[1], second);
    EXPECT_TRUE(panel.rowSelected(1));
    EXPECT_FALSE(panel.rowSelected(2)) << "body rows are not independent occurrence selections";
    EXPECT_TRUE(panel.rowSelected(3));
    EXPECT_TRUE(summaryText(*fixture.view_).contains(QStringLiteral("2 parts")))
      << summaryText(*fixture.view_).toStdString();
    EXPECT_TRUE(fixture.view_->frameOccurrences(fixture.view_->selectedOccurrences()));

    fixture.view_->setNodeVisible(first, false);
    ASSERT_EQ(fixture.view_->selectedOccurrences().size(), 1u);
    EXPECT_EQ(fixture.view_->selectedOccurrences().front(), second)
      << "hiding an occurrence prunes its occurrence selection";
    EXPECT_FALSE(panel.rowSelected(1));
    EXPECT_TRUE(panel.rowSelected(3));
    EXPECT_EQ(summaryText(*fixture.view_), QStringLiteral("second"));

    fixture.view_->setNodeVisible(first, true);
    panel.clickRow(1);
    ASSERT_EQ(fixture.view_->selectedOccurrences().size(), 1u);
    EXPECT_EQ(fixture.view_->selectedOccurrences().front(), first)
      << "a plain tree click replaces the occurrence selection";
    EXPECT_TRUE(panel.rowSelected(1));
    EXPECT_FALSE(panel.rowSelected(3));

    panel.clickRow(3, Qt::ShiftModifier);
    ASSERT_EQ(fixture.view_->selectedOccurrences().size(), 2u)
      << "Shift+click in the structure tree adds the occurrence range";
    EXPECT_TRUE(panel.rowSelected(1));
    EXPECT_TRUE(panel.rowSelected(3));
    panel.clickRow(3, Qt::ControlModifier | Qt::ShiftModifier);
    EXPECT_TRUE(fixture.view_->selectedOccurrences().empty())
      << "Ctrl+Shift+click in the structure tree removes the occurrence range";
    EXPECT_FALSE(panel.rowSelected(1));
    EXPECT_FALSE(panel.rowSelected(3));

    BrepStudioFixture::selectAll(*fixture.view_);
    ASSERT_EQ(fixture.view_->selectedOccurrences().size(), 2u)
      << "Ctrl+A in Occurrence domain selects every visible part instance";
    EXPECT_TRUE(summaryText(*fixture.view_).contains(QStringLiteral("2 parts")))
      << summaryText(*fixture.view_).toStdString();
    EXPECT_EQ(BrepStudioFixture::warmGeometries(*fixture.scene_view_->scene()), 2)
      << "every selected occurrence highlights its projected leaves";

    panel.toggleRow(0, false);
    EXPECT_TRUE(fixture.view_->selectedOccurrences().empty())
      << "hiding an ancestor occurrence prunes selected descendants";
    EXPECT_FALSE(panel.rowSelected(1));
    EXPECT_FALSE(panel.rowSelected(3));
}

TEST(BrepStudioTest, StructurePanelTypeColumnFitsItsContent)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(2));
    ASSERT_NE(document, nullptr);

    BrepStructurePanel panel;
    panel.follow(fixture.documents_, fixture.window_);
    ASSERT_EQ(panel.rowCount(), 5);

    QTreeWidget* tree = panel.impl<QWidget>()->findChild<QTreeWidget*>();
    ASSERT_NE(tree, nullptr);
    QHeaderView* header = tree->header();
    ASSERT_NE(header, nullptr);
    EXPECT_FALSE(header->stretchLastSection())
      << "the Type column must fit its short values, not absorb half the panel";
    EXPECT_EQ(header->sectionResizeMode(0), QHeaderView::Stretch);
    EXPECT_EQ(header->sectionResizeMode(1), QHeaderView::ResizeToContents);

    panel.impl<QWidget>()->resize(280, 320);
    panel.impl<QWidget>()->show();
    QCoreApplication::processEvents();
    EXPECT_GT(tree->columnWidth(0), tree->columnWidth(1))
      << "the name column takes the remaining width; the Type column stays compact";
}

TEST(BrepStudioTest, StructurePanelSelectionSyncDoesNotResizeOrExpandItsDockPane)
{
    BrepStudioFixture fixture;
    fixture.window_.show();
    QCoreApplication::processEvents();
    BrepDocument* document = fixture.open(makeBoxScene(2));
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);

    auto* panel = new BrepStructurePanel();
    auto* dock = fixture.window_.dockPanelManager()->createPanel(
      u8"brepstudio.dock.test.structure", u8"Structure", panel, vn::appfw::gui::DockAreas::Left);
    ASSERT_NE(dock, nullptr);
    panel->follow(fixture.documents_, fixture.window_);
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
    ASSERT_EQ(panel->rowCount(), 5);

    QWidget* pane = dock->impl<QWidget>();
    ASSERT_NE(pane, nullptr);
    QTreeWidget* tree = panel->impl<QWidget>()->findChild<QTreeWidget*>();
    ASSERT_NE(tree, nullptr);
    const int initial_width = pane->width();
    const int initial_hint  = pane->sizeHint().width();
    ASSERT_EQ(tree->topLevelItemCount(), 1);
    ASSERT_FALSE(tree->topLevelItem(0)->isExpanded());

    // View selection changes mirror into row selection; that must not expand the tree, widen the pane or change its
    // preferred width.
    fixture.view_->setActiveDomain(SelectionDomain::Occurrence);
    fixture.view_->selectOccurrence(BrepStudioFixture::nodePath(2u), SelectionMode::Replace);
    QCoreApplication::processEvents();
    EXPECT_FALSE(tree->topLevelItem(0)->isExpanded())
      << "mirroring selection must not expand the tree behind the user's back";
    EXPECT_EQ(pane->width(), initial_width);
    EXPECT_EQ(pane->sizeHint().width(), initial_hint);

    // An expanded tree with a long body name and a body selection keeps the same dock extent.
    tree->expandAll();
    QTreeWidgetItem* body = tree->topLevelItem(0)->child(0)->child(0);
    ASSERT_NE(body, nullptr);
    body->setText(0, QStringLiteral("a very long body name that would widen a content-driven structure panel"));
    panel->clickRow(2);
    QCoreApplication::processEvents();
    EXPECT_EQ(pane->width(), initial_width);
    EXPECT_EQ(pane->sizeHint().width(), initial_hint);
}

TEST(BrepStudioTest, StructurePanelRebindsItsViewMirrorOnHostAnnouncements)
{
    BrepStudioFixture fixture;
    BrepStructurePanel panel;
    panel.follow(fixture.documents_, fixture.window_);
    ASSERT_EQ(panel.rowCount(), 0);

    BrepDocument* document = fixture.open(makeBoxScene(2));
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);
    ASSERT_EQ(panel.rowCount(), 5);
    EXPECT_TRUE(panel.rowChecked(1));

    fixture.view_->setNodeVisible(BrepStudioFixture::nodePath(1u), false);
    EXPECT_TRUE(panel.rowChecked(1)) << "the panel re-reads visibility on a host view announcement, not by polling";
    vn::appfw::gui::CurrentViewEventArgs announcement(fixture.view_);
    fixture.host_.currentViewChanged.trigger(fixture.host_, announcement);
    EXPECT_FALSE(panel.rowChecked(1));

    fixture.view_->setActiveDomain(SelectionDomain::Occurrence);
    fixture.view_->selectOccurrence(BrepStudioFixture::nodePath(2u), SelectionMode::Replace);
    EXPECT_TRUE(panel.rowSelected(3)) << "the rebound selection connection mirrors later view selection changes";
}

TEST(BrepStudioTest, SharedSubassemblyOccurrencesKeepDistinctSelectionAndVisibilityPaths)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeSharedSubassemblyScene());
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);
    EXPECT_EQ(document->partCount(), 2u) << "two expanded part occurrences through one shared subassembly definition";
    EXPECT_EQ(document->bodyCount(), 2u) << "both placements count the shared body definition";
    EXPECT_EQ(document->faceCount(), 12u);

    const vn::rptr<const vn::brep::Part> part = document->assembly()->part(vn::brep::PartId(1u));
    ASSERT_NE(part, nullptr);
    const vn::rptr<const vn::brep::Body> body = part->body(vn::brep::BodyId(1u));
    ASSERT_NE(body, nullptr);
    const vn::brep::ElementId face_id = body->topology().element(vn::brep::ElementKind::Face, 0u);
    const auto left = BrepStudioFixture::addressOf(*fixture.view_, ElementKind::Face, 2u, face_id);
    const auto right = BrepStudioFixture::addressOf(*fixture.view_, ElementKind::Face, 4u, face_id);
    ASSERT_TRUE(left.has_value());
    ASSERT_TRUE(right.has_value());
    EXPECT_EQ(left->owner.occurrence,
              vn::brep::OccurrencePath({ vn::brep::OccurrenceId(1u), vn::brep::OccurrenceId(4u) }));
    EXPECT_EQ(right->owner.occurrence,
              vn::brep::OccurrencePath({ vn::brep::OccurrenceId(2u), vn::brep::OccurrenceId(4u) }));
    EXPECT_EQ(left->owner.part, right->owner.part);
    EXPECT_EQ(left->owner.body, right->owner.body);

    fixture.view_->setActiveDomain(SelectionDomain::Face);
    fixture.view_->selectElement(*left, SelectionMode::Replace);
    fixture.view_->selectElement(*right, SelectionMode::Add);
    ASSERT_EQ(fixture.view_->selection().count(ElementKind::Face), 2u);

    fixture.view_->setNodeVisible(vn::brep::OccurrencePath({ vn::brep::OccurrenceId(1u) }), false);
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Face), 1u)
      << "hiding the left subassembly occurrence drops only its nested placement selection";
    const auto remaining = fixture.view_->selection().selectedElements(ElementKind::Face);
    ASSERT_EQ(remaining.size(), 1u);
    EXPECT_EQ(remaining.front().owner.occurrence, right->owner.occurrence);
}

TEST(BrepStudioTest, DocumentRefusesMismatchedPairsAndInfoPanelCountsPlacedElements)
{
    BoxScene one = makeBoxScene(1);
    BoxScene two = makeBoxScene(2);
    ASSERT_NE(one.assembly.get(), nullptr);
    ASSERT_NE(two.assembly.get(), nullptr);
    ASSERT_NE(one.display.get(), nullptr);
    ASSERT_NE(two.display.get(), nullptr);

    EXPECT_EQ(openBrepDocument(vn::String::fromUtf8("mismatch"), {}, two.assembly, one.display), nullptr);
    EXPECT_EQ(openBrepDocument(vn::String::fromUtf8("mismatch"), {}, one.assembly, two.display), nullptr);
    BrepDocument direct(vn::String::fromUtf8("mismatch"), two.assembly, one.display);
    EXPECT_EQ(direct.assembly(), nullptr);
    EXPECT_EQ(direct.display(), nullptr);
    EXPECT_EQ(direct.faceCount(), 0u);

    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(2));
    ASSERT_NE(document, nullptr);
    BrepInfoPanel panel;
    panel.setDocument(document);
    EXPECT_EQ(panel.partsText(), QStringLiteral("2"));
    EXPECT_EQ(panel.bodiesText(), QStringLiteral("2"));
    EXPECT_EQ(panel.facesText(), QStringLiteral("12"));
    EXPECT_EQ(panel.edgesText(), QStringLiteral("24"));
    EXPECT_EQ(panel.edgesText(), QString::number(static_cast<qulonglong>(document->edgeCount())));
    EXPECT_EQ(panel.trianglesText(), QStringLiteral("24"));
}

TEST(BrepStudioTest, SceneReusesUnchangedPlacementsAcrossARevisionAndDisplayMapBuildsRangesLazily)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeTwoPartBoxScene());
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);

    const auto find_placement = [&](const BrepDisplayMap& map, const vn::brep::OccurrencePath& path,
                                    const ElementKind kind) -> std::uint32_t {
        const std::span<const BrepDisplayPlacement> placements = map.placements();
        for (std::uint32_t index = 0u; index < placements.size(); ++index) {
            if (placements[index].owner.occurrence == path && placements[index].kind == kind) {
                return index;
            }
        }
        return static_cast<std::uint32_t>(placements.size());
    };

    const BrepDisplayMap& before = fixture.view_->displayMap();
    EXPECT_EQ(before.numbers().kind_tables_built, 0u) << "opening a scene does not materialize element range tables";
    const std::uint32_t unchanged_face = find_placement(before, BrepStudioFixture::nodePath(2u), ElementKind::Face);
    const std::uint32_t unchanged_edge = find_placement(before, BrepStudioFixture::nodePath(2u), ElementKind::Edge);
    ASSERT_LT(unchanged_face, before.placements().size());
    ASSERT_LT(unchanged_edge, before.placements().size());
    const vn::sptr<vn::graphics::Geometry> unchanged_face_geometry = before.placements()[unchanged_face].geometry;
    const vn::sptr<vn::graphics::Geometry> unchanged_edge_geometry = before.placements()[unchanged_edge].geometry;
    ASSERT_NE(unchanged_face_geometry.get(), nullptr);
    ASSERT_NE(unchanged_edge_geometry.get(), nullptr);
    ASSERT_FALSE(before.placementRanges(unchanged_face).empty());
    EXPECT_EQ(before.numbers().kind_tables_built, 1u) << "only the queried body/kind table is materialized";
    ASSERT_FALSE(before.placementRanges(unchanged_edge).empty());
    EXPECT_EQ(before.numbers().kind_tables_built, 2u);
    (void)unchanged_face_geometry->localBounds();
    const std::uint64_t face_bounds_computations = unchanged_face_geometry->localBoundsComputationCount();
    EXPECT_NE(face_bounds_computations, 0u);
    (void)unchanged_face_geometry->prepareBvh();
    EXPECT_TRUE(unchanged_face_geometry->hasBvh());
    const std::uint32_t unchanged_node = before.placements()[unchanged_face].node;
    ASSERT_LT(unchanged_node, fixture.view_->nodeCount());

    const vn::brep::ElementId removed =
      document->assembly()->parts()[0]->bodies()[0]->topology().element(ElementKind::Face, 0u);
    const kit::AssemblyEditResult edited = document->deleteFaces(
      vn::brep::PartId(1u), vn::brep::BodyId(1u), std::span<const vn::brep::ElementId>(&removed, 1u));
    ASSERT_TRUE(edited.ok) << edited.reason.as_std_str();
    EXPECT_EQ(document->faceCount(), 11u);

    const BrepDisplayMap& after = fixture.view_->displayMap();
    const std::uint32_t   unchanged_face_after = find_placement(after, BrepStudioFixture::nodePath(2u), ElementKind::Face);
    const std::uint32_t   unchanged_edge_after = find_placement(after, BrepStudioFixture::nodePath(2u), ElementKind::Edge);
    ASSERT_LT(unchanged_face_after, after.placements().size());
    ASSERT_LT(unchanged_edge_after, after.placements().size());
    EXPECT_EQ(after.placements()[unchanged_face_after].node, unchanged_node);
    EXPECT_EQ(after.placements()[unchanged_face_after].geometry.get(), unchanged_face_geometry.get())
      << "the unchanged part keeps its Geometry leaf and derived caches across the edit";
    EXPECT_EQ(after.placements()[unchanged_edge_after].geometry.get(), unchanged_edge_geometry.get());
    EXPECT_EQ(unchanged_face_geometry->localBoundsComputationCount(), face_bounds_computations);
    EXPECT_TRUE(unchanged_face_geometry->hasBvh()) << "the retained leaf keeps its lazy pick tree";
    EXPECT_EQ(after.numbers().kind_tables_built, 2u)
      << "rebuilding the display map does not materialize untouched body range tables";
    ASSERT_FALSE(after.placementRanges(unchanged_face_after).empty());
    EXPECT_EQ(after.numbers().kind_tables_built, 3u) << "a query materializes that body/kind table on demand";
    EXPECT_NE(after.placements()[unchanged_face_after].geometry.get(), nullptr);

    // The edited part's placement is a new leaf and still resolves through the revised topology map.
    const std::optional<ElementAddress> edited_address =
      BrepStudioFixture::firstAddress(*fixture.view_, ElementKind::Face, 1u);
    ASSERT_TRUE(edited_address.has_value());
    EXPECT_EQ(edited_address->owner.part, vn::brep::PartId(1u));
    const std::uint64_t materialized_before_undo = after.numbers().kind_tables_built;
    EXPECT_EQ(materialized_before_undo, 4u)
      << "querying the edited part's face placement materialized its own body/kind table";

    ASSERT_TRUE(document->undo());
    const BrepDisplayMap& restored = fixture.view_->displayMap();
    const std::uint32_t   restored_face = find_placement(restored, BrepStudioFixture::nodePath(2u), ElementKind::Face);
    ASSERT_LT(restored_face, restored.placements().size());
    EXPECT_EQ(restored.placements()[restored_face].geometry.get(), unchanged_face_geometry.get())
      << "undo reconciles unchanged placements without discarding their retained leaves";
    EXPECT_EQ(restored.numbers().kind_tables_built, materialized_before_undo)
      << "the cumulative range-table counter records only materialization, not map rebuilds";
}

TEST(BrepStudioTest, SceneReconcileRefreshesEntryIndicesWhenAnEarlierEntryShifts)
{
    BoxScene scene = makeTwoPartBoxScene();
    if (scene.assembly == nullptr || scene.display == nullptr) {
        GTEST_SKIP() << "a two-part projection needs the backend";
    }

    BrepScene built;
    built.build(scene.assembly, scene.display);
    ASSERT_TRUE(built.hasRoots());

    const auto placement_index = [](const BrepDisplayMap& map, const vn::brep::PartId part,
                                    const ElementKind kind) -> std::uint32_t {
        for (std::uint32_t index = 0u; index < map.placements().size(); ++index) {
            const BrepDisplayPlacement& placement = map.placements()[index];
            if (placement.owner.part == part && placement.kind == kind) {
                return index;
            }
        }
        return static_cast<std::uint32_t>(map.placements().size());
    };
    const auto                                         part_one = vn::brep::PartId(1u);
    const auto                                         part_two = vn::brep::PartId(2u);
    const BrepDisplayMap&                              before   = built.displayMap();
    const std::uint32_t                                face_before = placement_index(before, part_two, ElementKind::Face);
    const std::uint32_t                                edge_before = placement_index(before, part_two, ElementKind::Edge);
    ASSERT_LT(face_before, before.placements().size());
    ASSERT_LT(edge_before, before.placements().size());
    const vn::sptr<vn::graphics::Geometry> face_geometry = before.placements()[face_before].geometry;
    const vn::sptr<vn::graphics::Geometry> edge_geometry = before.placements()[edge_before].geometry;
    const std::uint32_t                    face_entry    = before.placements()[face_before].entry;
    const std::uint32_t                    edge_entry    = before.placements()[edge_before].entry;

    const vn::brep::AssemblyBodyRecord* part_two_body = nullptr;
    for (const vn::brep::AssemblyBodyRecord& body : scene.display->topology->bodies()) {
        if (body.part == part_two) {
            part_two_body = &body;
            break;
        }
    }
    ASSERT_NE(part_two_body, nullptr);
    ASSERT_FALSE(part_two_body->entries.empty());
    const std::uint32_t insert_at =
      *std::min_element(part_two_body->entries.begin(), part_two_body->entries.end());

    // Insert one unrelated entry before part 2, shifting every part-2 entry index by one while its mesh pointers
    // (and therefore what BrepScene sees as a retained source identity) stay unchanged.
    std::vector<vn::models::Model::Entry> revised_entries(
      scene.display->model->meshes().begin(), scene.display->model->meshes().end());
    ASSERT_LT(insert_at, revised_entries.size());
    vn::models::Model::Entry dummy;
    dummy.mesh = cloneDisplayMesh(*scene.display->model->meshes()[insert_at].mesh);
    revised_entries.insert(revised_entries.begin() + static_cast<std::ptrdiff_t>(insert_at), std::move(dummy));

    const auto rebase_records = [insert_at](const std::vector<vn::brep::ElementRecord>& records) {
        std::vector<vn::brep::ElementRecord> rebased = records;
        for (vn::brep::ElementRecord& record : rebased) {
            if (record.span.has_value() && record.span->entry >= insert_at) {
                record.span->entry += 1u;
            }
        }
        return rebased;
    };
    std::vector<vn::brep::AssemblyBodyRecord> revised_bodies;
    revised_bodies.reserve(scene.display->topology->bodies().size());
    for (const vn::brep::AssemblyBodyRecord& old : scene.display->topology->bodies()) {
        vn::brep::AssemblyBodyRecord body = old;
        bool                         shifted = false;
        for (std::uint32_t& entry : body.entries) {
            if (entry >= insert_at) {
                entry += 1u;
                shifted = true;
            }
        }
        if (body.part == part_one) {
            body.entries.push_back(insert_at);
        }
        if (shifted) {
            body.topology_map = vn::make_shared<vn::brep::TopologyMap>(
              rebase_records(old.topology_map->faces()), rebase_records(old.topology_map->edges()));
        }
        revised_bodies.push_back(std::move(body));
    }
    std::vector<vn::brep::AssemblyNodeRecord> revised_node_records(
      scene.display->topology->nodeRecords().begin(), scene.display->topology->nodeRecords().end());
    auto revised_topology =
      vn::make_shared<vn::brep::AssemblyTopology>(revised_bodies, revised_node_records);

    std::vector<vn::models::Model::Node> revised_nodes(scene.display->model->nodes().begin(),
                                                         scene.display->model->nodes().end());
    for (std::size_t node_index = 0u; node_index < revised_nodes.size(); ++node_index) {
        vn::models::Model::Node& node = revised_nodes[node_index];
        for (std::uint32_t& entry : node.meshes) {
            if (entry >= insert_at) {
                entry += 1u;
            }
        }
        if (node_index < revised_node_records.size() && revised_node_records[node_index].part == part_one) {
            node.meshes.push_back(insert_at);
        }
    }
    auto revised_model = vn::make_shared<vn::models::Model>();
    revised_model->setRoot(scene.display->model->root());
    revised_model->setNodes(std::move(revised_nodes));
    revised_model->setMeshes(std::move(revised_entries));
    auto revised      = vn::make_shared<vn::brep::TessellatedAssembly>();
    revised->model    = std::move(revised_model);
    revised->topology = std::move(revised_topology);
    ASSERT_TRUE(revised->matches(*scene.assembly));

    built.build(scene.assembly, revised);
    ASSERT_TRUE(built.hasRoots());
    const BrepDisplayMap& after      = built.displayMap();
    const std::uint32_t   face_after = placement_index(after, part_two, ElementKind::Face);
    const std::uint32_t   edge_after = placement_index(after, part_two, ElementKind::Edge);
    ASSERT_LT(face_after, after.placements().size());
    ASSERT_LT(edge_after, after.placements().size());
    const BrepDisplayPlacement& face_placement = after.placements()[face_after];
    const BrepDisplayPlacement& edge_placement = after.placements()[edge_after];
    EXPECT_EQ(face_placement.geometry.get(), face_geometry.get());
    EXPECT_EQ(edge_placement.geometry.get(), edge_geometry.get());
    EXPECT_EQ(face_placement.entry, face_entry + 1u);
    EXPECT_EQ(edge_placement.entry, edge_entry + 1u);
    EXPECT_EQ(face_placement.owner.occurrence, BrepStudioFixture::nodePath(2u));
    ASSERT_TRUE(face_placement.owner.part.isValid());
    EXPECT_EQ(face_placement.owner.part, part_two);
    ASSERT_TRUE(edge_placement.owner.part.isValid());
    EXPECT_EQ(edge_placement.owner.part, part_two);
    ASSERT_FALSE(after.placementRanges(face_after).empty());
    ASSERT_FALSE(after.placementRanges(edge_after).empty());
    const std::optional<ElementAddress> face_address = after.addressAt(face_after, 0u);
    ASSERT_TRUE(face_address.has_value());
    EXPECT_EQ(face_address->owner.part, part_two);
}

TEST(BrepStudioTest, SceneReusesUnchangedPlacementsWhenTheProjectionHasOneKind)
{
    for (const bool faces : { true, false }) {
        SCOPED_TRACE(faces ? "face-only projection" : "edge-only projection");
        BrepStudioFixture fixture;
        BrepDocument* document = fixture.open(makeTwoPartBoxScene(faces, !faces));
        ASSERT_NE(document, nullptr);
        ASSERT_NE(fixture.view_, nullptr);
        const ElementKind kind = faces ? ElementKind::Face : ElementKind::Edge;
        const auto geometry_for_second = [&](const BrepDisplayMap& map) {
            for (const BrepDisplayPlacement& placement : map.placements()) {
                if (placement.owner.occurrence == BrepStudioFixture::nodePath(2u) && placement.kind == kind) {
                    return placement.geometry;
                }
            }
            return vn::sptr<vn::graphics::Geometry>{};
        };
        const vn::sptr<vn::graphics::Geometry> before_geometry = geometry_for_second(fixture.view_->displayMap());
        ASSERT_NE(before_geometry.get(), nullptr);

        const vn::brep::ElementId removed =
          document->assembly()->parts()[0]->bodies()[0]->topology().element(ElementKind::Face, 0u);
        const kit::AssemblyEditResult edited = document->deleteFaces(
          vn::brep::PartId(1u), vn::brep::BodyId(1u), std::span<const vn::brep::ElementId>(&removed, 1u));
        ASSERT_TRUE(edited.ok) << edited.reason.as_std_str();

        const vn::sptr<vn::graphics::Geometry> after_geometry = geometry_for_second(fixture.view_->displayMap());
        ASSERT_NE(after_geometry.get(), nullptr);
        EXPECT_EQ(after_geometry.get(), before_geometry.get())
          << "a projection with only one element kind reconciles its unchanged placement instead of rebuilding";
    }
}

TEST(BrepStudioTest, SceneReconcileKeepsConvertedMaterialIdentityPerPartition)
{
    BoxScene scene = makeTwoPartBoxScene();
    ASSERT_NE(scene.assembly.get(), nullptr);
    ASSERT_NE(scene.display.get(), nullptr);
    const auto material = vn::make_shared<vn::models::ColorMaterial>(vn::Colorf(0.25f, 0.5f, 0.75f, 1.0f));
    std::vector<vn::models::Model::Entry> entries(scene.display->model->meshes().begin(),
                                                  scene.display->model->meshes().end());
    for (vn::models::Model::Entry& entry : entries) {
        entry.material = material;
    }
    scene.display->model->setMeshes(std::move(entries));

    BrepScene built;
    built.build(scene.assembly, scene.display);
    ASSERT_TRUE(built.hasRoots());
    const auto geometry_for = [](const BrepDisplayMap& map, const vn::brep::PartId part, const ElementKind kind) {
        for (const BrepDisplayPlacement& placement : map.placements()) {
            if (placement.owner.part == part && placement.kind == kind) {
                return placement.geometry;
            }
        }
        return vn::sptr<vn::graphics::Geometry>{};
    };
    const vn::sptr<vn::graphics::Geometry> face_before_one =
      geometry_for(built.displayMap(), vn::brep::PartId(1u), ElementKind::Face);
    const vn::sptr<vn::graphics::Geometry> face_before_two =
      geometry_for(built.displayMap(), vn::brep::PartId(2u), ElementKind::Face);
    const vn::sptr<vn::graphics::Geometry> edge_before_one =
      geometry_for(built.displayMap(), vn::brep::PartId(1u), ElementKind::Edge);
    const vn::sptr<vn::graphics::Geometry> edge_before_two =
      geometry_for(built.displayMap(), vn::brep::PartId(2u), ElementKind::Edge);
    ASSERT_NE(face_before_one.get(), nullptr);
    ASSERT_NE(face_before_two.get(), nullptr);
    ASSERT_NE(edge_before_one.get(), nullptr);
    ASSERT_NE(edge_before_two.get(), nullptr);
    const vn::sptr<vn::graphics::Material> face_asset = face_before_one->material().asset();
    const vn::sptr<vn::graphics::Material> edge_asset = edge_before_one->material().asset();
    ASSERT_NE(face_asset.get(), nullptr);
    ASSERT_NE(edge_asset.get(), nullptr);
    EXPECT_EQ(face_before_two->material().asset().get(), face_asset.get())
      << "a full build converts one source material once per scene partition";
    EXPECT_EQ(edge_before_two->material().asset().get(), edge_asset.get());

    std::vector<vn::models::Model::Entry> revised_entries(scene.display->model->meshes().begin(),
                                                          scene.display->model->meshes().end());
    std::vector<std::uint32_t> changed_entries;
    for (const vn::brep::AssemblyBodyRecord& record : scene.display->topology->bodies()) {
        if (record.part == vn::brep::PartId(1u)) {
            changed_entries.insert(changed_entries.end(), record.entries.begin(), record.entries.end());
        }
    }
    ASSERT_FALSE(changed_entries.empty());
    for (const std::uint32_t entry_index : changed_entries) {
        ASSERT_NE(revised_entries[entry_index].mesh.get(), nullptr);
        revised_entries[entry_index].mesh = cloneDisplayMesh(*revised_entries[entry_index].mesh);
    }
    auto revised_model = vn::make_shared<vn::models::Model>();
    revised_model->setRoot(scene.display->model->root());
    revised_model->setNodes(std::vector<vn::models::Model::Node>(scene.display->model->nodes().begin(),
                                                                 scene.display->model->nodes().end()));
    revised_model->setMeshes(std::move(revised_entries));
    auto revised        = vn::make_shared<vn::brep::TessellatedAssembly>();
    revised->model      = std::move(revised_model);
    revised->topology   = scene.display->topology;

    built.build(scene.assembly, revised);
    ASSERT_TRUE(built.hasRoots());
    const vn::sptr<vn::graphics::Geometry> face_after_one =
      geometry_for(built.displayMap(), vn::brep::PartId(1u), ElementKind::Face);
    const vn::sptr<vn::graphics::Geometry> face_after_two =
      geometry_for(built.displayMap(), vn::brep::PartId(2u), ElementKind::Face);
    const vn::sptr<vn::graphics::Geometry> edge_after_one =
      geometry_for(built.displayMap(), vn::brep::PartId(1u), ElementKind::Edge);
    const vn::sptr<vn::graphics::Geometry> edge_after_two =
      geometry_for(built.displayMap(), vn::brep::PartId(2u), ElementKind::Edge);
    ASSERT_NE(face_after_one.get(), nullptr);
    ASSERT_NE(edge_after_one.get(), nullptr);
    EXPECT_EQ(face_after_two.get(), face_before_two.get());
    EXPECT_EQ(edge_after_two.get(), edge_before_two.get());
    EXPECT_NE(face_after_one.get(), face_before_one.get());
    EXPECT_NE(edge_after_one.get(), edge_before_one.get());
    EXPECT_EQ(face_after_one->material().asset().get(), face_asset.get())
      << "a reconciled face leaf keeps the partition's converted material identity";
    EXPECT_EQ(edge_after_one->material().asset().get(), edge_asset.get())
      << "a reconciled edge leaf keeps the partition's converted material identity";
}

TEST(BrepStudioTest, SceneReconcilePreservesPbrOpacityWhenReusingARetainedMaterial)
{
    BoxScene scene = makeTwoPartBoxScene();
    ASSERT_NE(scene.assembly.get(), nullptr);
    ASSERT_NE(scene.display.get(), nullptr);
    const auto material =
      vn::make_shared<vn::models::PbrMaterial>(vn::Colorf(0.3f, 0.4f, 0.5f, 1.0f), 0.2f, 0.6f, 0.4f);
    std::vector<vn::models::Model::Entry> entries(scene.display->model->meshes().begin(),
                                                  scene.display->model->meshes().end());
    std::vector<std::uint32_t>            part_one_entries;
    for (const vn::brep::AssemblyBodyRecord& record : scene.display->topology->bodies()) {
        if (record.part == vn::brep::PartId(1u)) {
            part_one_entries.insert(part_one_entries.end(), record.entries.begin(), record.entries.end());
        }
    }
    ASSERT_FALSE(part_one_entries.empty());
    for (const std::uint32_t entry_index : part_one_entries) {
        entries[entry_index].material = material;
    }
    scene.display->model->setMeshes(std::move(entries));

    const auto geometry_for = [](const BrepDisplayMap& map, const vn::brep::PartId part, const ElementKind kind) {
        for (const BrepDisplayPlacement& placement : map.placements()) {
            if (placement.owner.part == part && placement.kind == kind) {
                return placement.geometry;
            }
        }
        return vn::sptr<vn::graphics::Geometry>{};
    };

    BrepScene built;
    built.build(scene.assembly, scene.display);
    ASSERT_TRUE(built.hasRoots());
    const vn::sptr<vn::graphics::Geometry> face_before =
      geometry_for(built.displayMap(), vn::brep::PartId(1u), ElementKind::Face);
    ASSERT_NE(face_before.get(), nullptr);
    const vn::sptr<vn::graphics::Material> face_asset = face_before->material().asset();
    ASSERT_NE(face_asset.get(), nullptr);
    EXPECT_FLOAT_EQ(face_before->opacity(), 0.4f) << "SceneBuild maps PBR opacity onto the leaf opacity";

    std::vector<vn::models::Model::Entry> revised_entries(scene.display->model->meshes().begin(),
                                                          scene.display->model->meshes().end());
    for (const std::uint32_t entry_index : part_one_entries) {
        ASSERT_NE(revised_entries[entry_index].mesh.get(), nullptr);
        revised_entries[entry_index].mesh = cloneDisplayMesh(*revised_entries[entry_index].mesh);
    }
    auto revised_model = vn::make_shared<vn::models::Model>();
    revised_model->setRoot(scene.display->model->root());
    revised_model->setNodes(std::vector<vn::models::Model::Node>(scene.display->model->nodes().begin(),
                                                                 scene.display->model->nodes().end()));
    revised_model->setMeshes(std::move(revised_entries));
    auto revised        = vn::make_shared<vn::brep::TessellatedAssembly>();
    revised->model      = std::move(revised_model);
    revised->topology   = scene.display->topology;

    built.build(scene.assembly, revised);
    ASSERT_TRUE(built.hasRoots());
    const vn::sptr<vn::graphics::Geometry> face_after =
      geometry_for(built.displayMap(), vn::brep::PartId(1u), ElementKind::Face);
    ASSERT_NE(face_after.get(), nullptr);
    EXPECT_NE(face_after.get(), face_before.get());
    EXPECT_EQ(face_after->material().asset().get(), face_asset.get())
      << "the changed leaf reuses the retained converted material binding";
    EXPECT_FLOAT_EQ(face_after->opacity(), 0.4f)
      << "the changed leaf keeps the retained material's PBR leaf opacity";
}

TEST(BrepStudioTest, SceneReconcileConvertsANewSourceMaterialForChangedEntries)
{
    BoxScene scene = makeTwoPartBoxScene();
    ASSERT_NE(scene.assembly.get(), nullptr);
    ASSERT_NE(scene.display.get(), nullptr);
    const auto material_a = vn::make_shared<vn::models::ColorMaterial>(vn::Colorf(0.2f, 0.3f, 0.4f, 1.0f));
    const auto material_b = vn::make_shared<vn::models::ColorMaterial>(vn::Colorf(0.8f, 0.25f, 0.1f, 1.0f));
    std::vector<vn::models::Model::Entry> entries(scene.display->model->meshes().begin(),
                                                  scene.display->model->meshes().end());
    std::vector<std::uint32_t>            part_one_entries;
    for (const vn::brep::AssemblyBodyRecord& record : scene.display->topology->bodies()) {
        if (record.part == vn::brep::PartId(1u)) {
            part_one_entries.insert(part_one_entries.end(), record.entries.begin(), record.entries.end());
        }
    }
    ASSERT_FALSE(part_one_entries.empty());
    for (const std::uint32_t entry_index : part_one_entries) {
        entries[entry_index].material = material_a;
    }
    scene.display->model->setMeshes(std::move(entries));

    const auto geometry_for = [](const BrepDisplayMap& map, const vn::brep::PartId part, const ElementKind kind) {
        for (const BrepDisplayPlacement& placement : map.placements()) {
            if (placement.owner.part == part && placement.kind == kind) {
                return placement.geometry;
            }
        }
        return vn::sptr<vn::graphics::Geometry>{};
    };

    BrepScene built;
    built.build(scene.assembly, scene.display);
    const vn::sptr<vn::graphics::Geometry> part_two_face_before =
      geometry_for(built.displayMap(), vn::brep::PartId(2u), ElementKind::Face);
    const vn::sptr<vn::graphics::Geometry> part_one_face_before =
      geometry_for(built.displayMap(), vn::brep::PartId(1u), ElementKind::Face);
    ASSERT_NE(part_two_face_before.get(), nullptr);
    ASSERT_NE(part_one_face_before.get(), nullptr);
    const vn::sptr<vn::graphics::Material> material_a_asset = part_one_face_before->material().asset();
    const vn::sptr<vn::graphics::Material> part_two_asset   = part_two_face_before->material().asset();

    std::vector<vn::models::Model::Entry> revised_entries(scene.display->model->meshes().begin(),
                                                          scene.display->model->meshes().end());
    for (const std::uint32_t entry_index : part_one_entries) {
        ASSERT_NE(revised_entries[entry_index].mesh.get(), nullptr);
        revised_entries[entry_index].mesh     = cloneDisplayMesh(*revised_entries[entry_index].mesh);
        revised_entries[entry_index].material = material_b;
    }
    auto revised_model = vn::make_shared<vn::models::Model>();
    revised_model->setRoot(scene.display->model->root());
    revised_model->setNodes(std::vector<vn::models::Model::Node>(scene.display->model->nodes().begin(),
                                                                 scene.display->model->nodes().end()));
    revised_model->setMeshes(std::move(revised_entries));
    auto revised      = vn::make_shared<vn::brep::TessellatedAssembly>();
    revised->model    = std::move(revised_model);
    revised->topology = scene.display->topology;

    built.build(scene.assembly, revised);
    const vn::sptr<vn::graphics::Geometry> part_two_face_after =
      geometry_for(built.displayMap(), vn::brep::PartId(2u), ElementKind::Face);
    const vn::sptr<vn::graphics::Geometry> part_one_face_after =
      geometry_for(built.displayMap(), vn::brep::PartId(1u), ElementKind::Face);
    ASSERT_NE(part_two_face_after.get(), nullptr);
    ASSERT_NE(part_one_face_after.get(), nullptr);
    EXPECT_EQ(part_two_face_after.get(), part_two_face_before.get());
    EXPECT_NE(part_one_face_after.get(), part_one_face_before.get());
    const vn::sptr<vn::graphics::Material> new_asset = part_one_face_after->material().asset();
    ASSERT_NE(new_asset.get(), nullptr);
    EXPECT_NE(new_asset.get(), material_a_asset.get())
      << "a source material no retained leaf holds is converted instead of reusing another material";
    EXPECT_NE(new_asset.get(), part_two_asset.get()) << "the changed partition keeps its own converted material";
    EXPECT_EQ(part_two_face_after->material().asset().get(), part_two_asset.get());
}

TEST(BrepStudioTest, DocumentDeleteFaceUndoRedoAndRefusalsKeepStateCoherent)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(1));
    ASSERT_NE(document, nullptr);
    EXPECT_EQ(document->revision(), 0u);
    EXPECT_FALSE(document->isDirty());
    EXPECT_FALSE(document->canUndo());
    EXPECT_FALSE(document->canRedo());

    const vn::sptr<const vn::brep::Body> body = document->assembly()->parts()[0]->bodies()[0];
    const vn::brep::ElementId removed = body->topology().element(vn::brep::ElementKind::Face, 0u);
    const vn::brep::ElementId kept    = body->topology().element(vn::brep::ElementKind::Face, 1u);
    const kit::AssemblyEditResult edited = document->deleteFaces(
      vn::brep::PartId(1u), vn::brep::BodyId(1u), std::span<const vn::brep::ElementId>(&removed, 1u));
    ASSERT_TRUE(edited.ok) << edited.reason.as_std_str();
    ASSERT_TRUE(edited.changed);
    EXPECT_EQ(document->revision(), 1u);
    EXPECT_TRUE(document->isDirty());
    EXPECT_TRUE(document->canUndo());
    EXPECT_FALSE(document->canRedo());
    EXPECT_EQ(document->faceCount(), 5u);
    ASSERT_TRUE(document->lastElementTransition().has_value());
    EXPECT_TRUE(document->lastElementTransition()->elements.wasDeleted(removed));
    EXPECT_EQ(document->lastElementTransition()->elements.mapped(kept), kept);
    ASSERT_NE(document->display(), nullptr);
    EXPECT_EQ(document->display()->topology->bodies()[0].topology_map->faceCount(), 5u);

    // A stale id and an all-face request are refused without touching revision, history or dirty state.
    const kit::AssemblyEditResult stale = document->deleteFaces(
      vn::brep::PartId(1u), vn::brep::BodyId(1u), std::span<const vn::brep::ElementId>(&removed, 1u));
    EXPECT_FALSE(stale.ok);
    EXPECT_EQ(document->revision(), 1u);
    EXPECT_EQ(document->undoDepth(), 1u);
    EXPECT_TRUE(document->isDirty());

    std::vector<vn::brep::ElementId> all_faces;
    const auto new_body = document->assembly()->parts()[0]->bodies()[0];
    for (const vn::brep::ElementId id : new_body->topology().elements(vn::brep::ElementKind::Face)) {
        all_faces.push_back(id);
    }
    const kit::AssemblyEditResult all =
      document->deleteFaces(vn::brep::PartId(1u), vn::brep::BodyId(1u), all_faces);
    EXPECT_FALSE(all.ok);
    EXPECT_EQ(document->faceCount(), 5u);
    EXPECT_EQ(document->revision(), 1u);

    EXPECT_TRUE(document->undo());
    EXPECT_EQ(document->faceCount(), 6u);
    EXPECT_EQ(document->revision(), 2u);
    EXPECT_FALSE(document->isDirty());
    EXPECT_TRUE(document->canRedo());
    EXPECT_FALSE(document->lastElementTransition().has_value());

    EXPECT_TRUE(document->redo());
    EXPECT_EQ(document->faceCount(), 5u);
    EXPECT_EQ(document->revision(), 3u);
    EXPECT_TRUE(document->isDirty());
    EXPECT_FALSE(document->canRedo());
    EXPECT_EQ(document->undoDepth(), 1u);

    BoxScene fresh = makeBoxScene(1);
    EXPECT_TRUE(document->adoptSource(std::move(fresh.assembly), std::move(fresh.display)));
    EXPECT_EQ(document->faceCount(), 6u);
    EXPECT_EQ(document->revision(), 4u);
    EXPECT_FALSE(document->isDirty());
    EXPECT_FALSE(document->canUndo());
    EXPECT_FALSE(document->canRedo());
    EXPECT_FALSE(document->adoptSource({}, {}));
    EXPECT_EQ(document->revision(), 4u);
    EXPECT_EQ(document->faceCount(), 6u);
}

TEST(BrepStudioTest, EditingASharedDefinitionUpdatesBothInstancesAndRemapsSelection)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(2));
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);
    EXPECT_EQ(document->partCount(), 2u);
    EXPECT_EQ(document->bodyCount(), 2u);
    EXPECT_EQ(document->faceCount(), 12u);

    const vn::sptr<const vn::brep::Body> body = document->assembly()->parts()[0]->bodies()[0];
    const vn::brep::ElementId removed = body->topology().element(vn::brep::ElementKind::Face, 0u);
    const vn::brep::ElementId kept    = body->topology().element(vn::brep::ElementKind::Face, 1u);

    const auto kept_node1 = BrepStudioFixture::addressOf(*fixture.view_, ElementKind::Face, 1u, kept);
    const auto removed_node2 = BrepStudioFixture::addressOf(*fixture.view_, ElementKind::Face, 2u, removed);
    ASSERT_TRUE(kept_node1.has_value());
    ASSERT_TRUE(removed_node2.has_value());
    EXPECT_EQ(kept_node1->owner.part, removed_node2->owner.part);
    EXPECT_EQ(kept_node1->owner.body, removed_node2->owner.body);
    EXPECT_NE(kept_node1->owner.occurrence, removed_node2->owner.occurrence);

    fixture.view_->setActiveDomain(SelectionDomain::Face);
    fixture.view_->selectElement(*kept_node1, SelectionMode::Replace);
    fixture.view_->selectElement(*removed_node2, SelectionMode::Add);
    ASSERT_EQ(fixture.view_->selection().count(ElementKind::Face), 2u);

    const kit::AssemblyEditResult edited = document->deleteFaces(
      vn::brep::PartId(1u), vn::brep::BodyId(1u), std::span<const vn::brep::ElementId>(&removed, 1u));
    ASSERT_TRUE(edited.ok) << edited.reason.as_std_str();
    EXPECT_EQ(document->faceCount(), 10u);
    EXPECT_EQ(document->bodyCount(), 2u);
    ASSERT_NE(document->display(), nullptr);
    EXPECT_EQ(document->display()->topology->bodies()[0].topology_map->faceCount(), 5u);
    ASSERT_EQ(document->model()->nodes().size(), 3u);
    EXPECT_EQ(document->model()->nodes()[1].meshes, document->model()->nodes()[2].meshes)
      << "both instances still share the edited definition's chunk entries";

    // The deleted face address dropped; the kept face address survived through the element map.
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Face), 1u);
    const auto remaining = fixture.view_->selection().selectedElements(ElementKind::Face);
    ASSERT_EQ(remaining.size(), 1u);
    EXPECT_EQ(remaining.front().owner.occurrence, BrepStudioFixture::nodePath(1u));
    EXPECT_EQ(remaining.front().element, kept);

    EXPECT_TRUE(document->undo());
    EXPECT_EQ(document->faceCount(), 12u);
    EXPECT_FALSE(document->isDirty());
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Face), 1u)
      << "undo reconciles selection by source id instead of stale ordinals";
    EXPECT_TRUE(document->redo());
    EXPECT_EQ(document->faceCount(), 10u);
}

TEST(BrepStudioTest, DocumentModifyFaceUndoRedoAndCommandKeepStateCoherent)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(1));
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);
    EXPECT_EQ(document->revision(), 0u);
    EXPECT_FALSE(document->isDirty());

    const vn::sptr<const vn::brep::Body> body = document->assembly()->parts()[0]->bodies()[0];
    const vn::brep::ElementId face = body->topology().element(vn::brep::ElementKind::Face, 0u);

    const kit::AssemblyEditResult edited = document->offsetFace(
      vn::brep::PartId(1u), vn::brep::BodyId(1u), face, 1.0);
    ASSERT_TRUE(edited.ok) << edited.reason.as_std_str();
    ASSERT_TRUE(edited.changed);
    EXPECT_EQ(document->revision(), 1u);
    EXPECT_TRUE(document->isDirty());
    EXPECT_TRUE(document->canUndo());
    EXPECT_EQ(document->faceCount(), 6u);
    ASSERT_TRUE(document->lastElementTransition().has_value());
    EXPECT_EQ(document->lastElementTransition()->part, vn::brep::PartId(1u));
    EXPECT_EQ(document->lastElementTransition()->body, vn::brep::BodyId(1u));
    EXPECT_FALSE(edited.elements.created().empty());

    const kit::AssemblyEditResult noop = document->offsetFace(
      vn::brep::PartId(1u), vn::brep::BodyId(1u), document->assembly()->parts()[0]->bodies()[0]->topology().element(
        vn::brep::ElementKind::Face, 0u), 0.0);
    EXPECT_TRUE(noop.ok);
    EXPECT_FALSE(noop.changed);
    EXPECT_EQ(document->revision(), 1u);

    const kit::AssemblyEditResult unknown = document->offsetFace(
      vn::brep::PartId(1u), vn::brep::BodyId(1u), vn::brep::ElementId(999999u), 1.0);
    EXPECT_FALSE(unknown.ok);
    EXPECT_EQ(document->revision(), 1u);
    EXPECT_EQ(document->faceCount(), 6u);

    EXPECT_TRUE(document->undo());
    EXPECT_EQ(document->revision(), 2u);
    EXPECT_FALSE(document->isDirty());
    EXPECT_TRUE(document->canRedo());
    EXPECT_EQ(document->faceCount(), 6u);
    EXPECT_TRUE(document->redo());
    EXPECT_EQ(document->revision(), 3u);
    EXPECT_TRUE(document->isDirty());

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<ModifyFaceCommand>(vn::String(u8"modify_face")));
    ASSERT_TRUE(commands.registerCommand<UndoEditCommand>(vn::String(u8"undo_edit")));
    ASSERT_TRUE(commands.registerCommand<RedoEditCommand>(vn::String(u8"redo_edit")));
    const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&fixture.window_);
    ASSERT_EQ(vn::appfw::gui::targetView(target), fixture.view_);

    const auto run_async = [&](const vn::String& name, const vn::appfw::CommandArguments& arguments) {
        return vn::appfw::MainThreadDispatcher::runToCompletion(commands.executeCommandAsync(name, arguments, target));
    };
    const vn::appfw::CommandArguments arguments = vn::appfw::CommandArguments::fromValues(
      { { vn::String(u8"distance"), vn::appfw::CommandValue(1.0) } });
    EXPECT_EQ(run_async(vn::String(u8"modify_face"), arguments).status(), vn::appfw::CommandStatus::NotApplicable)
      << "a distance without a selected face is refused before work";

    const auto address = BrepStudioFixture::firstAddress(*fixture.view_, ElementKind::Face, 1u);
    ASSERT_TRUE(address.has_value());
    fixture.view_->selectElement(*address, SelectionMode::Replace);
    const auto modified = run_async(vn::String(u8"modify_face"), arguments);
    EXPECT_EQ(modified.status(), vn::appfw::CommandStatus::Success) << modified.message().as_std_str();
    EXPECT_EQ(document->revision(), 4u);
    EXPECT_EQ(document->faceCount(), 6u);

    const vn::appfw::CommandArguments zero = vn::appfw::CommandArguments::fromValues(
      { { vn::String(u8"distance"), vn::appfw::CommandValue(0.0) } });
    EXPECT_EQ(run_async(vn::String(u8"modify_face"), zero).status(), vn::appfw::CommandStatus::InvalidArguments);
    EXPECT_EQ(document->revision(), 4u);
}

TEST(BrepStudioTest, DocumentEditRequestCommitRefusesStaleRevision)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(1));
    ASSERT_NE(document, nullptr);
    const vn::sptr<const vn::brep::Body> body = document->assembly()->parts()[0]->bodies()[0];
    const vn::brep::ElementId face = body->topology().element(vn::brep::ElementKind::Face, 0u);

    const BrepDocument::EditRequest stale_request = document->editRequest();
    kit::AssemblyEditResult stale_result = kit::deleteFacesInAssembly(
      *stale_request.assembly, vn::brep::PartId(1u), vn::brep::BodyId(1u),
      std::span<const vn::brep::ElementId>(&face, 1u), stale_request.options, stale_request.cache);
    ASSERT_TRUE(stale_result.ok) << stale_result.reason.as_std_str();

    const kit::AssemblyEditResult fresh = document->offsetFace(
      vn::brep::PartId(1u), vn::brep::BodyId(1u), face, 1.0);
    ASSERT_TRUE(fresh.ok) << fresh.reason.as_std_str();
    EXPECT_EQ(document->revision(), 1u);
    const auto current_source = document->assembly();

    const kit::AssemblyEditResult committed = document->commitEdit(stale_request, std::move(stale_result));
    EXPECT_FALSE(committed.ok);
    EXPECT_FALSE(committed.changed);
    EXPECT_FALSE(committed.reason.empty());
    EXPECT_EQ(document->revision(), 1u);
    EXPECT_EQ(document->assembly(), current_source);
}

TEST(BrepStudioTest, DeleteFaceUndoRedoAndFrameCommandsDriveTheDocumentAndView)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(1));
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<DeleteFaceCommand>(vn::String(u8"delete_face")));
    ASSERT_TRUE(commands.registerCommand<UndoEditCommand>(vn::String(u8"undo_edit")));
    ASSERT_TRUE(commands.registerCommand<RedoEditCommand>(vn::String(u8"redo_edit")));
    ASSERT_TRUE(commands.registerCommand<FrameSelectionCommand>(vn::String(u8"frame_selection")));

    const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&fixture.window_);
    ASSERT_EQ(vn::appfw::gui::targetView(target), fixture.view_);

    const auto run_delete = [&]() {
        return vn::appfw::MainThreadDispatcher::runToCompletion(
          commands.executeCommandAsync(vn::String(u8"delete_face"), target));
    };
    EXPECT_EQ(run_delete().status(), vn::appfw::CommandStatus::NotApplicable);
    EXPECT_EQ(commands.executeCommandAndWait(vn::String(u8"undo_edit"), target).status(),
              vn::appfw::CommandStatus::NotApplicable);
    EXPECT_EQ(commands.executeCommandAndWait(vn::String(u8"redo_edit"), target).status(),
              vn::appfw::CommandStatus::NotApplicable);
    EXPECT_EQ(commands.executeCommandAndWait(vn::String(u8"frame_selection"), target).status(),
              vn::appfw::CommandStatus::NotApplicable);

    const auto face = BrepStudioFixture::firstAddress(*fixture.view_, ElementKind::Face, 1u);
    ASSERT_TRUE(face.has_value());
    fixture.view_->selectElement(*face, SelectionMode::Replace);
    ASSERT_EQ(fixture.view_->selection().count(ElementKind::Face), 1u);

    const auto deleted = run_delete();
    EXPECT_EQ(deleted.status(), vn::appfw::CommandStatus::Success) << deleted.message().as_std_str();
    EXPECT_EQ(document->faceCount(), 5u);
    EXPECT_TRUE(document->isDirty());
    EXPECT_TRUE(fixture.view_->selection().elementsEmpty());

    const auto undone = commands.executeCommandAndWait(vn::String(u8"undo_edit"), target);
    EXPECT_EQ(undone.status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(document->faceCount(), 6u);
    EXPECT_FALSE(document->isDirty());

    const auto redone = commands.executeCommandAndWait(vn::String(u8"redo_edit"), target);
    EXPECT_EQ(redone.status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(document->faceCount(), 5u);
    EXPECT_TRUE(document->isDirty());

    fixture.view_->selectOccurrence(BrepStudioFixture::nodePath(1u));
    const auto framed = commands.executeCommandAndWait(vn::String(u8"frame_selection"), target);
    EXPECT_EQ(framed.status(), vn::appfw::CommandStatus::Success);

    fixture.view_->clearSelection();
    fixture.view_->selectBody(PlacedBody{ BrepStudioFixture::nodePath(1u), vn::brep::PartId(1u),
                                         vn::brep::BodyId(1u) },
                              SelectionMode::Replace);
    const auto body_framed = commands.executeCommandAndWait(vn::String(u8"frame_selection"), target);
    EXPECT_EQ(body_framed.status(), vn::appfw::CommandStatus::Success)
      << "frame_selection frames a selected placed body through its occurrence";
}

TEST(BrepStudioTest, StructurePanelShowsTreeSelectionAndHidesElements)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(2));
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);

    BrepStructurePanel panel;
    panel.follow(fixture.documents_, fixture.window_);
    ASSERT_EQ(panel.rowCount(), 5);
    EXPECT_EQ(panel.rowText(0), QStringLiteral("assembly"));
    EXPECT_EQ(panel.rowKind(0), QStringLiteral("Assembly"));
    EXPECT_EQ(panel.rowText(1), QStringLiteral("first"));
    EXPECT_EQ(panel.rowKind(1), QStringLiteral("Part"));
    EXPECT_EQ(panel.rowText(2), QStringLiteral("box body"));
    EXPECT_EQ(panel.rowKind(2), QStringLiteral("Body"));
    EXPECT_EQ(panel.rowText(3), QStringLiteral("second"));
    EXPECT_EQ(panel.rowKind(3), QStringLiteral("Part"));
    EXPECT_EQ(panel.rowText(4), QStringLiteral("box body"));
    EXPECT_EQ(panel.rowKind(4), QStringLiteral("Body"));
    EXPECT_FALSE(panel.rowChecked(2)) << "a shared body row has no independent placement visibility checkbox";
    QTreeWidget* tree = panel.impl<QWidget>()->findChild<QTreeWidget*>();
    ASSERT_NE(tree, nullptr);
    QTreeWidgetItem* body_item = tree->topLevelItem(0)->child(0)->child(0);
    ASSERT_NE(body_item, nullptr);
    EXPECT_EQ(body_item->flags() & Qt::ItemIsUserCheckable, 0) << "body rows are non-checkable leaves";
    panel.toggleRow(2, false);
    EXPECT_FALSE(body_item->data(0, Qt::CheckStateRole).isValid())
      << "toggling a body row does not create a checkbox it does not have";
    EXPECT_EQ(summaryText(*fixture.view_), QString()) << "nothing selected reads as an empty summary";

    // The structure panel has no selection/domain readout; the view ability supplies the summary.
    EXPECT_EQ(panel.impl<QWidget>()->findChild<QLabel*>(QStringLiteral("selectionSummary")), nullptr);

    fixture.view_->setActiveDomain(SelectionDomain::Occurrence);
    EXPECT_EQ(fixture.view_->activeDomain(), SelectionDomain::Occurrence);
    fixture.view_->setActiveDomain(SelectionDomain::Face);
    EXPECT_EQ(fixture.view_->activeDomain(), SelectionDomain::Face);

    panel.clickRow(2);
    EXPECT_TRUE(fixture.view_->selectedOccurrences().empty());
    ASSERT_EQ(fixture.view_->selection().bodyCount(), 1u);
    const PlacedBody expected_body{ BrepStudioFixture::nodePath(1u), vn::brep::PartId(1u),
                                         vn::brep::BodyId(1u) };
    EXPECT_EQ(fixture.view_->selection().selectedBodies().front(), expected_body)
      << "a body row selects the placed body, not its owning part occurrence";
    EXPECT_EQ(fixture.view_->activeDomain(), SelectionDomain::Body);
    EXPECT_FALSE(panel.rowSelected(1));
    EXPECT_TRUE(panel.rowSelected(2));
    EXPECT_TRUE(summaryText(*fixture.view_).contains(QStringLiteral("1 body")))
      << summaryText(*fixture.view_).toStdString();
    fixture.view_->setActiveDomain(SelectionDomain::Face);
    EXPECT_EQ(summaryText(*fixture.view_), QString()) << "switching exclusive groups clears body selection";

    const auto face = BrepStudioFixture::firstAddress(*fixture.view_, ElementKind::Face, 1u);
    ASSERT_TRUE(face.has_value());
    int summary_events = 0;
    auto summary_connection = fixture.view_->selectionSummaryChanged.connect(
      [&summary_events](vn::appfw::gui::SelectionSummary&, vn::EventArgs&) { ++summary_events; });
    fixture.view_->selectElement(*face, SelectionMode::Replace);
    EXPECT_TRUE(summaryText(*fixture.view_).contains(QStringLiteral("1 face")))
      << summaryText(*fixture.view_).toStdString();
    EXPECT_EQ(summary_events, 1) << "a displayed summary change raises one event";

    BrepStudioFixture::selectAll(*fixture.view_);
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Face), 12u);
    EXPECT_TRUE(summaryText(*fixture.view_).contains(QStringLiteral("12 faces")))
      << summaryText(*fixture.view_).toStdString();
    EXPECT_EQ(summary_events, 2);

    panel.toggleRow(1, false);
    EXPECT_FALSE(fixture.view_->isNodeVisible(BrepStudioFixture::nodePath(1u)));
    EXPECT_EQ(fixture.view_->selection().count(ElementKind::Face), 6u)
      << "hiding an instance drops its hidden face addresses";
    EXPECT_TRUE(summaryText(*fixture.view_).contains(QStringLiteral("6 faces")))
      << summaryText(*fixture.view_).toStdString();
    EXPECT_EQ(summary_events, 3) << "content pruning updates the summary once";
}

TEST(BrepStudioTest, ReloadDocumentReplacesContentOrLeavesItUnchanged)
{
    if (vn::brepio::BrepLoader::supportedExtensions().empty()) {
        GTEST_SKIP() << "reload needs the B-rep backend";
    }
    BrepStudioFixture fixture;

    const std::filesystem::path path =
      std::filesystem::temp_directory_path() / "vine_brepstudio_reload_test.step";
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    const vn::sptr<vn::models::BrepShape> shape = vn::brep::makeBrep(vn::models::Box(2.0f, 2.0f, 2.0f));
    ASSERT_NE(shape, nullptr);
    ASSERT_EQ(vn::brepio::BrepExporter().exportAs(*shape, vn::brepio::BrepFormat::Step, path), vn::io::IoError::Ok);

    BrepDocument* document = fixture.openFormat(path, u8"step");
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(document->source().valid());
    EXPECT_EQ(document->format().as_std_str(), std::string("step"));
    EXPECT_EQ(document->faceCount(), 6u);
    EXPECT_FALSE(document->isDirty());

    // `reload_document` resolves its reader through the execution context's application manager; this case opens its
    // document in a local manager for isolation, so the product type and readable formats must also be known there.
    auto* app_documents = vn::appfw::Application::current() != nullptr
                            ? vn::appfw::Application::current()->documentManager()
                            : nullptr;
    ASSERT_NE(app_documents, nullptr);
    if (!app_documents->isTypeRegistered(vn::String(BrepDocument::kTypeId))) {
        vn::appfw::DocumentTypeRegistration type;
        type.type_id = BrepDocument::kTypeId;
        type.content = brepDocumentPayload;
        ASSERT_TRUE(app_documents->registerType(type));
    }
    for (const vn::appfw::DocumentFormatRegistration& format :
         brepFormatRegistrations(vn::String(BrepDocument::kTypeId), nullptr)) {
        if (!app_documents->findFormat(format.type_id, format.name).has_value()) {
            ASSERT_TRUE(app_documents->registerFormat(format));
        }
    }

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<ReloadDocumentCommand>(vn::String(u8"reload_document")));
    const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&fixture.window_);
    ASSERT_EQ(vn::appfw::gui::targetView(target), fixture.view_);

    const vn::sptr<const vn::brep::Body> body = document->assembly()->parts()[0]->bodies()[0];
    const vn::brep::ElementId removed = body->topology().element(vn::brep::ElementKind::Face, 0u);
    ASSERT_TRUE(document->deleteFaces(vn::brep::PartId(1u), vn::brep::BodyId(1u),
                                      std::span<const vn::brep::ElementId>(&removed, 1u))
                  .ok);
    ASSERT_EQ(document->faceCount(), 5u);
    ASSERT_TRUE(document->isDirty());

    const auto reload = [&]() {
        return vn::appfw::MainThreadDispatcher::runToCompletion(
          commands.executeCommandAsync(vn::String(u8"reload_document"), target));
    };
    const auto reloaded = reload();
    EXPECT_EQ(reloaded.status(), vn::appfw::CommandStatus::Success) << reloaded.message().as_std_str();
    EXPECT_EQ(document->faceCount(), 6u);
    EXPECT_FALSE(document->isDirty());
    EXPECT_FALSE(document->canUndo());
    EXPECT_GT(fixture.view_->nodeCount(), 0u);

    const vn::sptr<const vn::brep::Body> reloaded_body = document->assembly()->parts()[0]->bodies()[0];
    const vn::brep::ElementId reloaded_removed = reloaded_body->topology().element(vn::brep::ElementKind::Face, 0u);
    ASSERT_TRUE(document->deleteFaces(vn::brep::PartId(1u), vn::brep::BodyId(1u),
                                      std::span<const vn::brep::ElementId>(&reloaded_removed, 1u))
                  .ok);
    const std::uint64_t revision_before_failed_reload = document->revision();
    std::filesystem::remove(path, ignored);

    const auto failed = reload();
    EXPECT_NE(failed.status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(document->faceCount(), 5u);
    EXPECT_EQ(document->revision(), revision_before_failed_reload);
    EXPECT_TRUE(document->isDirty());
    EXPECT_TRUE(document->canUndo());
}

TEST(BrepStudioTest, ExportMeshCommandExportsSelectedOccurrenceBodyAndFace)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(2));
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<ExportMeshCommand>(vn::String(u8"export_mesh")));
    const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&fixture.window_);
    ASSERT_EQ(vn::appfw::gui::targetView(target), fixture.view_);

    const auto load_triangles = [](const std::filesystem::path& path) -> std::size_t {
        vn::meshio::MeshLoader::Options options;
        options.scale_mode = vn::meshio::MeshLoader::ScaleMode::Disabled;
        vn::meshio::MeshLoader loader(options);
        auto                   loaded = loader.loadMerged(path);
        if (!loaded) {
            return 0u;
        }
        return loaded.value()->triangleCount();
    };
    const auto export_selected = [&](const std::filesystem::path& path) {
        const vn::String line = vn::String(u8"stl ") + vn::String(path.u8string()) + vn::String(u8" --scope selected");
        return commands.executeCommandAndWait(vn::String(u8"export_mesh"),
                                              vn::appfw::CommandArguments(vn::appfw::tokenizeCommandLine(line)), target);
    };

    const std::filesystem::path occurrence_path =
      std::filesystem::temp_directory_path() / "vine_brepstudio_export_occurrence.stl";
    const std::filesystem::path body_path =
      std::filesystem::temp_directory_path() / "vine_brepstudio_export_body.stl";
    const std::filesystem::path face_path =
      std::filesystem::temp_directory_path() / "vine_brepstudio_export_face.stl";
    const std::filesystem::path parts_obj_path =
      std::filesystem::temp_directory_path() / "vine_brepstudio_export_command_parts.obj";
    const std::filesystem::path parts_mtl_path =
      parts_obj_path.parent_path() / "vine_brepstudio_export_command_parts.mtl";
    std::error_code ignored;
    std::filesystem::remove(occurrence_path, ignored);
    std::filesystem::remove(body_path, ignored);
    std::filesystem::remove(face_path, ignored);
    std::filesystem::remove(parts_obj_path, ignored);
    std::filesystem::remove(parts_mtl_path, ignored);

    EXPECT_EQ(document->triangleCount(), 24u) << "two placements of a twelve-triangle box count 24 placed triangles";
    const std::size_t instance_triangles = document->triangleCount() / document->partCount();
    fixture.view_->selectOccurrence(BrepStudioFixture::nodePath(2u), SelectionMode::Replace);
    const auto occurrence_result = export_selected(occurrence_path);
    EXPECT_EQ(occurrence_result.status(), vn::appfw::CommandStatus::Success)
      << occurrence_result.message().as_std_str();
    EXPECT_EQ(load_triangles(occurrence_path), instance_triangles)
      << "one selected occurrence exports one instance's triangles";

    const vn::String parts_line = vn::String(u8"obj ") + vn::String(parts_obj_path.u8string()) +
                                  vn::String(u8" --scope selected --materials per_part");
    const auto parts_result = commands.executeCommandAndWait(vn::String(u8"export_mesh"),
                                                              vn::appfw::CommandArguments(vn::appfw::tokenizeCommandLine(parts_line)),
                                                              target);
    EXPECT_EQ(parts_result.status(), vn::appfw::CommandStatus::Success) << parts_result.message().as_std_str();
    const auto read_text_file = [](const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    EXPECT_NE(read_text_file(parts_obj_path).find("usemtl part_1_second"), std::string::npos);
    EXPECT_NE(read_text_file(parts_mtl_path).find("newmtl part_1_second"), std::string::npos);

    fixture.view_->clearSelection();
    fixture.view_->selectBody(PlacedBody{ BrepStudioFixture::nodePath(1u), vn::brep::PartId(1u),
                                               vn::brep::BodyId(1u) },
                              SelectionMode::Replace);
    const auto body_result = export_selected(body_path);
    EXPECT_EQ(body_result.status(), vn::appfw::CommandStatus::Success) << body_result.message().as_std_str();
    EXPECT_EQ(load_triangles(body_path), instance_triangles);

    fixture.view_->clearSelection();
    const auto face = BrepStudioFixture::firstAddress(*fixture.view_, ElementKind::Face, 1u);
    ASSERT_TRUE(face.has_value());
    fixture.view_->selectElement(*face, SelectionMode::Replace);
    const auto face_result = export_selected(face_path);
    EXPECT_EQ(face_result.status(), vn::appfw::CommandStatus::Success) << face_result.message().as_std_str();
    EXPECT_EQ(load_triangles(face_path), 2u) << "one box face is two triangles";

    fixture.view_->clearSelection();
    const auto edge = BrepStudioFixture::firstAddress(*fixture.view_, ElementKind::Edge, 1u);
    ASSERT_TRUE(edge.has_value());
    fixture.view_->selectElement(*edge, SelectionMode::Replace);
    const auto edge_result = export_selected(face_path);
    EXPECT_EQ(edge_result.status(), vn::appfw::CommandStatus::NotApplicable)
      << "edge selection is not mesh geometry";

    std::filesystem::remove(occurrence_path, ignored);
    std::filesystem::remove(body_path, ignored);
    std::filesystem::remove(face_path, ignored);
    std::filesystem::remove(parts_obj_path, ignored);
    std::filesystem::remove(parts_mtl_path, ignored);
}

TEST(BrepStudioTest, StepFormatIsWritableAndSaveAdvancesTheCleanBaseline)
{
    if (vn::brepio::BrepLoader::supportedExtensions().empty()) {
        GTEST_SKIP() << "a B-rep write needs the backend";
    }

    bool saw_step_write = false;
    for (const vn::appfw::DocumentFormatRegistration& format :
         brepFormatRegistrations(vn::String(BrepDocument::kTypeId), nullptr)) {
        const bool is_step = format.name.as_std_str() == "step";
        EXPECT_EQ(static_cast<bool>(format.write), is_step)
          << "only step carries the product structure; iges/brep stay readable-only";
        saw_step_write = saw_step_write || (is_step && static_cast<bool>(format.write));
    }
    EXPECT_TRUE(saw_step_write);

    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(1));
    ASSERT_NE(document, nullptr);
    ASSERT_FALSE(document->isDirty());
    EXPECT_TRUE(document->canClose());

    const vn::sptr<const vn::brep::Body> body = document->assembly()->parts()[0]->bodies()[0];
    const vn::brep::ElementId removed = body->topology().element(vn::brep::ElementKind::Face, 0u);
    ASSERT_TRUE(document->deleteFaces(vn::brep::PartId(1u), vn::brep::BodyId(1u),
                                      std::span<const vn::brep::ElementId>(&removed, 1u))
                  .ok);
    ASSERT_EQ(document->faceCount(), 5u);
    ASSERT_TRUE(document->isDirty());
    EXPECT_FALSE(document->canClose()) << "the base close rule refuses a dirty document";

    const std::filesystem::path path =
      std::filesystem::temp_directory_path() / "vine_brepstudio_save_test.step";
    std::error_code ignored;
    std::filesystem::remove(path, ignored);

    // A payload-built document has no source yet, so Save is a save-as through the type's step writer.
    ASSERT_FALSE(fixture.documents_.canSave(*document));
    ASSERT_TRUE(fixture.documents_.saveAs(*document, vn::appfw::fileSource(path), vn::String(u8"step")));
    EXPECT_TRUE(std::filesystem::exists(path));
    EXPECT_EQ(document->format().as_std_str(), std::string("step"));
    EXPECT_TRUE(document->source().valid());
    EXPECT_FALSE(document->isDirty());
    EXPECT_TRUE(document->canClose());

    vn::brepio::BrepLoader loader;
    {
        const auto loaded = loader.loadAssembly(path);
        ASSERT_TRUE(loaded) << "the saved step file should read back";
        ASSERT_EQ((*loaded)->parts().size(), 1u);
        ASSERT_EQ((*loaded)->parts()[0]->bodies().size(), 1u);
        EXPECT_EQ((*loaded)->parts()[0]->bodies()[0]->topology().elementCount(vn::brep::ElementKind::Face), 5u);
    }

    // The save advanced the clean baseline: undo moves to a revision the saved file does not hold, so it is dirty;
    // redo returns to the saved revision and is clean again.
    ASSERT_TRUE(document->undo());
    EXPECT_EQ(document->faceCount(), 6u);
    EXPECT_TRUE(document->isDirty());
    EXPECT_FALSE(document->canClose());
    ASSERT_TRUE(document->redo());
    EXPECT_EQ(document->faceCount(), 5u);
    EXPECT_FALSE(document->isDirty());
    EXPECT_TRUE(document->canClose());

    // A later edit saves in place through the recorded source and format.
    const vn::sptr<const vn::brep::Body> edited_body = document->assembly()->parts()[0]->bodies()[0];
    const vn::brep::ElementId next_removed =
      edited_body->topology().element(vn::brep::ElementKind::Face, 0u);
    ASSERT_TRUE(document->deleteFaces(vn::brep::PartId(1u), vn::brep::BodyId(1u),
                                      std::span<const vn::brep::ElementId>(&next_removed, 1u))
                  .ok);
    ASSERT_EQ(document->faceCount(), 4u);
    ASSERT_TRUE(document->isDirty());
    ASSERT_TRUE(fixture.documents_.canSave(*document));
    ASSERT_TRUE(fixture.documents_.save(*document));
    EXPECT_FALSE(document->isDirty());
    {
        const auto loaded = loader.loadAssembly(path);
        ASSERT_TRUE(loaded) << "the in-place save should hold the later edit";
        EXPECT_EQ((*loaded)->parts()[0]->bodies()[0]->topology().elementCount(vn::brep::ElementKind::Face), 4u);
    }
    std::filesystem::remove(path, ignored);
}

TEST(BrepStudioTest, DirtyBrepDocumentRefusesSilentCloseAndQuitQuestionDecides)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(1));
    ASSERT_NE(document, nullptr);

    const vn::sptr<const vn::brep::Body> body = document->assembly()->parts()[0]->bodies()[0];
    const vn::brep::ElementId removed = body->topology().element(vn::brep::ElementKind::Face, 0u);
    ASSERT_TRUE(document->deleteFaces(vn::brep::PartId(1u), vn::brep::BodyId(1u),
                                      std::span<const vn::brep::ElementId>(&removed, 1u))
                  .ok);
    ASSERT_TRUE(document->isDirty());
    EXPECT_FALSE(document->canClose());

    const vn::appfw::CloseResult refused = fixture.documents_.close(document);
    EXPECT_FALSE(refused.isClosed()) << "no close question installed means a dirty document is never dropped silently";
    EXPECT_EQ(refused.refusal(), vn::appfw::CloseRefusal::Document);
    EXPECT_EQ(fixture.documents_.documents().size(), 1u);
    EXPECT_TRUE(document->isDirty());

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    int                        asked = 0;
    const brepstudio::CloseQuestion cancel_question{
      [&asked](const vn::appfw::Document&) {
          ++asked;
          return brepstudio::KeepChangesAnswer::Cancel;
      },
      [](vn::appfw::Document&) { return vn::appfw::CloseAnswer::allow(); }};
    const vn::appfw::CloseAnswer cancelled =
      brepstudio::askToQuit(fixture.documents_, commands, cancel_question);
    EXPECT_FALSE(cancelled.allowed);
    EXPECT_TRUE(cancelled.reason.empty());
    EXPECT_EQ(asked, 1) << "the dirty document was asked once";
    EXPECT_EQ(fixture.documents_.documents().size(), 1u);

    const brepstudio::CloseQuestion discard_question{
      [&asked](const vn::appfw::Document&) {
          ++asked;
          return brepstudio::KeepChangesAnswer::Discard;
      },
      [](vn::appfw::Document&) { return vn::appfw::CloseAnswer::allow(); }};
    const vn::appfw::CloseAnswer discarded =
      brepstudio::askToQuit(fixture.documents_, commands, discard_question);
    EXPECT_TRUE(discarded.allowed);
    EXPECT_EQ(asked, 2);
    EXPECT_EQ(fixture.documents_.documents().size(), 1u) << "quit asks; it does not itself close the document";
}

TEST(SelectionDomainsTest, BrepViewOffersOrderedOptionsAndAnnouncesActiveDomain)
{
    BrepStudioFixture fixture;
    BrepDocument* document = fixture.open(makeBoxScene(1));
    ASSERT_NE(document, nullptr);
    ASSERT_NE(fixture.view_, nullptr);

    auto* ability = dynamic_cast<vn::appfw::gui::SelectionDomains*>(fixture.view_);
    ASSERT_NE(ability, nullptr);

    const std::span<const vn::appfw::gui::SelectionDomainOption> options = ability->selectionDomains();
    ASSERT_EQ(options.size(), 4u);
    EXPECT_EQ(options[0].id, vn::String(u8"part"));
    EXPECT_EQ(options[1].id, vn::String(u8"face"));
    EXPECT_EQ(options[2].id, vn::String(u8"edge"));
    EXPECT_EQ(options[3].id, vn::String(u8"body"));
    EXPECT_EQ(options[0].label, vn::appfw::translate("brepstudio", "Part"));
    EXPECT_EQ(options[1].label, vn::appfw::translate("brepstudio", "Face"));
    EXPECT_EQ(options[2].label, vn::appfw::translate("brepstudio", "Edge"));
    EXPECT_EQ(options[3].label, vn::appfw::translate("brepstudio", "Body"));
    for (const vn::appfw::gui::SelectionDomainOption& option : options) {
        EXPECT_FALSE(option.icon.isNull()) << "every offered domain carries its picker icon";
    }

    // First non-empty display switches from Occurrence to Face, and the ability reports that offered id.
    EXPECT_EQ(ability->activeSelectionDomain(), vn::String(u8"face"));
    EXPECT_EQ(fixture.view_->activeDomain(), SelectionDomain::Face);

    std::vector<vn::String> seen;
    auto connection = ability->activeSelectionDomainChanged.connect(
      [&seen](vn::appfw::gui::SelectionDomains& sender, vn::EventArgs&) { seen.push_back(sender.activeSelectionDomain()); });

    EXPECT_TRUE(ability->setActiveSelectionDomain(u8"edge"));
    EXPECT_EQ(ability->activeSelectionDomain(), vn::String(u8"edge"));
    EXPECT_EQ(fixture.view_->activeDomain(), SelectionDomain::Edge);
    ASSERT_EQ(seen.size(), 1u);
    EXPECT_EQ(seen.back(), vn::String(u8"edge"));

    // Already active is a successful no-op without an event.
    EXPECT_TRUE(ability->setActiveSelectionDomain(u8"edge"));
    EXPECT_EQ(seen.size(), 1u);

    // Empty and unknown or unoffered ids are refused and leave state unchanged.
    EXPECT_FALSE(ability->setActiveSelectionDomain(vn::String()));
    EXPECT_FALSE(ability->setActiveSelectionDomain(u8"vertex"));
    EXPECT_FALSE(ability->setActiveSelectionDomain(u8"no-such-domain"));
    EXPECT_EQ(fixture.view_->activeDomain(), SelectionDomain::Edge);
    EXPECT_EQ(seen.size(), 1u);

    // An internal unoffered domain reports an empty active id and still announces the state change.
    fixture.view_->setActiveDomain(SelectionDomain::Vertex);
    EXPECT_EQ(fixture.view_->activeDomain(), SelectionDomain::Vertex);
    EXPECT_TRUE(ability->activeSelectionDomain().empty());
    ASSERT_EQ(seen.size(), 2u);
    EXPECT_TRUE(seen.back().empty());

    EXPECT_TRUE(ability->setActiveSelectionDomain(u8"body"));
    EXPECT_EQ(fixture.view_->activeDomain(), SelectionDomain::Body);
    EXPECT_EQ(seen.size(), 3u);
    EXPECT_EQ(seen.back(), vn::String(u8"body"));

    // Keys 1..N follow the option table order.
    BrepStudioFixture::pressKey(*fixture.view_, vn::windowing::KeyCode::D1);
    EXPECT_EQ(fixture.view_->activeDomain(), SelectionDomain::Occurrence);
    EXPECT_EQ(seen.size(), 4u);
    EXPECT_EQ(seen.back(), vn::String(u8"part"));
    BrepStudioFixture::pressKey(*fixture.view_, vn::windowing::KeyCode::D2);
    EXPECT_EQ(fixture.view_->activeDomain(), SelectionDomain::Face);
    EXPECT_EQ(seen.size(), 5u);
    EXPECT_EQ(seen.back(), vn::String(u8"face"));
    BrepStudioFixture::pressKey(*fixture.view_, vn::windowing::KeyCode::D3);
    EXPECT_EQ(fixture.view_->activeDomain(), SelectionDomain::Edge);
    EXPECT_EQ(seen.size(), 6u);
    EXPECT_EQ(seen.back(), vn::String(u8"edge"));
    BrepStudioFixture::pressKey(*fixture.view_, vn::windowing::KeyCode::D4);
    EXPECT_EQ(fixture.view_->activeDomain(), SelectionDomain::Body);
    EXPECT_EQ(seen.size(), 7u);
    EXPECT_EQ(seen.back(), vn::String(u8"body"));

    // A selection click that switches domains announces the one active-domain change through the ability.
    BrepStudioFixture::pressKey(*fixture.view_, vn::windowing::KeyCode::D2);
    ASSERT_EQ(fixture.view_->activeDomain(), SelectionDomain::Face);
    const std::size_t before_click = seen.size();
    fixture.view_->selectOccurrence(BrepStudioFixture::nodePath(1u), SelectionMode::Replace);
    EXPECT_EQ(fixture.view_->activeDomain(), SelectionDomain::Occurrence);
    EXPECT_EQ(seen.size(), before_click + 1u);
    EXPECT_EQ(seen.back(), vn::String(u8"part"));
}

TEST(BrepStudioTest, DisplayPrecisionConfigFeedsReadParametersAndDocumentOptions)
{
    vn::appfw::ConfigRegistry registry;
    ASSERT_TRUE(registerBrepDisplayConfig(registry));
    ASSERT_TRUE(registerBrepDisplayConfig(registry)) << "registration is idempotent";

    const auto* deflection_item = registry.item(vn::String(kDisplayDeflectionKey));
    const auto* angle_item      = registry.item(vn::String(kDisplayAngleKey));
    ASSERT_NE(deflection_item, nullptr);
    ASSERT_NE(angle_item, nullptr);
    ASSERT_TRUE(deflection_item->hasDefault());
    EXPECT_DOUBLE_EQ(deflection_item->defaultDouble(), 1.0);
    EXPECT_DOUBLE_EQ(angle_item->defaultDouble(), 0.5);
    ASSERT_TRUE(deflection_item->hasRange());
    EXPECT_DOUBLE_EQ(deflection_item->minDouble(), kMinimumDisplayPrecision);
    EXPECT_DOUBLE_EQ(deflection_item->maxDouble(), kMaximumDisplayDeflection);
    ASSERT_TRUE(angle_item->hasRange());
    EXPECT_DOUBLE_EQ(angle_item->maxDouble(), kMaximumDisplayAngle);

    const vn::appfw::CommandParameterSet declaration = brepReadParameters();
    ASSERT_EQ(declaration.parameters.size(), 2u);
    EXPECT_EQ(declaration.parameters[0].name, vn::String(u8"deflection"));
    EXPECT_EQ(declaration.parameters[1].name, vn::String(u8"angle"));
    EXPECT_EQ(declaration.parameters[0].kind, vn::appfw::CommandParameterKind::Double);
    EXPECT_EQ(declaration.parameters[1].kind, vn::appfw::CommandParameterKind::Double);
    EXPECT_FALSE(declaration.parameters[0].required);
    EXPECT_FALSE(declaration.parameters[1].required);
    ASSERT_TRUE(declaration.parameters[0].default_value.has_value());
    EXPECT_DOUBLE_EQ(*declaration.parameters[0].default_value->doubleValue(), 1.0);
    ASSERT_TRUE(declaration.parameters[1].default_value.has_value());
    EXPECT_DOUBLE_EQ(*declaration.parameters[1].default_value->doubleValue(), 0.5);
    EXPECT_EQ(deflection_item->label(), declaration.parameters[0].label)
      << "settings and read-parameter metadata come from one field table";
    EXPECT_EQ(deflection_item->description(), declaration.parameters[0].description);
    EXPECT_EQ(angle_item->label(), declaration.parameters[1].label);
    EXPECT_EQ(angle_item->description(), declaration.parameters[1].description);

    vn::appfw::ConfigManager config;
    config.setDouble(vn::String(kDisplayDeflectionKey), 0.25);
    config.setDouble(vn::String(kDisplayAngleKey), 0.4);
    const vn::brep::TessellationOptions configured_options = brepDisplayOptions(&config);
    EXPECT_DOUBLE_EQ(configured_options.deflection, 0.25);
    EXPECT_DOUBLE_EQ(configured_options.angle, 0.4);
    EXPECT_TRUE(configured_options.edges);
    const vn::brep::TessellationOptions configured = brepTessellationOptions(brepReadDefaults(&config));
    EXPECT_DOUBLE_EQ(configured.deflection, 0.25);
    EXPECT_DOUBLE_EQ(configured.angle, 0.4);
    EXPECT_TRUE(configured.edges);
    const vn::brep::TessellationOptions read_round_trip = brepTessellationOptions(brepReadValues(configured));
    EXPECT_DOUBLE_EQ(read_round_trip.deflection, 0.25);
    EXPECT_DOUBLE_EQ(read_round_trip.angle, 0.4);
    EXPECT_TRUE(read_round_trip.edges);

    // Hand-edited invalid config values fall back to the tessellation defaults independently.
    config.setDouble(vn::String(kDisplayDeflectionKey), -1.0);
    config.setDouble(vn::String(kDisplayAngleKey), 10.0);
    const vn::brep::TessellationOptions fallback = brepTessellationOptions(brepReadDefaults(&config));
    EXPECT_DOUBLE_EQ(fallback.deflection, 1.0);
    EXPECT_DOUBLE_EQ(fallback.angle, 0.5);
    EXPECT_TRUE(fallback.edges);

    // A document payload carries and preserves the chosen projection options.
    BoxScene scene = makeBoxScene(1);
    brepstudio::kit::BrepDocumentPayload payload;
    payload.display_name         = vn::String::fromUtf8("configured scene");
    payload.assembly             = std::move(scene.assembly);
    payload.display              = std::move(scene.display);
    payload.tessellation_options = configured;
    std::unique_ptr<vn::appfw::Document> opened = openBrepDocumentPayload(payload);
    ASSERT_NE(opened, nullptr);
    const auto* document = dynamic_cast<const BrepDocument*>(opened.get());
    ASSERT_NE(document, nullptr);
    EXPECT_DOUBLE_EQ(document->tessellationOptions().deflection, 0.25);
    EXPECT_DOUBLE_EQ(document->tessellationOptions().angle, 0.4);
    EXPECT_TRUE(document->tessellationOptions().edges);
    const std::unique_ptr<vn::Object> content = brepDocumentPayload(*document);
    ASSERT_NE(content, nullptr);
    const auto* round_trip = vn::obj_cast<brepstudio::kit::BrepDocumentPayload>(content.get());
    ASSERT_NE(round_trip, nullptr);
    EXPECT_DOUBLE_EQ(round_trip->tessellation_options.deflection, 0.25);
    EXPECT_DOUBLE_EQ(round_trip->tessellation_options.angle, 0.4);
}

TEST(BrepStudioTest, ConfigDefaultsReachPreparedReadParametersAndReloadKeepsDocumentOptions)
{
    if (vn::brepio::BrepLoader::supportedExtensions().empty()) {
        GTEST_SKIP() << "B-rep read/reload needs the backend";
    }
    BrepStudioFixture fixture;
    fixture.config_.setDouble(vn::String(kDisplayDeflectionKey), 0.2);
    fixture.config_.setDouble(vn::String(kDisplayAngleKey), 0.3);

    const std::filesystem::path path =
      std::filesystem::temp_directory_path() / "vine_brepstudio_display_options_reload.step";
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    const vn::sptr<vn::models::BrepShape> shape = vn::brep::makeBrep(vn::models::Box(2.0f, 2.0f, 2.0f));
    ASSERT_NE(shape, nullptr);
    ASSERT_EQ(vn::brepio::BrepExporter().exportAs(*shape, vn::brepio::BrepFormat::Step, path), vn::io::IoError::Ok);

    // The prepared declaration pre-fills the configured defaults for the dialog/non-interactive path.
    const std::optional<vn::appfw::DocumentFormatReader> reader =
      fixture.documents_.readerForFormat(vn::String(BrepDocument::kTypeId), vn::String(u8"step"));
    ASSERT_TRUE(reader.has_value());
    const vn::appfw::DocumentReadPreparation prepared = fixture.documents_.prepareReadParameters(*reader);
    ASSERT_TRUE(prepared.problem.empty()) << prepared.problem.as_std_str();
    ASSERT_EQ(prepared.declaration.parameters.size(), 2u);
    ASSERT_TRUE(prepared.declaration.parameters[0].default_value.has_value());
    EXPECT_DOUBLE_EQ(*prepared.declaration.parameters[0].default_value->doubleValue(), 0.2);
    ASSERT_TRUE(prepared.declaration.parameters[1].default_value.has_value());
    EXPECT_DOUBLE_EQ(*prepared.declaration.parameters[1].default_value->doubleValue(), 0.3);

    // Opening with explicit values stores those values in the payload/document, not the config defaults.
    const vn::appfw::CommandArguments explicit_values = vn::appfw::CommandArguments::fromValues({
      { vn::String(u8"deflection"), vn::appfw::CommandValue(0.75) },
      { vn::String(u8"angle"), vn::appfw::CommandValue(0.8) },
    });
    BrepDocument* document = fixture.openFormat(path, u8"step", explicit_values);
    ASSERT_NE(document, nullptr);
    EXPECT_DOUBLE_EQ(document->tessellationOptions().deflection, 0.75);
    EXPECT_DOUBLE_EQ(document->tessellationOptions().angle, 0.8);
    EXPECT_TRUE(document->tessellationOptions().edges);
    EXPECT_DOUBLE_EQ(document->editRequest().options.deflection, 0.75)
      << "edit re-projection uses the document's pinned options";

    // Reload keeps the document's options and does not prompt or take the current config values.
    auto* app_documents = vn::appfw::Application::current() != nullptr
                            ? vn::appfw::Application::current()->documentManager()
                            : nullptr;
    ASSERT_NE(app_documents, nullptr);
    if (!app_documents->isTypeRegistered(vn::String(BrepDocument::kTypeId))) {
        vn::appfw::DocumentTypeRegistration type;
        type.type_id = BrepDocument::kTypeId;
        type.content = brepDocumentPayload;
        ASSERT_TRUE(app_documents->registerType(type));
    }
    for (const vn::appfw::DocumentFormatRegistration& format :
         brepFormatRegistrations(vn::String(BrepDocument::kTypeId), nullptr)) {
        if (!app_documents->findFormat(format.type_id, format.name).has_value()) {
            ASSERT_TRUE(app_documents->registerFormat(format));
        }
    }
    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<ReloadDocumentCommand>(vn::String(u8"reload_document")));
    const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&fixture.window_);
    const vn::appfw::CommandResult reloaded = vn::appfw::MainThreadDispatcher::runToCompletion(
      commands.executeCommandAsync(vn::String(u8"reload_document"), target));
    EXPECT_EQ(reloaded.status(), vn::appfw::CommandStatus::Success) << reloaded.message().as_std_str();
    EXPECT_DOUBLE_EQ(document->tessellationOptions().deflection, 0.75);
    EXPECT_DOUBLE_EQ(document->tessellationOptions().angle, 0.8);
    EXPECT_TRUE(document->tessellationOptions().edges);

    // An edit keeps the same pinned options.
    const vn::sptr<const vn::brep::Body> body = document->assembly()->parts()[0]->bodies()[0];
    const vn::brep::ElementId removed = body->topology().element(vn::brep::ElementKind::Face, 0u);
    ASSERT_TRUE(document->deleteFaces(vn::brep::PartId(1u), vn::brep::BodyId(1u),
                                      std::span<const vn::brep::ElementId>(&removed, 1u))
                  .ok);
    EXPECT_DOUBLE_EQ(document->tessellationOptions().deflection, 0.75);
    EXPECT_DOUBLE_EQ(document->tessellationOptions().angle, 0.8);

    std::filesystem::remove(path, ignored);
}

namespace
{

vn::sptr<const vn::brep::Assembly> makeManyBodyBoxAssembly(const std::size_t body_count)
{
    vn::models::Box box(2.0f, 2.0f, 2.0f);
    box.setName(vn::String::fromUtf8("shared box shape"));
    const vn::sptr<vn::models::BrepShape> shape = vn::brep::makeBrep(box);
    if (shape == nullptr) {
        return {};
    }
    std::vector<vn::sptr<const vn::brep::Body>> bodies;
    bodies.reserve(body_count);
    for (std::size_t index = 0u; index < body_count; ++index) {
        const vn::sptr<const vn::brep::Body> body =
          vn::brep::makeBody(vn::brep::BodyId(static_cast<std::uint64_t>(index + 1u)), shape);
        if (body == nullptr) {
            return {};
        }
        bodies.push_back(body);
    }
    const auto part = vn::make_shared<vn::brep::Part>(vn::brep::PartId(1u), vn::String::fromUtf8("many bodies"),
                                                      std::move(bodies));
    vn::brep::Occurrence instance;
    instance.id     = vn::brep::OccurrenceId(1u);
    instance.name   = vn::String::fromUtf8("instance");
    instance.target = part->id();
    const auto root = vn::make_shared<vn::brep::AssemblyDefinition>(
      vn::brep::AssemblyId(1u), vn::String::fromUtf8("assembly"), std::vector<vn::brep::Occurrence>{ instance });
    return vn::make_shared<vn::brep::Assembly>(
      root->id(), std::vector<vn::sptr<const vn::brep::AssemblyDefinition>>{ root },
      std::vector<vn::sptr<const vn::brep::Part>>{ part });
}

std::vector<const vn::models::Mesh*> bodyChunkMeshes(const vn::brep::TessellatedAssembly& display,
                                                     const vn::brep::PartId part, const vn::brep::BodyId body)
{
    std::vector<const vn::models::Mesh*> meshes;
    for (const vn::brep::AssemblyBodyRecord& record : display.topology->bodies()) {
        if (record.part != part || record.body != body) {
            continue;
        }
        for (const std::uint32_t entry : record.entries) {
            if (entry < display.model->meshes().size()) {
                meshes.push_back(display.model->meshes()[entry].mesh.get());
            }
        }
        break;
    }
    return meshes;
}

} // namespace

TEST(BrepStudioTest, DocumentSizesTessellationCacheToInstalledAssemblyBodiesBeyondDefaultCapacity)
{
    constexpr std::size_t kBodyCount = 66u;
    const vn::sptr<const vn::brep::Assembly> assembly = makeManyBodyBoxAssembly(kBodyCount);
    if (assembly == nullptr) {
        GTEST_SKIP() << "a solid needs the backend";
    }
    vn::brep::TessellationOptions options;
    options.edges = false;
    const auto display = vn::brep::tessellateToAssembly(*assembly, options);
    ASSERT_NE(display.get(), nullptr);
    BrepDocument document(vn::String::fromUtf8("cache document"), assembly, display, options);
    ASSERT_EQ(document.bodyCount(), kBodyCount);

    const vn::sptr<const vn::brep::TessellatedAssembly> before = document.sharedDisplay();
    const vn::brep::BodyId edited_body(34u);
    const vn::brep::ElementId face =
      document.assembly()->parts()[0]->body(edited_body)->topology().element(vn::brep::ElementKind::Face, 0u);
    const kit::AssemblyEditResult edited = document.deleteFaces(
      vn::brep::PartId(1u), edited_body, std::span<const vn::brep::ElementId>(&face, 1u));
    ASSERT_TRUE(edited.ok) << edited.reason.as_std_str();
    const vn::sptr<const vn::brep::TessellatedAssembly> after = document.sharedDisplay();
    ASSERT_NE(after.get(), nullptr);

    for (std::size_t index = 0u; index < kBodyCount; ++index) {
        const vn::brep::BodyId body_id(static_cast<std::uint64_t>(index + 1u));
        const auto before_meshes = bodyChunkMeshes(*before, vn::brep::PartId(1u), body_id);
        const auto after_meshes  = bodyChunkMeshes(*after, vn::brep::PartId(1u), body_id);
        if (body_id == edited_body) {
            EXPECT_NE(after_meshes, before_meshes) << "the edited body is the one cache miss";
        }
        else {
            EXPECT_EQ(after_meshes, before_meshes)
              << "a document sized to its installed assembly retains and reuses every unchanged body beyond 64";
        }
    }
}

TEST(BrepStudioTest, DocumentEditReusesUnchangedBodiesForFirstMiddleAndLastEdits)
{
    constexpr std::size_t kBodyCount = 3u;
    const vn::sptr<const vn::brep::Assembly> assembly = makeManyBodyBoxAssembly(kBodyCount);
    if (assembly == nullptr) {
        GTEST_SKIP() << "a solid needs the backend";
    }
    vn::brep::TessellationOptions options;
    options.edges = false;
    const auto display = vn::brep::tessellateToAssembly(*assembly, options);
    ASSERT_NE(display.get(), nullptr);
    BrepDocument document(vn::String::fromUtf8("edit cache"), assembly, display, options);
    ASSERT_EQ(document.bodyCount(), kBodyCount);

    for (const vn::brep::BodyId target : { vn::brep::BodyId(1u), vn::brep::BodyId(2u), vn::brep::BodyId(3u) }) {
        const vn::sptr<const vn::brep::TessellatedAssembly> before = document.sharedDisplay();
        const vn::rptr<const vn::brep::Body> target_body = document.assembly()->parts()[0]->body(target);
        ASSERT_NE(target_body, nullptr);
        const vn::brep::ElementId face = target_body->topology().element(vn::brep::ElementKind::Face, 0u);
        const kit::AssemblyEditResult edited = document.deleteFaces(
          vn::brep::PartId(1u), target, std::span<const vn::brep::ElementId>(&face, 1u));
        ASSERT_TRUE(edited.ok) << edited.reason.as_std_str();
        const vn::sptr<const vn::brep::TessellatedAssembly> after = document.sharedDisplay();
        ASSERT_NE(after.get(), nullptr);
        for (std::size_t index = 0u; index < kBodyCount; ++index) {
            const vn::brep::BodyId body_id(static_cast<std::uint64_t>(index + 1u));
            const auto before_meshes = bodyChunkMeshes(*before, vn::brep::PartId(1u), body_id);
            const auto after_meshes  = bodyChunkMeshes(*after, vn::brep::PartId(1u), body_id);
            if (body_id == target) {
                EXPECT_NE(after_meshes, before_meshes);
            }
            else {
                EXPECT_EQ(after_meshes, before_meshes)
                  << "editing a first, middle or last body keeps every unchanged body cached";
            }
        }
    }
}
