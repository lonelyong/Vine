// 结构面板与 `frame_selection` 命令：面板把"当前文档的节点树 + 显隐 + 当前选择 + 尺寸"读出来，并把用户动作转给
// 视图；命令把"选中的部件"装进画面，没选中就拒绝。
//
// 这两个都不加载插件：面板是 header-only 的 `Control`，命令与视图一样是编译进这个用例的代码（见 CMakeLists 的
// target_sources），所以量到的是插件里真正跑的那段。

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QHeaderView>
#include <QMenu>
#include <QString>
#include <QTimer>
#include <QTreeWidget>
#include <QWidget>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/gui/CentralDocumentHost.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <vine/appfw/gui/DockPanelManager.hpp>
#include <vine/appfw/gui/DocumentViewRegistry.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/TriangleMesh.hpp>
#include <vine/windowing/InputEvent.hpp>

#include "MeshDocument.hpp"
#include "MeshRenderView.hpp"
#include "MeshStructurePanel.hpp"
#include "commands/DeleteTrianglesCommand.hpp"
#include "commands/FrameSelectionCommand.hpp"
#include "commands/HideSelectedCommand.hpp"
#include "commands/HideUnselectedCommand.hpp"
#include "commands/ShowAllCommand.hpp"
#include "commands/MergeCommand.hpp"

namespace
{

vn::appfw::CommandResult runMeshCommand(vn::appfw::CommandManager& commands, const vn::String& name,
                                        const vn::appfw::CommandTarget& target = {})
{
    return vn::appfw::MainThreadDispatcher::runToCompletion(commands.executeCommandAsync(name, target));
}

QString summaryText(const meshstudio::MeshRenderView& view)
{
    const vn::String summary = view.selectionSummary();
    return QString::fromUtf8(reinterpret_cast<const char*>(summary.data()), static_cast<int>(summary.size()));
}

/**
 * @brief 用例自己的载荷：一份已经带结构的模型（内容无关，形状是两个节点各一个三角形）。
 */
struct StructureTreePayload : public vn::Object {
    VN_OBJECT_META_DECL;

    vn::String                           name;
    vn::sptr<vn::models::Model> model;
};

VN_OBJECT_META_IMPL(StructureTreePayload, vn::Object)

constexpr const char8_t* kMeshType = meshstudio::MeshDocument::kTypeId;

vn::sptr<vn::models::TriangleMesh> makePartMesh(const char8_t* name, float cx)
{
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({
      vn::math::Vec3f{ cx - 0.5F, -0.5F, 0.0F },
      vn::math::Vec3f{ cx + 0.5F, -0.5F, 0.0F },
      vn::math::Vec3f{ cx,        0.5F,  0.0F }
    });
    mesh->setIndices({ 0u, 1u, 2u });
    mesh->setName(name);
    return mesh;
}

/**
 * @brief 根 + 左子节点 + 右子节点（索引 0 / 1 / 2，各画一个三角形，世界 x 分别偏 -1 / +1）。
 */
vn::sptr<vn::models::Model> makeTwoNodeModel()
{
    auto model = vn::make_shared<vn::models::Model>();

    vn::models::Model::Node root;
    root.name     = u8"root";
    root.children = { 1U, 2U };

    vn::models::Model::Node left;
    left.name   = u8"left";
    left.meshes = { 0U };

    vn::models::Model::Node right;
    right.name   = u8"right";
    right.meshes = { 1U };

    vn::models::Model::Entry left_entry;
    left_entry.mesh = makePartMesh(u8"left", -1.0F);
    vn::models::Model::Entry right_entry;
    right_entry.mesh = makePartMesh(u8"right", 1.0F);

    model->setNodes({ root, left, right });
    model->setMeshes({ left_entry, right_entry });
    model->setRoot(0U);
    return model;
}

/**
 * @brief 注册类型、打开器与视图，返回这份模型文档并设为当前。
 */
vn::appfw::Document* openModel(vn::appfw::DocumentManager& documents)
{
    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id = kMeshType;
    EXPECT_TRUE(documents.registerType(registration));
    EXPECT_TRUE(documents.registerOpener<StructureTreePayload>({
      .type_id = kMeshType,
      .open    = [](const StructureTreePayload& payload) -> std::unique_ptr<vn::appfw::Document> {
          return std::make_unique<meshstudio::MeshDocument>(payload.name, vn::sptr<vn::models::Model>(payload.model));
      },
    }));

    StructureTreePayload payload;
    payload.name  = u8"dual";
    payload.model = makeTwoNodeModel();

    vn::appfw::Document* document = documents.open(&payload);
    if (document != nullptr) {
        documents.setCurrent(document);
    }
    return document;
}

} // namespace

TEST(MeshStudioStructureTest, ThePanelTrianglesColumnFitsItsContent)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));
    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    meshstudio::MeshStructurePanel panel;
    panel.follow(documents, window);
    ASSERT_NE(openModel(documents), nullptr);
    ASSERT_EQ(panel.rowCount(), 3);

    QTreeWidget* tree = panel.impl<QWidget>()->findChild<QTreeWidget*>();
    ASSERT_NE(tree, nullptr);
    QHeaderView* header = tree->header();
    ASSERT_NE(header, nullptr);
    EXPECT_FALSE(header->stretchLastSection())
      << "the Triangles column must fit its short counts, not absorb half the panel";
    EXPECT_EQ(header->sectionResizeMode(0), QHeaderView::Stretch);
    EXPECT_EQ(header->sectionResizeMode(1), QHeaderView::ResizeToContents);

    panel.impl<QWidget>()->resize(280, 320);
    panel.impl<QWidget>()->show();
    QCoreApplication::processEvents();
    EXPECT_GT(tree->columnWidth(0), tree->columnWidth(1))
      << "the node-name column takes the remaining width; the Triangles column stays compact";
}

TEST(MeshStudioStructureTest, ThePanelListsTheNodesAndMirrorsSelection)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    meshstudio::MeshStructurePanel panel;
    panel.follow(documents, window);
    EXPECT_EQ(panel.rowCount(), 0) << "没有当前文档：一行也没有";

    vn::appfw::Document* document = openModel(documents);
    ASSERT_NE(document, nullptr);
    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    view->activate();

    // 三行：根在前、子在后（先序）。三角形数只算节点自己的 entry。
    ASSERT_EQ(panel.rowCount(), 3);
    EXPECT_EQ(panel.rowText(0), QStringLiteral("root"));
    EXPECT_EQ(panel.rowText(1), QStringLiteral("left"));
    EXPECT_EQ(panel.rowText(2), QStringLiteral("right"));
    EXPECT_EQ(panel.rowTriangles(0), QStringLiteral("0")) << "根不画任何东西";
    EXPECT_EQ(panel.rowTriangles(1), QStringLiteral("1"));
    EXPECT_EQ(panel.rowTriangles(2), QStringLiteral("1"));
    EXPECT_TRUE(panel.rowChecked(1) && panel.rowChecked(2));

    // 尺寸：两个单位三角形分别偏 -1 / +1 ⇒ x 从 -1.5 到 1.5，y 从 -0.5 到 0.5，z 是 0。
    EXPECT_EQ(panel.sizeText(), QStringLiteral("3 × 1 × 0"));
    EXPECT_EQ(summaryText(*view), QString()) << "nothing selected reads as an empty summary";

    int summary_events = 0;
    auto summary_connection = view->selectionSummaryChanged.connect(
      [&summary_events](vn::appfw::gui::SelectionSummary&, vn::EventArgs&) { ++summary_events; });

    // 点一行 = 选中那个模型节点：视图是持有者，面板跟上。
    panel.clickRow(1);
    ASSERT_EQ(view->selectedNodes().size(), 1u);
    EXPECT_EQ(view->selectedNodes()[0], 1u);
    EXPECT_TRUE(panel.rowSelected(1));
    EXPECT_FALSE(panel.rowSelected(2));
    EXPECT_EQ(summaryText(*view), QStringLiteral("left"));
    EXPECT_EQ(summary_events, 1) << "a displayed summary change raises one event";

    // 反过来也一样：视图改选择，面板的行跟着改（selectionChanged）。
    view->selectNode(2);
    EXPECT_FALSE(panel.rowSelected(1));
    EXPECT_TRUE(panel.rowSelected(2));
    EXPECT_EQ(summaryText(*view), QStringLiteral("right"));
    EXPECT_EQ(summary_events, 2);

    // 拨勾 = 显隐：状态在视图里，文档保持干净。
    panel.toggleRow(2, false);
    EXPECT_FALSE(view->isNodeVisible(2));
    EXPECT_FALSE(panel.rowChecked(2));
    EXPECT_FALSE(document->isDirty());

    panel.toggleRow(2, true);
    EXPECT_TRUE(view->isNodeVisible(2));
}

TEST(MeshStudioStructureTest, ThePanelAndKeysSwitchNodeAndTriangleDomains)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    ASSERT_NE(openModel(documents), nullptr);
    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    view->activate();

    meshstudio::MeshStructurePanel panel;
    panel.follow(documents, window);
    EXPECT_EQ(summaryText(*view), QString());

    EXPECT_TRUE(view->setActiveSelectionDomain(u8"triangle"));
    EXPECT_EQ(view->activeDomain(), meshstudio::SelectionDomain::Triangle);
    EXPECT_EQ(summaryText(*view), QString());

    view->selectTriangle(0u, 0u, meshstudio::SelectionMode::Replace);
    EXPECT_TRUE(summaryText(*view).contains(QStringLiteral("1 triangle"))) << summaryText(*view).toStdString();

    EXPECT_TRUE(view->setActiveSelectionDomain(u8"node"));
    EXPECT_EQ(view->activeDomain(), meshstudio::SelectionDomain::Node);
    EXPECT_TRUE(view->selectedTriangles().empty()) << "switching to the exclusive Node domain clears the triangle set";
    EXPECT_EQ(summaryText(*view), QString());

    const auto scene_view = view->renderControl()->view();
    ASSERT_NE(scene_view, nullptr);
    vn::windowing::KeyEvent key;
    key.pressed = true;
    key.code    = vn::windowing::KeyCode::D2;
    scene_view->pushEvent(key);
    EXPECT_EQ(view->activeDomain(), meshstudio::SelectionDomain::Triangle);
    key.code = vn::windowing::KeyCode::D1;
    scene_view->pushEvent(key);
    EXPECT_EQ(view->activeDomain(), meshstudio::SelectionDomain::Node);
}

TEST(MeshStudioStructureTest, DoubleClickingANodeRowFramesItInTheView)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    ASSERT_NE(openModel(documents), nullptr);
    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    view->activate();

    const auto scene_view = view->renderControl()->view();
    ASSERT_NE(scene_view, nullptr);
    const auto camera = scene_view->camera();
    ASSERT_NE(camera, nullptr);
    camera->lookAt(vn::math::Vec3d(0.0, 0.0, 7.0), vn::math::Vec3d(0.0, 0.0, 0.0), vn::math::Vec3d(0.0, 1.0, 0.0));
    camera->setPerspective(30.0, 0.1, 100.0);
    camera->setAspect(1.0);
    scene_view->resize(400, 400, 1.0);

    meshstudio::MeshStructurePanel panel;
    panel.follow(documents, window);
    ASSERT_EQ(panel.rowCount(), 3);

    // Double-clicking the right node selects it and aims the camera at its box without dirtying the document.
    panel.doubleClickRow(2);
    ASSERT_EQ(view->selectedNodes().size(), 1u);
    EXPECT_EQ(view->selectedNodes()[0], 2u);
    EXPECT_NEAR(camera->target().x, 1.0, 1.0e-6);
    EXPECT_FALSE(documents.current()->isDirty()) << "framing from the panel is view state";
}

TEST(MeshStudioStructureTest, CollapsedBranchesSurviveAContentRebuild)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    ASSERT_NE(openModel(documents), nullptr);
    auto* document = dynamic_cast<meshstudio::MeshDocument*>(documents.current());
    ASSERT_NE(document, nullptr);

    meshstudio::MeshStructurePanel panel;
    panel.follow(documents, window);
    ASSERT_EQ(panel.rowCount(), 3);
    EXPECT_TRUE(panel.rowExpanded(0)) << "a freshly opened model shows its structure";

    panel.setRowExpanded(0, false);
    ASSERT_FALSE(panel.rowExpanded(0));

    // A content rebuild of the same document re-creates the rows but keeps the branch collapsed.
    document->commitChange();
    ASSERT_EQ(panel.rowCount(), 3);
    EXPECT_FALSE(panel.rowExpanded(0));

    panel.setRowExpanded(0, true);
    document->commitChange();
    ASSERT_EQ(panel.rowCount(), 3);
    EXPECT_TRUE(panel.rowExpanded(0));
}

TEST(MeshStudioStructureTest, TheFrameSelectionCommandRefusesWithoutASelectionAndFramesWithOne)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    ASSERT_NE(openModel(documents), nullptr);

    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    view->activate();

    const auto scene_view = view->renderControl()->view();
    ASSERT_NE(scene_view, nullptr);
    const auto camera = scene_view->camera();
    ASSERT_NE(camera, nullptr);
    camera->lookAt(vn::math::Vec3d(0.0, 0.0, 7.0), vn::math::Vec3d(0.0, 0.0, 0.0), vn::math::Vec3d(0.0, 1.0, 0.0));
    camera->setPerspective(30.0, 0.1, 100.0);
    camera->setAspect(1.0);
    scene_view->resize(400, 400, 1.0);

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<meshstudio::FrameSelectionCommand>(vn::String(u8"frame_selection")));

    const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&window);
    ASSERT_EQ(vn::appfw::gui::targetView(target), view);

    // 没选中：命令看懂请求，但没什么可对准 —— NotApplicable，不是失败。
    const auto refused = commands.executeCommandAndWait(vn::String(u8"frame_selection"), target);
    EXPECT_EQ(refused.status(), vn::appfw::CommandStatus::NotApplicable);
    EXPECT_FALSE(refused.message().empty());
    EXPECT_NEAR(camera->target().x, 0.0, 1.0e-9) << "拒绝时相机不动";

    // 选中右部件再跑：相机对准它的中心。
    view->selectNode(2);
    const auto ran = commands.executeCommandAndWait(vn::String(u8"frame_selection"), target);
    EXPECT_EQ(ran.status(), vn::appfw::CommandStatus::Success);
    EXPECT_NEAR(camera->target().x, 1.0, 1.0e-6);
    EXPECT_LT((camera->eye() - camera->target()).length(), 7.0);

    // 目标里没有视图（一个控制台宿主的样子）：同样是 NotApplicable，不是崩溃。
    const auto headless = commands.executeCommandAndWait(vn::String(u8"frame_selection"));
    EXPECT_EQ(headless.status(), vn::appfw::CommandStatus::NotApplicable);
}

TEST(MeshStudioStructureTest, DeleteTrianglesConsumesTheViewSelectionAndPrunesTheEntry)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    ASSERT_NE(openModel(documents), nullptr);

    auto* document = dynamic_cast<meshstudio::MeshDocument*>(documents.current());
    ASSERT_NE(document, nullptr);
    ASSERT_EQ(document->triangleCount(), 2u);
    ASSERT_EQ(document->meshCount(), 2u);

    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    view->activate();

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<meshstudio::DeleteTrianglesCommand>(vn::String(u8"delete_triangles")));

    const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&window);
    ASSERT_EQ(vn::appfw::gui::targetView(target), view);

    // Nothing selected: understood, not a failure.
    const auto refused = runMeshCommand(commands, vn::String(u8"delete_triangles"), target);
    EXPECT_EQ(refused.status(), vn::appfw::CommandStatus::NotApplicable);
    EXPECT_EQ(document->triangleCount(), 2u);

    // The left part's only triangle goes: its entry has no triangle left and is pruned, the right entry is remapped.
    view->selectTriangle(0u, 0u, meshstudio::SelectionMode::Replace);
    ASSERT_EQ(view->selectedTriangles().size(), 1u);
    const auto ran = runMeshCommand(commands, vn::String(u8"delete_triangles"), target);
    EXPECT_EQ(ran.status(), vn::appfw::CommandStatus::Success);
    EXPECT_TRUE(document->isDirty());
    EXPECT_EQ(document->triangleCount(), 1u);
    EXPECT_EQ(document->meshCount(), 1u);
    EXPECT_TRUE(view->selectedTriangles().empty()) << "the ordinals renumbered; the view cleared the selection";

    ASSERT_EQ(document->model()->meshes().size(), 1u);
    EXPECT_TRUE(document->model()->nodes()[1].meshes.empty());
    ASSERT_EQ(document->model()->nodes()[2].meshes.size(), 1u);
    EXPECT_EQ(document->model()->nodes()[2].meshes[0], 0u);

    // No target view (a console host): NotApplicable, not a crash.
    const auto headless = runMeshCommand(commands, vn::String(u8"delete_triangles"));
    EXPECT_EQ(headless.status(), vn::appfw::CommandStatus::NotApplicable);
}

TEST(MeshStudioStructureTest, MergeTheSelectedNodeAndSelectTheMergedNode)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    ASSERT_NE(openModel(documents), nullptr);

    auto* document = dynamic_cast<meshstudio::MeshDocument*>(documents.current());
    ASSERT_NE(document, nullptr);

    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    view->activate();

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<meshstudio::MergeCommand>(vn::String(u8"merge")));

    const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&window);
    ASSERT_EQ(vn::appfw::gui::targetView(target), view);

    // No selected part: the default `selection` scope has nothing to flatten.
    const auto refused = runMeshCommand(commands, vn::String(u8"merge"), target);
    EXPECT_EQ(refused.status(), vn::appfw::CommandStatus::NotApplicable);

    // Select the ROOT: flattening it really replaces the hierarchy (an isolated child with no transform and one
    // entry is the documented no-op).
    view->selectNode(0u);
    const auto ran = runMeshCommand(commands, vn::String(u8"merge"), target);
    EXPECT_EQ(ran.status(), vn::appfw::CommandStatus::Success) << ran.message().as_std_str();
    EXPECT_TRUE(document->isDirty());
    EXPECT_EQ(document->triangleCount(), 2u) << "the merge keeps every triangle";
    ASSERT_EQ(view->selectedNodes().size(), 1u) << "the merged node becomes the selection";
    EXPECT_EQ(view->selectedNodes()[0], 0u);

    // One node is left, and both source entries carried no material, so they are one group.
    ASSERT_EQ(document->model()->nodes().size(), 1u);
    ASSERT_EQ(document->model()->meshes().size(), 1u);
    ASSERT_EQ(document->model()->nodes()[0].meshes.size(), 1u);
    EXPECT_EQ(document->model()->nodes()[0].meshes[0], 0u);
    const auto* merged_mesh = vn::obj_cast<vn::models::Mesh>(document->model()->meshes()[0].mesh.get());
    ASSERT_NE(merged_mesh, nullptr);
    EXPECT_EQ(merged_mesh->triangleCount(), 2u);

    // A headless run cannot answer the `selection` scope.
    const auto headless = runMeshCommand(commands, vn::String(u8"merge"));
    EXPECT_EQ(headless.status(), vn::appfw::CommandStatus::NotApplicable);
}

TEST(MeshStudioStructureTest, ThePanelAndViewCarryAMultiNodeSelectionSet)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    ASSERT_NE(openModel(documents), nullptr);
    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    view->activate();

    meshstudio::MeshStructurePanel panel;
    panel.follow(documents, window);
    ASSERT_EQ(panel.rowCount(), 3);

    // The tree's extended selection mirrors into the view's node set; the summary counts several nodes.
    panel.selectRows({ 1, 2 });
    ASSERT_EQ(view->selectedNodes().size(), 2u);
    EXPECT_EQ(view->selectedNodes()[0], 1u);
    EXPECT_EQ(view->selectedNodes()[1], 2u);
    EXPECT_TRUE(panel.rowSelected(1) && panel.rowSelected(2));
    EXPECT_FALSE(panel.rowSelected(0));
    EXPECT_EQ(summaryText(*view), QStringLiteral("2 nodes"));

    // Selecting in the view mirrors the row set back; replacing with one row drops the other.
    const std::uint32_t both[] = { 1u, 2u, 99u };
    view->selectNodes(both, meshstudio::SelectionMode::Replace);
    EXPECT_EQ(view->selectedNodes().size(), 2u) << "an unknown node index is ignored";
    EXPECT_TRUE(panel.rowSelected(1) && panel.rowSelected(2));
    panel.clickRow(1);
    ASSERT_EQ(view->selectedNodes().size(), 1u);
    EXPECT_EQ(view->selectedNodes()[0], 1u);
    EXPECT_FALSE(panel.rowSelected(2));

    // Clearing the tree selection clears the view's node set in the Node domain.
    panel.selectRows({});
    EXPECT_TRUE(view->selectedNodes().empty());
    EXPECT_EQ(view->activeDomain(), meshstudio::SelectionDomain::Node);
    EXPECT_EQ(summaryText(*view), QString());
}

TEST(MeshStudioStructureTest, MergeCommandFlattensSeveralSelectedNodesIntoOne)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    ASSERT_NE(openModel(documents), nullptr);

    auto* document = dynamic_cast<meshstudio::MeshDocument*>(documents.current());
    ASSERT_NE(document, nullptr);
    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    view->activate();

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<meshstudio::MergeCommand>(vn::String(u8"merge")));
    const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&window);

    const std::uint32_t children[] = { 1u, 2u };
    view->selectNodes(children, meshstudio::SelectionMode::Replace);
    const auto ran = runMeshCommand(commands, vn::String(u8"merge"), target);
    EXPECT_EQ(ran.status(), vn::appfw::CommandStatus::Success) << ran.message().as_std_str();
    EXPECT_TRUE(document->isDirty());
    EXPECT_EQ(document->triangleCount(), 2u) << "both selected subtrees are merged";

    // The root survives as the merged node's parent; the merged node becomes the new selection.
    ASSERT_EQ(document->model()->nodes().size(), 2u);
    EXPECT_EQ(document->model()->root(), 0u);
    ASSERT_EQ(view->selectedNodes().size(), 1u);
    EXPECT_EQ(view->selectedNodes()[0], 1u);
    ASSERT_EQ(document->model()->nodes()[0].children.size(), 1u);
    EXPECT_EQ(document->model()->nodes()[0].children[0], 1u);
    EXPECT_EQ(document->model()->nodes()[1].name, vn::String(u8"merged"));
    EXPECT_EQ(document->model()->meshes().size(), 1u);
}

TEST(MeshStudioStructureTest, FrameAndHideActOnEverySelectedNode)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    ASSERT_NE(openModel(documents), nullptr);
    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    view->activate();

    const auto scene_view = view->renderControl()->view();
    ASSERT_NE(scene_view, nullptr);
    const auto camera = scene_view->camera();
    ASSERT_NE(camera, nullptr);
    camera->lookAt(vn::math::Vec3d(0.0, 0.0, 7.0), vn::math::Vec3d(0.0, 0.0, 0.0), vn::math::Vec3d(0.0, 1.0, 0.0));
    camera->setPerspective(30.0, 0.1, 100.0);
    camera->setAspect(1.0);
    scene_view->resize(400, 400, 1.0);

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<meshstudio::FrameSelectionCommand>(vn::String(u8"frame_selection")));
    ASSERT_TRUE(commands.registerCommand<meshstudio::HideSelectedCommand>(vn::String(u8"hide_selected")));
    const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&window);

    const std::uint32_t children[] = { 1u, 2u };
    view->selectNodes(children, meshstudio::SelectionMode::Replace);
    const auto framed = commands.executeCommandAndWait(vn::String(u8"frame_selection"), target);
    EXPECT_EQ(framed.status(), vn::appfw::CommandStatus::Success) << framed.message().as_std_str();
    EXPECT_NEAR(camera->target().x, 0.0, 1.0e-6) << "the two child boxes are centred on the model root";

    int  visibility_changes = 0;
    auto connection = view->visibilityChanged.connect(
      [&visibility_changes](meshstudio::MeshRenderView&) { ++visibility_changes; });
    const auto hidden = commands.executeCommandAndWait(vn::String(u8"hide_selected"), target);
    EXPECT_EQ(hidden.status(), vn::appfw::CommandStatus::Success);
    EXPECT_FALSE(view->isNodeVisible(1u));
    EXPECT_FALSE(view->isNodeVisible(2u));
    EXPECT_EQ(visibility_changes, 1) << "a multi-node hide is one batch: one announcement, one frame";
    EXPECT_FALSE(documents.current()->isDirty()) << "framing and hiding are view state";
}

TEST(MeshStudioStructureTest, HidingMirrorsIntoThePanelAndPrunesTheHiddenSelection)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    ASSERT_NE(openModel(documents), nullptr);
    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    view->activate();

    meshstudio::MeshStructurePanel panel;
    panel.follow(documents, window);
    ASSERT_EQ(panel.rowCount(), 3);

    // Hiding through the view (or the Hide ribbon command) unchecks the row and drops the node from the selection.
    view->selectNode(2u);
    ASSERT_TRUE(panel.rowSelected(2));
    view->setNodeVisible(2u, false);
    EXPECT_FALSE(panel.rowChecked(2));
    EXPECT_TRUE(view->selectedNodes().empty()) << "a hidden node is no longer selected";

    view->showAll();
    EXPECT_TRUE(panel.rowChecked(2)) << "Show All re-checks the row through the change signal";

    // A triangle on an entry drawn only by the hidden node is pruned; the active domain stays Triangle.
    ASSERT_TRUE(view->setActiveSelectionDomain(u8"triangle"));
    view->selectTriangle(1u, 0u, meshstudio::SelectionMode::Replace);
    ASSERT_EQ(view->selectedTriangles().size(), 1u);
    view->setNodeVisible(2u, false);
    EXPECT_TRUE(view->selectedTriangles().empty());
    EXPECT_EQ(view->activeDomain(), meshstudio::SelectionDomain::Triangle);
    view->showAll();

    // A hidden ancestor hides its subtree: the children keep their own checked flags (N8), the selection is pruned.
    view->selectNode(1u);
    view->setNodeVisible(0u, false);
    EXPECT_FALSE(panel.rowChecked(0));
    EXPECT_TRUE(panel.rowChecked(1));
    EXPECT_TRUE(panel.rowChecked(2));
    EXPECT_TRUE(view->selectedNodes().empty());
    EXPECT_TRUE(view->visibleNodes().empty());
    view->showAll();

    // Hide multi-node selection through the command: the loop snapshots the set before hiding prunes it.
    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<meshstudio::HideSelectedCommand>(vn::String(u8"hide_selected")));
    const std::uint32_t children[] = { 1u, 2u };
    view->selectNodes(children, meshstudio::SelectionMode::Replace);
    const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&window);
    const auto hidden = commands.executeCommandAndWait(vn::String(u8"hide_selected"), target);
    EXPECT_EQ(hidden.status(), vn::appfw::CommandStatus::Success) << hidden.message().as_std_str();
    EXPECT_FALSE(panel.rowChecked(1));
    EXPECT_FALSE(panel.rowChecked(2));
    EXPECT_TRUE(view->selectedNodes().empty());
    EXPECT_FALSE(documents.current()->isDirty());
}

TEST(MeshStudioStructureTest, HideUnselectedKeepsTheSelectedSubtreeAndMirrorsThePanel)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    ASSERT_NE(openModel(documents), nullptr);
    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    view->activate();

    meshstudio::MeshStructurePanel panel;
    panel.follow(documents, window);
    ASSERT_EQ(panel.rowCount(), 3);

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<meshstudio::HideUnselectedCommand>(vn::String(u8"hide_unselected")));
    ASSERT_TRUE(commands.registerCommand<meshstudio::ShowAllCommand>(vn::String(u8"show_all")));
    const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&window);

    panel.clickRow(1);
    ASSERT_EQ(view->selectedNodes().size(), 1u);
    const auto isolated = commands.executeCommandAndWait(vn::String(u8"hide_unselected"), target);
    EXPECT_EQ(isolated.status(), vn::appfw::CommandStatus::Success) << isolated.message().as_std_str();
    EXPECT_TRUE(panel.rowChecked(0)) << "the ancestor path of the selection stays visible";
    EXPECT_TRUE(panel.rowChecked(1)) << "the selected node stays visible";
    EXPECT_FALSE(panel.rowChecked(2)) << "the unselected sibling branch is hidden";
    EXPECT_TRUE(panel.rowSelected(1));
    EXPECT_FALSE(documents.current()->isDirty());

    const auto shown = commands.executeCommandAndWait(vn::String(u8"show_all"), target);
    EXPECT_EQ(shown.status(), vn::appfw::CommandStatus::Success);
    EXPECT_TRUE(panel.rowChecked(2));
}

TEST(MeshStudioStructureTest, RightClickSelectsAnUnselectedRowAndOpensTheSelectionMenu)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    ASSERT_NE(openModel(documents), nullptr);
    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    view->activate();

    meshstudio::MeshStructurePanel panel;
    panel.follow(documents, window);
    panel.impl<QWidget>()->resize(320, 280);
    panel.impl<QWidget>()->show();
    QCoreApplication::processEvents();

    QTreeWidget* tree = panel.impl<QWidget>()->findChild<QTreeWidget*>();
    ASSERT_NE(tree, nullptr);
    QTreeWidgetItem* root = tree->topLevelItem(0);
    ASSERT_NE(root, nullptr);
    ASSERT_GE(root->childCount(), 2);
    QTreeWidgetItem* right_row = root->child(1);
    ASSERT_NE(right_row, nullptr);

    panel.selectRows({ 1 });
    ASSERT_EQ(view->selectedNodes().size(), 1u);

    QStringList labels;
    bool        inspected = false;
    int         menu_opens = 0;
    QTimer::singleShot(0, [&labels, &inspected, &menu_opens] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (menu == nullptr) {
            return;
        }
        ++menu_opens;
        for (QAction* action : menu->actions()) {
            if (action != nullptr && !action->isSeparator()) {
                labels.push_back(action->text());
            }
        }
        inspected = true;
        menu->close();
    });
    const QRect row_rect = tree->visualItemRect(right_row);
    ASSERT_FALSE(row_rect.isEmpty());
    panel.showContextMenuAt(row_rect.center());

    EXPECT_TRUE(inspected) << "the right-click opens the selection menu";
    EXPECT_EQ(view->selectedNodes().size(), 1u) << "a right click on an unselected row selects only that row";
    EXPECT_EQ(view->selectedNodes()[0], 2u);
    EXPECT_EQ(labels, (QStringList{ QStringLiteral("Frame Selection"), QStringLiteral("Hide Selected"),
                                    QStringLiteral("Hide Unselected"), QStringLiteral("Show All") }));

    // The product policy filters the menu: a withheld command gets no item.
    vn::appfw::CommandPolicy policy;
    policy.hidden = { vn::String(u8"hide_unselected") };
    panel.setCommandPolicy(policy);
    labels.clear();
    inspected = false;
    QTimer::singleShot(0, [&labels, &inspected, &menu_opens] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (menu == nullptr) {
            return;
        }
        ++menu_opens;
        for (QAction* action : menu->actions()) {
            if (action != nullptr && !action->isSeparator()) {
                labels.push_back(action->text());
            }
        }
        inspected = true;
        menu->close();
    });
    panel.showContextMenuAt(row_rect.center());
    EXPECT_TRUE(inspected);
    EXPECT_FALSE(labels.contains(QStringLiteral("Hide Unselected")));
    EXPECT_TRUE(labels.contains(QStringLiteral("Hide Selected")));

    // A policy that withholds every entry makes the right click a no-op, including the selection change.
    vn::appfw::CommandPolicy all_hidden;
    all_hidden.hidden = { vn::String(u8"frame_selection"), vn::String(u8"hide_selected"),
                          vn::String(u8"hide_unselected"), vn::String(u8"show_all") };
    panel.setCommandPolicy(all_hidden);
    panel.selectRows({ 1 });
    ASSERT_EQ(view->selectedNodes().size(), 1u);
    ASSERT_EQ(view->selectedNodes()[0], 1u);
    const int opens_before = menu_opens;
    panel.showContextMenuAt(row_rect.center());
    EXPECT_EQ(menu_opens, opens_before) << "no menu is opened when the policy withholds every entry";
    ASSERT_EQ(view->selectedNodes().size(), 1u);
    EXPECT_EQ(view->selectedNodes()[0], 1u) << "a policy-empty right click does not change the selection";
}

TEST(SelectionDomainsTest, MeshViewOffersNodeAndTriangleAndUsesTheAbilityEvent)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    ASSERT_NE(openModel(documents), nullptr);
    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    view->activate();

    auto* ability = dynamic_cast<vn::appfw::gui::SelectionDomains*>(view);
    ASSERT_NE(ability, nullptr);

    const std::span<const vn::appfw::gui::SelectionDomainOption> options = ability->selectionDomains();
    ASSERT_EQ(options.size(), 2u);
    EXPECT_EQ(options[0].id, vn::String(u8"node"));
    EXPECT_EQ(options[1].id, vn::String(u8"triangle"));
    EXPECT_EQ(options[0].label, vn::appfw::translate("meshstudio", "Node"));
    EXPECT_EQ(options[1].label, vn::appfw::translate("meshstudio", "Triangle"));
    EXPECT_FALSE(options[0].icon.isNull());
    EXPECT_FALSE(options[1].icon.isNull());
    EXPECT_EQ(ability->activeSelectionDomain(), vn::String(u8"node"));

    std::vector<vn::String> seen;
    auto connection = ability->activeSelectionDomainChanged.connect(
      [&seen](vn::appfw::gui::SelectionDomains& sender, vn::EventArgs&) { seen.push_back(sender.activeSelectionDomain()); });

    EXPECT_FALSE(ability->setActiveSelectionDomain(vn::String()));
    EXPECT_FALSE(ability->setActiveSelectionDomain(u8"face"));
    EXPECT_EQ(view->activeDomain(), meshstudio::SelectionDomain::Node);
    EXPECT_TRUE(seen.empty());

    EXPECT_TRUE(ability->setActiveSelectionDomain(u8"triangle"));
    EXPECT_EQ(view->activeDomain(), meshstudio::SelectionDomain::Triangle);
    EXPECT_EQ(ability->activeSelectionDomain(), vn::String(u8"triangle"));
    ASSERT_EQ(seen.size(), 1u);
    EXPECT_EQ(seen.back(), vn::String(u8"triangle"));
    EXPECT_TRUE(ability->setActiveSelectionDomain(u8"triangle"));
    EXPECT_EQ(seen.size(), 1u);

    EXPECT_TRUE(ability->setActiveSelectionDomain(u8"node"));
    EXPECT_EQ(view->activeDomain(), meshstudio::SelectionDomain::Node);
    EXPECT_EQ(seen.size(), 2u);
    EXPECT_EQ(seen.back(), vn::String(u8"node"));

    const auto scene_view = view->renderControl()->view();
    ASSERT_NE(scene_view, nullptr);
    vn::windowing::KeyEvent key;
    key.pressed = true;
    key.code    = vn::windowing::KeyCode::D2;
    scene_view->pushEvent(key);
    EXPECT_EQ(view->activeDomain(), meshstudio::SelectionDomain::Triangle);
    EXPECT_EQ(seen.size(), 3u);
    EXPECT_EQ(seen.back(), vn::String(u8"triangle"));
    key.code = vn::windowing::KeyCode::D1;
    scene_view->pushEvent(key);
    EXPECT_EQ(view->activeDomain(), meshstudio::SelectionDomain::Node);
    EXPECT_EQ(seen.size(), 4u);
    EXPECT_EQ(seen.back(), vn::String(u8"node"));

    // Selecting a triangle in Node mode switches the active domain through the shared state machine and announces it
    // once through the ability.
    const std::size_t before_select = seen.size();
    view->selectTriangle(0u, 0u, meshstudio::SelectionMode::Replace);
    EXPECT_EQ(view->activeDomain(), meshstudio::SelectionDomain::Triangle);
    EXPECT_EQ(seen.size(), before_select + 1u);
    EXPECT_EQ(seen.back(), vn::String(u8"triangle"));
}
