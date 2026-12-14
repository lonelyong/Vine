#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <QWidget>

#include <QVBoxLayout>

#include <vine/Colorf.hpp>
#include <vine/Buffer.hpp>
#include <vine/Signal.hpp>
#include <vine/geom/spatial/Aabb.hpp>
#include <vine/intrusive_ptr.hpp>
#include <vine/math/Vector2.hpp>
#include <vine/math/Vector3.hpp>

#include <vine/appfw/Document.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RenderControl.hpp>
#include <vine/appfw/gui/View3D.hpp>

#include <vine/graphics/BuiltinPipeline.hpp>
#include <vine/graphics/Camera.hpp>
#include <vine/graphics/CameraManipulator.hpp>
#include <vine/graphics/FpsOverlay.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Light.hpp>
#include <vine/graphics/LightRig.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/OrbitCameraManipulator.hpp>
#include <vine/graphics/RayIntersection.hpp>
#include <vine/graphics/RenderBackend.hpp>
#include <vine/graphics/RenderEngine.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/SceneBuild.hpp>
#include <vine/graphics/SceneView.hpp>
#include <vine/graphics/StateNode.hpp>
#include <vine/graphics/Tool.hpp>
#include <meshstudio/kit/Operations.hpp>
#include <vine/windowing/InputEvent.hpp>

#include "ModelDocument.hpp"

namespace meshstudio
{

/**
 * @brief 这份视图的"点击"工具：把光标下的**模型元素**（部件或三角形）交回本视图。
 *
 * @details
 * - 点击 = `Claim::OnRelease`：按下只是把这次手势挂上，松开仍在松弛量内才算一次点击；一旦拖过松弛量，路由器把这次手势
 *   交给导航（相机照旧转），本工具收到 `onCancel(Abandoned)` —— "转相机"与"选东西"因此是路由的两条规则，而不是本类里的
 *   一串距离判断（松弛量住在 `InputRouter::kClickSlopPixels`，所有点击型工具共用）。
 * - 拾取只有一种做法：`ToolContext::picker()` —— 视口尺寸、相机、场景与"用户看到的那一帧"都由视图回答，本类不保存任何
 *   一份副本（`graphics-interaction.md` `N4`）。命中结果原样交回视图，由视图翻成模型元素（`SceneBuild::leaf_entries`）。
 * - 只认左键：其余按钮回答 `Claim::None`，留给窗口与导航。
 * - 按下不改任何东西（`P2`）：这次按下可能变成一次导航拖拽，那时它根本不是本工具的手势。
 */
class ModelPickTool final : public vn::graphics::Tool {
  public:
    /// 选择高亮 overlay 的专用图层位：拾取 mask 排除它，选择不会被自己的高亮偷走。
    static constexpr std::uint32_t kOverlayLayer = 1u << 31;

    /// 一次点击的回调：命中的场景元素（含三角形序号）与这次点击的修饰键。
    using Click = std::function<void(const vn::graphics::RayIntersectionResult& hit, vn::windowing::ModifierKey modifiers)>;

    /**
     * @brief 造一个点击工具。
     *
     * @param on_click 点击回调：视图在这里把命中结果翻成"选谁"。
     */
    explicit ModelPickTool(Click on_click)
      : on_click_(std::move(on_click))
    {}

  public:
    void onActivate(vn::graphics::ToolContext& context) override
    {
        context_ = &context; // 激活期间一直是活的（`N7`），本类只借它，不保存里面的值
    }

    void onDeactivate() override
    {
        context_ = nullptr;
    }

    Claim onPress(const vn::windowing::MouseEvent& event) override
    {
        // 左键挂一次点击；其余按钮留给导航/窗口 —— "按下才能拖"的手势不在这里。
        return event.button == vn::windowing::MouseButton::Left ? Claim::OnRelease : Claim::None;
    }

    void onMove(const vn::windowing::MouseEvent& event) override
    {
        (void)event; // 没有悬停反馈；挂起期间的移动由路由器判给导航，本类连看都不看
    }

    void onRelease(const vn::windowing::MouseEvent& event) override
    {
        if (context_ == nullptr || !on_click_) {
            return;
        }
        // 拾取 mask 排除高亮 overlay 自己的图层：命中不会是"刚才画出来的那层高亮"。
        on_click_(context_->picker().pick(event.x, event.y, vn::graphics::kAllLayers & ~kOverlayLayer), event.modifiers);
    }

    void onCancel(CancelReason reason) override
    {
        (void)reason; // 按下不改变任何东西，所以取消时也没有东西要收
    }

  private:
    Click                     on_click_;
    /// 视图回答的实时查询；只在激活期间有效（`N7`）。
    vn::graphics::ToolContext* context_ = nullptr;
};

/**
 * @brief 模型文档的视图：**真的把这份模型渲染出来**（不是显示两个数的替身）。
 *
 * **一个文档 = 一个视图 = 它自己那份资源**（appfw-document-model.md §7/§9）。应用级共享的只有外壳那一套
 * —— DockPanel、Ribbon 菜单（它们跟随"当前文档"的语义）；文档区里的东西一样不共享：
 *
 *  - 本视图**自带**渲染控件（自己的原生面、自己的会话/设备、自己编的管线）：两份同类型文档各有各的渲染面，
 *    切文档只是换页，不会把谁的资源借给谁；
 *  - 场景与 `Geometry` 副本是每份文档自己的：这套东西（相机、场景、轨道操纵器）**随渲染控件**走，
 *    一个文档一个控件，所以两份文档的相机状态互不影响，切回来还是各自的角度；
 *  - **懒建**：场景与 `SceneView` 在第一次真的上屏时才造（`activate()`），而会话在**第一次被布局过之后**
 *    才 attach（`RenderControl::init()`："宿主给时机、控件维护会话"）；打开十份文档就真的建十份设备——
 *    没有设备数量上限（旧的 4 设备天花板随参考后端一起退役）；服务不了的那一次 attach 仍**以理由失败**
 *    （`RenderControl` 进 `Failed` 并给出 `failureReason()`）。
 *  - **自带灯与帧率读数**：灯挂在场景上（`scene->addLighting(LightRig::studio().castShadow())` —— 主光投影，
 *    其余同预设；没人装就只有后端的常量填充，画面是一片平色），帧率读数由**控件的 recipe**声明
 *    （`control_->setRecipe(... .stats_overlay = true)`，尺寸与比例归链维护；同一份 recipe 再送一次是空操作）——
 *    读数归本视图，因为"这一份文档的帧率"就是这一块渲染面的帧率。
 *  - **回答"命令该作用在哪块区"**：本视图实现 `gui::View3D`，`viewer()` 交回本视图控件的画面请求、
 *    `requestFrame()` 请控件画一帧（本视图只有一个窗格）；命令在派发时解析出的目标就是本视图，于是别的插件
 *    （外壳的"显示模式"命令、`test_plugin` 的实时渲染演示）不必认识任何具体视图类，也不用去问窗口“谁是当前的”，
 *    更不依赖一个控件类型。
 *  - **点击选中**：本视图自己带一个点击工具（`ModelPickTool`：`Claim::OnRelease` —— 松开仍在松弛量内才算一次点击，
 *    拖过松弛量则由路由器把这手势交给导航），命中后由"几何叶子 → 模型节点"表反查到**模型节点索引**，把它画的全部叶子
 *    换成**高亮材质**（原来那份留着，落空或换选时原样还回去）。选择存的是**模型索引**而不是场景节点指针：场景每次内容
 *    变更都重建，指针会失效，索引不会（`selectedNode()` / `selectNode()`，命令与结构面板都读这一个答案）。显隐同理，
 *    按索引存在视图里，重建后重新应用 —— 两者都是"怎么看"，不进文档。拾取本身是框架的 `Picker`（视口尺寸、相机与
 *    "用户看到的那一帧"都来自视图），框架里没有"选择"这个概念，也不需要加一个。
 *
 * 几何信息（顶点数/三角形数）归 `ModelInfoPanel` 那个停靠面板，不在中央区里重复。
 *
 * 和这个插件里的面板一样，它是 header-only 的（成员定义都在类外、都带 `inline`）：用例可以直接 include 它来
 * 验证，而不必把插件的 .so 链进来（见 `tests/test_gui/MeshStudioTest.cpp`）。成员都内联也意味着它没有"键
 * 函数"，虚表在每个用到它的 TU 里都有一份弱定义 —— 这是它不需要 `VN_OBJECT_META_DECL` 的前提。
 */
class ModelRenderView final : public vn::appfw::gui::DocumentView, public vn::appfw::gui::View3D {
  public:
    /**
     * @brief 造一份模型视图（连同它自己的渲染面）。
     *
     * @param document 要呈现的模型文档（生命周期长于本视图：文档关闭时宿主销毁视图）。
     */
    explicit ModelRenderView(ModelDocument& document)
      : DocumentView(document, new QWidget())
      , model_(&document)
      , pick_tool_(std::make_unique<ModelPickTool>([this](const vn::graphics::RayIntersectionResult& hit, vn::windowing::ModifierKey modifiers) { selectAt(hit, modifiers); }))
    { // 本视图自己的渲染控件，铺满本视图的控件 —— 它和视图一起生、一起死（控件树是它的拥有者：
        // RenderControl 自己会在它的控件随父销毁时自毁）。
        control_     = new vn::appfw::gui::RenderControl();
        auto* layout = new QVBoxLayout(impl<QWidget>());
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(control_->impl<QWidget>());

        // 内容变了要重建场景/拾取树：文档自己是信号源（appfw-document-model.md D5），视图只订阅；
        // 连接随本视图销毁自动断开（Connection 的 RAII）。
        model_connection_ = model_->changed.connect([this](vn::appfw::ContentDocument&) { onModelChanged(); });
    }

    ~ModelRenderView() override
    {
        // 工具只是**借**给视图的输入路由器：销毁视图之前先摘下来（回调生命周期规则：析构里不跑客户代码）。
        // 先取消正在跑的手势，再 onDeactivate —— 两者都发生在工具、回调和视图都还完整的时候。
        if (view_ != nullptr) {
            view_->deactivateTool();
        }
    }

  public:
    /**
     * @brief 放进中央区的东西：本视图自己（连带它自己的渲染控件）。
     *
     * 一实例一页：3D 视图与 2D 视图在宿主眼里完全一样（都是"自己就是那一页"），所以宿主不需要知道
     * 谁在渲染 —— 宿主那套页规则只有一条。
     *
     * @return 本视图。
     */
    vn::appfw::gui::UIElement* content() override
    {
        return this;
    }

    /**
     * @brief 这份文档上屏：首次造场景并建立会话，之后只是重画。
     *
     * 相机只在第一次对准内容，之后保持使用者调过的视角（这正是"视图按实例"要保住的东西）。
     */
    void activate() override;

    /**
     * @brief 这份文档下屏：场景与控件留着（视图是实例的，切回来要保住视角），但**正在跑的手势要结束**。
     *
     * @details
     * - 下屏 = 这块 3D 面不再是被瞄准的那一块。宿主在切换时恰好调一次 `deactivate()`（`CentralDocumentHost`），
     *   所以这里按 `FocusLost` 取消手势（不提交任何东西）：不取消的话，松手可能落在**另一页**上，这个视图的
     *   手势就永远悬着，切回来以后第一个按下会被"已有手势"吞掉（`graphics-interaction.md` C12 / P12）。
     * - 场景、相机、选择与显隐都是"怎么看"，跨切换保留 —— 它们不属于手势。
     */
    void deactivate() override;

    /**
     * @brief 本视图呈现的那幅画面：请求对象 + 一帧请求（`gui::View3D` 的能力实现）。
     *
     * @details
     * - 本视图只有一个窗格，所以两件事都直接转给它自己的控件：`viewer()` 交回控件的请求（`Viewer`），
     *   `requestFrame()` 请控件画一帧。视图有多个窗格时在这里改答用户最后用的那一个，框架不用动。
     * - 命令因此不认识控件类型：它读/改请求、要一帧，GUI 与无头宿主问的是同一个接口。
     *
     * @return 请求对象；生命周期与本视图相同，永不为空。
     */
    vn::appfw::gui::Viewer* viewer() const override
    {
        return control_->viewer();
    }

    /**
     * @brief 请本视图的控件画一帧（合并到它下一次绘制；离屏时是空操作）。
     */
    void requestFrame() override
    {
        control_->requestFrame();
    }

    /**
     * @brief 本视图自己的渲染控件（控件半边；命令走 `viewer()`，不经过它）。
     *
     * @note 这是具体视图给本产品/本视图用例的访问器，不是 `gui::View3D` 的能力：能力交回的是画面请求。
     *
     * @return 控件；生命周期与本视图相同。
     */
    vn::appfw::gui::RenderControl* renderControl() const
    {
        return control_;
    }

    /**
     * @brief 当前选中的模型节点（MODEL 索引），没选中时为空。
     *
     * @details
     * - 选择是**视图状态**，但用模型自己的地址说出来：`Model` 的节点索引在重建前后不变，而场景节点指针每次重建
     *   都换一批（见 `onModelChanged()`）。命令、面板都读这一个答案。
     * - 一个节点可能画多个 entry（多个几何叶子）：选中它就是选中它的**每一个**叶子（同一个部件的高亮不该只亮一半）。
     *
     * @return 模型节点索引，或 `std::nullopt`。
     */
    std::optional<std::uint32_t> selectedNode() const
    {
        return selected_node_ == kNoNode ? std::nullopt : std::optional<std::uint32_t>(selected_node_);
    }

    /**
     * @brief The triangles the view has selected, addressed by (entry index, triangle ordinal).
     *
     * @details
     * - The ordinal is the one `Mesh::triangleCorners()` reports; it is a fact of the CURRENT model revision,
     *   so the set is cleared whenever the content changes.
     * - A triangle selection and a part selection are exclusive: selecting one clears the other, so an
     *   element command has exactly one answer to "what does this act on".
     *
     * @return The selected triangles; empty when the part selection is active.
     */
    std::span<const meshstudio::kit::TriangleRef> selectedTriangles() const
    {
        return selected_triangles_;
    }

    /**
     * @brief Selects (or with @p additive, toggles) one triangle and clears the part selection.
     *
     * @details
     * - @p additive false REPLACES the set; true toggles the named triangle in it.
     * - Selecting triangles clears the node selection: the two are one "what is selected" answer.
     *
     * @param entry     Entry index into the model's `meshes()`.
     * @param triangle  Triangle ordinal inside that entry's mesh.
     * @param additive  true to toggle in the current set, false to replace it.
     */
    void selectTriangle(std::uint32_t entry, std::uint32_t triangle, bool additive);

    /**
     * @brief Clears the triangle selection and removes its highlight overlay.
     */
    void clearTriangleSelection();

    /// 三角形选择变化信号（选中/取消/内容重建清空）：命令与面板读它。
    vn::Signal<ModelRenderView&> triangleSelectionChanged;

    /**
     * @brief 选中一个模型节点并高亮它画的全部几何。
     *
     * @details
     * - 越界或该节点没有场景节点（模型里被跳过）时清空选择：选择只指向真的画出来的东西。
     * - 选择真的变化时才触发 `selectionChanged`，面板据此只刷一行。
     *
     * @param index 模型节点索引（`Model::nodes()` 的下标）。
     */
    void selectNode(std::uint32_t index);

    /**
     * @brief 取消选择：把每个叶子原来的材质原样还回去，并把选择清空。
     *
     * @details
     * - 没有选择时什么也不做。
     */
    void clearSelection();

    /**
     * @brief 显隐一个模型节点（连带它的子树，`Node::setVisible` 是硬门）。
     *
     * @details
     * - 显隐是**视图状态**，不进文档：它不改模型、不标脏（`G13`：这是"怎么看"，不是"模型是什么"）。索引与状态
     *   跨重建保留（`hidden_`），重建时重新应用到新的场景节点上。
     *
     * @param index   模型节点索引。
     * @param visible false 隐藏该节点及整棵子树。
     */
    void setNodeVisible(std::uint32_t index, bool visible);

    /**
     * @brief 该节点自己的可见标志（祖先被隐藏时它仍然是 true，画面由祖先的门决定）。
     *
     * @param index 模型节点索引。
     * @return 该节点的标志；越界时为 true。
     */
    bool isNodeVisible(std::uint32_t index) const
    {
        return !hidden_.contains(index);
    }

    /**
     * @brief 模型节点数（场景里那张表的长度；没有模型时为 0）。
     *
     * @return 节点数。
     */
    std::uint32_t nodeCount() const
    {
        return static_cast<std::uint32_t>(nodes_.size());
    }

    /**
     * @brief 把相机对准一个模型节点（\"frame selection\"）。
     *
     * @details
     * - 盒子用 `Node::boundingBox()`（世界空间、纯几何，忽略显隐）：对准一个被隐藏的部件仍然是合法的意图。
     * - 取景规则归操纵器（`fitToBox`），本视图只负责"取哪个盒子"与出帧。
     *
     * @param index 模型节点索引。
     * @return 节点存在且相机被重新取景时为 true。
     */
    bool frameNode(std::uint32_t index);

    /// 选择变化信号（选中/取消/重建后节点消失）：面板用它同步行的选中态。
    vn::Signal<ModelRenderView&> selectionChanged;

    /// 没有选中任何节点的哨兵值（`selectedNode()` 用它区分"节点 0"）。
    static constexpr std::uint32_t kNoNode = 0xFFFFFFFFu;

    /**
     * @brief 右下角的帧率读数（查看器的链里的 HUD 档）。
     *
     * 读数不再由查看器自己造：查看器预设里的 `stats` 让链带上这个 HUD 档，于是**尺寸、比例、摆位、窗口缩放**
     * 全归链维护（见 `PassChain`），显示/隐藏是链上的零重建开关（`PassChain::setPassEnabled()`），读数本身按
     * 配方公开的角色常量 `BuiltinPipeline::kStatsRole` 取。空文档时视图还没建链，这里就是空指针。
     *
     * @return 读数 pass；视图还没有链时是空指针。
     */
    vn::raw_ptr<vn::graphics::FpsOverlay> fpsOverlay() const
    {
        auto* view     = view_.get();
        auto* pipeline = view != nullptr ? view->chain() : nullptr;
        return pipeline != nullptr
                   ? vn::obj_cast<vn::graphics::FpsOverlay>(pipeline->overlayContent(vn::String(vn::graphics::BuiltinPipeline::kStatsRole)))
                   : nullptr;
    }

  private:
    /**
     * @brief 造这份模型的场景（只造一次）：内容放进控件那个 view 的场景里。
     *
     * @details
     * - 网格为空时不造，`activate()` 会因此什么都不呈现。
     */
    void buildScene();

    /**
     * @brief 文档内容变了：重建场景与节点表，再按索引把显隐与选择装回去。
     *
     * @details
     * - 选择存的是**模型索引**，所以重建后仍然有效；只有该索引在新模型里没有场景节点了（部件真的消失）才清空，
     *   并触发 `selectionChanged`。这正是不拿场景节点指针存选择的原因（旧指针在重建后指向已释放的节点）。
     */
    void onModelChanged();

    /**
     * @brief 把一次点击的拾取结果翻成"选谁"（部件或三角形）。
     *
     * @details
     * - 拾取（射线、视口尺寸、"用户看到的那一帧"）是 `ModelPickTool` 用视图的 `Picker` 做的；这里只把命中结果按
     *   "几何叶子 → 模型节点/entry"表反查成模型元素，再决定选中谁。没有命中任何东西也算一次合法的"点空白"。
     *
     * @param hit 点击处的场景拾取结果（`hit.geometry` 为 null 表示落空）。
     * @param modifiers 这次点击的修饰键；Control 选择三角形，否则选择整个部件。
     */
    void selectAt(const vn::graphics::RayIntersectionResult& hit, vn::windowing::ModifierKey modifiers);

    /**
     * @brief Toggles one triangle in the selection and rebuilds the highlight overlay.
     *
     * @param entry    Entry index into the model's `meshes()`.
     * @param triangle Triangle ordinal inside that entry's mesh.
     */
    void toggleTriangle(std::uint32_t entry, std::uint32_t triangle);

    /**
     * @brief Rebuilds the highlight overlay: one index buffer per selected entry, sharing the leaf geometry's channels.
     *
     * @details
     * - The overlay is a `Geometry` whose position/normal channels are the LEAF'S (the mesh's own for a triangle
     *   mesh, the triangulated copy for a quad/mixed source), carrying only the selected corners and the highlight
     *   material. It sits under a `StateNode` with a dedicated layer and a polygon offset, so it draws on top and
     *   the pick query can exclude it.
     */
    void rebuildTriangleOverlays();

    /**
     * @brief Removes every overlay node this view added and forgets its leaves.
     */
    void removeTriangleOverlays();

    /**
     * @brief Answers the highlight material, creating it once.
     *
     * @return The shared highlight material; never null.
     */
    vn::intrusive_ptr<vn::graphics::Material> ensureHighlightMaterial();

    /**
     * @brief 把"这一批叶子换成了高亮材质"记下来并换上去（换选前先 `removeHighlight()`）。
     *
     * @param index 模型节点索引。
     */
    void applyHighlight(std::uint32_t index);

    /**
     * @brief 把每个叶子的原材质原样还回去并清空记录（选择本身由调用者清）。
     */
    void removeHighlight();

    /**
     * @brief 把一个场景节点自己的几何叶子收进 @p out（不进入另一模型节点的子树）。
     *
     * @details
     * - 一个节点可以画多个 entry，叶子还可能被 `StateNode` 包一层（双面材质）；"自己的叶子"停在下一个模型节点的
     *   场景节点之前 —— 那是另一个部件，不归这次选择。
     *
     * @param node 场景节点（一个模型节点的场景节点）。
     * @param out  收叶子的数组（追加）。
     */
    void collectOwnLeaves(vn::graphics::Node& node, std::vector<vn::graphics::Geometry*>& out) const;

    /**
     * @brief 给这份文档的场景装灯。
     *
     * 灯是**场景**的属性，不是渲染面的：每个视图有自己的场景（见类注释），所以每个视图必须自己带灯，否则这份
     * 文档会落进"零灯"那一档 —— 后端在没有环境光时只补一个 0.15 的常量填充，网格于是被画成一片平色，看起来
     * 就是"没有光照效果"。
     *
     * 用的是 `LightRig::studio()` 那套（一环境 + 主光 + 补光，方向**世界固定**、不跟相机走）：绕行或自转时明暗
     * 只随几何变化，同一个模型永远有同一张明暗图，"这里是不是画错了"才有可对照的答案。
     *
     * @param scene 这份视图的场景。
     */
    static void addLighting(vn::graphics::Scene& scene);

    /**
     * @brief 给没有材质的几何补一份中灰材质（显示策略，不是模型的事实）。
     *
     * 文件里没声明材质的网格（STL 就是这种）在引擎里落到"默认材质"；查看器给它一份中灰（不是纯白）—— 前向
     * 程序把材质与环境/漫反射相乘，纯白在亮背景下会让明暗看不出来。整棵子树共用**同一份**材质对象，于是后端
     * 能把它们归成一个批次。
     *
     * @param node   子树根。
     * @param shared 共用那份中灰材质。
     */
    static void applyDefaultMaterials(vn::graphics::Node& node, const vn::intrusive_ptr<vn::graphics::Material>& shared);

    /**
     * @brief 给会被拾取的大 draw 备好三角形树（加载时一次，第一次点击不用再付建树的时间）。
     *
     * @details
     * - 树是**几何自己按需派生的缓存**（`graphics-geometry.md` F33）：查看器在这里替它决定“值得建”， 判据是这条
     *   draw 的三角形数 —— 阈值是查看器的策略，树本身不知道什么叫值得（小 draw 线性扫比建树快）。
     * - 已经备过的 draw 再调一次不会重建（流的钥匙没变），所以 `buildScene()` 重试是无害的。
     * - 建不出来（空流、非三角拓扑、坐标非有限）就是没有树：拾取退回线性扫，命中结果不变。
     *
     * @param node 子树根（`sceneFromModel` 造出来的那棵）。
     */
    static void preparePickTrees(vn::graphics::Node& node);

    /// 达到这个三角形数的 draw 才为拾取建树；更小的线性扫更快（`graphics-geometry.md` 2.9）。
    static constexpr std::size_t kPickTreeTriangleCount = 512;

  private:
    ModelDocument*                 model_   = nullptr;
    vn::appfw::gui::RenderControl* control_ = nullptr;
    /// 点击工具：本视图拥有，激活期间借给视图的输入路由器（见 `buildScene()` 与析构）。
    std::unique_ptr<ModelPickTool> pick_tool_;
    /// 文档内容变更订阅：文档活得更久，但连接随本视图销毁自动断开。
    vn::Connection model_connection_;
    /// 控件那个 view（借来放场景的，不是本视图造的）：`SceneView` 归渲染面所有，见 `buildScene()`。
    vn::intrusive_ptr<vn::graphics::SceneView> view_;
    /// 右下角的帧率读数由查看器预设提供（`ViewerOptions::stats`），见 `fpsOverlay()`。
    bool fitted_ = false;
    /// 模型节点索引 → 它的场景节点（`SceneBuild::nodes` 的副本，重建时整表换掉）。
    std::vector<vn::intrusive_ptr<vn::graphics::Node>> nodes_;
    /// 几何叶子 → 它属于哪个模型节点（拾取的命中结果靠它反查到部件）。
    std::unordered_map<const vn::graphics::Geometry*, std::uint32_t> leaf_owner_;
    /// 几何叶子 → 它画的是哪个模型 entry（三角形选择的地址靠它反查）。
    std::unordered_map<const vn::graphics::Geometry*, std::uint32_t> leaf_entry_;
    /// 已建出来的模型节点的场景节点（原始指针，只在 `nodes_` 活着时有效）："自己的叶子"在那个集合处停下。
    std::unordered_set<const vn::graphics::Node*> model_nodes_;
    /// 被隐藏的模型节点：视图状态，跨重建保留（不进文档，不标脏）。
    std::unordered_set<std::uint32_t> hidden_;
    /// 当前选中的模型节点，`kNoNode` = 没选中。
    std::uint32_t selected_node_ = kNoNode;
    /// 当前选中的三角形（entry + 序号）：视图状态，内容一变就清空（序号会重排）。
    std::vector<meshstudio::kit::TriangleRef> selected_triangles_;
    /// 同一个选择的钥匙集合（`entry << 32 | triangle`），用于 O(1) 切换判断。
    std::unordered_set<std::uint64_t> selected_triangle_keys_;
    /// 高亮 overlay 的 StateNode（图层 + 深度偏移），随选择变化重建。
    std::vector<vn::intrusive_ptr<vn::graphics::Node>> overlay_nodes_;
    /// overlay 自己的几何：节点高亮/拾取表不能把它们当成部件。
    std::unordered_set<const vn::graphics::Geometry*> overlay_leaves_;
    /// 选中后换上高亮的叶子，以及每个叶子原来的材质（取消选择时原样还回去）。
    std::vector<std::pair<vn::intrusive_ptr<vn::graphics::Geometry>, vn::intrusive_ptr<vn::graphics::MaterialValues>>> highlighted_;
    /// 高亮材质（第一次选中时才造）：橙色、低高光，与中灰的模型放在一起一眼能认出"选中的是它"。
    vn::intrusive_ptr<vn::graphics::Material> highlight_;
};

inline void ModelRenderView::applyDefaultMaterials(vn::graphics::Node& node, const vn::intrusive_ptr<vn::graphics::Material>& shared)
{
    if (auto* geometry = dynamic_cast<vn::graphics::Geometry*>(&node)) {
        if (geometry->material() == nullptr) {
            geometry->setMaterial(shared);
        }
        return;
    }
    if (auto* group = dynamic_cast<vn::graphics::Group*>(&node)) {
        for (const auto& child : group->children()) {
            if (child != nullptr) {
                applyDefaultMaterials(*child, shared);
            }
        }
    }
}

inline void ModelRenderView::preparePickTrees(vn::graphics::Node& node)
{
    if (auto* geometry = dynamic_cast<vn::graphics::Geometry*>(&node)) {
        for (std::size_t draw = 0; draw < geometry->primitiveCount(); ++draw) {
            if (geometry->triangleCount(draw) >= kPickTreeTriangleCount) {
                (void)geometry->prepareBvh(draw);
            }
        }
        return;
    }
    if (auto* group = dynamic_cast<vn::graphics::Group*>(&node)) {
        for (const auto& child : group->children()) {
            if (child != nullptr) {
                preparePickTrees(*child);
            }
        }
    }
}

inline void ModelRenderView::removeHighlight()
{
    // 原来那份材质**原样还回去**（而不是重造一份一样的）：材质是内容的属性，视图只是临时换了它。
    for (auto& [geometry, original] : highlighted_) {
        if (geometry != nullptr) {
            geometry->setMaterial(std::move(original));
        }
    }
    highlighted_.clear();
}

inline void ModelRenderView::collectOwnLeaves(vn::graphics::Node& node, std::vector<vn::graphics::Geometry*>& out) const
{
    auto* group = dynamic_cast<vn::graphics::Group*>(&node);
    if (group == nullptr) {
        return;
    }
    for (const auto& child : group->children()) {
        if (child == nullptr) {
            continue;
        }
        if (auto* geometry = dynamic_cast<vn::graphics::Geometry*>(child.get())) {
            if (!overlay_leaves_.contains(geometry)) {
                out.push_back(geometry);
            }
        }
        else if (!model_nodes_.contains(child.get())) {
            // A StateNode (or any non-model wrapper) is part of THIS node; another model node's scene node is a
            // different part and stops the walk.
            collectOwnLeaves(*child, out);
        }
    }
}

inline void ModelRenderView::applyHighlight(std::uint32_t index)
{
    if (index >= nodes_.size() || nodes_[index] == nullptr) {
        return;
    }
    highlight_ = ensureHighlightMaterial();

    std::vector<vn::graphics::Geometry*> leaves;
    collectOwnLeaves(*nodes_[index], leaves);
    highlighted_.reserve(leaves.size());
    for (vn::graphics::Geometry* leaf : leaves) {
        highlighted_.emplace_back(vn::intrusive_ptr<vn::graphics::Geometry>(leaf), vn::intrusive_ptr<vn::graphics::MaterialValues>(leaf->material()));
        leaf->setMaterial(highlight_);
    }
}

inline vn::intrusive_ptr<vn::graphics::Material> ModelRenderView::ensureHighlightMaterial()
{
    if (highlight_ == nullptr) {
        highlight_ = vn::make_intrusive<vn::graphics::Material>();
        // Roughness from the shininess this highlight used to state (16), by sqrt(2 / (n + 2)).
        highlight_->setBaseColor(vn::Colorf(1.0f, 0.55f, 0.12f, 1.0f));
        highlight_->setRoughness(0.333f);
    }
    return highlight_;
}

inline void ModelRenderView::selectNode(std::uint32_t index)
{
    clearTriangleSelection(); // one "what is selected" answer: choosing a part drops a triangle selection
    if (selected_node_ == index) {
        return;
    }
    removeHighlight();
    if (index >= nodes_.size() || nodes_[index] == nullptr) {
        const bool had = selected_node_ != kNoNode;
        selected_node_ = kNoNode;
        if (had) {
            selectionChanged.trigger(*this);
        }
        return;
    }
    selected_node_ = index;
    applyHighlight(index);
    selectionChanged.trigger(*this);
}

inline void ModelRenderView::clearSelection()
{
    if (selected_node_ == kNoNode) {
        return;
    }
    removeHighlight();
    selected_node_ = kNoNode;
    selectionChanged.trigger(*this);
}

inline void ModelRenderView::setNodeVisible(std::uint32_t index, bool visible)
{
    if (index >= nodes_.size() || nodes_[index] == nullptr) {
        return;
    }
    if (visible) {
        hidden_.erase(index);
    }
    else {
        hidden_.insert(index);
    }
    nodes_[index]->setVisible(visible);
    if (control_ != nullptr) {
        control_->renderFrame();
    }
}

inline bool ModelRenderView::frameNode(std::uint32_t index)
{
    if (view_ == nullptr || index >= nodes_.size() || nodes_[index] == nullptr) {
        return false;
    }
    auto* manipulator = dynamic_cast<vn::graphics::OrbitCameraManipulator*>(view_->manipulator());
    if (manipulator == nullptr || !manipulator->fitToBox(nodes_[index]->boundingBox())) {
        return false;
    }
    if (control_ != nullptr) {
        control_->renderFrame();
    }
    return true;
}

inline void ModelRenderView::selectAt(const vn::graphics::RayIntersectionResult& hit, vn::windowing::ModifierKey modifiers)
{
    if (view_ == nullptr) {
        return;
    }

    const bool triangle_chord = vn::testFlag(modifiers, vn::windowing::ModifierKey::Control);

    if (!hit.hit || hit.geometry == nullptr) {
        clearTriangleSelection();
        clearSelection();
        control_->renderFrame();
        return;
    }

    if (triangle_chord && hit.triangleIndex != std::numeric_limits<std::size_t>::max()) {
        const auto entry = leaf_entry_.find(hit.geometry.get());
        if (entry != leaf_entry_.end()) {
            // A triangle selection and a part selection are exclusive.
            clearSelection();
            toggleTriangle(entry->second, static_cast<std::uint32_t>(hit.triangleIndex));
            control_->renderFrame();
            return;
        }
    }

    clearTriangleSelection();
    const auto owner = leaf_owner_.find(hit.geometry.get());
    if (owner == leaf_owner_.end()) {
        clearSelection();
    }
    else {
        selectNode(owner->second);
    }

    // 按需出帧的控件也要把这一笔画出来（连续出帧时多要一帧无害）。后端每帧都会重读命令里的材质：
    // 材质自己数改动（`Material::revision()`），后端只比这一个数字（见 `ContentStore::updateMaterial`），
    // 所以这里不需要任何"通知后端"的调用。
    control_->renderFrame();
}

inline void ModelRenderView::clearTriangleSelection()
{
    if (selected_triangles_.empty() && overlay_nodes_.empty()) {
        return;
    }
    removeTriangleOverlays();
    selected_triangles_.clear();
    selected_triangle_keys_.clear();
    triangleSelectionChanged.trigger(*this);
    if (control_ != nullptr) {
        control_->renderFrame();
    }
}

inline void ModelRenderView::selectTriangle(std::uint32_t entry, std::uint32_t triangle, bool additive)
{
    clearSelection(); // one selection kind at a time
    if (!additive) {
        removeTriangleOverlays();
        selected_triangles_.clear();
        selected_triangle_keys_.clear();
        selected_triangles_.push_back(meshstudio::kit::TriangleRef{ entry, triangle });
        selected_triangle_keys_.insert((static_cast<std::uint64_t>(entry) << 32u) | triangle);
    }
    else {
        const std::uint64_t key = (static_cast<std::uint64_t>(entry) << 32u) | triangle;
        if (selected_triangle_keys_.contains(key)) {
            selected_triangle_keys_.erase(key);
            selected_triangles_.erase(std::remove_if(selected_triangles_.begin(),
                                                     selected_triangles_.end(),
                                                     [entry, triangle](const meshstudio::kit::TriangleRef& ref) {
                                                         return ref.entry == entry && ref.triangle == triangle;
                                                     }),
                                      selected_triangles_.end());
        }
        else {
            selected_triangles_.push_back(meshstudio::kit::TriangleRef{ entry, triangle });
            selected_triangle_keys_.insert(key);
        }
    }
    rebuildTriangleOverlays();
    triangleSelectionChanged.trigger(*this);
    if (control_ != nullptr) {
        control_->renderFrame();
    }
}

inline void ModelRenderView::toggleTriangle(std::uint32_t entry, std::uint32_t triangle)
{
    selectTriangle(entry, triangle, true);
}

inline void ModelRenderView::removeTriangleOverlays()
{
    for (const auto& node : overlay_nodes_) {
        auto* group = node != nullptr ? dynamic_cast<vn::graphics::Group*>(node->parent()) : nullptr;
        if (group != nullptr) {
            group->removeChild(node.get());
        }
    }
    overlay_nodes_.clear();
    overlay_leaves_.clear();
}

inline void ModelRenderView::rebuildTriangleOverlays()
{
    removeTriangleOverlays();
    if (selected_triangles_.empty()) {
        return;
    }
    const vn::models::Model* model = model_ != nullptr ? model_->model() : nullptr;
    if (model == nullptr) {
        return;
    }

    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> by_entry;
    for (const meshstudio::kit::TriangleRef& ref : selected_triangles_) {
        by_entry[ref.entry].push_back(ref.triangle);
    }

    for (const auto& [leaf, entry_index] : leaf_entry_) {
        const auto selected = by_entry.find(entry_index);
        if (selected == by_entry.end() || entry_index >= model->meshes().size()) {
            continue;
        }
        const vn::models::Model::Entry& entry = model->meshes()[entry_index];
        const auto* const               mesh  = vn::obj_cast<vn::models::Mesh>(entry.mesh.get());
        if (mesh == nullptr || leaf == nullptr) {
            continue;
        }

        // The overlay reads the LEAF's channels, not the mesh's: a quad or mixed source was triangulated at the
        // graphics boundary, and the picture the user selected is the triangulated one.
        const auto* const positions = leaf->buffer(vn::graphics::attributeLocation(vn::graphics::VertexAttribute::Position));
        const auto* const normals   = leaf->buffer(vn::graphics::attributeLocation(vn::graphics::VertexAttribute::Normal));
        if (positions == nullptr || normals == nullptr || positions->values == nullptr || normals->values == nullptr) {
            continue; // the base draw itself needs both; an overlay without them would not create a pipeline
        }

        std::vector<std::uint32_t> indices;
        indices.reserve(selected->second.size() * 3u);
        for (const std::uint32_t triangle : selected->second) {
            std::array<std::uint32_t, 3> corners{};
            if (mesh->triangleCorners(triangle, corners)) {
                indices.push_back(corners[0]);
                indices.push_back(corners[1]);
                indices.push_back(corners[2]);
            }
        }
        if (indices.empty()) {
            continue;
        }

        auto overlay = vn::make_intrusive<vn::graphics::Geometry>();
        overlay->addBuffer(vn::graphics::attributeLocation(vn::graphics::VertexAttribute::Position),
                           vn::graphics::AttributeChannel::fromSlice(positions->scalarSlice(), positions->components));
        overlay->addBuffer(vn::graphics::attributeLocation(vn::graphics::VertexAttribute::Normal),
                           vn::graphics::AttributeChannel::fromSlice(normals->scalarSlice(), normals->components));

        auto index_buffer = vn::intrusive_ptr<const vn::Buffer<std::uint32_t>>(new vn::Buffer<std::uint32_t>(std::move(indices)));
        vn::graphics::Primitive primitive;
        primitive.topology = vn::graphics::Topology::Triangles;
        primitive.indices  = vn::graphics::Primitive::IndexSpan::whole(index_buffer);
        overlay->setPrimitive(0u, std::move(primitive));
        overlay->setMaterial(ensureHighlightMaterial());

        auto state = vn::make_intrusive<vn::graphics::StateNode>();
        state->setLayers(ModelPickTool::kOverlayLayer);
        vn::graphics::PolygonOffset offset;
        offset.factor = 1.0f;
        offset.units  = 1.0f;
        state->setPolygonOffset(offset);
        state->addChild(overlay);

        // Attach beside the leaf so the overlay inherits the leaf's transform AND a wrapping StateNode's state
        // (a double-sided source's cull mode); the model node is the fallback when the leaf has no group parent.
        auto* parent = dynamic_cast<vn::graphics::Group*>(leaf->parent());
        if (parent == nullptr) {
            const auto owner = leaf_owner_.find(leaf);
            if (owner == leaf_owner_.end() || owner->second >= nodes_.size() || nodes_[owner->second] == nullptr) {
                continue;
            }
            parent = dynamic_cast<vn::graphics::Group*>(nodes_[owner->second].get());
        }
        if (parent == nullptr) {
            continue;
        }
        parent->addChild(state);
        overlay_nodes_.push_back(state);
        overlay_leaves_.insert(overlay.get());
    }
}

inline void ModelRenderView::addLighting(vn::graphics::Scene& scene)
{
    if (scene.hasLights()) {
        return; // 场景是本视图自己的，但建场景会重试（控件还没布局好时）：灯只装一次。
    }

    // 一套 studio 灯（一环境 + 主光 + 补光，方向世界固定）：以前这里手写 25 行，现在是一行 —— 预设的取值与
    // 原来那三盏一致（环境 0.25、主光 1.0、补光 0.35）。**主光投影**由 `castShadow()` 显式写明：预设本身不投射
    // （阴影是一条额外的 depth pass），这个产品视图自己选它 —— 见 `LightRig` / `BuiltinPipelineDesc::shadows`。
    scene.addLighting(vn::graphics::LightRig::studio().castShadow());
}

inline void ModelRenderView::buildScene()
{
    const vn::models::Model* source = model_ != nullptr ? model_->model() : nullptr;
    if (source == nullptr) {
        return; // 空文档：让 activate() 什么都不呈现，而不是建个空场景。
    }

    // 结构就是模型自己的：`sceneFromModel` 把节点树变成场景节点（identity → Group、非 identity →
    // MatrixTransform），每个 entry 一个 `Geometry`（顶点 buffer 共享，叶子不共享 —— 场景图是严格树）。
    const vn::graphics::SceneBuild converted = vn::graphics::sceneFromModel(*source);
    if (converted.root == nullptr) {
        return;
    }

    // 场景必须挂在**控件那个 view** 上，不能自己另造一个：`SurfaceWindow` 构造时就造了它唯一的那一个
    // `SceneView`（在那儿 setEngine，后端也只绑它），挂到别的 `SceneView` 上的东西屏幕上什么都不会有
    // —— 这正是"打开模型却看不到"的成因（demo_plugin 也是这么写的：`render_control->view()->scene()`）。
    // "一份文档一份相机"仍然成立：一个文档一个视图，一个视图一个控件，一个控件一个面、一个 view。
    auto* control_view = control_ != nullptr ? control_->view() : nullptr;
    if (control_view == nullptr) {
        return;
    }
    view_ = vn::intrusive_ptr<vn::graphics::SceneView>(control_view);

    // 导航方式不是本视图的状态：操纵器自己跟着 `CameraManipulator::preferredMode()` 生、跟着它变
    // （`graphics-navigation.md` 2.13），所以这里不写也不读。

    // 点击工具：导航一字不改（没人认领的按下照旧交给默认轨道操纵器），点击交给本视图。视口尺寸、相机、场景与"用户看到的
    // 那一帧"都由视图回答（`ToolContext`），所以这里没有第二份视口状态。同一个工具重复激活是空操作（内容重建时照调）。
    view_->activateTool(pick_tool_.get());

    // 文件里没声明材质的网格（STL 就是这种）补一份中灰：整棵子树共用**同一份**材质对象，后端能把它们
    // 归成一个批次；没有这一步，它们会落到引擎默认材质上（查看器不该让同一个模型有两种外观）。
    auto grey = vn::make_intrusive<vn::graphics::Material>();
    // Roughness from the shininess this fallback used to state (48), by sqrt(2 / (n + 2)).
    grey->setBaseColor(vn::Colorf(0.72f, 0.74f, 0.78f, 1.0f));
    grey->setRoughness(0.2f);
    applyDefaultMaterials(*converted.root, grey);

    // 拾取用的树在建场景时一次备好，而不是等第一次点击：SAH 建树在大网格上是可感知的一次卡顿，
    // 而“值不值得”是查看器的策略（见 preparePickTrees）。
    preparePickTrees(*converted.root);

    // 模型节点表：面板与选择说的是模型索引，这里把"索引 → 场景节点"和"几何叶子 → 索引"两面都记下来。
    // `SceneBuild::nodes` 是同一种表的答案（一个模型节点一个场景节点，被引用两次时取第一份）。
    nodes_.assign(converted.nodes.begin(), converted.nodes.end());
    model_nodes_.clear();
    leaf_owner_.clear();
    leaf_entry_.clear();
    for (const auto& node : nodes_) {
        if (node != nullptr) {
            model_nodes_.insert(node.get());
        }
    }
    {
        // `SceneBuild::leaf_entries` writes one row per leaf in creation order, and a DFS over the built tree
        // visits the leaves in that same order (a node's entries before its children). The row carries the
        // model address the pick needs: which node, and which mesh entry behind it.
        std::vector<const vn::graphics::Geometry*> leaves;
        const auto collect = [&](auto&& self, const vn::graphics::Node& node, std::vector<const vn::graphics::Geometry*>& out) -> void {
            if (const auto* geometry = dynamic_cast<const vn::graphics::Geometry*>(&node)) {
                out.push_back(geometry);
                return;
            }
            if (const auto* group = dynamic_cast<const vn::graphics::Group*>(&node)) {
                for (const auto& child : group->children()) {
                    if (child != nullptr) {
                        self(self, *child, out);
                    }
                }
            }
        };
        collect(collect, *converted.root, leaves);
        const std::size_t rows = std::min(leaves.size(), converted.leaf_entries.size());
        for (std::size_t row = 0; row < rows; ++row) {
            leaf_owner_.emplace(leaves[row], converted.leaf_entries[row].node);
            leaf_entry_.emplace(leaves[row], converted.leaf_entries[row].entry);
        }
    }

    auto root = converted.root;

    // 视图的引擎是面自己设好的（SurfaceWindow 那一段），这里只把内容放进去：内容场景、相机、轨道操纵器都是
    // 这一份文档自己的。
    auto scene = view_->scene();
    scene->setName(model_ != nullptr ? model_->title() : vn::String());
    scene->setRoot(root);
    addLighting(*scene);

    // 跨重建保留的视图状态：被隐藏的部件，以及按索引存着的选择。部件消失了就清选择并说出来 ——
    // 选择存索引而不是场景指针，为的就是这一步（旧指针在重建后指向已释放的节点）。
    for (const std::uint32_t index : hidden_) {
        if (index < nodes_.size() && nodes_[index] != nullptr) {
            nodes_[index]->setVisible(false);
        }
    }
    if (selected_node_ != kNoNode) {
        if (selected_node_ >= nodes_.size() || nodes_[selected_node_] == nullptr) {
            selected_node_ = kNoNode;
            selectionChanged.trigger(*this);
        }
        else {
            applyHighlight(selected_node_);
        }
    }
    // 帧率读数：让控件的 RECIPE 声明这个 HUD 档（"存在"是 recipe 字段，只读-改-写这一个字段；`setRecipe()` 对同一份
    // recipe 是空操作，所以"每次换模型都调一次"不再重建 —— 以前的无条件 setViewerOptions 每次都建链）。
    // 显示与隐藏是 style 的零重建开关（`ViewStyle::show_stats`，`System` 菜单里的"帧率"项就是它）。
    vn::appfw::gui::PipelineRecipe recipe = control_->viewerOptions().recipe;
    recipe.stats_overlay                  = true;
    control_->setRecipe(recipe);
}

inline void ModelRenderView::onModelChanged()
{
    // 内容要换了：正在跑的那次手势所指向的几何马上就不在了，先按 ContentChanged 取消（不提交任何东西，`C11`/`N1`）。
    if (view_ != nullptr) {
        view_->cancelGesture(vn::graphics::Tool::CancelReason::ContentChanged);
    }
    // 旧场景的节点马上要被释放：先把换上去的高亮材质还回去。选择本身**保留**（它存的是模型索引，不是指针），
    // 由 buildScene() 重新装上 —— 部件真的没了时，那一步会把它清掉并触发 selectionChanged。
    removeHighlight();
    // A triangle ordinal is a fact of the old revision: the edit renumbered the triangles, so the selection and
    // its overlay belong to the scene that is about to be released.
    clearTriangleSelection();
    if (view_ == nullptr) {
        return; // 还没上屏；activate() 会用新模型建场景。
    }
    if (auto scene = view_->scene()) {
        scene->setRoot(vn::intrusive_ptr<vn::graphics::Node>{});
    }
    nodes_.clear();
    leaf_owner_.clear();
    leaf_entry_.clear();
    model_nodes_.clear();
    buildScene();
    control_->renderFrame();
}

inline void ModelRenderView::activate()
{
    if (view_ == nullptr) {
        buildScene();
    }
    if (view_ == nullptr) {
        return; // 空文档：没有可呈现的东西，控件保持它自己的空白。
    }

    // 宿主给时机、控件维护会话：第一次真的被显示（布局过）时才建立；没建立成功下次 activate() 再试
    // （控件自己的规则：没拿到可用原生窗口时返回 false，不猜延时）。
    control_->init();
    if (!fitted_) {
        // 只在第一次对准内容：之后再切回来要保住使用者调好的视角（视图是实例的，就该是这个意思）。
        control_->fitToScreen();
        fitted_ = true;
    }

    // 载入完成 = 内容已经画出来了：这一帧真的画（上传就发生在这一帧里），后端在这一帧的尾部等完 fence 之后
    // 就把这一批的中转暂存还掉 —— 不需要宿主做任何事（见 `graphics-content-lifecycle.md` F16/F18）。所以不能用 `requestFrame()` 之外
    // 的猜测：`renderFrame()` 在这一调用内部就把帧画完，返回时正好是帧边界，下一帧来时那块暂存自然回落。
    control_->renderFrame();

    // 发布"当前 3D 视图"：现在由窗口**派生**回答（当前文档视图 → 活动窗格），视图不再往窗口里写任何东西 ——
    // 单槽发布会让两个可见区域互相覆盖（见 ADR-2026-10-24-command-target.md）。
}

inline void ModelRenderView::deactivate()
{
    // 切换文档就是这块面的一次焦点丢失：手势按 FocusLost 结束，否则松手落到另一页上，旧视图的手势永远悬着。
    // 场景、相机、选择、显隐都留着（见上面的注释）。
    if (view_ != nullptr) {
        view_->cancelGesture(vn::graphics::Tool::CancelReason::FocusLost);
    }
}

/**
 * @brief 视图工厂：登记给 `"model"` 类型。
 *
 * 按 `dynamic_cast` 取回具体类型：宿主按 `typeId()` 查表，所以拿到这里的文档**应该**是 `ModelDocument`；
 * 取不回来就返回空（宿主显示"视图工厂拒绝了这份文档"）。
 *
 * 每次调用给的是**新实例**（带着它自己的渲染面）—— 一个文档一个视图，没有共用控件这回事。
 *
 * @param document 要呈现的文档。
 * @return 新的视图（调用方通过返回的指针持有它），或空指针。
 */
inline std::unique_ptr<vn::appfw::gui::DocumentView> createRenderView(vn::appfw::Document& document)
{
    auto* model = dynamic_cast<ModelDocument*>(&document);
    if (model == nullptr) {
        return nullptr;
    }
    return std::make_unique<ModelRenderView>(*model);
}

} // namespace meshstudio
