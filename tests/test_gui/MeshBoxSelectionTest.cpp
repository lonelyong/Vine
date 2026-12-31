#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <vine/Object.hpp>
#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandAvailability.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/gui/CentralDocumentHost.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <vine/appfw/gui/DocumentViewRegistry.hpp>
#include <vine/appfw/gui/DockPanelToggles.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonBar.hpp>
#include <vine/appfw/gui/RibbonGroup.hpp>
#include <vine/appfw/gui/RibbonTab.hpp>
#include <vine/appfw/gui/StatusBar.hpp>
#include <vine/appfw/gui/StatusBarItem.hpp>
#include <vine/graphics/BuiltinPipeline.hpp>
#include <vine/graphics/Camera.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/CameraSnapshot.hpp>
#include <vine/graphics/FrameContext.hpp>
#include <vine/graphics/PassChain.hpp>
#include <vine/graphics/PassDesc.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/SceneView.hpp>
#include <vine/graphics/Tool.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/math/Rect2.hpp>
#include <vine/math/Vector2.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/models/LineMesh.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/QuadMesh.hpp>
#include <vine/models/TriangleMesh.hpp>
#include <vine/windowing/InputEvent.hpp>

#include <QAction>
#include <QKeySequence>
#include <QMenu>
#include <QToolButton>
#include <QWidget>

#include "MeshRegionOverlay.hpp"
#include "MeshRegionSelection.hpp"
#include "MeshAvailabilityRefresh.hpp"
#include "MeshRenderView.hpp"
#include "MeshSelectionTool.hpp"
#include "MeshSelectionToolStatusPresenter.hpp"
#include "MeshShortcuts.hpp"
#include "MeshStudioRibbon.hpp"
#include "commands/BoxSelectCommand.hpp"
#include "commands/ClickSelectCommand.hpp"
#include "MeshDocument.hpp"
#include "MeshPickTool.hpp"

namespace
{

namespace kit = meshstudio::kit;

constexpr const char8_t* kMeshType = meshstudio::MeshDocument::kTypeId;

vn::sptr<vn::models::TriangleMesh> makeTriangleMesh(const vn::math::Vec3f& a, const vn::math::Vec3f& b,
                                                    const vn::math::Vec3f& c)
{
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ a, b, c });
    return mesh;
}

vn::sptr<vn::models::Model> makeTwoNodeModel()
{
    auto model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node root;
    root.name     = u8"root";
    root.children = { 1u, 2u };
    vn::models::Model::Node left;
    left.name   = u8"left";
    left.meshes = { 0u };
    vn::models::Model::Node right;
    right.name   = u8"right";
    right.meshes = { 1u };
    vn::models::Model::Entry left_entry;
    left_entry.mesh = makeTriangleMesh({ -1.5F, -1.0F, 0.0F }, { -0.5F, -1.0F, 0.0F }, { -1.0F, 1.0F, 0.0F });
    vn::models::Model::Entry right_entry;
    right_entry.mesh = makeTriangleMesh({ 0.5F, -1.0F, 0.0F }, { 1.5F, -1.0F, 0.0F }, { 1.0F, 1.0F, 0.0F });
    model->setNodes({ root, left, right });
    model->setMeshes({ left_entry, right_entry });
    model->setRoot(0u);
    return model;
}

vn::sptr<vn::models::Model> makeLineOnlyModel()
{
    auto model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node root;
    root.name     = u8"root";
    root.children = { 1u };
    vn::models::Model::Node node;
    node.name   = u8"line";
    node.meshes = { 0u };
    auto line = vn::make_shared<vn::models::LineMesh>();
    line->setPositions({ { -1.0F, 0.0F, 0.0F }, { 1.0F, 0.0F, 0.0F } });
    line->setIndices({ 0u, 1u });
    vn::models::Model::Entry entry;
    entry.mesh = line;
    model->setNodes({ root, node });
    model->setMeshes({ entry });
    model->setRoot(0u);
    return model;
}

vn::sptr<vn::models::Model> makeStructuralModel()
{
    auto model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node root;
    root.name     = u8"root";
    root.children = { 1u };
    vn::models::Model::Node node;
    node.name = u8"empty";
    model->setNodes({ root, node });
    model->setRoot(0u);
    return model;
}

vn::math::Mat4d translation(double x, double y, double z)
{
    // Logical row-major layout: translation sits in the fourth column of the affine matrix.
    return vn::math::Mat4d(1.0, 0.0, 0.0, x, 0.0, 1.0, 0.0, y, 0.0, 0.0, 1.0, z, 0.0, 0.0, 0.0, 1.0);
}

vn::sptr<vn::models::Model> makeSharedNodeModel()
{
    auto model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node root;
    root.children = { 1u, 2u };
    vn::models::Model::Node left;
    left.transform = translation(-1.5, 0.0, 0.0);
    left.children  = { 3u };
    vn::models::Model::Node right;
    right.transform = translation(1.2, 0.0, 0.0);
    right.children  = { 3u };
    vn::models::Model::Node shared;
    shared.meshes = { 0u };
    vn::models::Model::Entry entry;
    entry.mesh = makeTriangleMesh({ 0.0F, 0.0F, 0.0F }, { 0.4F, 0.0F, 0.0F }, { 0.0F, 0.4F, 0.0F });
    model->setNodes({ root, left, right, shared });
    model->setMeshes({ entry });
    model->setRoot(0u);
    return model;
}

vn::sptr<vn::models::Model> makeParentAndSharedChildModel()
{
    auto parent_mesh = makeTriangleMesh({ 0.0F, 0.0F, 0.0F }, { 0.4F, 0.0F, 0.0F }, { 0.0F, 0.4F, 0.0F });
    parent_mesh->setName(u8"parent_mesh");
    auto child_mesh = makeTriangleMesh({ 0.0F, 0.0F, 0.0F }, { 0.4F, 0.0F, 0.0F }, { 0.0F, 0.4F, 0.0F });
    child_mesh->setName(u8"child_mesh");

    auto model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node root;
    root.children = { 1u, 2u };
    vn::models::Model::Node left;
    left.transform = translation(-1.5, 0.0, 0.0);
    left.meshes    = { 0u };
    left.children  = { 3u };
    vn::models::Model::Node right;
    right.transform = translation(1.2, 0.0, 0.0);
    right.meshes    = { 0u };
    right.children  = { 3u };
    vn::models::Model::Node shared;
    shared.meshes = { 1u };
    vn::models::Model::Entry parent_entry;
    parent_entry.mesh = parent_mesh;
    vn::models::Model::Entry child_entry;
    child_entry.mesh = child_mesh;
    model->setNodes({ root, left, right, shared });
    model->setMeshes({ parent_entry, child_entry });
    model->setRoot(0u);
    return model;
}

vn::sptr<vn::models::Model> makeQuadModel()
{
    auto quad = vn::make_shared<vn::models::QuadMesh>();
    quad->setPositions({ { -0.5F, -0.5F, 0.0F },
                         { 0.5F, -0.5F, 0.0F },
                         { -0.5F, 0.5F, 0.0F },
                         { 0.5F, 0.5F, 0.0F } });
    quad->setIndices({ 0u, 1u, 3u, 2u });
    auto model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node root;
    root.children = { 1u };
    vn::models::Model::Node node;
    node.meshes = { 0u };
    vn::models::Model::Entry entry;
    entry.mesh = quad;
    model->setNodes({ root, node });
    model->setMeshes({ entry });
    model->setRoot(0u);
    return model;
}

struct BoxPayload : public vn::Object {
    VN_OBJECT_META_DECL;

    vn::String                  name;
    vn::sptr<vn::models::Model> model;
};

VN_OBJECT_META_IMPL(BoxPayload, vn::Object)

struct BoxHost {
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;
    vn::appfw::gui::CentralDocumentHost* host{ nullptr };
    meshstudio::MeshDocument*            document{ nullptr };
    meshstudio::MeshRenderView*          view{ nullptr };

    bool open(vn::sptr<vn::models::Model> model)
    {
        auto* docks = window.dockPanelManager();
        if (docks == nullptr) {
            return false;
        }
        if (!documents.isTypeRegistered(kMeshType)) {
            vn::appfw::DocumentTypeRegistration registration;
            registration.type_id = kMeshType;
            if (!documents.registerType(registration)) {
                return false;
            }
        }
        if (!documents.registerOpener<BoxPayload>({
              .type_id = kMeshType,
              .open    = [](const BoxPayload& payload) -> std::unique_ptr<vn::appfw::Document> {
                  return std::make_unique<meshstudio::MeshDocument>(payload.name,
                                                                    vn::sptr<vn::models::Model>(payload.model));
              },
            })) {
            return false;
        }
        if (!views.registerView(kMeshType, meshstudio::createRenderView)) {
            return false;
        }
        host = new vn::appfw::gui::CentralDocumentHost(documents, views, *docks);
        BoxPayload payload;
        payload.name  = u8"box";
        payload.model = std::move(model);
        vn::appfw::Document* opened = documents.open(&payload);
        if (opened == nullptr || !documents.setCurrent(opened)) {
            return false;
        }
        document = dynamic_cast<meshstudio::MeshDocument*>(opened);
        view     = dynamic_cast<meshstudio::MeshRenderView*>(host->currentView());
        if (document == nullptr || view == nullptr) {
            return false;
        }
        view->activate();
        setCamera(*view);
        return true;
    }

    static void setCamera(meshstudio::MeshRenderView& target)
    {
        const auto scene_view = target.renderControl()->view();
        if (scene_view == nullptr) {
            return;
        }
        const auto camera = scene_view->camera();
        camera->lookAt(vn::math::Vec3d(0.0, 0.0, 7.0), vn::math::Vec3d(0.0, 0.0, 0.0), vn::math::Vec3d(0.0, 1.0, 0.0));
        camera->setOrthographic(-2.0, 2.0, -2.0, 2.0, 0.1, 100.0);
        camera->setAspect(1.0);
        scene_view->resize(400, 400, 1.0);
    }

    ~BoxHost()
    {
        delete host;
    }
};

double pixelX(double world_x)
{
    return 199.5 + 100.0 * world_x;
}

double pixelY(double world_y)
{
    return 199.5 - 100.0 * world_y;
}

vn::math::Rect2d windowRect(double xmin, double ymin, double xmax, double ymax)
{
    return vn::math::Rect2d(pixelX(xmin), pixelY(ymax), pixelX(xmax), pixelY(ymin));
}

class ViewFactsContext final : public vn::graphics::ToolContext {
  public:
    ViewFactsContext(meshstudio::MeshRenderView& view)
    {
        const auto scene_view = view.renderControl()->view();
        camera_ = scene_view->camera().get();
        scene_  = scene_view->scene().get();
        extent_ = vn::math::Vec2i(scene_view->areaWidth(), scene_view->areaHeight());
        presented_ = scene_view->presentedCamera();
    }

  public:
    vn::rptr<vn::graphics::Camera> camera() const override
    {
        return camera_;
    }

    vn::rptr<vn::graphics::Scene> scene() const override
    {
        return scene_;
    }

    vn::math::Vec2i pixelExtent() const override
    {
        return extent_;
    }

    const vn::graphics::CameraSnapshot& presentedCamera() const override
    {
        return presented_;
    }

  private:
    vn::rptr<vn::graphics::Camera> camera_{ nullptr };
    vn::rptr<vn::graphics::Scene>  scene_{ nullptr };
    vn::math::Vec2i                extent_{};
    vn::graphics::CameraSnapshot   presented_{};
};

vn::windowing::MouseEvent pressEvent(double x, double y, vn::windowing::ModifierKey modifiers = vn::windowing::ModifierKey::None)
{
    vn::windowing::MouseEvent event;
    event.button    = vn::windowing::MouseButton::Left;
    event.modifiers = modifiers;
    event.x         = x;
    event.y         = y;
    event.pressed   = true;
    return event;
}

vn::windowing::MouseEvent moveEvent(double x, double y, vn::windowing::ModifierKey modifiers = vn::windowing::ModifierKey::None)
{
    vn::windowing::MouseEvent event;
    event.button    = vn::windowing::MouseButton::None;
    event.modifiers = modifiers;
    event.x         = x;
    event.y         = y;
    event.pressed   = false;
    return event;
}

vn::windowing::MouseEvent releaseEvent(double x, double y,
                                      vn::windowing::ModifierKey modifiers = vn::windowing::ModifierKey::None)
{
    vn::windowing::MouseEvent event;
    event.button    = vn::windowing::MouseButton::Left;
    event.modifiers = modifiers;
    event.x         = x;
    event.y         = y;
    event.pressed   = false;
    return event;
}

void click(meshstudio::MeshRenderView& view, double x, double y,
           vn::windowing::ModifierKey modifiers = vn::windowing::ModifierKey::None)
{
    const auto scene_view = view.renderControl()->view();
    scene_view->pushEvent(pressEvent(x, y, modifiers));
    scene_view->pushEvent(releaseEvent(x, y, modifiers));
}

void dragBox(meshstudio::MeshRenderView& view, const vn::math::Rect2d& rect, const bool rightward = true,
             vn::windowing::ModifierKey modifiers = vn::windowing::ModifierKey::None)
{
    const auto scene_view = view.renderControl()->view();
    const double start_x  = rightward ? rect.xmin : rect.xmax;
    const double end_x    = rightward ? rect.xmax : rect.xmin;
    scene_view->pushEvent(pressEvent(start_x, rect.ymin, modifiers));
    scene_view->pushEvent(moveEvent((start_x + end_x) * 0.5, (rect.ymin + rect.ymax) * 0.5, modifiers));
    scene_view->pushEvent(moveEvent(end_x, rect.ymax, modifiers));
    scene_view->pushEvent(releaseEvent(end_x, rect.ymax, modifiers));
}

std::vector<std::uint32_t> nodesOf(meshstudio::MeshRenderView& view)
{
    const auto span = view.selectedNodes();
    return { span.begin(), span.end() };
}

std::vector<kit::TriangleRef> trianglesOf(meshstudio::MeshRenderView& view)
{
    const auto span = view.selectedTriangles();
    return { span.begin(), span.end() };
}

meshstudio::MeshRegionOverlay* overlayOf(meshstudio::MeshRenderView& view)
{
    const auto chain = view.renderControl()->view()->chain();
    if (chain == nullptr) {
        return nullptr;
    }
    return vn::obj_cast<meshstudio::MeshRegionOverlay>(
      chain->overlayContent(vn::String(meshstudio::kRegionOverlayRole)));
}

bool editRootName(meshstudio::MeshDocument& document)
{
    meshstudio::MeshDocument::EditRequest request = document.beginEdit();
    if (request.model == nullptr) {
        return false;
    }
    auto nodes = request.model->nodes();
    if (nodes.empty()) {
        return false;
    }
    nodes[0].name = u8"edited";
    request.model->setNodes(std::move(nodes));
    return document.commitEdit(request, request.model);
}

} // namespace

TEST(MeshBoxSelectionTest, SelectInRegionAppliesAllModesAndTheSharedExclusiveDomainRules)
{
    BoxHost host;
    ASSERT_TRUE(host.open(makeTwoNodeModel()));
    const auto context = ViewFactsContext(*host.view);
    const vn::math::Rect2d left  = windowRect(-1.6, -1.1, -0.4, 1.1);
    const vn::math::Rect2d right = windowRect(0.4, -1.1, 1.6, 1.1);
    const vn::math::Rect2d empty = windowRect(-0.2, -0.2, 0.2, 0.2);

    meshstudio::MeshRegionRequest request;
    request.domain = meshstudio::SelectionDomain::Node;
    request.rule   = meshstudio::MeshRegionRule::Enclosed;

    request.rect = left;
    host.view->selectInRegion(context, request, meshstudio::SelectionMode::Replace);
    EXPECT_EQ(nodesOf(*host.view), (std::vector<std::uint32_t>{ 1u }));
    EXPECT_EQ(host.view->activeDomain(), meshstudio::SelectionDomain::Node);

    request.rect = right;
    host.view->selectInRegion(context, request, meshstudio::SelectionMode::Add);
    EXPECT_EQ(nodesOf(*host.view), (std::vector<std::uint32_t>{ 1u, 2u }));
    host.view->selectInRegion(context, request, meshstudio::SelectionMode::Toggle);
    EXPECT_EQ(nodesOf(*host.view), (std::vector<std::uint32_t>{ 1u }));
    host.view->selectInRegion(context, request, meshstudio::SelectionMode::Remove);
    EXPECT_EQ(nodesOf(*host.view), (std::vector<std::uint32_t>{ 1u }));

    // A Node-mode triangle chord is dropped by a Node Replace, while Remove leaves the chord and domain untouched.
    click(*host.view, 100.0, 200.0, vn::windowing::ModifierKey::Control);
    ASSERT_EQ(host.view->activeDomain(), meshstudio::SelectionDomain::Node);
    ASSERT_EQ(host.view->selectedTriangles().size(), 1u);
    EXPECT_TRUE(host.view->selectedNodes().empty());

    request.rect = right;
    host.view->selectInRegion(context, request, meshstudio::SelectionMode::Remove);
    EXPECT_EQ(host.view->activeDomain(), meshstudio::SelectionDomain::Node);
    EXPECT_EQ(host.view->selectedTriangles().size(), 1u);
    EXPECT_TRUE(host.view->selectedNodes().empty());

    request.rect = left;
    host.view->selectInRegion(context, request, meshstudio::SelectionMode::Replace);
    EXPECT_EQ(nodesOf(*host.view), (std::vector<std::uint32_t>{ 1u }));
    EXPECT_TRUE(host.view->selectedTriangles().empty());

    // Empty Replace clears the target domain through the existing rule.
    request.rect = empty;
    host.view->selectInRegion(context, request, meshstudio::SelectionMode::Replace);
    EXPECT_TRUE(host.view->selectedNodes().empty());
    EXPECT_EQ(host.view->activeDomain(), meshstudio::SelectionDomain::Node);

    // Triangle domain + Crossing: a leftward drag selects the triangles touching the rectangle, not the nodes.
    host.view->setActiveDomain(meshstudio::SelectionDomain::Triangle);
    request.domain = meshstudio::SelectionDomain::Triangle;
    request.rule   = meshstudio::MeshRegionRule::Crossing;
    request.rect   = left;
    host.view->selectInRegion(context, request, meshstudio::SelectionMode::Replace);
    ASSERT_EQ(trianglesOf(*host.view).size(), 1u);
    EXPECT_EQ(trianglesOf(*host.view)[0].entry, 0u);
    EXPECT_TRUE(host.view->selectedNodes().empty());
    EXPECT_EQ(host.view->activeDomain(), meshstudio::SelectionDomain::Triangle);
}

TEST(MeshBoxSelectionTest, SelectInRegionRefreshesHighlightsSignalsAndLeavesTheDocumentClean)
{
    BoxHost host;
    ASSERT_TRUE(host.open(makeTwoNodeModel()));
    const auto context = ViewFactsContext(*host.view);
    int        node_signals = 0;
    int        triangle_signals = 0;
    int        summary_signals = 0;
    auto       node_connection     = host.view->selectionChanged.connect([&](meshstudio::MeshRenderView&) { ++node_signals; });
    auto       triangle_connection = host.view->triangleSelectionChanged.connect([&](meshstudio::MeshRenderView&) { ++triangle_signals; });
    auto       summary_connection  = host.view->selectionSummaryChanged.connect([&](vn::appfw::gui::SelectionSummary&, vn::EventArgs&) { ++summary_signals; });

    meshstudio::MeshRegionRequest request;
    request.rect   = windowRect(-1.6, -1.1, -0.4, 1.1);
    request.rule   = meshstudio::MeshRegionRule::Enclosed;
    request.domain = meshstudio::SelectionDomain::Node;
    host.view->selectInRegion(context, request, meshstudio::SelectionMode::Replace);
    EXPECT_EQ(nodesOf(*host.view), (std::vector<std::uint32_t>{ 1u }));
    EXPECT_GT(node_signals, 0);
    EXPECT_GT(summary_signals, 0);
    EXPECT_FALSE(host.document->isDirty());
    EXPECT_EQ(host.document->undoDepth(), 0u);

    // The selected node's leaf carries the highlight binding and the other node's does not.
    const auto root = host.view->renderControl()->view()->scene()->root();
    ASSERT_NE(root, nullptr);
    std::vector<vn::sptr<vn::graphics::Geometry>> geometries;
    const auto collect = [&](auto&& self, const vn::sptr<vn::graphics::Node>& node) -> void {
        if (node == nullptr) {
            return;
        }
        if (const auto geometry = vn::dynamic_pointer_cast<vn::graphics::Geometry>(node); geometry != nullptr) {
            geometries.push_back(geometry);
            return;
        }
        if (const auto* group = dynamic_cast<const vn::graphics::Group*>(node.get())) {
            for (const auto& child : group->children()) {
                self(self, child);
            }
        }
    };
    collect(collect, root);
    ASSERT_GE(geometries.size(), 2U);
    int highlighted = 0;
    for (const auto& geometry : geometries) {
        const auto colour = geometry->material().resolved().base_color;
        if (colour.r > colour.b + 0.2F) {
            ++highlighted;
        }
    }
    EXPECT_EQ(highlighted, 1);
    EXPECT_FALSE(host.document->isDirty());

    host.view->setActiveDomain(meshstudio::SelectionDomain::Triangle);
    request.domain = meshstudio::SelectionDomain::Triangle;
    request.rect   = windowRect(-1.6, -1.1, -0.4, 1.1);
    host.view->selectInRegion(context, request, meshstudio::SelectionMode::Replace);
    EXPECT_GT(triangle_signals, 0);
    EXPECT_FALSE(host.document->isDirty());
    EXPECT_EQ(host.document->undoDepth(), 0u);
}

TEST(MeshBoxSelectionTest, GestureClaimsReleaseSlopModifiersDomainAndPreviewAgree)
{
    BoxHost host;
    ASSERT_TRUE(host.open(makeTwoNodeModel()));
    const auto scene_view = host.view->renderControl()->view();

    // The pure preview predicate is the one source of rectangle, rule and mode.
    const auto rightward = meshstudio::resolveBoxPreview({ 100.0, 200.0 }, { 150.0, 260.0 },
                                                         vn::windowing::ModifierKey::None);
    EXPECT_EQ(rightward.rule, meshstudio::MeshRegionRule::Enclosed);
    EXPECT_EQ(rightward.mode, meshstudio::SelectionMode::Replace);
    EXPECT_EQ(rightward.rect, vn::math::Rect2d(100.0, 200.0, 150.0, 260.0));
    const auto leftward = meshstudio::resolveBoxPreview({ 150.0, 260.0 }, { 100.0, 200.0 },
                                                        vn::windowing::ModifierKey::Shift);
    EXPECT_EQ(leftward.rule, meshstudio::MeshRegionRule::Crossing);
    EXPECT_EQ(leftward.mode, meshstudio::SelectionMode::Add);
    const auto vertical = meshstudio::resolveBoxPreview({ 100.0, 200.0 }, { 100.0, 260.0 },
                                                        vn::windowing::ModifierKey::Control);
    EXPECT_EQ(vertical.rule, meshstudio::MeshRegionRule::Crossing);
    EXPECT_EQ(vertical.mode, meshstudio::SelectionMode::Toggle);
    const auto remove_preview = meshstudio::resolveBoxPreview(
      { 100.0, 200.0 }, { 150.0, 260.0 },
      vn::windowing::ModifierKey::Control | vn::windowing::ModifierKey::Shift);
    EXPECT_EQ(remove_preview.mode, meshstudio::SelectionMode::Remove);

    int tool_signals = 0;
    auto connection = host.view->selectionToolChanged.connect([&](meshstudio::MeshRenderView&) { ++tool_signals; });
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Click);
    host.view->setSelectionTool(meshstudio::SelectionTool::Box);
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Box);
    host.view->setSelectionTool(meshstudio::SelectionTool::Box);
    EXPECT_EQ(tool_signals, 1);

    // Press and movement inside the slop change nothing; release within the slop is a click and the tool stays Box.
    const vn::math::Rect2d left = windowRect(-1.6, -1.1, -0.4, 1.1);
    scene_view->pushEvent(pressEvent(100.0, 200.0));
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Box);
    EXPECT_TRUE(host.view->selectedNodes().empty());
    scene_view->pushEvent(moveEvent(101.0, 200.5));
    EXPECT_EQ(overlayOf(*host.view) != nullptr ? overlayOf(*host.view)->hasPreview() : false, false);
    scene_view->pushEvent(releaseEvent(102.0, 201.0));
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Box)
      << "the tool is view state and survives the gesture";
    EXPECT_EQ(nodesOf(*host.view), (std::vector<std::uint32_t>{ 1u }))
      << "a release inside the slop runs ordinary click selection";

    // Rightward drag is Enclosed and commits exactly the preview value; the Box tool persists for the next drag.
    scene_view->pushEvent(pressEvent(left.xmin, left.ymin));
    scene_view->pushEvent(moveEvent(left.xmax, left.ymax));
    auto* overlay = overlayOf(*host.view);
    ASSERT_NE(overlay, nullptr);
    ASSERT_TRUE(overlay->hasPreview());
    const auto preview = *overlay->preview();
    EXPECT_EQ(preview.rule, meshstudio::MeshRegionRule::Enclosed);
    EXPECT_EQ(preview.mode, meshstudio::SelectionMode::Replace);
    EXPECT_EQ(preview.rect, left);
    scene_view->pushEvent(releaseEvent(left.xmax, left.ymax));
    EXPECT_FALSE(overlay->hasPreview());
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Box);
    EXPECT_EQ(nodesOf(*host.view), (std::vector<std::uint32_t>{ 1u }));

    // Leftward drag is Crossing; Shift chooses Add; Ctrl chooses Toggle; Ctrl+Shift chooses Remove.
    host.view->selectNode(2u);
    scene_view->pushEvent(pressEvent(left.xmax, left.ymin, vn::windowing::ModifierKey::Shift));
    scene_view->pushEvent(moveEvent(left.xmin, left.ymax, vn::windowing::ModifierKey::Shift));
    ASSERT_TRUE(overlay->hasPreview());
    EXPECT_EQ(overlay->preview()->rule, meshstudio::MeshRegionRule::Crossing);
    EXPECT_EQ(overlay->preview()->mode, meshstudio::SelectionMode::Add);
    scene_view->pushEvent(releaseEvent(left.xmin, left.ymax, vn::windowing::ModifierKey::Shift));
    EXPECT_EQ(nodesOf(*host.view), (std::vector<std::uint32_t>{ 1u, 2u }));

    scene_view->pushEvent(pressEvent(left.xmin, left.ymin, vn::windowing::ModifierKey::Control));
    scene_view->pushEvent(moveEvent(left.xmax, left.ymax, vn::windowing::ModifierKey::Control));
    ASSERT_TRUE(overlay->hasPreview());
    EXPECT_EQ(overlay->preview()->mode, meshstudio::SelectionMode::Toggle);
    scene_view->pushEvent(releaseEvent(left.xmax, left.ymax, vn::windowing::ModifierKey::Control));
    EXPECT_EQ(nodesOf(*host.view), (std::vector<std::uint32_t>{ 2u }));

    // Node-mode Ctrl-drag selects nodes (never the triangle chord) and domain digits do not switch it.
    const vn::math::Rect2d right = windowRect(0.4, -1.1, 1.6, 1.1);
    host.view->selectNode(1u);
    scene_view->pushEvent(pressEvent(right.xmin, right.ymin, vn::windowing::ModifierKey::Control));
    scene_view->pushEvent(moveEvent(right.xmax, right.ymax, vn::windowing::ModifierKey::Control));
    vn::windowing::KeyEvent digit;
    digit.pressed   = true;
    digit.code      = vn::windowing::KeyCode::D2;
    scene_view->pushEvent(digit);
    EXPECT_EQ(host.view->activeDomain(), meshstudio::SelectionDomain::Node);
    scene_view->pushEvent(releaseEvent(right.xmax, right.ymax, vn::windowing::ModifierKey::Control));
    EXPECT_EQ(host.view->activeDomain(), meshstudio::SelectionDomain::Node);
    EXPECT_TRUE(host.view->selectedTriangles().empty());
    EXPECT_EQ(nodesOf(*host.view), (std::vector<std::uint32_t>{ 1u, 2u }))
      << "Ctrl-drag in Node mode toggles nodes, not the Node-mode triangle chord";
    EXPECT_EQ(overlay->preview(), std::nullopt);
    EXPECT_EQ(tool_signals, 1) << "gestures never change the selection tool";
}

TEST(MeshBoxSelectionTest, NavigationStaysTheDefaultAndACapturedBoxDragDoesNotMoveTheCamera)
{
    BoxHost host;
    ASSERT_TRUE(host.open(makeTwoNodeModel()));
    const auto scene_view = host.view->renderControl()->view();
    const auto camera     = scene_view->camera();
    const vn::math::Vec3d eye_before = camera->eye();

    // The Click tool is the default: left-drag still orbits.
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Click);
    scene_view->pushEvent(pressEvent(200.0, 200.0));
    scene_view->pushEvent(moveEvent(240.0, 230.0));
    scene_view->pushEvent(releaseEvent(240.0, 230.0));
    EXPECT_NE(camera->eye().x, eye_before.x);

    // The Box tool owns left-drag: the gesture itself never moves the camera, and a second drag needs no re-arm.
    BoxHost::setCamera(*host.view);
    const vn::math::Vec3d box_eye_before = camera->eye();
    host.view->setSelectionTool(meshstudio::SelectionTool::Box);
    dragBox(*host.view, windowRect(-1.6, -1.1, -0.4, 1.1));
    EXPECT_NEAR(camera->eye().x, box_eye_before.x, 1e-9);
    EXPECT_NEAR(camera->eye().y, box_eye_before.y, 1e-9);
    EXPECT_NEAR(camera->eye().z, box_eye_before.z, 1e-9);
    EXPECT_EQ(nodesOf(*host.view), (std::vector<std::uint32_t>{ 1u }));
    host.view->selectNode(2u);
    dragBox(*host.view, windowRect(-1.6, -1.1, -0.4, 1.1), true, vn::windowing::ModifierKey::Shift);
    EXPECT_EQ(nodesOf(*host.view), (std::vector<std::uint32_t>{ 1u, 2u }))
      << "the Box tool stays active after a gesture until it is switched";
    EXPECT_NEAR(camera->eye().x, box_eye_before.x, 1e-9);

    // Alt+left is navigation's while the Box tool owns the bare left button: the drag orbits and opens no box.
    scene_view->pushEvent(pressEvent(200.0, 200.0, vn::windowing::ModifierKey::Alt));
    scene_view->pushEvent(moveEvent(240.0, 230.0, vn::windowing::ModifierKey::Alt));
    EXPECT_EQ(overlayOf(*host.view) != nullptr ? overlayOf(*host.view)->hasPreview() : false, false)
      << "an Alt press is declined to navigation and opens no box";
    scene_view->pushEvent(releaseEvent(240.0, 230.0, vn::windowing::ModifierKey::Alt));
    EXPECT_NE(camera->eye().x, box_eye_before.x);
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Box);
}

TEST(MeshBoxSelectionTest, ABoxGestureRunsBesideAnInFlightNavigationDrag)
{
    BoxHost host;
    ASSERT_TRUE(host.open(makeTwoNodeModel()));
    const auto scene_view = host.view->renderControl()->view();
    const auto camera     = scene_view->camera();

    const vn::math::Vec3d target_before = camera->target();
    vn::windowing::MouseEvent right_press;
    right_press.button    = vn::windowing::MouseButton::Right;
    right_press.x         = 170.0;
    right_press.y         = 330.0;
    right_press.pressed   = true;
    scene_view->pushEvent(right_press);
    scene_view->pushEvent(moveEvent(180.0, 340.0));
    EXPECT_NE(camera->target().x, target_before.x) << "right-drag navigation is in flight";

    // The box starts after the navigation drag; its next move also advances the other button's pan by a small
    // amount, and the rectangle still encloses the left triangle.
    host.view->setSelectionTool(meshstudio::SelectionTool::Box);
    scene_view->pushEvent(pressEvent(20.0, 60.0));
    const vn::math::Vec3d target_before_box_move = camera->target();
    scene_view->pushEvent(moveEvent(182.0, 342.0));
    EXPECT_GT(std::abs(camera->target().x - target_before_box_move.x), 1.0e-9)
      << "the router keeps routing moves to the already-running button drag";
    scene_view->pushEvent(releaseEvent(182.0, 342.0));
    EXPECT_EQ(nodesOf(*host.view), (std::vector<std::uint32_t>{ 1u }))
      << "the box commits after release alongside the other button's navigation";
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Box);

    vn::windowing::MouseEvent right_release;
    right_release.button  = vn::windowing::MouseButton::Right;
    right_release.x       = 182.0;
    right_release.y       = 342.0;
    right_release.pressed = false;
    scene_view->pushEvent(right_release);
    EXPECT_FALSE(scene_view->inputRouter().isGestureRunning());
}

TEST(MeshBoxSelectionTest, EveryCancelPathClearsThePreviewKeepsTheToolAndChangesNoSelection)
{
    BoxHost host;
    ASSERT_TRUE(host.open(makeTwoNodeModel()));
    const auto scene_view = host.view->renderControl()->view();
    const auto left       = windowRect(-1.6, -1.1, -0.4, 1.1);
    auto* overlay         = overlayOf(*host.view);
    ASSERT_NE(overlay, nullptr);

    host.view->setSelectionTool(meshstudio::SelectionTool::Box);
    host.view->selectNode(2u);
    scene_view->pushEvent(pressEvent(left.xmin, left.ymin));
    scene_view->pushEvent(moveEvent(left.xmax, left.ymax));
    ASSERT_TRUE(overlay->hasPreview());
    vn::windowing::KeyEvent escape;
    escape.pressed = true;
    escape.code    = vn::windowing::KeyCode::Escape;
    scene_view->pushEvent(escape);
    EXPECT_FALSE(overlay->hasPreview());
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Box) << "a cancel ends the gesture, not the tool";
    EXPECT_FALSE(scene_view->inputRouter().isGestureRunning());
    EXPECT_EQ(nodesOf(*host.view), (std::vector<std::uint32_t>{ 2u }));
    // The next Escape performs the ordinary clear-selection chord; the tool still stays Box.
    scene_view->pushEvent(escape);
    EXPECT_TRUE(host.view->selectedNodes().empty());
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Box);

    // With no gesture running, Escape clears a non-empty selection in one press and the tool stays.
    host.view->selectNode(1u);
    scene_view->pushEvent(escape);
    EXPECT_TRUE(host.view->selectedNodes().empty());
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Box);

    // Host focus loss cancels a running gesture without applying it; the tool stays.
    scene_view->pushEvent(pressEvent(left.xmin, left.ymin));
    scene_view->pushEvent(moveEvent(left.xmax, left.ymax));
    ASSERT_TRUE(overlay->hasPreview());
    host.view->cancelRegionGesture();
    EXPECT_FALSE(overlay->hasPreview());
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Box);
    EXPECT_FALSE(scene_view->inputRouter().isGestureRunning());
    EXPECT_TRUE(host.view->selectedNodes().empty());
    host.view->cancelRegionGesture();
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Box);

    // External view mutations cancel a running gesture and leave the tool alone.
    scene_view->pushEvent(pressEvent(left.xmin, left.ymin));
    scene_view->pushEvent(moveEvent(left.xmax, left.ymax));
    ASSERT_TRUE(overlay->hasPreview());
    host.view->setActiveDomain(meshstudio::SelectionDomain::Triangle);
    EXPECT_FALSE(overlay->hasPreview());
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Box);
    EXPECT_FALSE(scene_view->inputRouter().isGestureRunning());

    host.view->setActiveDomain(meshstudio::SelectionDomain::Node);
    scene_view->pushEvent(pressEvent(left.xmin, left.ymin));
    scene_view->pushEvent(moveEvent(left.xmax, left.ymax));
    ASSERT_TRUE(overlay->hasPreview());
    host.view->setNodeVisible(2u, false);
    EXPECT_FALSE(overlay->hasPreview()) << "a visibility change cancels the running box gesture";
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Box);

    // Deactivation clears the running gesture's preview and keeps the tool.
    scene_view->pushEvent(pressEvent(left.xmin, left.ymin));
    scene_view->pushEvent(moveEvent(left.xmax, left.ymax));
    ASSERT_TRUE(overlay->hasPreview());
    host.view->deactivate();
    EXPECT_FALSE(overlay->hasPreview());
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Box);

    // Content replacement cancels a running gesture before rebuilding.
    BoxHost::setCamera(*host.view);
    host.view->selectNode(2u);
    scene_view->pushEvent(pressEvent(left.xmin, left.ymin));
    scene_view->pushEvent(moveEvent(left.xmax, left.ymax));
    ASSERT_TRUE(overlay->hasPreview());
    ASSERT_TRUE(editRootName(*host.document));
    EXPECT_FALSE(overlay->hasPreview());
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Box);
    EXPECT_FALSE(scene_view->inputRouter().isGestureRunning());
    EXPECT_EQ(nodesOf(*host.view), (std::vector<std::uint32_t>{ 2u }))
      << "content replacement cancels without applying the box";
}

TEST(MeshBoxSelectionTest, EscapeCancelsAnArmedClickPressAndViewChordsWaitForTheRelease)
{
    BoxHost host;
    ASSERT_TRUE(host.open(makeTwoNodeModel()));
    const auto scene_view = host.view->renderControl()->view();
    ASSERT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Click);

    vn::windowing::KeyEvent escape;
    escape.pressed = true;
    escape.code    = vn::windowing::KeyCode::Escape;

    // The default Click tool arms its press with Claim::OnRelease; the router holds that as a running gesture, so
    // Escape cancels the press instead of running the view's clear-selection chord.
    host.view->selectNode(2u);
    scene_view->pushEvent(pressEvent(299.5, 199.5));
    ASSERT_TRUE(scene_view->inputRouter().isGestureRunning());
    scene_view->pushEvent(escape);
    EXPECT_FALSE(scene_view->inputRouter().isGestureRunning()) << "Escape ends the armed click press";
    EXPECT_EQ(nodesOf(*host.view), (std::vector<std::uint32_t>{ 2u }))
      << "the armed press committed nothing and Escape did not clear the selection";
    scene_view->pushEvent(releaseEvent(299.5, 199.5));
    EXPECT_EQ(nodesOf(*host.view), (std::vector<std::uint32_t>{ 2u }))
      << "the release of a cancelled press belongs to nobody and selects nothing";

    // A view domain chord pressed while the click is armed is consumed by the running press too: the release still
    // runs the click in the domain the press started in.
    host.view->selectNode(1u);
    scene_view->pushEvent(pressEvent(299.5, 199.5));
    vn::windowing::KeyEvent two;
    two.pressed = true;
    two.code    = vn::windowing::KeyCode::D2;
    scene_view->pushEvent(two);
    EXPECT_EQ(host.view->activeDomain(), meshstudio::SelectionDomain::Node)
      << "a digit pressed while the click is armed does not switch the target domain";
    scene_view->pushEvent(releaseEvent(299.5, 199.5));
    EXPECT_EQ(host.view->activeDomain(), meshstudio::SelectionDomain::Node);
    EXPECT_EQ(nodesOf(*host.view), (std::vector<std::uint32_t>{ 2u })) << "the click selects the right node";

    // With no press armed, Escape is the view's clear-selection chord again.
    scene_view->pushEvent(escape);
    EXPECT_TRUE(host.view->selectedNodes().empty());
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Click);
}

TEST(MeshBoxSelectionTest, OverlayTracksRuleModeAndSurfaceLifetime)
{
    BoxHost host;
    ASSERT_TRUE(host.open(makeTwoNodeModel()));
    const auto scene_view = host.view->renderControl()->view();
    const auto chain      = scene_view->chain();
    ASSERT_NE(chain, nullptr);
    auto* overlay = overlayOf(*host.view);
    ASSERT_NE(overlay, nullptr);
    EXPECT_EQ(chain->overlayContent(vn::String(meshstudio::kRegionOverlayRole)), overlay);
    const auto published_revision = [&]() {
        scene_view->update(vn::graphics::FrameContext{});
        return overlay->content()->publishedSnapshot().revision();
    };
    const std::uint64_t idle_revision = published_revision();
    ASSERT_NE(idle_revision, 0u) << "the overlay's FrameUpdate publishes its content scene before a frame draws it";
    EXPECT_EQ(published_revision(), idle_revision) << "a frame with no preview edit keeps the publication";
    const auto pass = chain->passByRole(vn::String(meshstudio::kRegionOverlayRole));
    ASSERT_NE(pass, nullptr);
    EXPECT_EQ(pass->declaration().stage, vn::graphics::PassStage::Overlay);
    EXPECT_EQ(pass->declaration().order, meshstudio::kRegionOverlayOrder);
    const char8_t* const built_in_roles[] = { vn::graphics::BuiltinPipeline::kGizmoRole,
                                              vn::graphics::BuiltinPipeline::kViewCubeRole,
                                              vn::graphics::BuiltinPipeline::kStatsRole };
    for (const char8_t* built_in_role : built_in_roles) {
        const auto built_in_pass = chain->passByRole(vn::String(built_in_role));
        ASSERT_NE(built_in_pass, nullptr);
        EXPECT_GT(pass->declaration().order, built_in_pass->declaration().order)
          << "the gesture rectangle stacks above the built-in HUD rows";
    }
    EXPECT_LT(pass->declaration().order, vn::graphics::passStageOrder(vn::graphics::PassStage::Preview));
    EXPECT_TRUE(chain->isPassEnabled(vn::String(meshstudio::kRegionOverlayRole)));
    EXPECT_FALSE(overlay->hasPreview());
    EXPECT_FALSE(overlay->outline()->isVisible());
    EXPECT_EQ(overlay->outline()->triangleCount(0u), 0u);
    EXPECT_FALSE(scene_view->scene()->root() == nullptr);

    const auto left = windowRect(-1.6, -1.1, -0.4, 1.1);
    host.view->setSelectionTool(meshstudio::SelectionTool::Box);
    scene_view->pushEvent(pressEvent(left.xmin, left.ymin));
    scene_view->pushEvent(moveEvent(left.xmin + 1.0, left.ymin + 1.0));
    EXPECT_FALSE(overlay->hasPreview()) << "no preview is shown inside the click slop";
    scene_view->pushEvent(moveEvent(left.xmax, left.ymax));
    ASSERT_TRUE(overlay->hasPreview());
    EXPECT_TRUE(overlay->outline()->isVisible());
    const auto solid_triangles = overlay->outline()->triangleCount(0u);
    const auto solid_color     = overlay->outline()->material().resolved().base_color;
    EXPECT_GT(solid_triangles, 0u);
    const std::uint64_t preview_revision = published_revision();
    EXPECT_NE(preview_revision, idle_revision) << "a preview edit is published by the next frame's overlay update";

    // Toggle uses a different tint; leftward Crossing uses a dashed outline (more triangle pieces).
    scene_view->pushEvent(moveEvent(left.xmax, left.ymax, vn::windowing::ModifierKey::Control));
    const auto toggle_color = overlay->outline()->material().resolved().base_color;
    EXPECT_NE(toggle_color.r, solid_color.r);
    scene_view->pushEvent(releaseEvent(left.xmax, left.ymax, vn::windowing::ModifierKey::Control));
    EXPECT_FALSE(overlay->hasPreview());
    EXPECT_FALSE(overlay->outline()->isVisible());
    EXPECT_TRUE(chain->isPassEnabled(vn::String(meshstudio::kRegionOverlayRole)))
      << "gesture transitions never commit the pass table";
    const std::uint64_t cleared_revision = published_revision();
    EXPECT_NE(cleared_revision, preview_revision)
      << "the cleared outline is published too, so the frame draws an empty overlay";

    scene_view->pushEvent(pressEvent(left.xmax, left.ymin));
    scene_view->pushEvent(moveEvent(left.xmin, left.ymax));
    ASSERT_TRUE(overlay->hasPreview());
    EXPECT_EQ(overlay->preview()->rule, meshstudio::MeshRegionRule::Crossing);
    ASSERT_GT(overlay->outline()->triangleCount(0u), solid_triangles);
    scene_view->pushEvent(releaseEvent(left.xmin, left.ymax));

    // The overlay's scene is outside content picking: a query for the overlay geometry is not a content hit.
    EXPECT_EQ(scene_view->scene()->findNode(vn::String(u8"meshstudio_region_overlay")), nullptr);

    // A degenerate point preview must clear an existing visible outline, not just an already-empty one.
    meshstudio::MeshBoxPreview visible_preview;
    visible_preview.rect = vn::math::Rect2d(100.0, 100.0, 200.0, 180.0);
    visible_preview.rule = meshstudio::MeshRegionRule::Crossing;
    visible_preview.mode = meshstudio::SelectionMode::Replace;
    overlay->setPreview(visible_preview);
    ASSERT_TRUE(overlay->hasPreview());
    ASSERT_TRUE(overlay->outline()->isVisible());
    ASSERT_GT(overlay->outline()->triangleCount(0u), 0u);
    const std::uint64_t direct_revision = published_revision();
    EXPECT_NE(direct_revision, cleared_revision)
      << "a direct preview edit is published by the next frame's overlay update";

    meshstudio::MeshBoxPreview point;
    point.rect = vn::math::Rect2d(120.0, 130.0, 120.0, 130.0);
    point.rule = meshstudio::MeshRegionRule::Crossing;
    point.mode = meshstudio::SelectionMode::Replace;
    overlay->setPreview(point);
    EXPECT_FALSE(overlay->hasPreview());
    EXPECT_FALSE(overlay->outline()->isVisible());
    EXPECT_EQ(overlay->outline()->triangleCount(0u), 0u);
    EXPECT_FALSE(overlay->outline()->hasPositions());
    EXPECT_FALSE(overlay->outline()->hasNormals());
    EXPECT_NE(published_revision(), direct_revision) << "a degenerate point preview publishes the cleared outline";
    overlay->clearPreview();
    EXPECT_FALSE(overlay->hasPreview());
}

TEST(MeshBoxSelectionTest, OverlaySurvivesContentRebuildAndDropsWithTheProductPicture)
{
    auto host = std::make_unique<BoxHost>();
    ASSERT_TRUE(host->open(makeTwoNodeModel()));
    const auto scene_view = host->view->renderControl()->view();
    const auto old_chain  = scene_view->chain();
    ASSERT_NE(old_chain, nullptr);
    ASSERT_NE(overlayOf(*host->view), nullptr);

    // Content rebuild re-declares the overlay on the live chain.
    ASSERT_TRUE(editRootName(*host->document));
    const auto rebuilt_chain = scene_view->chain();
    ASSERT_NE(rebuilt_chain, nullptr);
    auto* const rebuilt_overlay = overlayOf(*host->view);
    ASSERT_NE(rebuilt_overlay, nullptr);
    EXPECT_EQ(rebuilt_chain->overlayContent(vn::String(meshstudio::kRegionOverlayRole)), rebuilt_overlay);
    EXPECT_EQ(old_chain, rebuilt_chain) << "the view re-declares the row on the live chain it rebuilt";

    // A host taking the chain over gets a chain with no product overlay; destroying the view clears the borrowed row
    // on the chain the host still holds.
    const auto current_chain = scene_view->chain();
    scene_view->setChain(nullptr);
    EXPECT_EQ(scene_view->chain(), nullptr);
    EXPECT_TRUE(current_chain->overlayContent(vn::String(meshstudio::kRegionOverlayRole)) != nullptr);
    host.reset();
    EXPECT_EQ(current_chain->overlayContent(vn::String(meshstudio::kRegionOverlayRole)), nullptr)
      << "destroying the view clears the borrowed overlay pointer from the chain it declared";
}

TEST(MeshBoxSelectionTest, SharedNodeBoxSelectionHighlightsEveryOccurrence)
{
    BoxHost host;
    ASSERT_TRUE(host.open(makeSharedNodeModel()));
    const auto context = ViewFactsContext(*host.view);

    meshstudio::MeshRegionRequest request;
    request.rect   = windowRect(-1.6, -0.1, 1.7, 0.5);
    request.rule   = meshstudio::MeshRegionRule::Enclosed;
    request.domain = meshstudio::SelectionDomain::Node;
    host.view->selectInRegion(context, request, meshstudio::SelectionMode::Replace);
    ASSERT_EQ(nodesOf(*host.view), (std::vector<std::uint32_t>{ 3u }));

    const auto root = host.view->renderControl()->view()->scene()->root();
    ASSERT_NE(root, nullptr);
    std::vector<vn::sptr<vn::graphics::Geometry>> geometries;
    const auto collect = [&](auto&& self, const vn::sptr<vn::graphics::Node>& node) -> void {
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
    collect(collect, root);
    ASSERT_EQ(geometries.size(), 2u);
    for (const auto& geometry : geometries) {
        const auto colour = geometry->material().resolved().base_color;
        EXPECT_GT(colour.r, colour.b + 0.2F) << "both occurrences of the selected shared node carry the highlight";
    }

    // The view's own frameNode path frames the union of both occurrences, not only the first table entry.
    ASSERT_TRUE(host.view->frameNode(3u));
    const auto camera = host.view->renderControl()->view()->camera();
    EXPECT_NEAR(camera->target().x, 0.05, 1.0e-6);
    EXPECT_NEAR(camera->target().y, 0.2, 1.0e-6);
}

TEST(MeshBoxSelectionTest, ParentBoxSelectionDoesNotLeakSharedChildHighlights)
{
    BoxHost host;
    ASSERT_TRUE(host.open(makeParentAndSharedChildModel()));
    const auto context = ViewFactsContext(*host.view);

    meshstudio::MeshRegionRequest request;
    request.rect   = windowRect(1.1, -0.1, 1.7, 0.5);
    request.rule   = meshstudio::MeshRegionRule::Enclosed;
    request.domain = meshstudio::SelectionDomain::Node;
    host.view->selectInRegion(context, request, meshstudio::SelectionMode::Replace);
    ASSERT_EQ(nodesOf(*host.view), (std::vector<std::uint32_t>{ 2u }));

    const auto root = host.view->renderControl()->view()->scene()->root();
    ASSERT_NE(root, nullptr);
    int parent_geometries   = 0;
    int parent_highlighted  = 0;
    int child_geometries    = 0;
    int child_highlighted   = 0;
    const auto collect = [&](auto&& self, const vn::sptr<vn::graphics::Node>& node) -> void {
        if (node == nullptr) {
            return;
        }
        if (const auto geometry = vn::dynamic_pointer_cast<vn::graphics::Geometry>(node); geometry != nullptr) {
            const bool warm = geometry->material().resolved().base_color.r >
                              geometry->material().resolved().base_color.b + 0.2F;
            if (geometry->name() == vn::String(u8"parent_mesh")) {
                ++parent_geometries;
                parent_highlighted += warm ? 1 : 0;
            }
            else if (geometry->name() == vn::String(u8"child_mesh")) {
                ++child_geometries;
                child_highlighted += warm ? 1 : 0;
            }
            return;
        }
        if (const auto* group = dynamic_cast<const vn::graphics::Group*>(node.get()); group != nullptr) {
            for (const auto& child : group->children()) {
                self(self, child);
            }
        }
    };
    collect(collect, root);
    ASSERT_EQ(parent_geometries, 2);
    ASSERT_EQ(child_geometries, 2);
    EXPECT_EQ(parent_highlighted, 1) << "only the selected right parent's own leaf is highlighted";
    EXPECT_EQ(child_highlighted, 0)
      << "the shared child's non-first occurrence must not leak into the selected parent's highlight";
}

TEST(MeshBoxSelectionTest, BoxSelectionUsesTriangulatedQuadOrdinalsAndEnclosesTheNode)
{
    BoxHost host;
    ASSERT_TRUE(host.open(makeQuadModel()));
    const auto context = ViewFactsContext(*host.view);

    meshstudio::MeshRegionRequest request;
    request.rect   = windowRect(-0.75, -0.75, 0.75, 0.75);
    request.rule   = meshstudio::MeshRegionRule::Enclosed;
    request.domain = meshstudio::SelectionDomain::Triangle;
    host.view->selectInRegion(context, request, meshstudio::SelectionMode::Replace);
    EXPECT_EQ(trianglesOf(*host.view), (std::vector<kit::TriangleRef>{ { 0u, 0u }, { 0u, 1u } }))
      << "quad triangulation ordinals match the model mesh's triangleAt() layout";

    host.view->setActiveDomain(meshstudio::SelectionDomain::Node);
    request.domain = meshstudio::SelectionDomain::Node;
    host.view->selectInRegion(context, request, meshstudio::SelectionMode::Replace);
    EXPECT_EQ(nodesOf(*host.view), (std::vector<std::uint32_t>{ 1u }));
}

TEST(MeshBoxSelectionTest, OverlayIsRestoredAfterAViewerRecipeRebuild)
{
    auto host = std::make_unique<BoxHost>();
    ASSERT_TRUE(host->open(makeTwoNodeModel()));
    auto* const control    = host->view->renderControl();
    const auto  scene_view = control->view();
    const vn::String role(meshstudio::kRegionOverlayRole);
    ASSERT_NE(overlayOf(*host->view), nullptr);

    auto recipe = control->viewerOptions().recipe;
    recipe.stats_overlay = !recipe.stats_overlay;
    ASSERT_TRUE(control->setRecipe(recipe));
    ASSERT_NE(scene_view->chain(), nullptr);
    EXPECT_EQ(overlayOf(*host->view), nullptr) << "the generic viewer rebuild dropped the product row";

    // Choosing the Box tool restores the row before the gesture starts.
    host->view->setSelectionTool(meshstudio::SelectionTool::Box);
    auto* const box_overlay = overlayOf(*host->view);
    ASSERT_NE(box_overlay, nullptr);
    EXPECT_EQ(scene_view->chain()->overlayContent(role), box_overlay);

    // A recipe rebuild between choosing the tool and the drag's first preview is repaired by the preview itself.
    recipe.stats_overlay = !recipe.stats_overlay;
    ASSERT_TRUE(control->setRecipe(recipe));
    EXPECT_EQ(overlayOf(*host->view), nullptr);
    dragBox(*host->view, windowRect(-1.6, -1.1, -0.4, 1.1));
    ASSERT_NE(overlayOf(*host->view), nullptr);
    EXPECT_EQ(scene_view->chain()->overlayContent(role), overlayOf(*host->view));
    EXPECT_FALSE(overlayOf(*host->view)->hasPreview());
    EXPECT_EQ(host->view->selectionTool(), meshstudio::SelectionTool::Box);
}

TEST(MeshBoxSelectionTest, SelectToolCommandsToggleAndStayAvailableAsViewState)
{
    BoxHost host;
    ASSERT_TRUE(host.open(makeTwoNodeModel()));

    auto* app = vn::appfw::Application::current();
    ASSERT_NE(app, nullptr);
    vn::appfw::CommandManager commands(app);
    const vn::String              box_command(u8"box_select");
    const vn::String              click_command(u8"click_select");
    ASSERT_TRUE(commands.registerCommand<meshstudio::BoxSelectCommand>(box_command));
    ASSERT_TRUE(commands.registerCommand<meshstudio::ClickSelectCommand>(click_command));
    meshstudio::MeshAvailabilityRefresh availability_refresh(commands, *host.host);

    const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&host.window);
    EXPECT_EQ(vn::appfw::gui::targetView(target), host.view);
    const auto context = vn::appfw::makeCommandAvailabilityContext(app, target);
    EXPECT_TRUE(commands.commandAvailability(box_command, context).isAvailable());
    EXPECT_TRUE(commands.commandAvailability(click_command, context).isAvailable());

    const auto run = [&](const vn::String& name) {
        return vn::appfw::MainThreadDispatcher::runToCompletion(commands.executeCommandAsync(name, target));
    };

    // box_select enters the Box tool; executing it while Box is active toggles back to the default Click tool.
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Click);
    ASSERT_EQ(run(box_command).status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Box);
    EXPECT_FALSE(host.document->isDirty());
    EXPECT_EQ(host.document->undoDepth(), 0u);
    EXPECT_TRUE(host.view->selectedNodes().empty());
    ASSERT_EQ(run(box_command).status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Click);

    // click_select always selects the default Click tool.
    EXPECT_EQ(run(click_command).status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Click);
    ASSERT_EQ(run(box_command).status(), vn::appfw::CommandStatus::Success);
    ASSERT_EQ(run(click_command).status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Click);

    // The tool is view state: hiding every visible placement keeps both tool commands available, so a checked tool
    // never greys out while its content is momentarily empty.
    host.view->setNodeVisible(1u, false);
    host.view->setNodeVisible(2u, false);
    EXPECT_FALSE(host.view->hasBoxSelectablePlacement());
    EXPECT_TRUE(commands.commandAvailability(box_command, context).isAvailable());
    EXPECT_TRUE(commands.commandAvailability(click_command, context).isAvailable());

    // Structural and line-only models have no box-selectable placement either; the view query names that fact.
    BoxHost line_host;
    ASSERT_TRUE(line_host.open(makeLineOnlyModel()));
    EXPECT_FALSE(line_host.view->hasBoxSelectablePlacement());
    BoxHost structural_host;
    ASSERT_TRUE(structural_host.open(makeStructuralModel()));
    EXPECT_FALSE(structural_host.view->hasBoxSelectablePlacement());
}

TEST(MeshBoxSelectionTest, SelectToolRibbonButtonsReflectAndSwitchTheViewTool)
{
    BoxHost host;
    ASSERT_TRUE(host.open(makeTwoNodeModel()));
    auto* app = vn::appfw::Application::current();
    ASSERT_NE(app, nullptr);
    // The ribbon's command bindings subscribe to the application's manager, so the test registers there.
    auto* commands = app->commandManager();
    ASSERT_NE(commands, nullptr);
    commands->unregisterCommand(vn::String(u8"box_select"));
    commands->unregisterCommand(vn::String(u8"click_select"));
    ASSERT_TRUE(commands->registerCommand<meshstudio::BoxSelectCommand>(vn::String(u8"box_select")));
    ASSERT_TRUE(commands->registerCommand<meshstudio::ClickSelectCommand>(vn::String(u8"click_select")));
    meshstudio::MeshAvailabilityRefresh availability_refresh(*commands, *host.host);

    auto toggles = meshstudio::installMeshStudioRibbon(host.window, vn::appfw::CommandPolicy{});
    EXPECT_EQ(toggles, nullptr) << "no docked panel means no panel toggles";
    auto* bar      = host.window.ribbonBar();
    auto* view_tab = bar->findTab(u8"meshstudio.tab.view");
    ASSERT_NE(view_tab, nullptr);
    auto* tool_group = view_tab->findGroup(u8"meshstudio.select");
    ASSERT_NE(tool_group, nullptr);
    const auto buttons = tool_group->impl<QWidget>()->findChildren<QToolButton*>();
    ASSERT_EQ(buttons.size(), 2);
    QToolButton* click_button = nullptr;
    QToolButton* box_button   = nullptr;
    for (QToolButton* button : buttons) {
        if (button->text().toStdString() == vn::appfw::translate("meshstudio", "Click").as_std_str()) {
            click_button = button;
        }
        if (button->text().toStdString() == vn::appfw::translate("meshstudio", "Box Select").as_std_str()) {
            box_button = button;
        }
    }
    ASSERT_NE(click_button, nullptr);
    ASSERT_NE(box_button, nullptr);
    EXPECT_TRUE(click_button->isCheckable());
    EXPECT_TRUE(box_button->isCheckable());
    EXPECT_TRUE(click_button->isChecked()) << "the view's default Click tool is the checked tool";
    EXPECT_FALSE(box_button->isChecked());

    // A tool switch from the view side (the B shortcut runs the same command) moves the ribbon's check.
    host.view->setSelectionTool(meshstudio::SelectionTool::Box);
    EXPECT_FALSE(click_button->isChecked());
    EXPECT_TRUE(box_button->isChecked());
    host.view->setSelectionTool(meshstudio::SelectionTool::Click);
    EXPECT_TRUE(click_button->isChecked());
    EXPECT_FALSE(box_button->isChecked());
    commands->unregisterCommand(vn::String(u8"box_select"));
    commands->unregisterCommand(vn::String(u8"click_select"));
}

TEST(MeshBoxSelectionTest, SelectToolStatusItemFollowsTheViewToolAndMenuPicksSetIt)
{
    BoxHost host;
    ASSERT_TRUE(host.open(makeTwoNodeModel()));
    auto* bar = host.window.statusBar();
    ASSERT_NE(bar, nullptr);

    auto presenter = std::make_unique<meshstudio::MeshSelectionToolStatusPresenter>(host.window, host.host);
    auto* item = bar->findItem(vn::String(meshstudio::kMeshSelectionToolStatusItemId));
    ASSERT_NE(item, nullptr);
    EXPECT_EQ(item->title(), vn::appfw::translate("meshstudio", "Selection tool"));
    EXPECT_EQ(item->role(), vn::appfw::gui::StatusBarItemRole::Document);
    EXPECT_EQ(item->side(), vn::appfw::gui::StatusBarSide::Right);
    EXPECT_EQ(item->provider(), vn::String(meshstudio::kMeshStudioStatusProvider));
    EXPECT_EQ(item->overflowPriority(), vn::appfw::gui::StatusBarItem::kOverflowPriorityAction);
    EXPECT_TRUE(bar->isItemVisible(item));

    auto* widget = item->content() != nullptr ? item->content()->impl<QWidget>() : nullptr;
    ASSERT_NE(widget, nullptr);
    auto* button = qobject_cast<QToolButton*>(widget);
    ASSERT_NE(button, nullptr);
    EXPECT_EQ(button->objectName(), QStringLiteral("selectionToolButton"));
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

    ASSERT_EQ(menu->actions().size(), 2);
    QAction* click_action = action_for(u8"click");
    QAction* box_action   = action_for(u8"box");
    ASSERT_NE(click_action, nullptr);
    ASSERT_NE(box_action, nullptr);
    EXPECT_EQ(click_action->text(), text_of(vn::appfw::translate("meshstudio", "Click")));
    EXPECT_EQ(box_action->text(), text_of(vn::appfw::translate("meshstudio", "Box Select")));
    EXPECT_FALSE(click_action->icon().isNull());
    EXPECT_FALSE(box_action->icon().isNull());
    EXPECT_TRUE(click_action->isChecked()) << "the Click tool is the default";
    EXPECT_FALSE(box_action->isChecked());
    EXPECT_TRUE(button->toolTip().contains(text_of(vn::appfw::translate("meshstudio", "Click"))));

    // A switch from the view side reaches the button and the menu check.
    host.view->setSelectionTool(meshstudio::SelectionTool::Box);
    EXPECT_TRUE(box_action->isChecked());
    EXPECT_FALSE(click_action->isChecked());

    // A menu pick calls the view and mirrors the result; the tool stays view state only.
    click_action->trigger();
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Click);
    EXPECT_TRUE(click_action->isChecked());
    EXPECT_FALSE(host.document->isDirty()) << "the selection-tool action changes view state only";
    box_action->trigger();
    EXPECT_EQ(host.view->selectionTool(), meshstudio::SelectionTool::Box);
    EXPECT_TRUE(box_action->isChecked());
    EXPECT_EQ(host.document->undoDepth(), 0u);

    // The plugin unload path withdraws the item by provider before releasing the presenter.
    EXPECT_EQ(bar->removeItems(vn::String(meshstudio::kMeshStudioStatusProvider)), 1);
    EXPECT_EQ(bar->findItem(vn::String(meshstudio::kMeshSelectionToolStatusItemId)), nullptr);
    presenter.reset();
    EXPECT_EQ(bar->numItems(), 0);
}

TEST(MeshBoxSelectionTest, ShortcutsAndRibbonBindTheOneBoxSelectAction)
{
    auto window = std::make_unique<vn::appfw::gui::MainWindow>();
    auto shortcuts = meshstudio::installMeshStudioShortcuts(*window, vn::appfw::CommandPolicy{});
    ASSERT_EQ(shortcuts.size(), 5u);
    bool has_b = false;
    for (QAction* action : window->impl<QWidget>()->actions()) {
        if (action != nullptr && action->shortcut() == QKeySequence::fromString(QStringLiteral("B"))) {
            has_b = true;
        }
    }
    EXPECT_TRUE(has_b);

    auto hidden_window = std::make_unique<vn::appfw::gui::MainWindow>();
    vn::appfw::CommandPolicy hidden;
    hidden.hidden = { vn::String(u8"box_select") };
    auto hidden_shortcuts = meshstudio::installMeshStudioShortcuts(*hidden_window, hidden);
    EXPECT_EQ(hidden_shortcuts.size(), 4u);
    for (QAction* action : hidden_window->impl<QWidget>()->actions()) {
        EXPECT_NE(action->shortcut(), QKeySequence::fromString(QStringLiteral("B")));
    }

    auto ribbon_window = std::make_unique<vn::appfw::gui::MainWindow>();
    meshstudio::installMeshStudioRibbon(*ribbon_window, hidden);
    auto* bar = ribbon_window->ribbonBar();
    auto* view_tab = bar->findTab(u8"meshstudio.tab.view");
    ASSERT_NE(view_tab, nullptr);
    auto* tool_group = view_tab->findGroup(u8"meshstudio.select");
    ASSERT_NE(tool_group, nullptr);
    const auto tool_buttons = tool_group->impl<QWidget>()->findChildren<QToolButton*>();
    ASSERT_EQ(tool_buttons.size(), 1u) << "only box_select is withheld from the tool group";
    EXPECT_EQ(tool_buttons[0]->text().toStdString(), vn::appfw::translate("meshstudio", "Click").as_std_str());
    auto* selection_group = view_tab->findGroup(u8"meshstudio.selection");
    ASSERT_NE(selection_group, nullptr);
    const auto buttons = selection_group->impl<QWidget>()->findChildren<QToolButton*>();
    EXPECT_EQ(buttons.size(), 3u) << "the selection set commands are untouched by a hidden tool";
    for (QToolButton* button : buttons) {
        EXPECT_NE(button->text().toStdString(), vn::appfw::translate("meshstudio", "Box Select").as_std_str());
    }
}
