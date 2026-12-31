// MeshStudio's workbench mechanisms: the document-owned edit/undo protocol, the dirty baseline, the close rule,
// and the view actions that frame and filter the selection without touching the document.

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <QAction>
#include <QApplication>
#include <QGuiApplication>
#include <QKeySequence>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QWidget>
#include <QWindow>

#include <vine/Object.hpp>
#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/gui/CentralDocumentHost.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <vine/appfw/gui/DockPanelManager.hpp>
#include <vine/appfw/gui/DocumentViewRegistry.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/meshio/MeshLoader.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/TriangleMesh.hpp>
#include <vine/windowing/InputEvent.hpp>
#include <meshstudio/kit/Operations.hpp>

#include "MeshAvailabilityRefresh.hpp"
#include "MeshShortcuts.hpp"
#include "MeshDocument.hpp"
#include "MeshProperties.hpp"
#include "MeshPropertiesPanel.hpp"
#include "MeshRenderView.hpp"
#include "commands/DeleteTrianglesCommand.hpp"
#include "commands/FrameSelectionCommand.hpp"
#include "commands/CompactVerticesCommand.hpp"
#include "commands/ExportCommand.hpp"
#include "commands/FlipNormalsCommand.hpp"
#include "commands/GenerateNormalsCommand.hpp"
#include "commands/HideSelectedCommand.hpp"
#include "commands/HideUnselectedCommand.hpp"
#include "commands/ClearSelectionCommand.hpp"
#include "commands/InvertSelectionCommand.hpp"
#include "commands/MeshRedoEditCommand.hpp"
#include "commands/MeshUndoEditCommand.hpp"
#include "commands/MergeCommand.hpp"
#include "commands/ReloadDocumentCommand.hpp"
#include "commands/RenameNodeCommand.hpp"
#include "commands/SelectAllCommand.hpp"
#include "commands/ShowAllCommand.hpp"
#include "commands/SimplifyCommand.hpp"
#include "commands/WeldVerticesCommand.hpp"

namespace
{

namespace kit = meshstudio::kit;

constexpr const char8_t* kMeshType = meshstudio::MeshDocument::kTypeId;

vn::sptr<vn::models::TriangleMesh> makePartMesh(const float cx)
{
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({
      vn::math::Vec3f{ cx - 0.5f, -0.5f, 0.0f },
      vn::math::Vec3f{ cx + 0.5f, -0.5f, 0.0f },
      vn::math::Vec3f{ cx,        0.5f,  0.0f }
    });
    mesh->setIndices({ 0u, 1u, 2u });
    return mesh;
}

/**
 * @brief Root with two child nodes, each drawing one triangle at x = -1 or +1.
 */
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
    left_entry.mesh = makePartMesh(-1.0f);
    vn::models::Model::Entry right_entry;
    right_entry.mesh = makePartMesh(1.0f);

    model->setNodes({ root, left, right });
    model->setMeshes({ left_entry, right_entry });
    model->setRoot(0u);
    return model;
}

/**
 * @brief Root with two child nodes drawing the same mesh entry.
 */
vn::sptr<vn::models::Model> makeSharedEntryModel()
{
    auto                    model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node root;
    root.name     = u8"root";
    root.children = { 1u, 2u };
    vn::models::Model::Node left;
    left.name   = u8"left";
    left.meshes = { 0u };
    vn::models::Model::Node right;
    right.name   = u8"right";
    right.meshes = { 0u };
    vn::models::Model::Entry entry;
    entry.mesh = makePartMesh(0.0f);

    model->setNodes({ root, left, right });
    model->setMeshes({ entry });
    model->setRoot(0u);
    return model;
}

/**
 * @brief One mesh over a 3x3 vertex grid: 8 triangles over two cells per axis.
 */
vn::sptr<vn::models::Model> makeGridModel()
{
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    vn::models::Vec3fArray positions;
    for (std::uint32_t z = 0; z < 3u; ++z) {
        for (std::uint32_t x = 0; x < 3u; ++x) {
            positions.emplace_back(static_cast<float>(x), 0.0f, static_cast<float>(z));
        }
    }
    mesh->setPositions(std::move(positions));
    mesh->setIndices({ 0u, 3u, 1u, 1u, 3u, 4u, 1u, 4u, 2u, 2u, 4u, 5u, 3u, 6u, 4u, 4u, 6u, 7u, 4u, 7u, 5u, 5u, 7u, 8u });

    auto                    model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node node;
    node.meshes = { 0u };
    vn::models::Model::Entry entry;
    entry.mesh = mesh;
    model->setNodes({ std::move(node) });
    model->setMeshes({ std::move(entry) });
    model->setRoot(0u);
    return model;
}

struct WorkbenchPayload : public vn::Object {
    VN_OBJECT_META_DECL;

    vn::String                  name;
    vn::sptr<vn::models::Model> model;
};

VN_OBJECT_META_IMPL(WorkbenchPayload, vn::Object)

class TestMeshDocument : public meshstudio::MeshDocument {
  public:
    using MeshDocument::MeshDocument;

    using MeshDocument::markSaved;
};

struct WorkbenchHost {
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;
    vn::appfw::gui::CentralDocumentHost* host{ nullptr };
    meshstudio::MeshDocument*            document{ nullptr };
    meshstudio::MeshRenderView*          view{ nullptr };

    bool open(vn::sptr<vn::models::Model> model = {})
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
        if (!documents.registerOpener<WorkbenchPayload>({
              .type_id = kMeshType,
              .open    = [](const WorkbenchPayload& payload) -> std::unique_ptr<vn::appfw::Document> {
                  return std::make_unique<meshstudio::MeshDocument>(payload.name, vn::sptr<vn::models::Model>(payload.model));
              },
            })) {
            return false;
        }
        if (!views.registerView(kMeshType, meshstudio::createRenderView)) {
            return false;
        }
        host = new vn::appfw::gui::CentralDocumentHost(documents, views, *docks);

        WorkbenchPayload payload;
        payload.name  = u8"workbench";
        payload.model = model != nullptr ? std::move(model) : makeTwoNodeModel();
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
        return true;
    }

    ~WorkbenchHost()
    {
        delete host;
    }
};

vn::appfw::CommandResult runMeshCommand(vn::appfw::CommandManager& commands, const vn::String& name,
                                        const vn::appfw::CommandTarget& target = {})
{
    return vn::appfw::MainThreadDispatcher::runToCompletion(commands.executeCommandAsync(name, target));
}

void setCameraLookingDownZ(meshstudio::MeshRenderView& view)
{
    const auto scene_view = view.renderControl()->view();
    ASSERT_NE(scene_view, nullptr);
    const auto camera = scene_view->camera();
    ASSERT_NE(camera, nullptr);
    camera->lookAt(vn::math::Vec3d(0.0, 0.0, 7.0), vn::math::Vec3d(0.0, 0.0, 0.0), vn::math::Vec3d(0.0, 1.0, 0.0));
    camera->setPerspective(30.0, 0.1, 100.0);
    camera->setAspect(1.0);
    scene_view->resize(400, 400, 1.0);
}

} // namespace

namespace
{

QString toQtText(const vn::String& text)
{
    return QString::fromUtf8(text.data(), static_cast<int>(text.size()));
}

} // namespace

TEST(MeshStudioWorkbenchTest, UndoRedoRestoresTheModelAndDirtyFollowsTheSavedBaseline)
{
    auto                    document = std::make_unique<TestMeshDocument>(u8"mesh", makeTwoNodeModel());
    const vn::models::Mesh* original_left = document->model()->meshes()[0].mesh.get();
    ASSERT_NE(original_left, nullptr);
    EXPECT_FALSE(document->isDirty());
    EXPECT_FALSE(document->canUndo());
    EXPECT_EQ(document->revision(), 0u);

    int  broadcasts = 0;
    auto connection = document->changed.connect([&broadcasts](vn::appfw::ContentDocument&) { ++broadcasts; });

    meshstudio::MeshDocument::EditRequest request = document->beginEdit();
    ASSERT_NE(request.model, nullptr);
    const kit::TriangleRef first_triangle{ 0u, 0u };
    kit::OperationResult   result = kit::deleteTriangles(*request.model, std::span<const kit::TriangleRef>(&first_triangle, 1u));
    ASSERT_TRUE(result.ok) << result.message.as_std_str();
    ASSERT_TRUE(result.changed);
    ASSERT_TRUE(document->commitEdit(request, request.model));
    EXPECT_EQ(broadcasts, 1);
    EXPECT_TRUE(document->isDirty());
    EXPECT_TRUE(document->canUndo());
    EXPECT_EQ(document->undoDepth(), 1u);
    EXPECT_EQ(document->revision(), 1u);
    EXPECT_EQ(document->triangleCount(), 1u);
    EXPECT_NE(document->model()->meshes()[0].mesh.get(), original_left) << "the edit installed a new mesh object";

    ASSERT_TRUE(document->undo());
    EXPECT_EQ(broadcasts, 2);
    EXPECT_FALSE(document->isDirty()) << "undo back to the open baseline is clean";
    EXPECT_EQ(document->triangleCount(), 2u);
    EXPECT_EQ(document->model()->meshes()[0].mesh.get(), original_left) << "the shallow snapshot restored the original mesh";
    EXPECT_FALSE(document->canUndo());
    EXPECT_TRUE(document->canRedo());
    EXPECT_EQ(document->revision(), 2u);

    ASSERT_TRUE(document->redo());
    EXPECT_EQ(broadcasts, 3);
    EXPECT_TRUE(document->isDirty());
    EXPECT_TRUE(document->canUndo());
    EXPECT_FALSE(document->canRedo());

    // Save makes the edited content the new baseline; undo away from it is dirty again, redo back is clean.
    document->markSaved();
    EXPECT_FALSE(document->isDirty());
    request = document->beginEdit();
    ASSERT_NE(request.model, nullptr);
    result = kit::deleteTriangles(*request.model, std::span<const kit::TriangleRef>(&first_triangle, 1u));
    ASSERT_TRUE(result.ok && result.changed);
    ASSERT_TRUE(document->commitEdit(request, request.model));
    EXPECT_TRUE(document->isDirty());
    ASSERT_TRUE(document->undo());
    EXPECT_FALSE(document->isDirty()) << "undo back to the saved baseline is clean";
    ASSERT_TRUE(document->undo());
    EXPECT_TRUE(document->isDirty()) << "undoing past the saved baseline is dirty again";
    ASSERT_TRUE(document->redo());
    EXPECT_FALSE(document->isDirty());
}

TEST(MeshStudioWorkbenchTest, AStaleEditIsRefusedAndLeavesTheDocumentUntouched)
{
    TestMeshDocument document(u8"mesh", makeTwoNodeModel());

    const meshstudio::MeshDocument::EditRequest stale_request = document.beginEdit();
    ASSERT_NE(stale_request.model, nullptr);

    // Another edit commits first and moves the revision on.
    meshstudio::MeshDocument::EditRequest first = document.beginEdit();
    const kit::OperationResult           result = kit::generateNormals(*first.model, meshstudio::kit::GenerateNormalsOptions{ meshstudio::kit::NormalShading::Flat });
    ASSERT_TRUE(result.ok && result.changed);
    ASSERT_TRUE(document.commitEdit(first, first.model));
    const std::uint64_t revision = document.revision();
    const auto*         current  = document.model()->meshes()[0].mesh.get();
    int                 broadcasts = 0;
    auto                connection = document.changed.connect([&broadcasts](vn::appfw::ContentDocument&) { ++broadcasts; });

    // The stale request cannot overwrite the newer content.
    const kit::OperationResult stale_result = kit::generateNormals(*stale_request.model, meshstudio::kit::GenerateNormalsOptions{ meshstudio::kit::NormalShading::Smooth });
    ASSERT_TRUE(stale_result.ok && stale_result.changed);
    EXPECT_FALSE(document.commitEdit(stale_request, stale_request.model));
    EXPECT_EQ(document.revision(), revision);
    EXPECT_EQ(document.model()->meshes()[0].mesh.get(), current);
    EXPECT_EQ(document.undoDepth(), 1u);
    EXPECT_EQ(broadcasts, 0) << "a refused stale commit announces nothing";

    // Undo/redo also move the revision on, so a request captured before them is stale after.
    meshstudio::MeshDocument::EditRequest before_undo = document.beginEdit();
    ASSERT_TRUE(document.undo());
    EXPECT_FALSE(document.commitEdit(before_undo, before_undo.model));
}

TEST(MeshStudioWorkbenchTest, AnEditRequestIsBoundToItsDocumentAndRefusesMissingModels)
{
    TestMeshDocument first(u8"first", makeTwoNodeModel());
    TestMeshDocument second(u8"second", makeTwoNodeModel());

    const meshstudio::MeshDocument::EditRequest foreign = first.beginEdit();
    ASSERT_NE(foreign.model, nullptr);
    ASSERT_EQ(second.revision(), 0u);
    EXPECT_FALSE(second.commitEdit(foreign, foreign.model)) << "a request issued by another document is refused";
    EXPECT_EQ(second.revision(), 0u);
    EXPECT_FALSE(second.canUndo());
    EXPECT_FALSE(second.isDirty());

    const meshstudio::MeshDocument::EditRequest own = second.beginEdit();
    EXPECT_FALSE(second.commitEdit(own, {})) << "a working-copy edit needs an edited model";
    EXPECT_EQ(second.revision(), 0u);
    EXPECT_FALSE(second.isDirty());
    EXPECT_TRUE(second.commitEdit(own, own.model));
    EXPECT_EQ(second.revision(), 1u);
    EXPECT_EQ(second.undoDepth(), 1u);

    TestMeshDocument empty(u8"empty", vn::sptr<vn::models::Model>{});
    const meshstudio::MeshDocument::EditRequest empty_request = empty.beginEdit();
    EXPECT_EQ(empty_request.model, nullptr);
    EXPECT_EQ(empty_request.owner, static_cast<const meshstudio::MeshDocument*>(&empty));
    EXPECT_FALSE(empty.commitEdit(empty_request, makeTwoNodeModel())) << "an empty document has no working copy";
    EXPECT_EQ(empty.revision(), 0u);
    EXPECT_FALSE(empty.isDirty());
}

TEST(MeshStudioWorkbenchTest, UndoRedoRestoresMultipleEditsAndNewEditClearsRedo)
{
    TestMeshDocument document(u8"mesh", makeTwoNodeModel());
    const auto*      left_original  = document.model()->meshes()[0].mesh.get();
    const auto*      right_original = document.model()->meshes()[1].mesh.get();

    meshstudio::MeshDocument::EditRequest first = document.beginEdit();
    ASSERT_TRUE(kit::renameNode(*first.model, 1u, vn::String(u8"renamed")).changed);
    ASSERT_TRUE(document.commitEdit(first, first.model));

    meshstudio::MeshDocument::EditRequest second = document.beginEdit();
    ASSERT_TRUE(kit::renameNode(*second.model, 2u, vn::String(u8"tail")).changed);
    ASSERT_TRUE(document.commitEdit(second, second.model));

    meshstudio::MeshDocument::EditRequest third = document.beginEdit();
    ASSERT_TRUE(kit::generateNormals(*third.model, kit::GenerateNormalsOptions{ kit::NormalShading::Flat }).changed);
    ASSERT_TRUE(document.commitEdit(third, third.model));

    EXPECT_EQ(document.undoDepth(), 3u);
    EXPECT_FALSE(document.canRedo());
    EXPECT_TRUE(document.isDirty());
    EXPECT_NE(document.model()->meshes()[0].mesh.get(), left_original);

    ASSERT_TRUE(document.undo());
    EXPECT_EQ(document.model()->nodes()[1].name, vn::String(u8"renamed"));
    EXPECT_EQ(document.model()->nodes()[2].name, vn::String(u8"tail"));
    EXPECT_EQ(document.model()->meshes()[0].mesh.get(), left_original);
    EXPECT_EQ(document.model()->meshes()[1].mesh.get(), right_original);
    EXPECT_TRUE(document.isDirty());
    EXPECT_EQ(document.redoDepth(), 1u);

    ASSERT_TRUE(document.undo());
    EXPECT_EQ(document.model()->nodes()[1].name, vn::String(u8"renamed"));
    EXPECT_EQ(document.model()->nodes()[2].name, vn::String(u8"right"));
    EXPECT_TRUE(document.isDirty());
    ASSERT_TRUE(document.undo());
    EXPECT_EQ(document.model()->nodes()[1].name, vn::String(u8"left"));
    EXPECT_FALSE(document.isDirty());
    EXPECT_FALSE(document.canUndo());
    EXPECT_EQ(document.redoDepth(), 3u);

    ASSERT_TRUE(document.redo());
    EXPECT_EQ(document.model()->nodes()[1].name, vn::String(u8"renamed"));
    EXPECT_TRUE(document.isDirty());
    EXPECT_EQ(document.redoDepth(), 2u);

    // A new edit after an undo clears the redo branch and pushes the current state on undo.
    meshstudio::MeshDocument::EditRequest branch = document.beginEdit();
    ASSERT_TRUE(kit::renameNode(*branch.model, 0u, vn::String(u8"newroot")).changed);
    ASSERT_TRUE(document.commitEdit(branch, branch.model));
    EXPECT_EQ(document.redoDepth(), 0u);
    EXPECT_FALSE(document.canRedo());
    EXPECT_FALSE(document.redo());
    EXPECT_EQ(document.undoDepth(), 2u);
    EXPECT_EQ(document.model()->nodes()[0].name, vn::String(u8"newroot"));
}

TEST(MeshStudioWorkbenchTest, AdoptingTheSourceClearsRedoHistoryToo)
{
    TestMeshDocument document(u8"mesh", makeTwoNodeModel());
    meshstudio::MeshDocument::EditRequest request = document.beginEdit();
    ASSERT_TRUE(document.commitEdit(request, makeTwoNodeModel()));
    ASSERT_TRUE(document.canUndo());
    ASSERT_TRUE(document.undo());
    ASSERT_FALSE(document.canUndo());
    ASSERT_TRUE(document.canRedo());

    const meshstudio::MeshDocument::EditRequest before_adopt = document.beginEdit();
    document.adoptSourceModel(makeTwoNodeModel());
    EXPECT_FALSE(document.canUndo());
    EXPECT_FALSE(document.canRedo());
    EXPECT_EQ(document.undoDepth(), 0u);
    EXPECT_EQ(document.redoDepth(), 0u);
    EXPECT_FALSE(document.isDirty());
    EXPECT_EQ(document.revision(), 3u);
    EXPECT_FALSE(document.commitEdit(before_adopt, before_adopt.model));
    EXPECT_EQ(document.revision(), 3u) << "adoption still invalidates requests captured before it";
}

TEST(MeshStudioWorkbenchTest, BoundedHistoryDropsTheOldestSnapshots)
{
    TestMeshDocument document(u8"mesh", makeTwoNodeModel());
    for (std::size_t step = 0; step < meshstudio::MeshDocument::kMaxHistoryDepth + 5u; ++step) {
        document.commitChange();
    }
    EXPECT_EQ(document.undoDepth(), meshstudio::MeshDocument::kMaxHistoryDepth);
}

TEST(MeshStudioWorkbenchTest, AdoptingTheSourceClearsHistoryAndTheBaseline)
{
    TestMeshDocument document(u8"mesh", makeTwoNodeModel());
    meshstudio::MeshDocument::EditRequest request = document.beginEdit();
    ASSERT_TRUE(document.commitEdit(request, makeTwoNodeModel()));
    ASSERT_TRUE(document.isDirty());
    ASSERT_TRUE(document.canUndo());

    document.adoptSourceModel(makeTwoNodeModel());
    EXPECT_FALSE(document.isDirty());
    EXPECT_FALSE(document.canUndo());
    EXPECT_FALSE(document.canRedo());
    EXPECT_EQ(document.undoDepth(), 0u);
    EXPECT_EQ(document.redoDepth(), 0u);
    EXPECT_EQ(document.revision(), 2u) << "adoption advances the revision after the edit";
}

TEST(MeshStudioWorkbenchTest, DirtyDocumentsRefuseSilentClose)
{
    TestMeshDocument document(u8"mesh", makeTwoNodeModel());
    EXPECT_TRUE(document.canClose());

    meshstudio::MeshDocument::EditRequest request = document.beginEdit();
    const kit::OperationResult           result  = kit::generateNormals(*request.model, meshstudio::kit::GenerateNormalsOptions{ meshstudio::kit::NormalShading::Flat });
    ASSERT_TRUE(result.ok && result.changed);
    ASSERT_TRUE(document.commitEdit(request, request.model));
    EXPECT_TRUE(document.isDirty());
    EXPECT_FALSE(document.canClose()) << "a dirty document cannot close silently";

    ASSERT_TRUE(document.undo());
    EXPECT_TRUE(document.canClose()) << "undo back to the source content closes freely";

    document.markSaved();
    EXPECT_TRUE(document.canClose());
}

TEST(MeshStudioWorkbenchTest, UndoRedoCommandsMapEmptyHistoryToNotApplicable)
{
    WorkbenchHost host;
    ASSERT_TRUE(host.open());

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<meshstudio::MeshUndoEditCommand>(vn::String(u8"undo_edit")));
    ASSERT_TRUE(commands.registerCommand<meshstudio::MeshRedoEditCommand>(vn::String(u8"redo_edit")));
    const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&host.window);

    const auto empty_undo = commands.executeCommandAndWait(vn::String(u8"undo_edit"), target);
    EXPECT_EQ(empty_undo.status(), vn::appfw::CommandStatus::NotApplicable);
    const auto empty_redo = commands.executeCommandAndWait(vn::String(u8"redo_edit"), target);
    EXPECT_EQ(empty_redo.status(), vn::appfw::CommandStatus::NotApplicable);

    meshstudio::MeshDocument::EditRequest request = host.document->beginEdit();
    const kit::OperationResult           result  = kit::generateNormals(*request.model, meshstudio::kit::GenerateNormalsOptions{ meshstudio::kit::NormalShading::Flat });
    ASSERT_TRUE(result.ok && result.changed);
    ASSERT_TRUE(host.document->commitEdit(request, request.model));
    const std::uint64_t edited_revision = host.document->revision();

    const auto undone = commands.executeCommandAndWait(vn::String(u8"undo_edit"), target);
    EXPECT_EQ(undone.status(), vn::appfw::CommandStatus::Success);
    EXPECT_FALSE(host.document->isDirty());
    EXPECT_EQ(host.document->revision(), edited_revision + 1u);

    const auto redone = commands.executeCommandAndWait(vn::String(u8"redo_edit"), target);
    EXPECT_EQ(redone.status(), vn::appfw::CommandStatus::Success);
    EXPECT_TRUE(host.document->isDirty());
}

TEST(MeshStudioWorkbenchTest, FrameSelectionFramesASelectedTriangleInWorldSpace)
{
    WorkbenchHost host;
    ASSERT_TRUE(host.open());
    setCameraLookingDownZ(*host.view);

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<meshstudio::FrameSelectionCommand>(vn::String(u8"frame_selection")));
    const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&host.window);

    // Select a triangle on the left part: no node is selected, so the triangle's world box is framed.
    host.view->selectTriangle(0u, 0u, meshstudio::SelectionMode::Replace);
    ASSERT_TRUE(host.view->selectedTriangles().size() == 1u);
    ASSERT_TRUE(host.view->selectedNodes().empty());

    const auto framed = commands.executeCommandAndWait(vn::String(u8"frame_selection"), target);
    EXPECT_EQ(framed.status(), vn::appfw::CommandStatus::Success) << framed.message().as_std_str();
    const auto camera = host.view->renderControl()->view()->camera();
    ASSERT_NE(camera, nullptr);
    EXPECT_NEAR(camera->target().x, -1.0, 1.0e-5) << "the left triangle lives at x = -1 in world space";
    EXPECT_LT((camera->eye() - camera->target()).length(), 7.0) << "framing pulls the camera closer than the whole scene";
    EXPECT_FALSE(host.document->isDirty()) << "framing is view state";
}

TEST(MeshStudioWorkbenchTest, ViewChordsFrameHideShowAndInvertWithoutTouchingTheDocument)
{
    WorkbenchHost host;
    ASSERT_TRUE(host.open());
    setCameraLookingDownZ(*host.view);

    auto* app = vn::appfw::Application::current();
    ASSERT_NE(app, nullptr);
    auto* commands = app->commandManager();
    ASSERT_NE(commands, nullptr);
    for (const char8_t* name : { u8"frame_selection", u8"hide_selected", u8"hide_unselected", u8"show_all" }) {
        commands->unregisterCommand(vn::String(name));
    }
    ASSERT_TRUE(commands->registerCommand<meshstudio::FrameSelectionCommand>(vn::String(u8"frame_selection")));
    ASSERT_TRUE(commands->registerCommand<meshstudio::HideSelectedCommand>(vn::String(u8"hide_selected")));
    ASSERT_TRUE(commands->registerCommand<meshstudio::HideUnselectedCommand>(vn::String(u8"hide_unselected")));
    ASSERT_TRUE(commands->registerCommand<meshstudio::ShowAllCommand>(vn::String(u8"show_all")));

    meshstudio::MeshAvailabilityRefresh availability_refresh(*commands, *host.host);
    auto shortcuts = meshstudio::installMeshStudioShortcuts(host.window, app->commandPolicy());
    ASSERT_EQ(shortcuts.size(), 5u) << "the product shortcuts include B for box_select";
    QWidget* const window_widget = host.window.impl<QWidget>();
    ASSERT_NE(window_widget, nullptr);
    const auto press_shortcut = [&](const char8_t* key) {
        const QKeySequence wanted = QKeySequence::fromString(QString::fromUtf8(reinterpret_cast<const char*>(key)));
        for (QAction* action : window_widget->actions()) {
            if (action != nullptr && action->shortcut() == wanted) {
                action->trigger();
                for (int tick = 0; tick < 200; ++tick) {
                    QCoreApplication::processEvents();
                }
                return true;
            }
        }
        return false;
    };

    const auto scene_view = host.view->renderControl()->view();
    ASSERT_NE(scene_view, nullptr);
    const auto camera = scene_view->camera();
    ASSERT_NE(camera, nullptr);
    const auto press_view = [&](vn::windowing::KeyCode code, vn::windowing::ModifierKey modifiers = vn::windowing::ModifierKey::None) {
        vn::windowing::KeyEvent key;
        key.pressed   = true;
        key.code      = code;
        key.modifiers = modifiers;
        scene_view->pushEvent(key);
    };

    // The view-state chords are window-level command shortcuts: F frames the selection (the right node sits at x = 1).
    host.view->selectNode(2u);
    ASSERT_TRUE(press_shortcut(u8"F"));
    EXPECT_NEAR(camera->target().x, 1.0, 1.0e-5);
    EXPECT_FALSE(host.document->isDirty()) << "framing is view state";

    // H hides the selected node; hiding prunes the selection. Alt+H shows every hidden node again.
    ASSERT_TRUE(press_shortcut(u8"H"));
    EXPECT_FALSE(host.view->isNodeVisible(2u));
    EXPECT_TRUE(host.view->selectedNodes().empty());
    ASSERT_TRUE(press_shortcut(u8"Alt+H"));
    EXPECT_TRUE(host.view->isNodeVisible(2u));

    // Shift+H hides the unselected nodes while keeping the selection and its ancestor path visible.
    host.view->selectNode(1u);
    ASSERT_TRUE(press_shortcut(u8"Shift+H"));
    EXPECT_TRUE(host.view->isNodeVisible(0u));
    EXPECT_TRUE(host.view->isNodeVisible(1u));
    EXPECT_FALSE(host.view->isNodeVisible(2u));
    EXPECT_EQ(host.view->selectedNodes().size(), 1u);
    EXPECT_EQ(host.view->selectedNodes()[0], 1u);
    ASSERT_TRUE(press_shortcut(u8"Alt+H"));
    EXPECT_TRUE(host.view->isNodeVisible(2u));

    // Ctrl+I stays a view tool chord and inverts the active domain's selection over the visible population.
    host.view->selectNode(1u);
    press_view(vn::windowing::KeyCode::I, vn::windowing::ModifierKey::Control);
    const std::span<const std::uint32_t> selected = host.view->selectedNodes();
    ASSERT_EQ(selected.size(), 2u);
    EXPECT_EQ(selected[0], 0u);
    EXPECT_EQ(selected[1], 2u);

    EXPECT_FALSE(host.document->isDirty()) << "every chord is view state only";
    EXPECT_EQ(host.document->undoDepth(), 0u);

    shortcuts.clear();
    for (const char8_t* name : { u8"frame_selection", u8"hide_selected", u8"hide_unselected", u8"show_all" }) {
        commands->unregisterCommand(vn::String(name));
    }
}

TEST(MeshStudioWorkbenchTest, EscapeClearsTheSelectionWithoutTouchingTheDocument)
{
    WorkbenchHost host;
    ASSERT_TRUE(host.open());

    const auto scene_view = host.view->renderControl()->view();
    ASSERT_NE(scene_view, nullptr);
    host.view->selectNode(2u);
    ASSERT_EQ(host.view->selectedNodes().size(), 1u);

    vn::windowing::KeyEvent key;
    key.pressed = true;
    key.code    = vn::windowing::KeyCode::Escape;
    scene_view->pushEvent(key);
    EXPECT_TRUE(host.view->selectedNodes().empty());
    EXPECT_FALSE(host.document->isDirty());

    host.view->selectTriangle(0u, 0u, meshstudio::SelectionMode::Replace);
    ASSERT_FALSE(host.view->selectedTriangles().empty());
    scene_view->pushEvent(key);
    EXPECT_TRUE(host.view->selectedTriangles().empty());
    EXPECT_EQ(host.view->activeDomain(), meshstudio::SelectionDomain::Triangle) << "clearing keeps the active domain";
    EXPECT_FALSE(host.document->isDirty());
}

TEST(MeshStudioWorkbenchTest, SimplifyRunsOnAWorkingCopyAndUndoesTheCommit)
{
    WorkbenchHost host;
    ASSERT_TRUE(host.open(makeGridModel()));
    ASSERT_EQ(host.document->triangleCount(), 8u);

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<meshstudio::SimplifyCommand>(vn::String(u8"simplify")));
    const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&host.window);
    ASSERT_EQ(vn::appfw::gui::targetView(target), host.view);

    const auto result = vn::appfw::MainThreadDispatcher::runToCompletion(commands.executeCommandAsync(
      vn::String(u8"simplify"), vn::appfw::CommandArguments(vn::appfw::tokenizeCommandLine(vn::String(u8"--ratio 0.25"))), target));
    ASSERT_EQ(result.status(), vn::appfw::CommandStatus::Success) << result.message().as_std_str();
    EXPECT_TRUE(host.document->isDirty());
    EXPECT_LT(host.document->triangleCount(), 8u) << "the reduction was committed on the application thread";
    EXPECT_GE(host.document->triangleCount(), 1u);
    EXPECT_EQ(host.document->undoDepth(), 1u);

    ASSERT_TRUE(host.document->undo());
    EXPECT_EQ(host.document->triangleCount(), 8u) << "the undo snapshot kept the pre-simplify working copy";
    EXPECT_FALSE(host.document->isDirty());
}

TEST(MeshStudioWorkbenchTest, CleanupCommandsCommitThroughTheWorkbenchAndUndo)
{
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f{ 0, 0, 0 }, vn::math::Vec3f{ 1, 0, 0 }, vn::math::Vec3f{ 0, 1, 0 },
                         vn::math::Vec3f{ 9, 9, 9 } });
    mesh->setIndices({ 0u, 1u, 2u });
    auto model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node node;
    node.meshes = { 0u };
    vn::models::Model::Entry entry;
    entry.mesh = mesh;
    model->setNodes({ node });
    model->setMeshes({ entry });
    model->setRoot(0u);

    WorkbenchHost host;
    ASSERT_TRUE(host.open(model));
    ASSERT_EQ(host.document->vertexCount(), 4u);

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<meshstudio::CompactVerticesCommand>(vn::String(u8"compact_vertices")));
    ASSERT_TRUE(commands.registerCommand<meshstudio::FlipNormalsCommand>(vn::String(u8"flip_normals")));
    ASSERT_TRUE(commands.registerCommand<meshstudio::WeldVerticesCommand>(vn::String(u8"weld_vertices")));
    const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&host.window);

    const auto compacted = runMeshCommand(commands, vn::String(u8"compact_vertices"), target);
    EXPECT_EQ(compacted.status(), vn::appfw::CommandStatus::Success) << compacted.message().as_std_str();
    EXPECT_EQ(host.document->vertexCount(), 3u);
    EXPECT_TRUE(host.document->isDirty());
    ASSERT_TRUE(host.document->undo());
    EXPECT_EQ(host.document->vertexCount(), 4u);

    const auto flipped = runMeshCommand(commands, vn::String(u8"flip_normals"), target);
    EXPECT_EQ(flipped.status(), vn::appfw::CommandStatus::Success) << flipped.message().as_std_str();
    EXPECT_TRUE(host.document->isDirty());
    ASSERT_TRUE(host.document->undo());
    EXPECT_FALSE(host.document->isDirty());

    const auto welded = runMeshCommand(commands, vn::String(u8"weld_vertices"), target);
    EXPECT_EQ(welded.status(), vn::appfw::CommandStatus::Success) << welded.message().as_std_str();
    EXPECT_FALSE(host.document->isDirty()) << "no duplicates: weld is a clean no-op";
}

TEST(MeshStudioWorkbenchTest, ScalableEditCommandsDeclareLongRunningAndUndoable)
{
    const auto check = [](const vn::appfw::CommandFlags flags) {
        EXPECT_TRUE(vn::testFlag(flags, vn::appfw::CommandFlags::LongRunning));
        EXPECT_TRUE(vn::testFlag(flags, vn::appfw::CommandFlags::Undoable));
    };
    check(meshstudio::SimplifyCommand{}.flags());
    check(meshstudio::GenerateNormalsCommand{}.flags());
    check(meshstudio::DeleteTrianglesCommand{}.flags());
    check(meshstudio::MergeCommand{}.flags());
    check(meshstudio::WeldVerticesCommand{}.flags());
    check(meshstudio::CompactVerticesCommand{}.flags());
    check(meshstudio::FlipNormalsCommand{}.flags());

    // Undo/redo are document snapshot moves: the view rebuild is a reaction, so they are not LongRunning.
    EXPECT_FALSE(vn::testFlag(meshstudio::MeshUndoEditCommand{}.flags(), vn::appfw::CommandFlags::LongRunning));
    EXPECT_FALSE(vn::testFlag(meshstudio::MeshRedoEditCommand{}.flags(), vn::appfw::CommandFlags::LongRunning));
    // A trivial metadata edit also stays synchronous.
    EXPECT_FALSE(vn::testFlag(meshstudio::RenameNodeCommand{}.flags(), vn::appfw::CommandFlags::LongRunning));
}

TEST(MeshStudioWorkbenchTest, AlgorithmParametersCarryLabelsAndSafeDefaults)
{
    const auto parameter_in = [](const vn::appfw::CommandParameterSet& set, const char8_t* name) {
        for (const vn::appfw::CommandParameter& parameter : set.parameters) {
            if (parameter.name == vn::String(name)) {
                return &parameter;
            }
        }
        return static_cast<const vn::appfw::CommandParameter*>(nullptr);
    };
    const auto parameter_of = [&parameter_in](const std::vector<vn::appfw::CommandParameterSet>& sets,
                                              const char8_t*                                 name) {
        for (const vn::appfw::CommandParameterSet& set : sets) {
            if (const auto* parameter = parameter_in(set, name); parameter != nullptr) {
                return parameter;
            }
        }
        return static_cast<const vn::appfw::CommandParameter*>(nullptr);
    };

    const auto simplify_sets = meshstudio::SimplifyCommand{}.parameterSets();
    ASSERT_EQ(simplify_sets.size(), 1u);
    const auto* ratio = parameter_of(simplify_sets, u8"ratio");
    ASSERT_NE(ratio, nullptr);
    EXPECT_EQ(ratio->label, vn::appfw::translate("meshstudio", "Triangle ratio"));
    EXPECT_FALSE(ratio->description.empty());
    ASSERT_TRUE(ratio->default_value.has_value());
    EXPECT_DOUBLE_EQ(*ratio->default_value->doubleValue(), kit::SimplifyOptions{}.ratio);
    const auto* boundary = parameter_of(simplify_sets, u8"boundary");
    ASSERT_NE(boundary, nullptr);
    EXPECT_EQ(boundary->label, vn::appfw::translate("meshstudio", "Boundary"));
    ASSERT_EQ(boundary->choices.size(), 2u);
    ASSERT_TRUE(boundary->default_value.has_value());
    ASSERT_NE(boundary->default_value->stringValue(), nullptr);
    EXPECT_EQ(*boundary->default_value->stringValue(), vn::String(u8"free"));

    const auto generate_sets = meshstudio::GenerateNormalsCommand{}.parameterSets();
    ASSERT_EQ(generate_sets.size(), 1u);
    const auto* mode = parameter_of(generate_sets, u8"mode");
    ASSERT_NE(mode, nullptr);
    EXPECT_EQ(mode->label, vn::appfw::translate("meshstudio", "Shading"));
    EXPECT_FALSE(mode->description.empty());
    ASSERT_EQ(mode->choices.size(), 3u);
    ASSERT_TRUE(mode->default_value.has_value());
    ASSERT_NE(mode->default_value->stringValue(), nullptr);
    EXPECT_EQ(*mode->default_value->stringValue(), vn::String(u8"smooth"));
    const auto* crease_angle = parameter_of(generate_sets, u8"crease_angle");
    ASSERT_NE(crease_angle, nullptr);
    EXPECT_EQ(crease_angle->label, vn::appfw::translate("meshstudio", "Crease angle"));
    EXPECT_NE(crease_angle->description.as_std_str().find("degrees"), std::string::npos)
      << "the crease angle must state its unit";
    ASSERT_TRUE(crease_angle->default_value.has_value());
    EXPECT_DOUBLE_EQ(*crease_angle->default_value->doubleValue(), kit::GenerateNormalsOptions{}.crease_angle_degrees);
    ASSERT_TRUE(crease_angle->constraint.has_value());
    const auto* crease_interval = std::get_if<vn::appfw::CommandNumberInterval>(&*crease_angle->constraint);
    ASSERT_NE(crease_interval, nullptr);
    ASSERT_TRUE(crease_interval->lower.has_value());
    ASSERT_TRUE(crease_interval->upper.has_value());
    EXPECT_DOUBLE_EQ(crease_interval->lower->value, kit::kMinimumCreaseAngleDegrees);
    EXPECT_DOUBLE_EQ(crease_interval->upper->value, kit::kMaximumCreaseAngleDegrees);
    const auto* weighting = parameter_of(generate_sets, u8"weighting");
    ASSERT_NE(weighting, nullptr);
    EXPECT_EQ(weighting->label, vn::appfw::translate("meshstudio", "Normal weighting"));
    ASSERT_EQ(weighting->choices.size(), 3u);
    ASSERT_TRUE(weighting->default_value.has_value());
    ASSERT_NE(weighting->default_value->stringValue(), nullptr);
    EXPECT_EQ(*weighting->default_value->stringValue(), vn::String(u8"area"));

    const auto weld_sets = meshstudio::WeldVerticesCommand{}.parameterSets();
    ASSERT_EQ(weld_sets.size(), 1u);
    const auto* tolerance = parameter_of(weld_sets, u8"tolerance");
    ASSERT_NE(tolerance, nullptr);
    EXPECT_EQ(tolerance->label, vn::appfw::translate("meshstudio", "Tolerance"));
    EXPECT_NE(tolerance->description.as_std_str().find("model units"), std::string::npos)
      << "the weld tolerance must state its unit";
    ASSERT_TRUE(tolerance->default_value.has_value());
    EXPECT_DOUBLE_EQ(*tolerance->default_value->doubleValue(), kit::WeldOptions{}.tolerance);
    const auto* uv_seams = parameter_of(weld_sets, u8"uv_seams");
    ASSERT_NE(uv_seams, nullptr);
    EXPECT_EQ(uv_seams->label, vn::appfw::translate("meshstudio", "UV seams"));
    ASSERT_TRUE(uv_seams->default_value.has_value());
    ASSERT_NE(uv_seams->default_value->stringValue(), nullptr);
    EXPECT_EQ(*uv_seams->default_value->stringValue(), vn::String(u8"preserve"));
    const auto* colour_seams = parameter_of(weld_sets, u8"colour_seams");
    ASSERT_NE(colour_seams, nullptr);
    EXPECT_EQ(colour_seams->label, vn::appfw::translate("meshstudio", "Colour seams"));
    ASSERT_TRUE(colour_seams->default_value.has_value());
    ASSERT_NE(colour_seams->default_value->stringValue(), nullptr);
    EXPECT_EQ(*colour_seams->default_value->stringValue(), vn::String(u8"preserve"));

    const auto merge_sets = meshstudio::MergeCommand{}.parameterSets();
    ASSERT_EQ(merge_sets.size(), 1u);
    const auto* scope = parameter_of(merge_sets, u8"scope");
    ASSERT_NE(scope, nullptr);
    EXPECT_EQ(scope->label, vn::appfw::translate("meshstudio", "Scope"));
    ASSERT_TRUE(scope->default_value.has_value());
    ASSERT_NE(scope->default_value->stringValue(), nullptr);
    EXPECT_EQ(*scope->default_value->stringValue(), vn::String(u8"selection"))
      << "merging the whole model must stay an explicit choice";

    EXPECT_TRUE(meshstudio::CompactVerticesCommand{}.parameterSets().empty())
      << "compact has no user decision to ask for";
    EXPECT_TRUE(meshstudio::FlipNormalsCommand{}.parameterSets().empty())
      << "flip has no user decision to ask for";
    EXPECT_TRUE(meshstudio::DeleteTrianglesCommand{}.parameterSets().empty())
      << "delete acts on the current selection";

    const auto export_sets = meshstudio::ExportCommand{}.parameterSets();
    ASSERT_FALSE(export_sets.empty());
    for (const vn::appfw::CommandParameterSet& set : export_sets) {
        const auto* output = parameter_in(set, u8"output");
        ASSERT_NE(output, nullptr);
        EXPECT_EQ(output->label, vn::appfw::translate("meshstudio", "Output file"));
        const auto* export_scope = parameter_in(set, u8"scope");
        ASSERT_NE(export_scope, nullptr);
        EXPECT_EQ(export_scope->label, vn::appfw::translate("meshstudio", "Scope"));
        if (const auto* encoding = parameter_in(set, u8"encoding"); encoding != nullptr) {
            EXPECT_EQ(encoding->label, vn::appfw::translate("meshstudio", "Encoding"));
        }
    }
}

TEST(MeshStudioWorkbenchTest, FaceAlgorithmsGreyOutWhenTheModelHasNoFaces)
{
    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<meshstudio::SimplifyCommand>(vn::String(u8"simplify")));
    ASSERT_TRUE(commands.registerCommand<meshstudio::GenerateNormalsCommand>(vn::String(u8"generate_normals")));
    ASSERT_TRUE(commands.registerCommand<meshstudio::WeldVerticesCommand>(vn::String(u8"weld_vertices")));
    ASSERT_TRUE(commands.registerCommand<meshstudio::CompactVerticesCommand>(vn::String(u8"compact_vertices")));
    ASSERT_TRUE(commands.registerCommand<meshstudio::FlipNormalsCommand>(vn::String(u8"flip_normals")));
    ASSERT_TRUE(commands.registerCommand<meshstudio::MergeCommand>(vn::String(u8"merge")));

    const auto availability = [&commands](const char8_t* name, meshstudio::MeshDocument& document) {
        vn::appfw::CommandTarget target;
        target.document = &document;
        return commands.commandAvailability(
          vn::String(name), vn::appfw::makeCommandAvailabilityContext(vn::appfw::Application::current(), target));
    };

    TestMeshDocument empty(u8"empty", vn::sptr<vn::models::Model>{});
    for (const char8_t* name : { u8"simplify", u8"generate_normals", u8"weld_vertices", u8"compact_vertices", u8"flip_normals", u8"merge" }) {
        const vn::appfw::CommandAvailability answer = availability(name, empty);
        EXPECT_FALSE(answer.isAvailable()) << vn::String(name).as_std_str();
        EXPECT_EQ(answer.reason, vn::appfw::CommandAvailabilityReason::NotApplicable) << vn::String(name).as_std_str();
        EXPECT_EQ(answer.detail, vn::appfw::translate("meshstudio", "The model has no faces"))
          << vn::String(name).as_std_str();
    }

    TestMeshDocument with_faces(u8"faces", makeTwoNodeModel());
    for (const char8_t* name : { u8"simplify", u8"generate_normals", u8"weld_vertices", u8"compact_vertices", u8"flip_normals", u8"merge" }) {
        const vn::appfw::CommandAvailability answer = availability(name, with_faces);
        EXPECT_TRUE(answer.isAvailable()) << vn::String(name).as_std_str() << ": " << answer.detail.as_std_str();
    }
}

TEST(MeshStudioWorkbenchTest, ExportVisibleScopeExportsOnlyUnhiddenNodes)
{
    WorkbenchHost host;
    ASSERT_TRUE(host.open());
    host.view->setNodeVisible(2u, false);

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<meshstudio::ExportCommand>(vn::String(u8"export")));
    const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&host.window);

    const std::filesystem::path output = std::filesystem::temp_directory_path() / "vine_meshstudio_visible_export.stl";
    const vn::String line = vn::String(u8"stl ") + vn::String(output.u8string()) + vn::String(u8" --scope visible");
    const auto result = commands.executeCommandAndWait(vn::String(u8"export"),
                                                       vn::appfw::CommandArguments(vn::appfw::tokenizeCommandLine(line)), target);
    ASSERT_EQ(result.status(), vn::appfw::CommandStatus::Success) << result.message().as_std_str();

    vn::meshio::MeshLoader::Options options;
    options.scale_mode = vn::meshio::MeshLoader::ScaleMode::Disabled;
    vn::meshio::MeshLoader loader(options);
    auto loaded = loader.loadMerged(output);
    ASSERT_TRUE(loaded.ok()) << static_cast<int>(loaded.error());
    EXPECT_EQ(loaded.value()->triangleCount(), 1u) << "the hidden right node is excluded from the export";
    std::error_code ignored;
    std::filesystem::remove(output, ignored);
    EXPECT_FALSE(host.document->isDirty()) << "export is not an edit";
}

TEST(MeshStudioWorkbenchTest, PropertiesPanelMirrorsSelectionAndShowsNodeEntries)
{
    {
        meshstudio::MeshPropertiesPanel empty_panel;
        EXPECT_TRUE(empty_panel.detailsText().contains(QStringLiteral("Open a mesh document")))
          << "no document yet is explained instead of showing an empty sheet";
        QLineEdit* edit = empty_panel.impl<QWidget>()->findChild<QLineEdit*>();
        ASSERT_NE(edit, nullptr);
        EXPECT_FALSE(edit->isClearButtonEnabled()) << "a clear affordance cannot succeed on a non-empty-name rule";
    }

    WorkbenchHost host;
    ASSERT_TRUE(host.open());

    meshstudio::MeshPropertiesPanel panel;
    panel.follow(host.documents, host.window);
    EXPECT_FALSE(panel.selectionText().contains(QStringLiteral("right")));
    EXPECT_TRUE(panel.detailsText().contains(QStringLiteral("Select a node")));
    EXPECT_FALSE(panel.nameEditable());

    host.view->selectNode(2u);
    const meshstudio::MeshPropertiesView snapshot =
      meshstudio::describeSelection(*host.document, host.view->selectedNodes(), host.view->selectedTriangles());
    EXPECT_EQ(snapshot.kind, meshstudio::MeshPropertiesView::SelectionKind::Nodes);
    EXPECT_TRUE(snapshot.singleNode());
    ASSERT_EQ(snapshot.nodes.size(), 1u);
    EXPECT_EQ(snapshot.nodes[0].node_index, 2u);
    ASSERT_EQ(snapshot.nodes[0].entries.size(), 1u);
    EXPECT_EQ(snapshot.nodes[0].entries[0].vertices, 3u);
    EXPECT_EQ(snapshot.nodes[0].entries[0].triangles, 1u);
    EXPECT_EQ(panel.selectionText(), QStringLiteral("right"));
    EXPECT_TRUE(panel.nameEditable());
    EXPECT_EQ(panel.nameText(), QStringLiteral("right"));
    EXPECT_TRUE(panel.detailsText().contains(QStringLiteral("Transform")));
    EXPECT_TRUE(panel.detailsText().contains(QStringLiteral("Entries: 1")));
    EXPECT_TRUE(panel.detailsText().contains(QStringLiteral("Triangles: 1")));

    // Several selected nodes show a count and one summary per node; the name editor is hidden.
    const std::uint32_t both[] = { 1u, 2u };
    host.view->selectNodes(both, meshstudio::SelectionMode::Replace);
    const meshstudio::MeshPropertiesView multiple =
      meshstudio::describeSelection(*host.document, host.view->selectedNodes(), host.view->selectedTriangles());
    EXPECT_EQ(multiple.kind, meshstudio::MeshPropertiesView::SelectionKind::Nodes);
    EXPECT_FALSE(multiple.singleNode());
    ASSERT_EQ(multiple.nodes.size(), 2u);
    EXPECT_EQ(multiple.nodes[0].name, vn::String(u8"left"));
    EXPECT_EQ(multiple.nodes[1].name, vn::String(u8"right"));
    EXPECT_EQ(panel.selectionText(), QStringLiteral("2 nodes"));
    EXPECT_FALSE(panel.nameEditable());
    EXPECT_TRUE(panel.detailsText().contains(QStringLiteral("left")));
    EXPECT_TRUE(panel.detailsText().contains(QStringLiteral("right")));

    host.view->selectTriangle(0u, 0u, meshstudio::SelectionMode::Replace);
    EXPECT_TRUE(panel.selectionText().contains(QStringLiteral("triangle")));
    EXPECT_TRUE(panel.detailsText().contains(QStringLiteral("Select a node")));
    host.view->clearSelection();
    EXPECT_TRUE(panel.selectionText().contains(QStringLiteral("no selection")));
}

TEST(MeshStudioWorkbenchTest, PropertiesPanelRenamesTheSelectedNodeThroughTheUndoableCommand)
{
    WorkbenchHost host;
    ASSERT_TRUE(host.open());
    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(commands, nullptr);
    ASSERT_TRUE(commands->registerCommand<meshstudio::RenameNodeCommand>(vn::String(u8"rename_node")));

    meshstudio::MeshPropertiesPanel panel;
    panel.follow(host.documents, host.window);
    host.view->selectNode(2u);
    ASSERT_TRUE(panel.nameEditable());
    ASSERT_EQ(panel.nameText(), QStringLiteral("right"));

    panel.renameSelectedNode(QStringLiteral("  stroked  "));
    EXPECT_EQ(host.document->model()->nodes()[2].name, vn::String(u8"stroked"));
    EXPECT_TRUE(host.document->isDirty());
    EXPECT_EQ(host.document->undoDepth(), 1u);
    EXPECT_EQ(panel.selectionText(), QStringLiteral("stroked"));
    EXPECT_EQ(panel.nameText(), QStringLiteral("stroked"));

    ASSERT_TRUE(host.document->undo());
    EXPECT_EQ(host.document->model()->nodes()[2].name, vn::String(u8"right"));
    EXPECT_FALSE(host.document->isDirty());
    EXPECT_EQ(panel.selectionText(), QStringLiteral("right"));
    EXPECT_EQ(panel.nameText(), QStringLiteral("right"));

    // An empty name is not a rename: the field is restored and the document stays clean.
    panel.renameSelectedNode(QStringLiteral("   "));
    EXPECT_EQ(host.document->model()->nodes()[2].name, vn::String(u8"right"));
    EXPECT_FALSE(host.document->isDirty());
    EXPECT_EQ(panel.nameText(), QStringLiteral("right"));

    // A multi-node selection does not offer the single-node name editor.
    const std::uint32_t both[] = { 1u, 2u };
    host.view->selectNodes(both, meshstudio::SelectionMode::Replace);
    EXPECT_FALSE(panel.nameEditable());
}

TEST(MeshStudioWorkbenchTest, CommandsGreyOutWhenTheirSelectionVisibilityOrHistoryIsEmpty)
{
    WorkbenchHost host;
    ASSERT_TRUE(host.open());

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<meshstudio::FrameSelectionCommand>(vn::String(u8"frame_selection")));
    ASSERT_TRUE(commands.registerCommand<meshstudio::HideSelectedCommand>(vn::String(u8"hide_selected")));
    ASSERT_TRUE(commands.registerCommand<meshstudio::HideUnselectedCommand>(vn::String(u8"hide_unselected")));
    ASSERT_TRUE(commands.registerCommand<meshstudio::ShowAllCommand>(vn::String(u8"show_all")));
    ASSERT_TRUE(commands.registerCommand<meshstudio::SelectAllCommand>(vn::String(u8"select_all")));
    ASSERT_TRUE(commands.registerCommand<meshstudio::InvertSelectionCommand>(vn::String(u8"invert_selection")));
    ASSERT_TRUE(commands.registerCommand<meshstudio::ClearSelectionCommand>(vn::String(u8"clear_selection")));
    ASSERT_TRUE(commands.registerCommand<meshstudio::DeleteTrianglesCommand>(vn::String(u8"delete_triangles")));
    ASSERT_TRUE(commands.registerCommand<meshstudio::MeshUndoEditCommand>(vn::String(u8"undo_edit")));
    ASSERT_TRUE(commands.registerCommand<meshstudio::MeshRedoEditCommand>(vn::String(u8"redo_edit")));
    ASSERT_TRUE(commands.registerCommand<meshstudio::ReloadDocumentCommand>(vn::String(u8"reload_document")));

    const auto availability = [&commands, &host](const char8_t* name) {
        const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&host.window);
        return commands.commandAvailability(
          vn::String(name), vn::appfw::makeCommandAvailabilityContext(vn::appfw::Application::current(), target));
    };
    const auto unavailable = [&availability](const char8_t* name) {
        const vn::appfw::CommandAvailability answer = availability(name);
        EXPECT_FALSE(answer.isAvailable()) << vn::String(name).as_std_str();
        EXPECT_EQ(answer.reason, vn::appfw::CommandAvailabilityReason::NotApplicable) << vn::String(name).as_std_str();
        EXPECT_FALSE(answer.detail.empty()) << vn::String(name).as_std_str();
    };
    const auto available = [&availability](const char8_t* name) {
        const vn::appfw::CommandAvailability answer = availability(name);
        EXPECT_TRUE(answer.isAvailable()) << vn::String(name).as_std_str() << ": " << answer.detail.as_std_str();
    };

    // Node domain with no selection: only the population-wide selection commands are runnable.
    available(u8"select_all");
    available(u8"invert_selection");
    unavailable(u8"frame_selection");
    unavailable(u8"hide_selected");
    unavailable(u8"hide_unselected");
    unavailable(u8"clear_selection");
    unavailable(u8"delete_triangles");
    unavailable(u8"show_all");
    unavailable(u8"undo_edit");
    unavailable(u8"redo_edit");
    unavailable(u8"reload_document"); // a memory-opened document has no source

    host.view->selectNode(2u);
    available(u8"frame_selection");
    available(u8"hide_selected");
    available(u8"hide_unselected");
    available(u8"clear_selection");
    unavailable(u8"delete_triangles");

    // Hiding the selected node prunes it from the selection and enables Show All.
    host.view->setNodeVisible(2u, false);
    EXPECT_TRUE(host.view->selectedNodes().empty());
    unavailable(u8"frame_selection");
    unavailable(u8"hide_selected");
    unavailable(u8"hide_unselected");
    available(u8"show_all");
    const auto shown = commands.executeCommandAndWait(vn::String(u8"show_all"), vn::appfw::gui::resolveCommandTarget(&host.window));
    EXPECT_EQ(shown.status(), vn::appfw::CommandStatus::Success) << shown.message().as_std_str();
    unavailable(u8"show_all");

    // Triangle domain: the population still exists, Delete waits for a selected triangle, Hide waits for a node.
    ASSERT_TRUE(host.view->setActiveSelectionDomain(u8"triangle"));
    available(u8"select_all");
    unavailable(u8"delete_triangles");
    host.view->selectTriangle(0u, 0u);
    available(u8"delete_triangles");
    available(u8"frame_selection");
    available(u8"clear_selection");
    unavailable(u8"hide_selected");
    unavailable(u8"hide_unselected");

    host.view->setNodeVisible(1u, false);
    EXPECT_TRUE(host.view->selectedTriangles().empty());
    EXPECT_EQ(host.view->activeDomain(), meshstudio::SelectionDomain::Triangle);
    unavailable(u8"delete_triangles");

    // An edit enables Undo; undo enables Redo and disables Undo again.
    host.view->selectTriangle(1u, 0u);
    const auto deleted = runMeshCommand(commands, vn::String(u8"delete_triangles"), vn::appfw::gui::resolveCommandTarget(&host.window));
    ASSERT_EQ(deleted.status(), vn::appfw::CommandStatus::Success) << deleted.message().as_std_str();
    available(u8"undo_edit");
    unavailable(u8"redo_edit");
    const auto undone = commands.executeCommandAndWait(vn::String(u8"undo_edit"), vn::appfw::gui::resolveCommandTarget(&host.window));
    ASSERT_EQ(undone.status(), vn::appfw::CommandStatus::Success) << undone.message().as_std_str();
    unavailable(u8"undo_edit");
    available(u8"redo_edit");
}

TEST(MeshStudioWorkbenchTest, VisibleSelectionPopulationCountsASharedEntryOnceAndPrunesOnlyWhenNoVisibleNodeDrawsIt)
{
    WorkbenchHost host;
    ASSERT_TRUE(host.open(makeSharedEntryModel()));
    ASSERT_TRUE(host.view->setActiveSelectionDomain(u8"triangle"));

    EXPECT_TRUE(host.view->selectAll());
    ASSERT_EQ(host.view->selectedTriangles().size(), 1u);
    EXPECT_EQ(host.view->selectedTriangles()[0].entry, 0u);
    EXPECT_EQ(host.view->selectedTriangles()[0].triangle, 0u);

    host.view->setNodeVisible(2u, false);
    EXPECT_EQ(host.view->selectedTriangles().size(), 1u) << "the left node still draws the shared entry";
    EXPECT_EQ(host.view->activeDomain(), meshstudio::SelectionDomain::Triangle);

    host.view->setNodeVisible(1u, false);
    EXPECT_TRUE(host.view->selectedTriangles().empty()) << "no visible node draws the entry now";
    EXPECT_EQ(host.view->activeDomain(), meshstudio::SelectionDomain::Triangle) << "pruning keeps the active domain";

    host.view->showAll();
    EXPECT_TRUE(host.view->hasVisiblePopulation());
}

TEST(MeshStudioWorkbenchTest, TheAvailabilityRefreshAnnouncesViewStateChanges)
{
    WorkbenchHost host;
    ASSERT_TRUE(host.open());

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    meshstudio::MeshAvailabilityRefresh refresh(commands, *host.host);
    int notify_count = 0;
    auto connection = commands.availability_changed.connect(
      [&notify_count](vn::appfw::CommandManager&, vn::EventArgs&) { ++notify_count; });

    host.view->selectNode(2u);
    EXPECT_GT(notify_count, 0);
    int before = notify_count;
    host.view->setActiveSelectionDomain(u8"triangle");
    EXPECT_GT(notify_count, before);
    before = notify_count;
    host.view->setActiveSelectionDomain(u8"node");
    EXPECT_GT(notify_count, before);
    before = notify_count;
    host.view->setNodeVisible(2u, false);
    EXPECT_GT(notify_count, before);
    before = notify_count;
    host.view->showAll();
    EXPECT_GT(notify_count, before);
}

TEST(MeshStudioWorkbenchTest, HideSelectedAndShowAllAreViewCommandsThatLeaveTheDocumentClean)
{
    WorkbenchHost host;
    ASSERT_TRUE(host.open());

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<meshstudio::HideSelectedCommand>(vn::String(u8"hide_selected")));
    ASSERT_TRUE(commands.registerCommand<meshstudio::ShowAllCommand>(vn::String(u8"show_all")));
    const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&host.window);

    const auto refused = commands.executeCommandAndWait(vn::String(u8"hide_selected"), target);
    EXPECT_EQ(refused.status(), vn::appfw::CommandStatus::NotApplicable);

    host.view->selectNode(2u);
    const auto hidden = commands.executeCommandAndWait(vn::String(u8"hide_selected"), target);
    EXPECT_EQ(hidden.status(), vn::appfw::CommandStatus::Success);
    EXPECT_FALSE(host.view->isNodeVisible(2u));
    EXPECT_FALSE(host.document->isDirty());

    const auto shown = commands.executeCommandAndWait(vn::String(u8"show_all"), target);
    EXPECT_EQ(shown.status(), vn::appfw::CommandStatus::Success);
    EXPECT_TRUE(host.view->isNodeVisible(2u));
    EXPECT_FALSE(host.document->isDirty());

    const auto headless = commands.executeCommandAndWait(vn::String(u8"show_all"));
    EXPECT_EQ(headless.status(), vn::appfw::CommandStatus::NotApplicable);
}

TEST(MeshStudioWorkbenchTest, HideUnselectedIsolatesTheSelectedSubtreeAndLeavesTheDocumentClean)
{
    WorkbenchHost host;
    ASSERT_TRUE(host.open());

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<meshstudio::HideUnselectedCommand>(vn::String(u8"hide_unselected")));
    ASSERT_TRUE(commands.registerCommand<meshstudio::ShowAllCommand>(vn::String(u8"show_all")));
    const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&host.window);

    // Without a node selection the command refuses; a triangle selection does not name a node to keep.
    EXPECT_EQ(commands.executeCommandAndWait(vn::String(u8"hide_unselected"), target).status(),
              vn::appfw::CommandStatus::NotApplicable);
    ASSERT_TRUE(host.view->setActiveSelectionDomain(u8"triangle"));
    host.view->selectTriangle(0u, 0u);
    EXPECT_EQ(commands.executeCommandAndWait(vn::String(u8"hide_unselected"), target).status(),
              vn::appfw::CommandStatus::NotApplicable);
    host.view->clearSelection();
    ASSERT_TRUE(host.view->setActiveSelectionDomain(u8"node"));

    int  visibility_changes = 0;
    auto visibility_connection = host.view->visibilityChanged.connect(
      [&visibility_changes](meshstudio::MeshRenderView&) { ++visibility_changes; });

    // Selecting the left leaf keeps the root path and the selected node visible, hides the right branch, and
    // announces visibility once.
    host.view->selectNode(1u);
    const auto isolated = commands.executeCommandAndWait(vn::String(u8"hide_unselected"), target);
    EXPECT_EQ(isolated.status(), vn::appfw::CommandStatus::Success) << isolated.message().as_std_str();
    EXPECT_TRUE(host.view->isNodeVisible(0u));
    EXPECT_TRUE(host.view->isNodeVisible(1u));
    EXPECT_FALSE(host.view->isNodeVisible(2u));
    ASSERT_EQ(host.view->selectedNodes().size(), 1u);
    EXPECT_EQ(host.view->selectedNodes()[0], 1u);
    EXPECT_EQ(visibility_changes, 1);
    EXPECT_FALSE(host.document->isDirty()) << "isolation is view state";

    // Running it again with the same selection is a clean no-op: no new visibility announcement.
    EXPECT_EQ(commands.executeCommandAndWait(vn::String(u8"hide_unselected"), target).status(),
              vn::appfw::CommandStatus::Success);
    EXPECT_EQ(visibility_changes, 1);

    // Show All restores the hidden branch.
    EXPECT_EQ(commands.executeCommandAndWait(vn::String(u8"show_all"), target).status(),
              vn::appfw::CommandStatus::Success);
    EXPECT_TRUE(host.view->isNodeVisible(2u));
    EXPECT_FALSE(host.document->isDirty());
}

TEST(MeshStudioWorkbenchTest, SelectAllInvertAndClearCommandsCoverTheVisibleActiveDomain)
{
    WorkbenchHost host;
    ASSERT_TRUE(host.open());

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<meshstudio::SelectAllCommand>(vn::String(u8"select_all")));
    ASSERT_TRUE(commands.registerCommand<meshstudio::InvertSelectionCommand>(vn::String(u8"invert_selection")));
    ASSERT_TRUE(commands.registerCommand<meshstudio::ClearSelectionCommand>(vn::String(u8"clear_selection")));
    const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&host.window);

    const auto run = [&commands, &target](const char8_t* name) {
        return commands.executeCommandAndWait(vn::String(name), target);
    };
    auto nodesOf = [&host] { return std::vector<std::uint32_t>(host.view->selectedNodes().begin(), host.view->selectedNodes().end()); };
    auto trianglesOf = [&host] {
        return std::vector<kit::TriangleRef>(host.view->selectedTriangles().begin(), host.view->selectedTriangles().end());
    };

    // Without a view the commands are understood but not applicable.
    for (const char8_t* name : { u8"select_all", u8"invert_selection", u8"clear_selection" }) {
        const auto headless = commands.executeCommandAndWait(vn::String(name));
        EXPECT_EQ(headless.status(), vn::appfw::CommandStatus::NotApplicable) << vn::String(name).as_std_str();
    }

    // Node domain: all three visible nodes (root and both children) are selected, hidden nodes excluded.
    EXPECT_EQ(run(u8"select_all").status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(nodesOf(), (std::vector<std::uint32_t>{ 0u, 1u, 2u }));
    host.view->selectNode(1u);
    EXPECT_EQ(run(u8"invert_selection").status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(nodesOf(), (std::vector<std::uint32_t>{ 0u, 2u }));
    host.view->setNodeVisible(2u, false);
    EXPECT_EQ(run(u8"select_all").status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(nodesOf(), (std::vector<std::uint32_t>{ 0u, 1u })) << "a hidden node is not part of the select-all population";
    host.view->showAll();

    EXPECT_EQ(run(u8"clear_selection").status(), vn::appfw::CommandStatus::Success);
    EXPECT_TRUE(host.view->selectedNodes().empty());
    EXPECT_EQ(run(u8"clear_selection").status(), vn::appfw::CommandStatus::NotApplicable);

    // Triangle domain: population is every triangle of every entry drawn by a visible node.
    ASSERT_TRUE(host.view->setActiveSelectionDomain(u8"triangle"));
    EXPECT_EQ(run(u8"select_all").status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(trianglesOf(), (std::vector<kit::TriangleRef>{ { 0u, 0u }, { 1u, 0u } }));
    EXPECT_EQ(run(u8"invert_selection").status(), vn::appfw::CommandStatus::Success);
    EXPECT_TRUE(host.view->selectedTriangles().empty()) << "the complement of the whole visible population is empty";

    host.view->selectTriangle(0u, 0u);
    EXPECT_EQ(run(u8"invert_selection").status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(trianglesOf(), (std::vector<kit::TriangleRef>{ { 1u, 0u } }));

    host.view->setNodeVisible(2u, false);
    EXPECT_EQ(run(u8"select_all").status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(trianglesOf(), (std::vector<kit::TriangleRef>{ { 0u, 0u } })) << "the hidden node's entry is left out";
    host.view->showAll();

    EXPECT_EQ(run(u8"clear_selection").status(), vn::appfw::CommandStatus::Success);
    EXPECT_TRUE(host.view->selectedTriangles().empty());
    EXPECT_EQ(host.view->activeDomain(), meshstudio::SelectionDomain::Triangle) << "clearing keeps the active domain";

    // Ctrl+A in the view selects every visible node of the Node domain.
    host.view->setActiveSelectionDomain(u8"node");
    const auto scene_view = host.view->renderControl()->view();
    ASSERT_NE(scene_view, nullptr);
    vn::windowing::KeyEvent key;
    key.pressed   = true;
    key.code      = vn::windowing::KeyCode::A;
    key.modifiers = vn::windowing::ModifierKey::Control;
    scene_view->pushEvent(key);
    EXPECT_EQ(nodesOf(), (std::vector<std::uint32_t>{ 0u, 1u, 2u }));

    EXPECT_FALSE(host.document->isDirty()) << "selection commands are view state only";
    EXPECT_EQ(host.document->undoDepth(), 0u);
}

TEST(MeshStudioWorkbenchTest, TheViewportRightClickOffersTheSelectionCommandsAndFitToWindow)
{
    const QWindowList windows_before = QGuiApplication::allWindows();
    WorkbenchHost      host;
    ASSERT_TRUE(host.open());

    QWindow* surface = nullptr;
    for (QWindow* candidate : QGuiApplication::allWindows()) {
        if (!windows_before.contains(candidate) && candidate->surfaceType() == QSurface::VulkanSurface) {
            surface = candidate;
            break;
        }
    }
    ASSERT_NE(surface, nullptr) << "the mesh view creates its render surface";

    QStringList labels;
    bool        inspected = false;
    QTimer::singleShot(20, [&labels, &inspected] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (menu == nullptr) {
            return;
        }
        for (QAction* action : menu->actions()) {
            if (action != nullptr && !action->isSeparator()) {
                labels.push_back(action->text());
            }
        }
        inspected = true;
        menu->close();
    });

    const auto send_right = [&](QEvent::Type type) {
        const Qt::MouseButtons buttons = type == QEvent::MouseButtonPress ? Qt::RightButton : Qt::NoButton;
        QMouseEvent            event(type, QPointF(24, 24), surface->mapToGlobal(QPoint(24, 24)), Qt::RightButton,
                                     buttons, Qt::NoModifier);
        QApplication::sendEvent(surface, &event);
    };
    send_right(QEvent::MouseButtonPress);
    send_right(QEvent::MouseButtonRelease);
    for (int tick = 0; tick < 200 && !inspected; ++tick) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }

    EXPECT_TRUE(inspected) << "the viewport right click opens the selection context menu";
    EXPECT_EQ(labels, (QStringList{ toQtText(vn::appfw::translate("meshstudio", "Frame Selection")),
                                    toQtText(vn::appfw::translate("meshstudio", "Hide Selected")),
                                    toQtText(vn::appfw::translate("meshstudio", "Hide Unselected")),
                                    toQtText(vn::appfw::translate("meshstudio", "Show All")),
                                    toQtText(vn::appfw::translate("appfw", "Fit to window")) }));
}
