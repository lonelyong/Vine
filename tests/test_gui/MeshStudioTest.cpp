// 模型查看器（测试插件）的**模型信息面板**：顶点数、三角形数与部件数要显示对，而且要跟着当前文档走。
//
// 这条用例不加载插件：面板是 header-only 的（没有元数据、没有信号槽），用例直接 include 它、自己接上
// DocumentManager —— 和插件 load() 里做的是同一件事（followDocumentManager），所以面板的"跟当前文档走"
// 这一段是被真跑到的，而不是靠人去点。
//
// 文件载荷那条路（`MeshDocumentOpeners.hpp`）也是 header-only 的：插件登记的打开器就是那个函数，所以下面那条
// "文件载荷真的走到渲染几何"的用例验的是**插件自己那段代码**，不是它的复述。

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

#include <QLabel>
#include <QWidget>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/CommandProgress.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/ProgressHost.hpp>
#include <vine/appfw/gui/CentralDocumentHost.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <vine/appfw/gui/Control.hpp>
#include <vine/appfw/gui/DockPanelManager.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/DocumentViewRegistry.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RenderControl.hpp>
#include <vine/graphics/BuiltinPipeline.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/RenderArea.hpp>
#include <vine/graphics/RayIntersection.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/SceneView.hpp>
#include <vine/meshio/MeshFormat.hpp>
#include <vine/meshio/MeshLoader.hpp>
#include <meshstudio/kit/MeshDocumentPayload.hpp>
#include <meshstudio/kit/Operations.hpp>
#include <vine/models/MixedMesh.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/QuadMesh.hpp>
#include <vine/models/TriangleMesh.hpp>
#include <vine/windowing/InputEvent.hpp>
#include <vine/windowing/MouseButton.hpp>

#include "MeshDocumentOpeners.hpp"
#include "MeshDocument.hpp"
#include "MeshInfoPanel.hpp"
#include "MeshRenderView.hpp"
#include "TestMeshData.hpp"
#include "commands/ExportCommand.hpp"
#include "commands/MeshCommandSupport.hpp"
#include "commands/MeshEditSupport.hpp"
#include "commands/ReloadDocumentCommand.hpp"
#include "commands/SimplifyCommand.hpp"

namespace
{

/**
 * @brief 一个**不是模型**的文档：面板该照样报它的类型与标题，三个数则说"不是模型文档"。
 */
class OtherDocument : public vn::appfw::Document {
  public:
    vn::String typeId() const override
    {
        return u8"other";
    }

    vn::String title() const override
    {
        return u8"别的文档";
    }

    bool isDirty() const override
    {
        return false;
    }
};

constexpr const char8_t* kMeshType = meshstudio::MeshDocument::kTypeId;

/**
 * @brief The readable STL format the model type's reload looks up: the same reading rule the plugin's meshio format
 *        runs.
 */
vn::appfw::DocumentFormatRegistration modelStlFormat()
{
    vn::appfw::DocumentFormatRegistration format;
    format.type_id    = kMeshType;
    format.name       = u8"stl";
    format.extensions = { vn::String(u8"stl") };
    format.read       = [](const vn::appfw::DocumentSource& source, const vn::appfw::CommandArguments&, vn::progress::ProgressRange progress) -> std::unique_ptr<vn::Object> {
        return meshstudio::readMeshFormatPayload(source, std::move(progress));
    };
    return format;
}

bool registerModelType(vn::appfw::DocumentManager& documents)
{
    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id      = kMeshType;
    registration.display_name = u8"模型";
    if (!documents.registerType(registration)) {
        return false;
    }

    // One readable STL format: `reload_document` resolves the reader by the source's suffix, so a document opened from
    // a .stl file is reloadable.
    return documents.registerFormat(modelStlFormat());
}

/**
 * @brief Registers the model type and its readable STL format on the APPLICATION's document manager (idempotent).
 *
 * @details
 * - `reload_document` resolves the reader through the document manager of its execution context's application (the
 *   suite's shared one); these cases open their document in a local manager, so the registry the command queries must
 *   know the format as well.
 */
void registerAppModelFormat()
{
    auto* app = vn::appfw::Application::current();
    ASSERT_NE(app, nullptr);
    auto* documents = app->documentManager();
    ASSERT_NE(documents, nullptr);
    if (!documents->isTypeRegistered(kMeshType)) {
        vn::appfw::DocumentTypeRegistration registration;
        registration.type_id      = kMeshType;
        registration.display_name = u8"模型";
        ASSERT_TRUE(documents->registerType(registration));
    }
    if (!documents->findFormat(kMeshType, u8"stl").has_value()) {
        ASSERT_TRUE(documents->registerFormat(modelStlFormat()));
    }
}

/**
 * @brief 内存载荷的打开器：和插件登记的是**同一个函数**（header-only，见 MeshDocumentOpeners.hpp），
 * 于是"补法线"这条规则在用例里被真跑到，而不是被一份"简化版"复述掉。
 */
bool registerModelOpener(vn::appfw::DocumentManager& documents)
{
    return documents.registerOpener<meshstudio::kit::MeshDocumentPayload>({
      .type_id = kMeshType,
      .open    = [](const meshstudio::kit::MeshDocumentPayload& payload) -> std::unique_ptr<vn::appfw::Document> {
          return meshstudio::openMeshDocumentPayload(payload);
      },
    });
}

/**
 * @brief 一条已经带结构的载荷（多部件模型的用例用）：证明文档/视图吃的不只是"一个网格"。
 */
struct TestModelTreePayload : public vn::Object {
    VN_OBJECT_META_DECL;

    vn::String                             name;
    vn::sptr<vn::models::Model> model;
};

VN_OBJECT_META_IMPL(TestModelTreePayload, vn::Object)

bool registerModelTreeOpener(vn::appfw::DocumentManager& documents)
{
    return documents.registerOpener<TestModelTreePayload>({
      .type_id = kMeshType,
      .open    = [](const TestModelTreePayload& payload) -> std::unique_ptr<vn::appfw::Document> {
          return std::make_unique<meshstudio::MeshDocument>(payload.name, vn::sptr<vn::models::Model>(payload.model));
      },
    });
}

/**
 * @brief 开一份模型文档并把它设为当前（"打开就显示这一份"是宿主的策略，用例里这样模拟）。
 */
vn::appfw::Document* openModel(vn::appfw::DocumentManager& documents, vn::String name, vn::sptr<vn::models::TriangleMesh> mesh)
{
    meshstudio::kit::MeshDocumentPayload payload;
    payload.display_name = name;
    payload.model        = meshstudio::singleMeshModel(name, std::move(mesh));

    vn::appfw::Document* document = documents.open(&payload);
    if (document != nullptr) {
        documents.setCurrent(document);
    }
    return document;
}

/**
 * @brief Opens a file through the registered STL format and makes the document current.
 */
meshstudio::MeshDocument* openModelFile(vn::appfw::DocumentManager& documents, const std::filesystem::path& path)
{
    vn::appfw::Document* opened = documents.openFormat(vn::String(kMeshType), vn::String(u8"stl"), vn::appfw::fileSource(path));
    auto*                document = dynamic_cast<meshstudio::MeshDocument*>(opened);
    if (document != nullptr) {
        documents.setCurrent(document);
    }
    return document;
}

/**
 * @brief Makes a real edit through the document's working-copy/commit door (renames the root node).
 */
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

/**
 * @brief 把一份 12 个三角形的盒子写成 STL：用来制造“文件在磁盘上变了”。
 */
void writeBoxStlFile(const std::filesystem::path& path)
{
    vn::models::Model        model;
    vn::models::Model::Node  node;
    node.name   = u8"box";
    node.meshes = { 0U };
    vn::models::Model::Entry entry;
    entry.mesh = meshstudio::makeBoxMesh();
    model.setNodes({ std::move(node) });
    model.setMeshes({ std::move(entry) });
    model.setRoot(0U);

    ASSERT_EQ(meshstudio::kit::exportModel(model, path, vn::meshio::MeshFormat::Stl, false), vn::io::IoError::Ok);
}

/**
 * @brief 跑 reload_document：目标只给文档，命令的声明也只需要文档。
 *
 * reload 是 `LongRunning`：读在工作线程上完成，装回去的那一步投递回应用线程（和 `open_mesh` 同一条规矩）。
 * 直接 `Task::result()` 会让应用线程既等在任务上、又没人投递它自己的续段，所以用调度器的泵驱动它 ——
 * 那正是“应用线程上的阻塞式驱动”这个入口存在的理由（MainThreadDispatcher::runToCompletion）。
 */
vn::appfw::CommandResult reloadDocument(vn::appfw::CommandManager& commands, vn::appfw::Document* document)
{
    vn::appfw::CommandTarget target;
    target.document = document;
    return vn::appfw::MainThreadDispatcher::runToCompletion(
        commands.executeCommandAsync(vn::String(u8"reload_document"), target));
}

/**
 * @brief 几何里存在这一个顶点吗（顺序不保证：加载器会去重顶点、按缓存局部性重排）。
 */
bool hasVertex(const vn::graphics::Geometry& geometry, float x, float y, float z)
{
    const auto* positions = geometry.buffer(0);
    if (positions == nullptr) {
        return false;
    }
    for (std::size_t i = 0; i < positions->vertexCount(); ++i) {
        const std::array<float, 3> vertex = positions->xyz(i);
        if (std::abs(vertex[0] - x) < 1.0e-5f && std::abs(vertex[1] - y) < 1.0e-5f && std::abs(vertex[2] - z) < 1.0e-5f) {
            return true;
        }
    }
    return false;
}

/**
 * @brief 子树里的第一件几何（模型的节点树可能有多层：`sceneFromModel` 每个节点一个容器）。
 */
const vn::graphics::Geometry* firstGeometry(const vn::graphics::Node& node)
{
    if (const auto* geometry = dynamic_cast<const vn::graphics::Geometry*>(&node)) {
        return geometry;
    }
    if (const auto* group = dynamic_cast<const vn::graphics::Group*>(&node)) {
        for (const auto& child : group->children()) {
            if (child != nullptr) {
                if (const auto* found = firstGeometry(*child)) {
                    return found;
                }
            }
        }
    }
    return nullptr;
}

/**
 * @brief 子树里的全部几何（多部件模型：场景里有几个叶子）。
 */
void collectGeometries(const vn::graphics::Node& node, std::vector<const vn::graphics::Geometry*>& out)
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

/**
 * @brief 一个三角形，平移到 @p cx（两个部件并排，拾取能分清谁是谁）。
 */
vn::sptr<vn::models::TriangleMesh> makePartMesh(const char8_t* name, float cx)
{
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f{ cx - 0.5F, -0.5F, 0.0F }, vn::math::Vec3f{ cx + 0.5F, -0.5F, 0.0F }, vn::math::Vec3f{ cx, 0.5F, 0.0F } });
    mesh->setIndices({ 0u, 1u, 2u });
    mesh->setName(name);
    return mesh;
}

/**
 * @brief 两个部件的模型：同一个节点下两个 entry（数据上是两份网格）。
 */
vn::sptr<vn::models::Model> makeTwoPartModel()
{
    auto model = vn::make_shared<vn::models::Model>();

    vn::models::Model::Node node;
    node.name   = u8"parts";
    node.meshes = { 0U, 1U };

    vn::models::Model::Entry left;
    left.mesh = makePartMesh(u8"left", -1.0F);
    vn::models::Model::Entry right;
    right.mesh = makePartMesh(u8"right", 1.0F);

    model->setNodes({ node });
    model->setMeshes({ left, right });
    model->setRoot(0U);
    return model;
}

/**
 * @brief 两个**节点**的模型（根 + 两个各带一个网格的子节点）：一行一个部件的形状。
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
 * @brief The numeric interval one product command declares for @p name, so a case can read a declaration against the
 *   kit's own domain.
 *
 * @details
 * - The answer is a COPY: every case hands in a temporary (`Command::parameterSets()`), and a pointer into it would
 *   dangle as soon as the full expression ended.
 *
 * @param declaration Parameter sets a command states.
 * @param name        Parameter to find.
 * @return The declared interval; empty when the parameter declares none or declares another arm.
 */
std::optional<vn::appfw::CommandNumberInterval> declaredInterval(const std::vector<vn::appfw::CommandParameterSet>& declaration,
                                                                const vn::String&                                  name)
{
    for (const vn::appfw::CommandParameterSet& set : declaration) {
        for (const vn::appfw::CommandParameter& parameter : set.parameters) {
            if (parameter.name != name || !parameter.constraint.has_value()) {
                continue;
            }
            if (const auto* interval = std::get_if<vn::appfw::CommandNumberInterval>(&*parameter.constraint)) {
                return *interval;
            }
        }
    }
    return std::nullopt;
}

} // namespace

TEST(MeshStudioTest, TheInfoPanelIsEmptyWhileThereIsNoCurrentDocument)
{
    vn::appfw::DocumentManager documents;
    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelOpener(documents));

    meshstudio::MeshInfoPanel panel;
    panel.followDocumentManager(documents);

    EXPECT_EQ(panel.typeText(), QStringLiteral("— (no current document)"));
    EXPECT_EQ(panel.titleText(), QStringLiteral("— (no current document)"));
    EXPECT_EQ(panel.verticesText(), QStringLiteral("— (no current document)"));
    EXPECT_EQ(panel.trianglesText(), QStringLiteral("— (no current document)"));

    // 打开一份但**不设为当前**：面板不动（它跟的是"当前"，不是"有哪些"）。
    ASSERT_NE(openModel(documents, u8"立方体", meshstudio::makeBoxMesh()), nullptr);
    documents.setCurrent(nullptr);
    EXPECT_EQ(panel.verticesText(), QStringLiteral("— (no current document)")) << "打开不等于当前";
}

TEST(MeshStudioTest, TheInfoPanelShowsTheVertexAndTriangleCountsOfTheCurrentDocument)
{
    vn::appfw::DocumentManager documents;
    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelOpener(documents));

    meshstudio::MeshInfoPanel panel;
    panel.followDocumentManager(documents);

    // 立方体：8 个顶点 / 12 个三角形（makeBoxMesh 里数得出来）。
    vn::appfw::Document* box = openModel(documents, u8"立方体", meshstudio::makeBoxMesh());
    ASSERT_NE(box, nullptr);
    EXPECT_EQ(panel.typeText(), QStringLiteral("mesh"));
    EXPECT_EQ(panel.titleText(), QStringLiteral("立方体"));
    EXPECT_EQ(panel.verticesText(), QStringLiteral("8"));
    EXPECT_EQ(panel.trianglesText(), QStringLiteral("12"));
    EXPECT_EQ(panel.meshesText(), QStringLiteral("1")) << "单网格载荷被包成一个网格条目";

    // 网格 2×2：顶点 (2+1)² = 9，三角形 2·2² = 8 —— 换一份当前文档，三个数跟着换。
    vn::appfw::Document* grid = openModel(documents, u8"网格", meshstudio::makeGridMesh(2));
    ASSERT_NE(grid, nullptr);
    ASSERT_NE(grid, box);
    EXPECT_EQ(panel.titleText(), QStringLiteral("网格"));
    EXPECT_EQ(panel.verticesText(), QStringLiteral("9"));
    EXPECT_EQ(panel.trianglesText(), QStringLiteral("8"));
    EXPECT_EQ(panel.meshesText(), QStringLiteral("1"));

    // 切回去：面板显示的是**当前**那一份，不是最后打开的那一份。
    ASSERT_TRUE(documents.setCurrent(box));
    EXPECT_EQ(panel.titleText(), QStringLiteral("立方体"));
    EXPECT_EQ(panel.verticesText(), QStringLiteral("8"));
    EXPECT_EQ(panel.trianglesText(), QStringLiteral("12"));

    // 关掉当前文档 ⇒ 管理器先发 current_changed(nullptr)，面板回到空状态。
    ASSERT_TRUE(documents.close(box).isClosed());
    EXPECT_EQ(panel.verticesText(), QStringLiteral("— (no current document)"));
    EXPECT_EQ(documents.current(), nullptr);
}

TEST(MeshStudioTest, DocumentCountsQuadAndMixedMeshesAsTriangles)
{
    auto model = vn::make_shared<vn::models::Model>();

    auto quad = vn::make_shared<vn::models::QuadMesh>();
    quad->setPositions({ { 0, 0, 0 }, { 1, 0, 0 }, { 1, 1, 0 }, { 0, 1, 0 } });

    auto mixed = vn::make_shared<vn::models::MixedMesh>();
    mixed->setPositions({ { 0, 0, 0 }, { 1, 0, 0 }, { 1, 1, 0 }, { 0, 1, 0 }, { -1, 0, 0 } });
    mixed->setFaceOffsets({ 0u, 5u });

    std::vector<vn::models::Model::Entry> entries(2);
    entries[0].mesh = quad;
    entries[1].mesh = mixed;
    model->setMeshes(std::move(entries));

    meshstudio::MeshDocument document(u8"polygons", std::move(model));
    EXPECT_EQ(document.vertexCount(), 9u);
    EXPECT_EQ(document.triangleCount(), 5u);
}

TEST(MeshStudioTest, AContentChangeAnnouncesItselfAndUpdatesTheCounts)
{
    meshstudio::MeshDocument document(u8"mesh", makeTwoPartModel());
    EXPECT_FALSE(document.isDirty()) << "刚打开/刚构造时不脏";
    EXPECT_EQ(document.meshCount(), 2u);

    int  fired      = 0;
    auto connection = document.changed.connect([&fired](vn::appfw::ContentDocument&) { ++fired; });

    document.replaceModel(vn::sptr<vn::models::Model>{});

    EXPECT_EQ(fired, 1) << "一次替换只广播一次";
    EXPECT_TRUE(document.isDirty());
    EXPECT_EQ(document.meshCount(), 0u);
    EXPECT_EQ(document.vertexCount(), 0u);
    EXPECT_EQ(document.triangleCount(), 0u);
}

// 就地编辑的答案只有一个来源：命令的工作副本由 `MeshDocument::beginEdit()` 取得，结果只在 `commitMeshEdit()` /
// `commitEdit()` 接受后安装一次，并且只在"真的变了"时广播一次。四个命令共用这条路径，所以这里验的是规矩本身。
TEST(MeshStudioTest, AModelEditAnswersAndAnnouncesFromOnePlace)
{
    meshstudio::MeshDocument document(u8"mesh", makeTwoPartModel());

    int  broadcasts = 0; // 文档自己的 changed 信号
    int  announced  = 0; // 本用例交给 helper 的 post-commit 回调
    auto connection = document.changed.connect([&broadcasts](vn::appfw::ContentDocument&) { ++broadcasts; });
    const auto after = [&announced] { ++announced; };

    meshstudio::MeshDocument::EditRequest request = document.beginEdit();
    ASSERT_NE(request.model, nullptr);
    const std::uint64_t revision = document.revision();

    meshstudio::kit::OperationResult refused;
    refused.ok      = false;
    refused.message = u8"the mesh is gone";
    const auto failed = meshstudio::commitMeshEdit(document, request, refused, after);
    EXPECT_EQ(failed.status(), vn::appfw::CommandStatus::Failed);
    EXPECT_EQ(failed.message(), refused.message);

    meshstudio::kit::OperationResult no_change;
    no_change.ok      = true;
    no_change.changed = false;
    no_change.message = u8"already at this ratio";
    const auto unchanged = meshstudio::commitMeshEdit(document, request, no_change);
    EXPECT_EQ(unchanged.status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(unchanged.message(), no_change.message) << "没变化也把 kit 的话带回给调用者";
    EXPECT_FALSE(document.isDirty()) << "没变化不是编辑：文档保持干净";

    EXPECT_EQ(announced, 0) << "前三种结果都不宣布";
    EXPECT_EQ(broadcasts, 0) << "前三种结果都不广播";
    EXPECT_EQ(document.revision(), revision) << "被拒绝/无变化的请求不改文档版本";

    // A real changed edit modifies the working copy before the commit installs it.
    auto nodes = request.model->nodes();
    ASSERT_FALSE(nodes.empty());
    nodes[0].name = u8"edited";
    request.model->setNodes(std::move(nodes));

    meshstudio::kit::OperationResult changed;
    changed.ok      = true;
    changed.changed = true;
    const auto edited = meshstudio::commitMeshEdit(document, request, changed, after);
    EXPECT_EQ(edited.status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(announced, 1) << "一次编辑只宣布一次";
    EXPECT_EQ(broadcasts, 1) << "默认的宣布就是 commitEdit() 的一次广播";
    EXPECT_TRUE(document.isDirty());
    EXPECT_EQ(document.revision(), revision + 1u) << "提交推进版本";
    EXPECT_EQ(document.undoDepth(), 1u) << "提交留下一条撤销历史";
}

TEST(MeshStudioTest, TheInfoPanelFollowsAContentChange)
{
    vn::appfw::DocumentManager documents;
    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelTreeOpener(documents));

    meshstudio::MeshInfoPanel panel;
    panel.followDocumentManager(documents);

    TestModelTreePayload payload;
    payload.name  = u8"两部件";
    payload.model = makeTwoPartModel();

    vn::appfw::Document* opened = documents.open(&payload);
    ASSERT_NE(opened, nullptr);
    ASSERT_TRUE(documents.setCurrent(opened));
    EXPECT_EQ(panel.trianglesText(), QStringLiteral("2"));

    // 同一份文档的内容被命令改过（这里是整体替换成空模型）：面板订阅文档的 changed，重读三个数。
    auto* model_document = dynamic_cast<meshstudio::MeshDocument*>(opened);
    ASSERT_NE(model_document, nullptr);
    model_document->replaceModel(vn::sptr<vn::models::Model>{});

    EXPECT_EQ(panel.trianglesText(), QStringLiteral("0"));
    EXPECT_EQ(panel.verticesText(), QStringLiteral("0"));
    EXPECT_EQ(panel.meshesText(), QStringLiteral("0"));
}

TEST(MeshStudioTest, TheInfoPanelSaysSoWhenTheCurrentDocumentIsNotAModel)
{
    vn::appfw::DocumentManager documents;
    ASSERT_TRUE(registerModelType(documents));

    vn::appfw::DocumentTypeRegistration other;
    other.type_id = u8"other";
    other.create  = [](const vn::appfw::CommandArguments&) { return std::make_unique<OtherDocument>(); };
    ASSERT_TRUE(documents.registerType(other));

    meshstudio::MeshInfoPanel panel;
    panel.followDocumentManager(documents);

    vn::appfw::Document* stranger = documents.create(u8"other");
    ASSERT_NE(stranger, nullptr);
    ASSERT_TRUE(documents.setCurrent(stranger));

    // 类型与标题照样显示；三个数说清楚"不是模型文档"，而不是假装 0。
    EXPECT_EQ(panel.typeText(), QStringLiteral("other"));
    EXPECT_EQ(panel.titleText(), QStringLiteral("别的文档"));
    EXPECT_EQ(panel.verticesText(), QStringLiteral("— (not a mesh document)"));
    EXPECT_EQ(panel.trianglesText(), QStringLiteral("— (not a mesh document)"));
    EXPECT_EQ(panel.meshesText(), QStringLiteral("— (not a mesh document)"));
}

TEST(MeshStudioTest, TheSceneCarriesItsOwnLights)
{
    // 灯是**场景**的属性（`Scene::addLight`），而每个视图有自己的场景：没人给这份文档装灯，它就落在"零灯"
    // 那一档 —— 后端在没有环境光时只补一个 0.15 常量填充，网格被画成一片平色，看起来就是"没有光照效果"。
    // 这条钉住"视图自带灯"，以及灯是**世界固定**的方向光（不跟相机走：绕行时明暗只随几何变）。
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);

    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelOpener(documents));
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    ASSERT_NE(openModel(documents, u8"立方体", meshstudio::makeBoxMesh()), nullptr);

    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    view->activate();

    auto*      control = view->renderControl();
    ASSERT_NE(control, nullptr);
    const auto scene_view = control->view();
    ASSERT_NE(scene_view, nullptr);
    const auto scene = scene_view->scene();
    ASSERT_NE(scene, nullptr);

    const auto& lights = scene->lights();
    ASSERT_GE(lights.size(), 3u) << "环境光 + 主光 + 补光：少了就只剩平色";

    std::size_t ambient     = 0;
    std::size_t directional = 0;
    for (const auto& light : lights) {
        if (light == nullptr || !light->isEnabled()) {
            continue;
        }
        if (light->type() == vn::graphics::LightType::Ambient) {
            ++ambient;
        }
        if (light->type() == vn::graphics::LightType::Directional) {
            ++directional;
            // 方向光必须有真实方向（零向量照不出明暗差别）。
            const auto direction = light->direction();
            EXPECT_GT(std::abs(direction.x) + std::abs(direction.y) + std::abs(direction.z), 0.0) << "方向光的朝向不能是零向量";
        }
    }
    EXPECT_EQ(ambient, 1u) << "恰好一盏环境光：多了会洗掉明暗";
    EXPECT_GE(directional, 2u) << "主光 + 背面补光";

    // 视图自己的场景：它给的就是控件那个 view 的场景，不是另外造的一个。
    EXPECT_EQ(scene.get(), control->view()->scene().get());
}

TEST(MeshStudioTest, TheNavigationPreferenceReachesTheViewsManipulator)
{
    // A navigation metaphor is the application's PREFERENCE, not this document's state (`graphics-navigation.md`
    // 2.13): the manipulator starts in it and follows it while the picture is open, so a view neither remembers a
    // mode nor has to be told about a pick - and the document is never marked dirty by what a drag means.
    // The preference is process-wide, so this case puts it back where it found it.
    const auto previous = vn::graphics::CameraManipulator::preferredMode();
    struct Restore {
        vn::graphics::CameraManipulator::Mode mode;
        ~Restore()
        {
            vn::graphics::CameraManipulator::setPreferredMode(mode);
        }
    } restore{ previous };

    using Mode = vn::graphics::CameraManipulator::Mode;

    // Picked before the picture exists: the manipulator is built lazily, so this is what "the preference is the
    // starting point" has to mean for a document opened after the choice.
    vn::graphics::CameraManipulator::setPreferredMode(Mode::Trackball);

    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);

    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelOpener(documents));
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    auto*                                document = openModel(documents, u8"立方体", meshstudio::makeBoxMesh());
    ASSERT_NE(document, nullptr);

    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);

    view->activate();
    ASSERT_NE(view->renderControl(), nullptr);
    ASSERT_NE(view->renderControl()->view(), nullptr);
    auto* manipulator = view->renderControl()->view()->manipulator();
    ASSERT_NE(manipulator, nullptr);
    EXPECT_EQ(manipulator->mode(), Mode::Trackball) << "the picture opens in the preference";

    vn::graphics::CameraManipulator::setPreferredMode(Mode::FirstPerson);
    EXPECT_EQ(manipulator->mode(), Mode::FirstPerson) << "a live picture follows the preference at once";
    EXPECT_FALSE(document->isDirty()) << "how a view is navigated is not a document edit";
}

TEST(MeshStudioTest, TheSceneCarriesItsOwnFrameRateReadout)
{
    // 帧率读数现在是**控件查看器 recipe** 里的 HUD 档（`recipe.stats_overlay = true` 后 `setRecipe`，见
    // MeshRenderView::buildScene）：查看器不再自己造 pass、不再自己接尺寸与比例。这条钉四件事：①读数在、且在画；
    // ②它是**查看器那条链**的一部分（不是随手挂在引擎上的孤儿）；③`activate()` 可重复（不重建、不叠 pass）；
    // ④显示/隐藏是零重建的开关。
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);

    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelOpener(documents));
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    ASSERT_NE(openModel(documents, u8"立方体", meshstudio::makeBoxMesh()), nullptr); // 宿主显示 ⇒ activate()

    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    auto*      control = view->renderControl();
    ASSERT_NE(control, nullptr);
    const auto engine = control->engine();
    ASSERT_NE(engine, nullptr);

    const auto scene_view = control->view();
    ASSERT_NE(scene_view, nullptr);
    const auto pipeline = scene_view->chain();
    ASSERT_NE(pipeline, nullptr) << "上屏之后查看器该给视图一条链";
    // 预设说的是"这条链有没有读数"（结构决定），读数在不在是链上的 pass 说了算。
    EXPECT_TRUE(control->viewerOptions().recipe.stats_overlay) << "查看器的 recipe 要带这个 HUD 档";
    EXPECT_TRUE(control->viewerOptions().recipe.gizmo_overlay) << "左下角坐标轴与右上角方块并存";
    EXPECT_TRUE(control->viewerOptions().recipe.view_cube_overlay) << "右上角 ViewCube 要声明";
    EXPECT_TRUE(control->viewerOptions().style.show_gizmo);
    EXPECT_TRUE(control->viewerOptions().style.show_view_cube);

    // 读数（内容对象）与画它的 pass 是两件事：可见性问 pass（enabled 是声明状态），内容归对象。两者都按配方公开的
    // 角色常量寻址（`vn::graphics::BuiltinPipeline::kStatsRole`），链上不再有按 overlay 命名的专用访问器。
    const vn::String stats_role(vn::graphics::BuiltinPipeline::kStatsRole);
    const vn::String gizmo_role(vn::graphics::BuiltinPipeline::kGizmoRole);
    auto* readout = view->fpsOverlay();
    ASSERT_NE(readout, nullptr) << "查看器要让链带上帧率读数";
    EXPECT_EQ(static_cast<const void*>(readout),
              static_cast<const void*>(vn::obj_cast<vn::graphics::FpsOverlay>(pipeline->overlayContent(stats_role))))
        << "读数必须是那条链里的一个，不是另挂在引擎上的孤儿 pass";
    auto readout_pass = pipeline->passByRole(stats_role);
    ASSERT_NE(readout_pass, nullptr);
    EXPECT_TRUE(readout_pass->isEnabled());
    EXPECT_TRUE(pipeline->isPassEnabled(stats_role));

    // 再上屏几次只该重画：链不重建、pass 不重复注册。
    const std::size_t registered = engine->passCount();
    view->activate();
    view->activate();
    EXPECT_EQ(engine->passCount(), registered) << "activate() 可重复：读数不能挂两遍";
    EXPECT_EQ(scene_view->chain(), pipeline);

    // 宿主想关掉读数：开关只切 pass 的 enabled（引擎跳过被禁用的 pass），链与 pass 表都不动。
    EXPECT_TRUE(pipeline->setPassEnabled(stats_role, false).applied());
    EXPECT_FALSE(readout_pass->isEnabled());
    EXPECT_FALSE(pipeline->passByRole(stats_role)->isEnabled());
    EXPECT_EQ(engine->passCount(), registered);
    EXPECT_EQ(scene_view->chain(), pipeline) << "开关不该重建链";
    EXPECT_TRUE(pipeline->setPassEnabled(stats_role, true).applied());
    EXPECT_TRUE(readout_pass->isEnabled());

    // 关掉之后**重建**（配方换一个结构字段 ⇒ 一条新链）不该把它偷偷点亮：重建读的是活着那条链的运行期选择。
    vn::sptr<vn::graphics::PassChain> old_pipeline(pipeline); // 拿住它：地址会因为回收而被重用，比对象才作数
    // 关读数走 STYLE（记忆在 ViewStyle 里）：重建重放的是整份 style，不是"活链上碰巧关着的那个开关"。
    vn::appfw::gui::ViewStyle style = control->viewerOptions().style;
    style.show_stats                = false;
    ASSERT_TRUE(control->setStyle(style));
    auto options    = control->viewerOptions().recipe;
    options.shadows = !options.shadows;
    ASSERT_TRUE(control->setRecipe(options)) << "结构变化 = 一次建链";
    auto rebuilt = scene_view->chain();
    ASSERT_NE(rebuilt, nullptr);
    ASSERT_NE(rebuilt, old_pipeline.get()) << "结构变了，链是新的";
    EXPECT_TRUE(rebuilt->isPassEnabled(gizmo_role)) << "坐标轴仍然亮着";
    EXPECT_TRUE(rebuilt->isPassEnabled(vn::String(vn::graphics::BuiltinPipeline::kViewCubeRole))) << "ViewCube 也仍然亮着";
    EXPECT_FALSE(rebuilt->isPassEnabled(stats_role)) << "使用者关掉的读数不许跟着重建回来";
    EXPECT_TRUE(rebuilt->setPassEnabled(stats_role, true).applied());

    // 改大小安全：读数的摆位与尺寸由链在 resize 时算（不再有查看器那套 layout 步）。
    scene_view->resize(400, 300, control->devicePixelRatio());
    EXPECT_TRUE(scene_view->chain()->passByRole(stats_role)->isEnabled());
}

TEST(MeshStudioTest, EachDocumentViewOwnsItsOwnRenderArea)
{
    // 视图层那三段（注册表 / 宿主 / 中央容器）在 DocumentViewTest 里各自被钉过；这条钉的是**插件自己**那一段，
    // 以及"一个文档 = 一个视图 = 它自己那份资源"：视图自带渲染控件（自己的面/会话/设备），两份文档的控件与引擎
    // **都不是同一个**；宿主看到的是一实例一页（`content()` 就是视图自己）。
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);

    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelOpener(documents));
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    // 外壳自己放的东西（真应用里是那块 3D 演示视图）：宿主一显示文档就该把它换下去。
    vn::appfw::gui::Control shell_content(new QWidget());
    docks->setCentralWidget(&shell_content);

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    EXPECT_FALSE(host.ownsCentralArea()) << "没有当前文档之前不接管中央区";

    vn::appfw::Document* box_document = openModel(documents, u8"立方体", meshstudio::makeBoxMesh());
    ASSERT_NE(box_document, nullptr);

    auto* first = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(first, nullptr) << "中央区里应该是插件登记的那个渲染视图";
    EXPECT_EQ(first->content(), first) << "视图交出去的就是它自己：一实例一页";
    EXPECT_EQ(host.shownContent(), first);
    EXPECT_NE(first->renderControl(), nullptr);
    EXPECT_EQ(first->renderControl()->engine(), first->renderControl()->view()->engine()) << "自己的控件服务自己的 view";

    // The dispatch resolves the target from the shown view: no view publishes itself into a window-wide slot, and
    // two visible areas each keep their own answer (see ADR-2026-10-24-command-target.md).
    EXPECT_EQ(vn::appfw::gui::targetView(vn::appfw::gui::resolveCommandTarget(&window)), first) << "当前文档视图就是派发该给出的那块 3D 区";

    // 第二份：另一个视图、另一块渲染面、另一个引擎 —— 资源不共享（共享的只有 DockPanel/Ribbon 那套外壳）。
    ASSERT_NE(openModel(documents, u8"网格", meshstudio::makeGridMesh(2)), nullptr);
    auto* second = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(second, nullptr);
    ASSERT_NE(second, first);
    EXPECT_NE(second->renderControl(), first->renderControl()) << "每份文档一块自己的渲染面";
    EXPECT_NE(second->renderControl()->engine(), first->renderControl()->engine()) << "各自的会话，不共享";
    EXPECT_NE(second->renderControl()->view(), first->renderControl()->view()) << "各自的 view";
    EXPECT_EQ(vn::appfw::gui::targetView(vn::appfw::gui::resolveCommandTarget(&window)), second) << "切到第二份文档，派发的目标跟着换（派生，不是谁最后发布）";

    // 关掉当前那份：它的视图和它那套资源跟着消失，另一份接替成为当前文档（tab 条表达不了“什么都没选中”，
    // 所以宿主在 close 之后请求接替的那一格）。另一份的视图和资源原样还在 —— 视图仍按实例缓存。
    ASSERT_NE(documents.current(), nullptr);
    ASSERT_TRUE(documents.close(documents.current()).isClosed());
    ASSERT_NE(host.currentView(), nullptr) << "另一份接替成为当前文档";
    EXPECT_EQ(host.currentView(), first);
    EXPECT_EQ(host.findView(*box_document), first) << "另一份的视图还带着自己的资源在";
}

TEST(MeshStudioTest, AFilePayloadReachesTheRenderSceneInTheSourceUnits)
{
    // The format-open path: a file read reaches the document and the rendered geometry, and the viewer never rescales
    // the source coordinates (the loader's default Auto scaling would multiply a 1-unit triangle by 1000).
    const std::filesystem::path stl_path = std::filesystem::temp_directory_path() / "vn_meshstudio_units.stl";
    meshstudio::writeTriangleStlFile(stl_path);

    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);

    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelOpener(documents));
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    vn::appfw::Document* document = documents.openFormat(vn::String(kMeshType), vn::String(u8"stl"), vn::appfw::fileSource(stl_path));
    ASSERT_NE(document, nullptr) << "a readable format and opener must build the document";
    ASSERT_TRUE(documents.setCurrent(document));

    std::filesystem::remove(stl_path);

    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    view->activate(); // 场景是懒建的：上屏（这里显式叫一次）才造

    auto*      control = view->renderControl();
    ASSERT_NE(control, nullptr);
    const auto scene_view = control->view();
    ASSERT_NE(scene_view, nullptr);
    const auto scene = scene_view->scene();
    ASSERT_NE(scene, nullptr) << "视图必须真的给这份文档建了场景";

    const auto root = scene->root();
    ASSERT_NE(root, nullptr);
    const auto* geometry = firstGeometry(*root);
    ASSERT_NE(geometry, nullptr) << "场景里能走到的第一件几何就是网格";

    // 文件里就是一个三角形，坐标就是那三个 —— 没被单位换算碰过。
    const auto* positions = geometry->buffer(0);
    ASSERT_NE(positions, nullptr);
    EXPECT_EQ(positions->vertexCount(), 3u);
    EXPECT_TRUE(hasVertex(*geometry, 0.0f, 0.0f, 0.0f));
    EXPECT_TRUE(hasVertex(*geometry, 1.0f, 0.0f, 0.0f));
    EXPECT_TRUE(hasVertex(*geometry, 0.0f, 1.0f, 0.0f));
}

TEST(MeshStudioTest, AMemoryPayloadGetsTheVertexNormalsTheForwardStageReads)
{
    // 内存载荷最容易忘法线：来源是程序造的，不是文件。而前向内容程序无条件读 location 1（ShaderAbi 的 Normal），
    // 缺了它 vk 后端连管线都建不出来（VUID-VkGraphicsPipelineCreateInfo-Input-07904），不是"画得不好看"。
    // 两个打开器因此共用同一条补齐规则；这条钉的是插件登记的那个函数本身。
    meshstudio::kit::MeshDocumentPayload payload;
    payload.display_name = u8"cube";
    payload.model        = meshstudio::singleMeshModel(u8"cube", meshstudio::makeBoxMesh());

    auto document = meshstudio::openMeshDocumentPayload(payload);
    ASSERT_NE(document, nullptr);
    auto* model_document = dynamic_cast<meshstudio::MeshDocument*>(document.get());
    ASSERT_NE(model_document, nullptr);
    auto* model = model_document->model();
    ASSERT_NE(model, nullptr);

    for (const vn::models::Model::Entry& entry : model->meshes()) {
        auto* mesh = vn::obj_cast<vn::models::Mesh>(entry.mesh.get());
        ASSERT_NE(mesh, nullptr);
        EXPECT_EQ(mesh->normals().size(), mesh->positions().size()) << "the smooth stage reads location 1";
    }
}

TEST(MeshStudioTest, ALoadedPayloadIsHeldToTheViewerRulesAtTheDocumentDoor)
{
    // 已读载荷是最容易被"生产者自觉"绕过的一道门：读取规则（有三角面、有法线）只在 `readMeshFile()` 里跑过，
    // 而这条载荷任何生产者都能造。所以文档门口再走一遍**同一条**规则（`prepareModelForViewer()`）：缺法线的模型
    // 当场补齐，画不出三角形的模型不收 —— 这条钉的是门口本身，而不是读取那一半。
    auto mesh = meshstudio::makeBoxMesh(); // 盒子只有位置与索引：没有法线正是要补的那条

    auto                    model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node node;
    node.meshes = { 0U };
    vn::models::Model::Entry entry;
    entry.mesh = mesh;
    model->setNodes({ std::move(node) });
    model->setMeshes({ std::move(entry) });
    model->setRoot(0U);

    meshstudio::kit::MeshDocumentPayload payload;
    payload.display_name = u8"box";
    payload.model        = model;

    auto document = meshstudio::openMeshDocumentPayload(payload);
    ASSERT_NE(document, nullptr);
    for (const vn::models::Model::Entry& model_entry : model->meshes()) {
        auto* loaded_mesh = vn::obj_cast<vn::models::Mesh>(model_entry.mesh.get());
        ASSERT_NE(loaded_mesh, nullptr);
        EXPECT_EQ(loaded_mesh->normals().size(), loaded_mesh->positions().size()) << "the smooth stage reads location 1";
    }

    // 空载荷和没有三角面的模型（点云、纯 b-rep 的形状）都没有东西可画：门口拒绝，原因进日志。
    meshstudio::kit::MeshDocumentPayload null_payload;
    EXPECT_EQ(meshstudio::openMeshDocumentPayload(null_payload), nullptr);

    meshstudio::kit::MeshDocumentPayload empty;
    empty.model = vn::make_shared<vn::models::Model>();
    EXPECT_EQ(meshstudio::openMeshDocumentPayload(empty), nullptr);
}

TEST(MeshStudioTest, ALoadedQuadModelPassesTheSameViewerDoorAsATriangleMesh)
{
    auto quad = vn::make_shared<vn::models::QuadMesh>();
    quad->setPositions({ { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 0.0f }, { 0.0f, 1.0f, 0.0f } });

    auto                    model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node node;
    node.meshes = { 0U };
    vn::models::Model::Entry entry;
    entry.mesh = quad;
    model->setNodes({ std::move(node) });
    model->setMeshes({ std::move(entry) });
    model->setRoot(0U);

    meshstudio::kit::MeshDocumentPayload payload;
    payload.display_name = u8"quad";
    payload.model        = model;

    auto document = meshstudio::openMeshDocumentPayload(payload);
    ASSERT_NE(document, nullptr) << "a quad draws triangles, so the viewer acceptance rule accepts it";
    auto* model_document = dynamic_cast<meshstudio::MeshDocument*>(document.get());
    ASSERT_NE(model_document, nullptr);
    EXPECT_EQ(model_document->triangleCount(), 2u);
    ASSERT_EQ(quad->normals().size(), quad->positions().size()) << "the door authors the missing normal channel";
}

TEST(MeshStudioTest, ALargeMeshBuildsItsPickTreeLazilyOnTheFirstPick)
{
    // The draw's triangle tree is a lazy cache: opening a model builds no tree, the first pick that reaches a large
    // draw prepares it, and later picks share it. Small draws stay on the linear walk.
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);
    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelOpener(documents));
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    // 32 x 32 格 = 2048 个三角形：远高于延迟建树的 512 阈值。
    ASSERT_NE(openModel(documents, u8"网格", meshstudio::makeGridMesh(32)), nullptr);
    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    view->activate();
    const auto scene = view->renderControl()->view()->scene();
    ASSERT_NE(scene, nullptr);
    const auto* large = firstGeometry(*scene->root());
    ASSERT_NE(large, nullptr);
    ASSERT_EQ(large->primitiveCount(), 1u);
    EXPECT_GE(large->triangleCount(0), 512u);
    EXPECT_EQ(large->bvh(0), nullptr) << "opening a model must not build a pick tree";

    // A scene ray through the grid reaches the lazy tree on demand.
    const vn::geom::spatial::Rayd ray(vn::math::Point3d(0.0, 10.0, 0.0), vn::math::Vec3d(0.0, -1.0, 0.0));
    const auto hit = vn::graphics::RayIntersection::intersectScene(ray, scene.get());
    ASSERT_TRUE(hit.hit);
    EXPECT_NE(large->bvh(0), nullptr) << "the first large pick prepares the draw tree";

    // 一个三角形的小网格：不建树，拾取走线性扫。
    ASSERT_NE(openModel(documents, u8"单片", makePartMesh(u8"one", 0.0f)), nullptr);
    auto* small_view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(small_view, nullptr);
    small_view->activate();
    const auto small_scene = small_view->renderControl()->view()->scene();
    ASSERT_NE(small_scene, nullptr);
    const auto* small = firstGeometry(*small_scene->root());
    ASSERT_NE(small, nullptr);
    EXPECT_EQ(small->triangleCount(0), 1u);
    EXPECT_EQ(small->bvh(0), nullptr) << "threshold-below draws keep the linear walk";
}

TEST(MeshStudioTest, AMultiPartModelReachesTheSceneAsPartsAndSelectionPicksOne)
{
    // 一个模型两个部件：文档的三个数按 entry 汇总、场景里是两个叶子、点击只选中被点中的那一个。
    // 这是"文档持模型树"的验收 —— 摊平成单网格时这些都不可能成立。
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);

    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelTreeOpener(documents));
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    TestModelTreePayload payload;
    payload.name  = u8"双部件";
    payload.model = makeTwoNodeModel();

    vn::appfw::Document* document = documents.open(&payload);
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(documents.setCurrent(document));

    const auto* model_document = dynamic_cast<const meshstudio::MeshDocument*>(document);
    ASSERT_NE(model_document, nullptr);
    EXPECT_EQ(model_document->meshCount(), 2U);
    EXPECT_EQ(model_document->vertexCount(), 6U) << "两份网格各 3 个顶点";
    EXPECT_EQ(model_document->triangleCount(), 2U) << "每个部件一个三角形";

    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    view->activate(); // 场景是懒建的（同文件载荷那条用例）

    auto*      control = view->renderControl();
    ASSERT_NE(control, nullptr);
    const auto scene_view = control->view();
    ASSERT_NE(scene_view, nullptr);
    const auto scene = scene_view->scene();
    ASSERT_NE(scene, nullptr);

    // 相机与视口由用例定死（同点击用例）：世界 x = ±1 在 400×400 的画面上落在像素 93 / 307。
    const auto camera = scene_view->camera();
    ASSERT_NE(camera, nullptr);
    camera->lookAt(vn::math::Vec3d(0.0, 0.0, 7.0), vn::math::Vec3d(0.0, 0.0, 0.0), vn::math::Vec3d(0.0, 1.0, 0.0));
    camera->setPerspective(30.0, 0.1, 100.0);
    camera->setAspect(1.0);
    scene_view->resize(400, 400, 1.0);

    const auto root = scene->root();
    ASSERT_NE(root, nullptr);
    std::vector<const vn::graphics::Geometry*> parts;
    collectGeometries(*root, parts);
    ASSERT_EQ(parts.size(), 2U) << "两个 entry ⇒ 两个叶子";
    std::vector<vn::String> names;
    names.reserve(parts.size());
    for (const auto* part : parts) {
        names.push_back(part->name());
    }
    EXPECT_NE(std::find(names.begin(), names.end(), vn::String(u8"left")), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), vn::String(u8"right")), names.end());

    // 两个部件的原材质：命中后只有一个节点（它的叶子）换高亮，另一个原样。
    const auto original_left  = parts[0]->material();
    const auto original_right = parts[1]->material();
    const auto click = [&](double x, double y) {
        vn::windowing::MouseEvent press;
        press.button  = vn::windowing::MouseButton::Left;
        press.x       = x;
        press.y       = y;
        press.pressed = true;
        scene_view->pushEvent(press);
        vn::windowing::MouseEvent release = press;
        release.pressed                = false;
        scene_view->pushEvent(release);
    };

    click(93.0, 200.0);
    ASSERT_EQ(view->selectedNodes().size(), 1u);
    EXPECT_EQ(view->selectedNodes()[0], 1u) << "点左边只选中左子节点（根是 0）";
    EXPECT_NE(parts[0]->material(), original_left) << "左边的部件换成了高亮";
    EXPECT_EQ(parts[1]->material(), original_right) << "另一个部件不受影响";

    click(307.0, 200.0);
    ASSERT_EQ(view->selectedNodes().size(), 1u);
    EXPECT_EQ(view->selectedNodes()[0], 2u) << "换选只动被点中的部件";
    EXPECT_EQ(parts[0]->material(), original_left);
    EXPECT_NE(parts[1]->material(), original_right);

    click(4.0, 4.0);
    EXPECT_TRUE(view->selectedNodes().empty()) << "点空白 = 取消选择";
    EXPECT_EQ(parts[0]->material(), original_left);
    EXPECT_EQ(parts[1]->material(), original_right);
}

// 点击选中：视图自己带一个点击工具（`MeshPickTool`，`Claim::OnRelease`），导航仍是默认轨道操纵器 —— 选择是
// **业务**（住在这份视图里），框架里没有"选择"这个概念。这条钉四件事：① 激活的确实是点击工具；② 点在模型上 ⇒ 命中并
// 换上高亮材质；③ 点空白 ⇒ 取消选择、**原来那份材质原样还回去**（不是重造一份）；④ 拖拽（按下与松开不在一处）
// 不选中 —— 松弛量归输入路由器（`InputRouter::kClickSlopPixels`），转完相机不会顺手选中一个东西。
TEST(MeshStudioTest, AClickSelectsTheGeometryUnderTheCursorAndHighlightsIt)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);

    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelOpener(documents));
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    ASSERT_NE(openModel(documents, u8"立方体", meshstudio::makeBoxMesh()), nullptr);

    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    auto*      control = view->renderControl();
    ASSERT_NE(control, nullptr);
    const auto scene_view = control->view();
    ASSERT_NE(scene_view, nullptr);

    // 相机与视口由用例定死：这条判的是拾取与高亮，不是"视图自己怎么对准内容"（那条归 fitToScreen）。
    // 站位刻意留了余量：立方体是 2×2×2（半边长 1），相机拉到 z=7、fov 30 ⇒ 画面角落那条射线在 z=1 平面上
    // 偏出 1.6 左右，**真的落空**（判"点空白"必须真的落空，否则量到的是别的东西）。
    const auto camera = scene_view->camera();
    ASSERT_NE(camera, nullptr);
    camera->lookAt(vn::math::Vec3d(0.0, 0.0, 7.0), vn::math::Vec3d(0.0, 0.0, 0.0), vn::math::Vec3d(0.0, 1.0, 0.0));
    camera->setPerspective(30.0, 0.1, 100.0);
    camera->setAspect(1.0);
    scene_view->resize(400, 400, 1.0);

    // ① 视图装的是自己的点击工具（不是"只有导航"）：激活的是 `MeshPickTool`。
    ASSERT_NE(scene_view->tool(), nullptr) << "视图必须把点击交回自己（MeshPickTool）";
    EXPECT_NE(dynamic_cast<meshstudio::MeshPickTool*>(scene_view->tool()), nullptr);

    const auto scene = scene_view->scene();
    ASSERT_NE(scene, nullptr);
    const auto root = scene->root();
    ASSERT_NE(root, nullptr);
    auto* geometry = const_cast<vn::graphics::Geometry*>(firstGeometry(*root));
    ASSERT_NE(geometry, nullptr);
    const auto original = geometry->material();
    ASSERT_FALSE(original.empty()) << "模型几何自带那份中灰材质（见 MeshRenderView::applyDefaultMaterials）";
    EXPECT_TRUE(view->selectedNodes().empty()) << "一开始没有选中任何东西";

    const auto click = [&](double x, double y) {
        vn::windowing::MouseEvent press;
        press.button  = vn::windowing::MouseButton::Left;
        press.x       = x;
        press.y       = y;
        press.pressed = true;
        scene_view->pushEvent(press);
        vn::windowing::MouseEvent release = press;
        release.pressed                = false;
        scene_view->pushEvent(release);
    };

    // ② 点画面正中（相机就是照原点的 ⇒ 射线命中那个立方体）：选中 + 高亮材质。
    // 选择是一个**模型节点索引**（单网格载荷被包成节点 0），不是场景指针 —— 重建后索引仍然有效。
    click(200.0, 200.0);
    ASSERT_EQ(view->selectedNodes().size(), 1u) << "命中的几何属于节点 0";
    EXPECT_EQ(view->selectedNodes()[0], 0u);
    ASSERT_FALSE(geometry->material().empty());
    EXPECT_NE(geometry->material(), original) << "选中要看得见：材质换成了高亮那份";
    const auto       highlight_material = geometry->material();
    const vn::Colorf highlight_colour   = geometry->material().resolved().base_color;
    EXPECT_GT(highlight_colour.r, highlight_colour.b) << "高亮是暖色（橙），与中灰的模型分得开";

    // ③ 点空白（角落）：取消选择，材质**原样**还回去。
    // 角落必须真的落空（见上面站位的余量），否则这条量到的是"点中了别的东西"。
    click(4.0, 4.0);
    EXPECT_TRUE(view->selectedNodes().empty()) << "点空白 = 取消选择";
    EXPECT_EQ(geometry->material(), original) << "还回去的必须是原来那一份，不是一件复制品";

    // ④ 拖拽不选中，且**导航照旧**：按下与松开不在一处（超过松弛量）⇒ 不拾取；
    //    中间那几个移动事件原样转发给内层轨道操纵器 ⇒ 相机确实动了（拾取那一半没有把导航吃掉）。
    const vn::math::Vec3d eye_before = camera->eye();
    {
        vn::windowing::MouseEvent press;
        press.button  = vn::windowing::MouseButton::Left;
        press.x       = 200.0;
        press.y       = 200.0;
        press.pressed = true;
        scene_view->pushEvent(press);

        vn::windowing::MouseEvent move = press;
        move.button                 = vn::windowing::MouseButton::None;
        move.pressed                = false;
        move.x                      = 230.0;
        move.y                      = 240.0;
        scene_view->pushEvent(move);
        move.x = 260.0;
        move.y = 240.0;
        scene_view->pushEvent(move);

        vn::windowing::MouseEvent release = move;
        release.button                 = vn::windowing::MouseButton::Left;
        scene_view->pushEvent(release);
    }
    EXPECT_NE(camera->eye().x, eye_before.x) << "拖拽仍然是转相机（事件转发给了轨道操纵器）";
    EXPECT_TRUE(view->selectedNodes().empty()) << "转相机不是选东西：拖拽结束不拾取";
    EXPECT_EQ(geometry->material(), original);

    // ⑤ 再点一次仍然选中同一件，且用的还是那份高亮材质（视图只备一份，不每次拾取再造一件）。
    click(200.0, 200.0);
    ASSERT_EQ(view->selectedNodes().size(), 1u);
    EXPECT_EQ(view->selectedNodes()[0], 0u);
    ASSERT_FALSE(geometry->material().empty());
    EXPECT_EQ(geometry->material(), highlight_material) << "高亮材质是视图自己那一份，跨次拾取复用";
    EXPECT_EQ(geometry->material().resolved().base_color.r, highlight_colour.r);
}

// 三角形选择：Control+点击选中光标下的那一只三角形，普通点击仍然选整个部件；两者互斥。第二次 Control+点击
// 把同一只三角形取消 —— 它同时钉住"高亮 overlay 不参与拾取"：如果 overlay 会抢命中，第二次点击会落空并把
// 选择清掉（或选到部件），而不是把这一只取消。
TEST(MeshStudioTest, CtrlClickSelectsATriangleAndTheOverlayDoesNotStealThePick)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);

    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelOpener(documents));
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);
    ASSERT_NE(openModel(documents, u8"立方体", meshstudio::makeBoxMesh()), nullptr);

    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    view->activate();
    auto*      control = view->renderControl();
    ASSERT_NE(control, nullptr);
    const auto scene_view = control->view();
    ASSERT_NE(scene_view, nullptr);
    const auto camera = scene_view->camera();
    ASSERT_NE(camera, nullptr);
    camera->lookAt(vn::math::Vec3d(0.0, 0.0, 7.0), vn::math::Vec3d(0.0, 0.0, 0.0), vn::math::Vec3d(0.0, 1.0, 0.0));
    camera->setPerspective(30.0, 0.1, 100.0);
    camera->setAspect(1.0);
    scene_view->resize(400, 400, 1.0);

    const auto click = [&](double x, double y, vn::windowing::ModifierKey modifiers) {
        vn::windowing::MouseEvent press;
        press.button    = vn::windowing::MouseButton::Left;
        press.modifiers = modifiers;
        press.x         = x;
        press.y         = y;
        press.pressed   = true;
        scene_view->pushEvent(press);
        vn::windowing::MouseEvent release = press;
        release.pressed                = false;
        scene_view->pushEvent(release);
    };

    // A plain click first selects the whole part; Control+click then replaces that with one triangle.
    click(200.0, 200.0, vn::windowing::ModifierKey::None);
    ASSERT_EQ(view->selectedNodes().size(), 1u);

    click(200.0, 200.0, vn::windowing::ModifierKey::Control);
    ASSERT_EQ(view->selectedTriangles().size(), 1u);
    EXPECT_EQ(view->selectedTriangles()[0].entry, 0u);
    EXPECT_TRUE(view->selectedNodes().empty()) << "a triangle selection clears the part selection";

    // The second Control+click must toggle the SAME triangle off: the highlight overlay is excluded from the pick.
    click(200.0, 200.0, vn::windowing::ModifierKey::Control);
    EXPECT_TRUE(view->selectedTriangles().empty()) << "the overlay must not steal the hit";

    // And a plain click still selects the part, leaving no triangle selected.
    click(200.0, 200.0, vn::windowing::ModifierKey::None);
    ASSERT_EQ(view->selectedNodes().size(), 1u);
    EXPECT_TRUE(view->selectedTriangles().empty());
}

// 切换文档 = 这块 3D 面不再是被瞄准的那一块。宿主对旧视图恰好调一次 deactivate()，视图就在那里按 FocusLost 结束
// 正在跑的手势：否则松手落到另一页上，旧视图的手势永远悬着 —— 切回来以后第一个按下会被"已有手势"吞掉，那个文档
// 从此点不动。顺带钉住"一份文档一个工具实例"：两个文档各有自己的路由器与工具。
TEST(MeshStudioTest, SwitchingDocumentsCancelsTheGestureTheHiddenViewWasHolding)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);

    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelOpener(documents));
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    vn::appfw::Document* first = openModel(documents, u8"第一份", meshstudio::makeBoxMesh());
    ASSERT_NE(first, nullptr);

    auto* first_view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(first_view, nullptr);
    first_view->activate();
    const auto first_scene = first_view->renderControl()->view();
    ASSERT_NE(first_scene, nullptr);
    first_scene->resize(400, 400, 1.0);

    const auto press = [](double x, double y) {
        vn::windowing::MouseEvent event;
        event.button  = vn::windowing::MouseButton::Left;
        event.x       = x;
        event.y       = y;
        event.pressed = true;
        return event;
    };

    first_scene->pushEvent(press(200.0, 200.0));
    ASSERT_TRUE(first_scene->inputRouter().isGestureRunning()) << "按下把这次点击挂在了第一份文档上";

    // 打开并切到第二份：宿主对第一份的视图调一次 deactivate()。
    vn::appfw::Document* second = openModel(documents, u8"第二份", meshstudio::makeGridMesh(2));
    ASSERT_NE(second, nullptr);
    EXPECT_EQ(documents.current(), second);

    EXPECT_FALSE(first_scene->inputRouter().isGestureRunning()) << "下屏的视图不再持有手势：松手可能落在另一页上";
    EXPECT_TRUE(first_view->selectedNodes().empty()) << "取消不提交任何东西";

    auto* second_view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(second_view, nullptr);
    ASSERT_NE(second_view, first_view);
    ASSERT_NE(second_view->renderControl()->view(), nullptr);
    EXPECT_NE(second_view->renderControl()->view()->tool(), first_scene->tool()) << "一份文档一个工具实例：工具不跨视图共享";

    // 切回来：那条路由没有被那次取消弄坏 —— 按一下再松开，选择照旧。
    ASSERT_TRUE(documents.setCurrent(first));
    first_scene->pushEvent(press(200.0, 200.0));
    vn::windowing::MouseEvent release = press(200.0, 200.0);
    release.pressed                = false;
    first_scene->pushEvent(release);
    EXPECT_EQ(first_view->selectedNodes().size(), 1u) << "切换文档之后，旧视图的点击仍然有效";
}

// 适应屏幕：视图不再自带拾取型操纵器，导航就是那个默认轨道操纵器 —— 它绑着视图的相机与场景。少了场景，
// `fitToScreen()` 永远没有包围盒可用，打开文件时的自动对焦与右键菜单都会退化成默认相机：默认站在 z=5，
// 毫米级模型因此显得巨大，而滚轮步长按当前距离比例放大，几乎缩不回来。
// 模型按毫米建模（边长 2000），顺带钉住第二件事：取景要把相机的近/远平面一起放大 —— 默认 far=1000 会把
// 取景后的模型整个挡在远平面外面。
TEST(MeshStudioTest, TheViewFramesTheSceneItDraws)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);

    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelOpener(documents));
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    // 毫米级的立方体：边长 2000，半对角线约 1732 —— 正是报告里那个工作台的量级。
    auto                     box = meshstudio::makeBoxMesh();
    vn::models::Vec3fArray scaled;
    scaled.reserve(box->positions().size());
    for (const auto& position : box->positions()) {
        scaled.emplace_back(position.x * 1000.0f, position.y * 1000.0f, position.z * 1000.0f);
    }
    box->setPositions(std::move(scaled));
    ASSERT_NE(openModel(documents, u8"毫米级立方体", box), nullptr);

    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    view->activate(); // 场景是懒建的：上屏（这里显式叫一次）才造

    auto*      control = view->renderControl();
    ASSERT_NE(control, nullptr);
    const auto scene_view = control->view();
    ASSERT_NE(scene_view, nullptr);
    const auto camera = scene_view->camera();
    ASSERT_NE(camera, nullptr);

    const auto scene = scene_view->scene();
    ASSERT_NE(scene, nullptr);
    ASSERT_NE(scene->root(), nullptr) << "场景里得有内容，取景才有范围";
    const auto bounds = scene->boundingBox();
    ASSERT_TRUE(bounds.isValid());
    const double radius = (bounds.size() * 0.5).length();

    // 先把相机塞到内容里去：一次真的取景必须把它推到包围盒外。
    camera->lookAt(vn::math::Vec3d(0.0, 0.0, 0.2), vn::math::Vec3d(0.0, 0.0, 0.0), vn::math::Vec3d(0.0, 1.0, 0.0));
    camera->setPerspective(90.0, 0.1, 1000.0);
    camera->setAspect(1.0);

    ASSERT_TRUE(scene_view->fitToScreen()) << "默认轨道操纵器必须绑着视图的场景，否则 fitToScreen 没有包围盒可用";

    const double distance = (camera->eye() - camera->target()).length();
    EXPECT_GT(distance, radius) << "整个模型都在眼前";
    EXPECT_LT(distance, radius * 10.0) << "按内容的规模取景，而不是退回默认相机的站位";

    const auto centre = bounds.center();
    EXPECT_NEAR(camera->target().x, centre.x, 1e-3);
    EXPECT_NEAR(camera->target().y, centre.y, 1e-3);
    EXPECT_NEAR(camera->target().z, centre.z, 1e-3);

    // 默认 far=1000 会把取景后的模型整个挡在外面 —— 近/远平面要跟着内容放大。
    EXPECT_LT(camera->nearPlane(), distance - radius) << "内容不能被近平面切掉";
    EXPECT_GT(camera->farPlane(), distance + radius) << "内容不能落在远平面之外";
}

/**
 * @brief 记录它拿到的目标：命令实例随执行销毁，所以记在静态上（用例自己清零）。
 */
class TargetRecordingCommand final : public vn::appfw::Command {
  public:
    /// 最近一次执行收到的目标。
    static inline vn::appfw::CommandTarget s_seen{};

  public:
    vn::String name() const override
    {
        return u8"record_target";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::String description() const override
    {
        return u8"records the execution target";
    }

    // 声明它需要视图：没拿到目标时框架应该在命令体之前就拒绝。
    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::appfw::CommandRequirements requirements() const override
    {
        vn::appfw::CommandRequirements declared;
        declared.needs_view = true;
        return declared;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override
    {
        s_seen = context->target();
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }
};

TEST(MeshStudioTest, TheCommandTargetTravelsWithTheExecution)
{
    // 目标在**派发时**解析（当前文档 → 它的视图），然后随执行走：命令不自己去问"谁是当前视图"，
    // 也不要每个视图级命令各写一遍空链判断（见 ADR-2026-10-24-command-target.md）。
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);

    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelOpener(documents));
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    // 什么都没有：空目标（合法状态，不是失败）。
    EXPECT_TRUE(vn::appfw::gui::resolveCommandTarget(&window).isEmpty());

    vn::appfw::Document* document = openModel(documents, u8"立方体", meshstudio::makeBoxMesh());
    ASSERT_NE(document, nullptr);
    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);

    const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&window);
    EXPECT_EQ(target.document, document) << "文档从视图取：视图知道自己的文档，反向不成立";
    EXPECT_EQ(vn::appfw::gui::targetView(target), view) << "视图就是那块 3D 区的宿主";

    // 派发带目标：命令收到的是**派发时**那一个，不是运行时再问一遍。
    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    TargetRecordingCommand::s_seen = {};
    ASSERT_TRUE(commands.registerCommand<TargetRecordingCommand>(vn::String(u8"record_target")));
    const auto ran = commands.executeCommandAndWait(vn::String(u8"record_target"), target);
    EXPECT_EQ(ran.status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(TargetRecordingCommand::s_seen.document, document);
    EXPECT_EQ(TargetRecordingCommand::s_seen.view, view);

    // 不给目标：同一条命令被框架统一拒绝，命令体一次都不跑。
    TargetRecordingCommand::s_seen = {};
    const auto refused             = commands.executeCommandAndWait(vn::String(u8"record_target"));
    EXPECT_EQ(refused.status(), vn::appfw::CommandStatus::NotApplicable);
    EXPECT_FALSE(refused.message().empty()) << "要说清缺什么";
    EXPECT_TRUE(TargetRecordingCommand::s_seen.isEmpty()) << "拒绝发生在命令体之前";
}

// 选择是**模型索引**（不是场景节点指针）：内容重建后索引仍然有效，重建出来的场景重新按索引高亮；
// 只有那个部件真的消失时才清空。这条钉三件事：① 重建后选择还在、且高亮落在同一部件上；② 部件消失 ⇒ 清空；
// ③ 显隐与选择都是视图状态，不碰文档（不标脏）。
TEST(MeshStudioTest, SelectionIsAModelIndexAndSurvivesAContentChange)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);

    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelTreeOpener(documents));
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    TestModelTreePayload payload;
    payload.name                  = u8"dual";
    payload.model                 = makeTwoNodeModel();
    vn::appfw::Document* document = documents.open(&payload);
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* model_document = dynamic_cast<meshstudio::MeshDocument*>(document);
    ASSERT_NE(model_document, nullptr);
    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    view->activate();

    // 暖色 = 高亮那份材质（model 几何是冷灰的，见 applyDefaultMaterials）。
    const auto warmParts = [](const std::vector<const vn::graphics::Geometry*>& parts) {
        int warm = 0;
        for (const auto* part : parts) {
            if (!part->material().empty()
                && part->material().resolved().base_color.r > part->material().resolved().base_color.b) {
                ++warm;
            }
        }
        return warm;
    };

    view->selectNode(1);
    ASSERT_EQ(view->selectedNodes().size(), 1u);
    EXPECT_EQ(view->selectedNodes()[0], 1u);
    {
        std::vector<const vn::graphics::Geometry*> parts;
        collectGeometries(*view->renderControl()->view()->scene()->root(), parts);
        ASSERT_EQ(parts.size(), 2U);
        EXPECT_EQ(warmParts(parts), 1) << "只有选中的那个部件换成高亮";
    }

    // A multi-node selection highlights every selected node's leaves.
    const std::uint32_t both_children[] = { 1u, 2u };
    view->selectNodes(both_children, meshstudio::SelectionMode::Replace);
    ASSERT_EQ(view->selectedNodes().size(), 2u);
    {
        std::vector<const vn::graphics::Geometry*> parts;
        collectGeometries(*view->renderControl()->view()->scene()->root(), parts);
        ASSERT_EQ(parts.size(), 2U);
        EXPECT_EQ(warmParts(parts), 2) << "两个选中节点都换成高亮";
    }

    // 内容变更（重建场景）：选择是索引，所以它还活着，并且新的场景重新按它高亮。
    model_document->commitChange();
    ASSERT_EQ(view->selectedNodes().size(), 2u) << "重建不能让选择失效";
    EXPECT_EQ(view->selectedNodes()[0], 1u);
    EXPECT_EQ(view->selectedNodes()[1], 2u);
    {
        std::vector<const vn::graphics::Geometry*> parts;
        collectGeometries(*view->renderControl()->view()->scene()->root(), parts);
        ASSERT_EQ(parts.size(), 2U);
        EXPECT_EQ(warmParts(parts), 2) << "重建后高亮仍落在同一组部件上";
    }

    // 换成只有一个节点的模型：索引 1、2 不再存在 ⇒ 选择被清空（选择只指向真的画出来的东西）。
    model_document->replaceModel(makeTwoPartModel());
    EXPECT_TRUE(view->selectedNodes().empty()) << "部件没了，选择跟着没";
    {
        std::vector<const vn::graphics::Geometry*> parts;
        collectGeometries(*view->renderControl()->view()->scene()->root(), parts);
        EXPECT_EQ(warmParts(parts), 0) << "没有选择就没有高亮";
    }
}

TEST(MeshStudioTest, HidingANodeIsViewStateThatOutlivesARebuildAndLeavesTheDocumentClean)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);

    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelTreeOpener(documents));
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    TestModelTreePayload payload;
    payload.name                  = u8"dual";
    payload.model                 = makeTwoNodeModel();
    vn::appfw::Document* document = documents.open(&payload);
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(documents.setCurrent(document));

    auto* model_document = dynamic_cast<meshstudio::MeshDocument*>(document);
    ASSERT_NE(model_document, nullptr);
    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    view->activate();

    view->setNodeVisible(2, false);
    EXPECT_FALSE(view->isNodeVisible(2));
    EXPECT_FALSE(model_document->isDirty()) << "显隐是「怎么看」，不是「模型是什么」";

    {
        const auto root = view->renderControl()->view()->scene()->root();
        ASSERT_NE(root, nullptr);
        const auto* group = dynamic_cast<const vn::graphics::Group*>(root.get());
        ASSERT_NE(group, nullptr);
        ASSERT_EQ(group->children().size(), 2U);
        EXPECT_FALSE(group->children()[1]->isVisible()) << "隐藏的是右子节点（索引 2）";
        EXPECT_TRUE(group->children()[0]->isVisible());
    }

    // 内容重建：隐藏状态按索引重新应用（它住在视图里，不随场景节点一起被释放）。
    model_document->commitChange();
    EXPECT_FALSE(view->isNodeVisible(2)) << "重建后仍然是右子节点被隐藏";
    {
        const auto root = view->renderControl()->view()->scene()->root();
        ASSERT_NE(root, nullptr);
        const auto* group = dynamic_cast<const vn::graphics::Group*>(root.get());
        ASSERT_NE(group, nullptr);
        ASSERT_EQ(group->children().size(), 2U);
        EXPECT_FALSE(group->children()[1]->isVisible());
    }

    view->setNodeVisible(2, true);
    EXPECT_TRUE(view->isNodeVisible(2));
}

// 对准选中：取景规则归操纵器（`OrbitCameraManipulator::fitToBox`），视图只决定取哪个盒子
// （`Node::boundingBox()`，世界空间）。这条量的是"相机移到那个部件的正前方、且拉近到装得下它"。
TEST(MeshStudioTest, FramingANodeAimsTheCameraAtItsBox)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);

    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelTreeOpener(documents));
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    TestModelTreePayload payload;
    payload.name                  = u8"dual";
    payload.model                 = makeTwoNodeModel();
    vn::appfw::Document* document = documents.open(&payload);
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(documents.setCurrent(document));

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

    const auto distance = [&camera] { return (camera->eye() - camera->target()).length(); };
    EXPECT_NEAR(camera->target().x, 0.0, 1.0e-9);

    ASSERT_TRUE(view->frameNode(2)) << "右子节点是索引 2";
    EXPECT_NEAR(camera->target().x, 1.0, 1.0e-6) << "轨道中心移到右部件的中心";
    EXPECT_NEAR(camera->target().y, 0.0, 1.0e-6);
    EXPECT_LT(distance(), 7.0) << "装得下一个单位大的部件，要比原来的站位更近";

    EXPECT_FALSE(view->frameNode(99)) << "越界的索引什么也不做";

    // 对准一个空选择对应的索引也拒绝（同样是"没有那个部件"）。
    EXPECT_FALSE(view->frameNode(meshstudio::MeshRenderView::kNoNode));
}

TEST(MeshStudioTest, AReloadedDocumentMatchesTheFileItWasOpenedFrom)
{
    // 重读装回**同一份文档**：内容回到文件，文档变干净，并且只广播一次 —— 视图与面板不会看到“新内容 + 仍然脏”。
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "vn_meshstudio_reload_same.stl";
    meshstudio::writeTriangleStlFile(path);

    vn::appfw::DocumentManager documents;
    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelOpener(documents));
    registerAppModelFormat();

    meshstudio::MeshDocument* document = openModelFile(documents, path);
    ASSERT_NE(document, nullptr);
    ASSERT_EQ(document->triangleCount(), 1U);
    ASSERT_EQ(document->meshCount(), 1U);
    const vn::models::Model* const before_model = document->model();
    ASSERT_NE(before_model, nullptr);

    int        changed    = 0;
    const auto connection = document->changed.connect([&changed](vn::appfw::ContentDocument&) { ++changed; });

    // 一次编辑（走工作副本/提交门：真正的内容变化才标脏）。
    ASSERT_TRUE(editRootName(*document));
    ASSERT_TRUE(document->isDirty());
    ASSERT_EQ(changed, 1);
    changed = 0;

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<meshstudio::ReloadDocumentCommand>(vn::String(u8"reload_document")));

    // 与 open_mesh 同一形状：慢的一半在工作线程上，状态栏因此显示真实进度；读取器不报分数时就是滚动的忙条
    // （appfw-progress.md 2.7 的 position == 0 规则）。少了这个标志，整条命令就没有宿主，也就没有进度条。
    const auto reload_flags = commands.commandFlags(vn::String(u8"reload_document"));
    ASSERT_TRUE(reload_flags.has_value());
    EXPECT_TRUE(vn::testFlag(*reload_flags, vn::appfw::CommandFlags::LongRunning));

    const auto result = reloadDocument(commands, document);
    EXPECT_EQ(result.status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(changed, 1) << "一个内容事实只广播一次";
    EXPECT_FALSE(document->isDirty()) << "内容等于来源，文档是干净的";
    EXPECT_EQ(document->triangleCount(), 1U);
    EXPECT_EQ(document->meshCount(), 1U);
    EXPECT_NE(document->model(), before_model) << "装上的是刚读出来的那份模型";

    std::filesystem::remove(path);
}

TEST(MeshStudioTest, AReloadSeesAFileThatChangedOnDisk)
{
    // 重读读的是文件**现在**的内容，不是打开时的快照（没有内存里的“原始副本”，meshstudio-reload.md D1）。
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "vn_meshstudio_reload_changed.stl";
    meshstudio::writeTriangleStlFile(path);

    vn::appfw::DocumentManager documents;
    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelOpener(documents));
    registerAppModelFormat();
    meshstudio::MeshDocument* document = openModelFile(documents, path);
    ASSERT_NE(document, nullptr);
    ASSERT_EQ(document->triangleCount(), 1U);

    // 别人（或另一个程序）把文件改了：12 个三角形。
    writeBoxStlFile(path);

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<meshstudio::ReloadDocumentCommand>(vn::String(u8"reload_document")));

    const auto result = reloadDocument(commands, document);
    EXPECT_EQ(result.status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(document->triangleCount(), 12U) << "读的是磁盘上的当前内容";

    std::filesystem::remove(path);
}

TEST(MeshStudioTest, AFailedReloadLeavesTheDocumentAsItWas)
{
    // 先读后装：文件没了，重读失败，文档里的模型、脏标记和来源一个都不动 —— 失败不毁掉要求它替换的东西。
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "vn_meshstudio_reload_missing.stl";
    meshstudio::writeTriangleStlFile(path);

    vn::appfw::DocumentManager documents;
    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelOpener(documents));
    registerAppModelFormat();
    meshstudio::MeshDocument* document = openModelFile(documents, path);
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(editRootName(*document));
    ASSERT_TRUE(document->isDirty());

    const vn::models::Model* const before_model     = document->model();
    const std::size_t              before_vertices  = document->vertexCount();
    const std::size_t              before_triangles = document->triangleCount();
    const vn::appfw::DocumentSource before_source   = document->source();

    std::filesystem::remove(path);

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<meshstudio::ReloadDocumentCommand>(vn::String(u8"reload_document")));

    const auto result = reloadDocument(commands, document);
    EXPECT_EQ(result.status(), vn::appfw::CommandStatus::Failed);
    EXPECT_FALSE(result.message().empty()) << "失败原因随结果走，而不是只落在日志里";
    EXPECT_EQ(document->model(), before_model) << "读失败不碰文档";
    EXPECT_EQ(document->vertexCount(), before_vertices);
    EXPECT_EQ(document->triangleCount(), before_triangles);
    EXPECT_TRUE(document->isDirty()) << "失败不改变脏标记";
    EXPECT_EQ(document->source(), before_source) << "失败不改变来源";
}

TEST(MeshStudioTest, ReloadWithoutASourceIsNotApplicable)
{
    // 内存载荷没有位置：看懂请求，但没有可读的来源 —— NotApplicable（不是失败），文档原样。
    vn::appfw::DocumentManager documents;
    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelOpener(documents));

    vn::appfw::Document* raw = openModel(documents, u8"cube", meshstudio::makeBoxMesh());
    ASSERT_NE(raw, nullptr);
    auto* document = dynamic_cast<meshstudio::MeshDocument*>(raw);
    ASSERT_NE(document, nullptr);
    ASSERT_FALSE(document->source().valid());

    const vn::models::Model* const before_model = document->model();

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<meshstudio::ReloadDocumentCommand>(vn::String(u8"reload_document")));

    const auto result = reloadDocument(commands, document);
    EXPECT_EQ(result.status(), vn::appfw::CommandStatus::NotApplicable);
    EXPECT_FALSE(result.message().empty());
    EXPECT_EQ(document->model(), before_model);
}

TEST(MeshStudioTest, ExportDoesNotMoveTheSource)
{
    // export 是序列化，不是 save：它写另一条路径，来源不跟着走；重读读的仍然是打开的那个文件。
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "vn_meshstudio_reload_export.stl";
    meshstudio::writeTriangleStlFile(path);

    vn::appfw::DocumentManager documents;
    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelOpener(documents));
    registerAppModelFormat();
    meshstudio::MeshDocument* document = openModelFile(documents, path);
    ASSERT_NE(document, nullptr);

    const std::filesystem::path exported = std::filesystem::temp_directory_path() / "vn_meshstudio_reload_export_copy.stl";
    ASSERT_EQ(meshstudio::kit::exportModel(*document->model(), exported, vn::meshio::MeshFormat::Stl, false), vn::io::IoError::Ok);
    EXPECT_EQ(document->source().address, vn::String(path.u8string())) << "导出不移动来源";

    // 打开的那个文件变了：重读读它，不是刚才导出的副本。
    writeBoxStlFile(path);

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<meshstudio::ReloadDocumentCommand>(vn::String(u8"reload_document")));

    const auto result = reloadDocument(commands, document);
    EXPECT_EQ(result.status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(document->triangleCount(), 12U) << "重读的是打开的那个文件";

    std::filesystem::remove(exported);
    std::filesystem::remove(path);
}

TEST(MeshStudioTest, AFileDocumentRecordsItsSource)
{
    // 文件那条路记下 scheme "file" + 路径的 UTF-8 拼写（原样往返）；内存那条路没有来源（meshstudio-reload.md 3.3 / C4）。
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "vn_meshstudio_reload_source.stl";
    meshstudio::writeTriangleStlFile(path);

    vn::appfw::DocumentManager documents;
    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelOpener(documents));

    meshstudio::MeshDocument* file_document = openModelFile(documents, path);
    ASSERT_NE(file_document, nullptr);
    EXPECT_TRUE(file_document->source().valid());
    EXPECT_EQ(file_document->source().scheme, vn::String(u8"file"));
    EXPECT_EQ(file_document->source().address, vn::String(path.u8string())) << "UTF-8 拼写，读回来还是同一条路径";

    vn::appfw::Document* memory = openModel(documents, u8"cube", meshstudio::makeBoxMesh());
    ASSERT_NE(memory, nullptr);
    EXPECT_FALSE(memory->source().valid()) << "内存载荷不是位置，没有来源";

    // A source's scheme is runtime data of the document, not an opener declaration.

    std::filesystem::remove(path);
}

// 一条命令的进度是**一个**刻度上的两段：工作线程那段只报到 kWorkerStageShare，剩下的留给应用线程上的安装段
// （建文档 / 重建场景 / 首帧）—— 于是大模型装场景时条停在 80 %，而不是已经 100 % 却还在忙。
TEST(MeshStudioTest, ACommandScaleKeepsItsInstallStageBelowTheWorkerStage)
{
    vn::appfw::ProgressHost         host;
    vn::appfw::OperationProgress    progress{ &host };

    vn::progress::ProgressScope root = vn::appfw::beginOperationProgress(progress, u8"Opening");
    EXPECT_DOUBLE_EQ(host.indicator().position(), 0.0) << "开一条刻度不是从终点开始";

    {
        // The worker's band: carved on this thread, consumed where the hop runs.
        vn::progress::ProgressScope worker(vn::appfw::workerStage(root), "Opening", 1.0);
        EXPECT_DOUBLE_EQ(host.indicator().position(), 0.0);
    }
    EXPECT_DOUBLE_EQ(host.indicator().position(), vn::appfw::kWorkerStageShare) << "读取段结束只到它自己的末端";

    {
        vn::progress::ProgressScope install = vn::appfw::installStage(progress, root, u8"Building the scene");
        EXPECT_DOUBLE_EQ(host.indicator().position(), vn::appfw::kWorkerStageShare) << "安装段开始时还没到 100 %";
        EXPECT_EQ(host.label(), vn::String(u8"Building the scene")) << "阶段名同时写在宿主上，观察者读得到";
    }
    EXPECT_DOUBLE_EQ(host.indicator().position(), 1.0) << "安装段结束才收满整条刻度";

    // No host (a fixture): the same code path is inert instead of branching around its progress.
    vn::appfw::OperationProgress none{};
    vn::progress::ProgressScope  no_host    = vn::appfw::beginOperationProgress(none, u8"Opening");
    vn::progress::ProgressRange  no_work    = vn::appfw::workerStage(no_host);
    EXPECT_FALSE(no_work.isActive());
    vn::progress::ProgressScope no_install = vn::appfw::installStage(none, no_host, u8"Building the scene");
    EXPECT_FALSE(no_install.isActive());
}

// The ratio domain is ONE definition (appfw-command-constraints.md 2.10): the kit owns the numbers and refuses a value
// outside them, and the simplify command declaration states the same interval so the call is refused before the instance
// exists. Reading the declaration against the kit's constants here is what keeps the two spellings together - the
// command names those constants, so only a hand-typed number could drift, and this case is where it would show.
TEST(MeshStudioTest, TheRatioDeclarationStatesTheKitsDomain)
{
    const std::optional<vn::appfw::CommandNumberInterval> in_place =
        declaredInterval(meshstudio::SimplifyCommand().parameterSets(), u8"ratio");
    ASSERT_TRUE(in_place.has_value()) << "simplify declares the ratio as an interval";

    ASSERT_TRUE(in_place->lower.has_value());
    EXPECT_DOUBLE_EQ(in_place->lower->value, meshstudio::kit::kMinimumTriangleRatio);
    EXPECT_TRUE(in_place->lower->excluded) << "the algorithm refuses the lower end itself";
    ASSERT_TRUE(in_place->upper.has_value());
    EXPECT_DOUBLE_EQ(in_place->upper->value, meshstudio::kit::kMaximumTriangleRatio);
    EXPECT_FALSE(in_place->upper->excluded) << "keeping every triangle is a legal target";
}

TEST(MeshStudioTest, ExportCommandExportsSelectedNodeAndTriangle)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;
    auto*                                docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);

    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelTreeOpener(documents));
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));
    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    TestModelTreePayload payload;
    payload.name  = u8"two parts";
    payload.model = makeTwoNodeModel();
    vn::appfw::Document* document = documents.open(&payload);
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(documents.setCurrent(document));
    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    view->activate();

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<meshstudio::ExportCommand>(vn::String(u8"export")));
    const vn::appfw::CommandTarget target = vn::appfw::gui::resolveCommandTarget(&window);
    ASSERT_EQ(vn::appfw::gui::targetView(target), view);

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
        return commands.executeCommandAndWait(vn::String(u8"export"),
                                              vn::appfw::CommandArguments(vn::appfw::tokenizeCommandLine(line)), target);
    };

    const std::filesystem::path node_path =
      std::filesystem::temp_directory_path() / "vine_meshstudio_export_node.stl";
    const std::filesystem::path nodes_path =
      std::filesystem::temp_directory_path() / "vine_meshstudio_export_nodes.stl";
    const std::filesystem::path triangle_path =
      std::filesystem::temp_directory_path() / "vine_meshstudio_export_triangle.stl";
    std::error_code ignored;
    std::filesystem::remove(node_path, ignored);
    std::filesystem::remove(nodes_path, ignored);
    std::filesystem::remove(triangle_path, ignored);

    view->selectNode(1u);
    const auto node_result = export_selected(node_path);
    EXPECT_EQ(node_result.status(), vn::appfw::CommandStatus::Success) << node_result.message().as_std_str();
    EXPECT_EQ(load_triangles(node_path), 1u) << "the selected node's subtree is one triangle";

    const std::uint32_t both_children[] = { 1u, 2u };
    view->selectNodes(both_children, meshstudio::SelectionMode::Replace);
    const auto nodes_result = export_selected(nodes_path);
    EXPECT_EQ(nodes_result.status(), vn::appfw::CommandStatus::Success) << nodes_result.message().as_std_str();
    EXPECT_EQ(load_triangles(nodes_path), 2u) << "both selected node subtrees are exported";

    view->selectTriangle(0u, 0u, meshstudio::SelectionMode::Replace);
    const auto triangle_result = export_selected(triangle_path);
    EXPECT_EQ(triangle_result.status(), vn::appfw::CommandStatus::Success)
      << triangle_result.message().as_std_str();
    EXPECT_EQ(load_triangles(triangle_path), 1u);

    view->clearSelection();
    const auto empty_result = export_selected(triangle_path);
    EXPECT_EQ(empty_result.status(), vn::appfw::CommandStatus::NotApplicable);

    std::filesystem::remove(node_path, ignored);
    std::filesystem::remove(nodes_path, ignored);
    std::filesystem::remove(triangle_path, ignored);
}
