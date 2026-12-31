# 渲染视图模块说明：`Viewer` / 引擎 / 视图 / 区

> 模块说明：**架构图 · 类关系图 · 简单 demo**，外加"要多幅画面怎么办"与常见问题。
> 逐个入口的参考手册在同目录的 [`graphics.md`](graphics.md) §3.10 / §3.11 / §4.2；设计依据（为什么这样切、否决过什么）在
> `.ai/design/graphics-architecture.md` §2/§3/§6/§8；落地记录与判据在 `.ai/memory/graphics.md` /
> `.ai/memory/appfw.md` 顶部的 S8 / S9 / S10a 条与"多格下线"那条。

## 1. 这个模块管什么

一块**窗口渲染区**：窗口 → 目标（交换链）→ 区 → 引擎 → **一个视图**。`Viewer` 是"这块区画成什么样"的**请求半边**：
一条请求（`ViewerOptions`）= 一条链，建好、采纳、声明（区上），全部落在同一个设备上。

| 角色 | 代码位置 | 回答的问题 | 拥有的东西 |
| --- | --- | --- | --- |
| `RenderControl` | [RenderControl.hpp](../../src/fw/appfw/sdk/vine/appfw/gui/RenderControl.hpp) | "一块窗口渲染区"（宿主把它交给 Qt 布局） | 原生窗口（`SurfaceWindow`）——引擎/区/视图/`Viewer` 都在它里面 |
| `SurfaceWindow` | [SurfaceWindow.hpp](../../src/fw/appfw/src/gui/SurfaceWindow.hpp) | 原生面 + attach + 尺寸/DPR + 输入 | 引擎、区、视图、`Viewer` |
| `Viewer` | [Viewer.hpp](../../src/fw/appfw/sdk/vine/appfw/gui/Viewer.hpp) | "这块区怎么画"（appfw 层的请求与建链） | 一条请求（[ViewerOptions.hpp](../../src/fw/appfw/sdk/vine/appfw/gui/ViewerOptions.hpp)） |
| `SceneView` | [SceneView.hpp](../../src/viz/graphics/sdk/vine/graphics/SceneView.hpp) | "一台相机看什么" | 相机、内容场景、操纵器、采纳的那条链 |
| `RenderEngine` | [RenderEngine.hpp](../../src/viz/graphics/sdk/vine/graphics/RenderEngine.hpp) | "这一帧画什么、按什么顺序" | pass 注册表、帧上下文 |
| `RenderArea` | [RenderArea.hpp](../../src/viz/graphics/sdk/vine/graphics/RenderArea.hpp) | "**哪条 pass 画这块窗口**、多大" | 呈现（一条）、尺寸与比例、目标（借用） |
| `PassChain` | [PassChain.hpp](../../src/viz/graphics/sdk/vine/graphics/PassChain.hpp) | "一个视图怎么画"（一条链的配方与运行期开关） | 一条链的 pass、档、离屏目标 |

**一块区只画一幅画**（多格已下线）。这不是省事：一帧里**可以**有多条 pass 画同一个窗口（叠层就是这么画的：窗口这一帧
的第一条 pass 无条件清两个附件，后面的 pass 声明不清屏就保留前面的画面），但"这幅画是哪一条"只有一个答案——谁吃输入
（`routedView()`）、谁拥有尺寸、`presentingPass()` 报谁。以前"谁呈现"靠**静默**推断（第二个共用相机的视图被默默吞掉），
现在它是宿主的一句话。需要两幅画面时，正确做法是**你自己说清接线**（见 §6）。

## 2. 架构图

```mermaid
graph TB
    subgraph app["宿主应用"]
        HOST["窗口 / 文档 / 命令 / 输入"]
    end

    subgraph fw["appfw —— 控件层"]
        RC["RenderControl<br/>一块窗口渲染区"]
        SW["SurfaceWindow<br/>原生面 / attach / 尺寸 DPR / 输入 / 状态机"]
        VW["Viewer<br/>这块区的请求与建链"]
    end

    subgraph gfx["graphics SDK —— 图形层"]
        ENG["RenderEngine<br/>一帧：画什么、按什么顺序"]
        VIEW["SceneView<br/>相机 / 内容 / 采纳的链"]
        AREA["RenderArea 区<br/>哪条 pass 画这块窗口 / 尺寸"]
        PIPE["PassChain<br/>一条链的配方与开关"]
    end

    subgraph contract["后端契约（SDK 的设备面）"]
        DEV["RenderDevice<br/>能力 / 资源 / 目标工厂"]
        EXE["RenderFrameExecutor<br/>executeFrame(frame, present_to)"]
        TGT["WindowPresentTarget<br/>句柄 / 尺寸跟随 / present"]
    end

    subgraph plugin["后端插件"]
        VK["gfx_backend_vk<br/>Vulkan：设备 / 帧驱动 / 提交"]
    end

    HOST --> RC
    RC --> SW
    RC --> VW
    SW --> ENG
    VW --> VIEW
    VIEW --> PIPE
    VW --> AREA
    ENG --> AREA
    ENG --> DEV
    DEV --> EXE
    DEV -.->|实现：一个对象同时是设备 + 执行器 + 目标| VK
    AREA --> TGT
    TGT -.->|present 一帧| HOST
```

分层读法（自上而下，每层只依赖下一层的契约）：

- **appfw**：把"窗口"这一件平台的事收进 `RenderControl` / `SurfaceWindow`（attach、尺寸、输入、失败状态机），把"这块区怎么画"收进 `Viewer`。
- **graphics SDK**：帧的单位是引擎（`RenderEngine`）；视图只采纳链（`SceneView` + `PassChain`）；"谁画这块窗口"是区自己的呈现（`RenderArea`）。
- **后端契约**：设备（`RenderDevice`）造目标（`WindowPresentTarget`，即 `PresentTarget` 的窗口实现）、跑帧（`RenderFrameExecutor`）；三者今天由插件的一个对象同时实现（`RenderBackend` 是那个聚合）。**帧只认 `PresentTarget`**（`resize` + `present`）：窗口那两条动词（`setWindowHandle` / `nativeHandle`）只属于拥有窗口的宿主。
- **插件**：Vulkan 的会话、录制与提交，宿主不直接碰。

## 3. 类关系图

```mermaid
classDiagram
    direction LR

    class RenderControl {
        +engine() RenderEngine*
        +view() SceneView*
        +viewer() Viewer*
        +surface() RenderArea*
        +init() bool
        +renderFrame()
        +viewerOptions() ViewerOptions
        +setRecipe(recipe) bool
        +setStyle(style) bool
        +setShadingMode(mode) bool
    }
    class SurfaceWindow {
        +engine() RenderEngine*
        +view() SceneView*
        +surface() RenderArea*
        +viewer() Viewer*
        +init() bool
        +renderFrame()
        +state() SurfaceState
    }
    class Viewer {
        +view() SceneView*
        +viewerOptions() ViewerOptions
        +setRecipe(recipe) bool
        +setStyle(style) bool
        +setShadingMode(mode) bool
        +release(view) bool
        +isActive() bool
        +takeArea()
    }
    class SceneView {
        +setEngine(engine)
        +setScene(scene)
        +setChain(chain)
        +resize(w, h, dpr)
    }
    class RenderEngine {
        +setDevice(device)
        +applyPlan(plan)
        +frame(dt)
    }
    class RenderArea {
        +present(view) PresentationOutcome
        +present(pass) PresentationOutcome
        +dismiss(view) bool
        +presentingPass() RenderPass*
        +presentedView() SceneView*
        +resize(w, h, dpr)
        +bindTarget(target)
    }
    class PassChain {
        +presentingPass() RenderPass*
        +picturePass() RenderPass*
        +setShadingMode(mode)
        +setPassEnabled(role, on)
        +rebindContent(old, new)
    }
    class WindowPresentTarget {
        +setWindowHandle(NativeWindowHandle)
        +nativeHandle() NativeWindowHandle
    }
    class PresentTarget {
        +resize(w, h)
        +present()
    }
    class RenderDevice

    RenderControl *-- SurfaceWindow : 拥有
    SurfaceWindow *-- RenderEngine : 拥有
    SurfaceWindow *-- SceneView : 拥有
    SurfaceWindow *-- RenderArea : 拥有
    SurfaceWindow *-- Viewer : 拥有
    Viewer o-- "0..1" SceneView : 一条请求，一个视图
    RenderArea o-- "0..1" SceneView : 呈现（声明关系）
    RenderArea o-- "0..1" RenderPass : 呈现（宿主自建的 pass）
    SceneView "N" --> "1" RenderEngine : 借用
    SceneView "N" --> "0..1" PassChain : 采纳
    RenderEngine "1" --> "1" RenderArea : 驱动
    RenderEngine "N" --> "1" RenderDevice : 设置（共享引用）
    RenderArea "1" --> "0..1" WindowPresentTarget : 借用（设备造）
    RenderDevice ..> WindowPresentTarget : 造
    WindowPresentTarget --|> PresentTarget : 窗口那一面（帧只认基类）
```

关系上的四条要点：

1. **拥有 vs 借用**：`RenderControl`/`SurfaceWindow` 拥有引擎、区、视图与 `Viewer`；视图是**借**引擎的（`SceneView::setEngine`）；**区是引擎自己的**（`RenderEngine::createArea()` 造出来并由引擎持有，宿主拿的只是一个句柄）。
2. **`Viewer` 不拥有"呈现"**：`isActive()` / `view()` 读的是区（`presentedView()`），`Viewer` 只存那条请求与为建链持有的视图引用。
3. **一个视图同时只呈现在一块区上**：呈现在别处的视图会被区**拒绝 + 报一次**（它从"自己呈现的那块区"读尺寸，两处就说不清画哪）。
4. **目标由设备造、区借用**：`RenderDevice::createSurfaceTarget(...)` 交出的目标归设备；`RenderArea::bindTarget(target)` 只是借来用（重建窗口是**在旧目标上重公告**，不是第二把目标）。

## 4. 简单使用 demo：一块窗口，一幅画面

```cpp
#include <QApplication>
#include <QVBoxLayout>
#include <QWidget>

#include <vine/appfw/gui/RenderControl.hpp>   // 一块窗口渲染区
#include <vine/appfw/gui/Viewer.hpp>          // 这条请求与建链
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/SceneView.hpp>
#include <vine/Ptr.hpp>

int main(int argc, char** argv)
{
    QApplication app(argc, argv);

    QWidget window;
    auto*   layout = new QVBoxLayout(&window);

    // ① 一块窗口渲染区：构造只组装（引擎 / 区 / 视图 / Viewer 都在里面，还没有会话）
    auto* control = new vn::appfw::gui::RenderControl();
    layout->addWidget(control->impl<QWidget>());

    // ② 配置（放在 new 之后的同步代码里，赶在 attach 之前）：设备不装就用应用点名的那个后端（`vntest` 是 "vk"，见
    //    RenderControl::setDefaultBackendName；VN_RENDER_BACKEND 覆盖）。应用没点名时只有在**唯一注册**时才自动用上，
    //    多个已注册则 attach 报出名字清单——控件不按名字序替你挑。
    auto scene = vn::make_shared<vn::graphics::Scene>();
    control->view()->setScene(scene);          // 内容（相机是视图自带的）

    // ③ 一条 recipe = 一条链：建好、采纳、在区上声明（默认路径本来就有它，这一步只是改要求）
    vn::appfw::gui::PipelineRecipe recipe;     // 链 / 阴影 / 样本数 / HUD 是否存在 / 离屏尺寸 / 内容分层
    recipe.shadows       = true;               // 默认就是它
    recipe.gizmo_overlay = true;               // 左下角坐标轴
    // recipe.layer_mask = 1u << 1;            // 这块区只画 layer 1 的内容（见 §6 的分层一条）
    control->setRecipe(recipe);                // 结构性改动 = 一次重建

    // ③' 样式是另一件事：档 + 背面剔除 + 背景色 + 每个已声明 overlay 显不显示，只改不同的字段、一次提交（一个 plan），永不重建
    vn::appfw::gui::ViewStyle style;
    style.mode            = vn::graphics::ShadingMode::Lit;
    style.cull_backfaces  = false;             // 视图的背面剔除开关：false 保持内容自己的 cull 状态（默认）
    style.background      = vn::Color(245, 245, 245).toLinear(); // 画面清屏色（线性光）；默认是模块灰 #333333
    style.show_stats      = false;             // 有读数档但不显示
    control->setStyle(style);
    // 注：不显式设 background 时，RenderControl 会把 QPalette::Window 色写进来，并跟随
    // GuiApplication::theme_changed 更新（浅色/深色主题切换时画面背景一起变）。

    // ④ 显示：第一拍兜底自动 attach（"配置窗口"：构造之后的同步代码都赶得上）
    window.show();
    return app.exec();
}
```

跑起来之后能直接用的：`control->renderFrame()`（按需出帧）、`control->setContinuousRendering(true)`（连续帧）、
`control->setShadingMode(...)`（换档：链表达得了就零重建）、`control->fitToScreen()`。

## 5. `setRecipe(recipe)`：三步，以及"这个 View 的 surface 是什么"

`Viewer::setRecipe` 把一条请求需要的顺序**一次做完**：

1. **校验**：当前 style 的档必须能被这份 recipe 描述的画面表达（`style.mode != Lit => recipe.path == Forward`；
   问法是建链器那边的 `BuiltinPipeline::canExpress(desc, mode)`，与活链上的 `PassChain::canExpress(mode)` 是同一条规则），
   不满足就**拒绝**，什么都不换；
2. **建链**：`BuiltinPipeline::build(engine, desc, view)` 按 recipe 建（相机与内容取自这个视图，HUD 的像素比取自区），
   并以**这个视图**为注册 scope：重建时同名的行原地更新，recipe 不再声明的行被移除（`PlanScope::Replace`）；
3. **采纳 + 声明 + 重放样式**：`view->setChain(...)`、`surface->present(view)`，然后在新链上重放整份 `ViewStyle`。

**这个 View 的 surface 就是它声明的那块区**（对控件来说 = `control->surface()`），绑定发生在第 3 步里。所以：

- "View 的 surface"不是构造参数，而是**声明关系**：谁声明了它，谁就是它现在的 surface（`presentedView()` 是读法）。
- 同一时刻一个视图最多呈现在一块区上：已经呈现在别处的视图会被区**拒绝 + 报一次**。
- 前提：视图必须已绑定**这个引擎**（`view->setEngine(control->engine())`）。
- `present(view/pass)` 返回 `PresentationOutcome`：`Declared` 是这次新声明，`AlreadyPresented` 是同一幅画已经呈现
  （不是失败；`declared()` / `alreadyPresented()` / `refused()` 可直接读），`Refused` 的 `refusal` 说明调用方要改什么
  （`ForeignView` / `NoChain` / `NoPresentingPass` / `UnregisteredPass` / `AnotherPresentation` 等）。
- 建链失败不会留下半个状态：请求、链与 style 都停在调用前（`Viewer` 只在成功后改记住的 recipe）。
- `setStyle` 是另一条路：它只改**跟当前不同**的那些字段（picture pass 的档、画几何的那条 pass 的背面剔除覆写
  `state.cullMode`：`cull_backfaces` 开时为 `CullMode::Back`、关时**复位**（不是写 `None`，内容自己的 cull 状态照旧生效）、
  `background`（picture pass 的附件 0 清屏色，延迟合成画面落在 `deferred_lighting` 而不是 `present` 拷贝上）、
  各已声明叶子 pass 的 `enabled`），并把它们作为**一次提交**交出去（`PassChain::restyle`），不建链；它可以被拒绝
  （链表达不了这个档，或声明落在一帧中间），拒绝时一个字段都没改。`setShadingMode(mode)` 就是"只换档"的那一次，不动 cull 状态与背景色。
  背面剔除落在**画几何的 pass** 上：前向画面就是 picture pass，延迟画面则是 G-buffer（全屏 pass 不承载 cull 覆写），
  深度 / 阴影 pass 与背景保持内容自己的 cull 状态；UI 按钮 `toggle_backface_culling` 就是设这个样式字段。
- 解除：`viewer->release(view)` —— 区里撤掉声明、`view.setSurface(nullptr)`，视图回到独立形态；链仍**采纳**在视图上（采纳是单向的），宿主换画法用 `setChain`。

```cpp
// 区这一侧的读法（控件把区交出来：control->surface()）
vn::rptr<vn::graphics::SceneView> who = control->surface()->presentedView();   // 谁在画这块窗口（宿主自建 pass 时为 null）
vn::rptr<vn::graphics::RenderPass> which = control->surface()->presentingPass();  // 哪条 pass 在画
```

## 6. 要多幅画面（分屏 / PiP / 叠加）怎么办

**自己说清接线**，SDK 不替你猜：

- **一条 pass 只画一部分内容**：内容分层（`Node::setLayers`）＋ pass 声明的掩码（`PassDesc::layer_mask`，或用配方
  `BuiltinPipelineDesc::layer_mask` / `ViewerOptions::layer_mask` 一次给整条链）。一条命令是否被收集 = `isVisible()`
  且它的层与掩码按位与非 0；没声明层的节点在 `kDefaultLayer`，掩码默认 `kAllLayers`（⇒ 不说就一切照旧）。例：
  阴影 caster 标 `caster->setLayers(1u << 1)`，阴影 pass 掩码 `1u << 1`，其余内容一个字都不用改。细节见
  `docs/guides/graphics.md` §3.14。
- **PiP / 画中画**：给那条 pass 一个子矩形（`desc.viewport = Viewport{...}`，设备像素）、并让它的输入是另一张**离屏目标**
  （`RenderTarget`，作为 pass 的输入声明）。`VN_VSG_*` 那几个 demo 开关走的就是这条路。
- **两块并排**：两支 pass，各自一个子矩形、各自读自己的离屏目标；**只有第一条 pass 清屏**（其余 `clear_enabled = false`）
  —— 清屏是整张附件的 load op，不是只擦这条 pass 的视口，所以第二条再清会把第一条画的整幅擦掉。位置与尺寸由你的布局算
  （`resize` 的一次公告 + 你的矩形）。
- **叠加 HUD**：在默认画面那条 pass 之后加一条不做深度、不清屏的 pass（`PassStage::Overlay` 就是给它的档位）。
- **要第二个"相机 + 内容"**：那就是第二个视图，得配第二个窗口（第二个 `RenderControl`）——一个区只画一幅画。

## 7. 多窗口

**一个 `RenderControl` = 一块窗口渲染区 = 一个引擎 = 一个区 = 一个 `Viewer` = 一把目标。**
所以多窗口就是**多个控件**（多文档窗口走的就是这条路）：

```cpp
// 第二个窗口：自己的一整套（引擎 / 区 / 目标 / Viewer）
auto* second = new vn::appfw::gui::RenderControl();
second->view()->setScene(control->view()->scene());   // 内容可以共享：同一个 Scene 交给两条链
```

- **能不能用一个 `Viewer` 管两块窗口？不能，且刻意如此**：`Viewer` 构造时就绑死一个引擎 + 一块区，`view()` / `isActive()` 都是**按区**的读。
- **同一份内容进两个窗口**：内容场景（`Scene`，以及它下面那些后端无关的 Node）**可以共享** —— 把它交给两个窗口各自的链即可；**相机是每个视图自带的**，要两个窗口看同一个角度，就在应用层同步两台相机的状态。
- **代价（今天）**：GPU 副本与编译按**后端设备**算 —— 两个窗口 = 两份显存、两遍编译。
- **没有设备数量上限**：每个窗口仍是自己的一份设备（见上一条的代价），但旧的“至多 4 个同时设备”天花板随
  参考后端一起退役（2026-11-23，[ADR-2026-11-23](../../.ai/decisions/ADR-2026-11-23-retiring-the-reference-backend.md)）。
- **设备共享（以后）**：`Device : Engine = 1 : N` 落地（S10b：插件的会话提升成设备）后，两个窗口可以共享一个设备（一份显存、一次编译），但仍然是**两个区、两个引擎、两个 `Viewer`** —— `Viewer : 区 = 1 : 1` 不动。
- **一帧跨多窗口**（同一场画面铺满两块屏）= S11，登记不做。

## 8. 常见问题

| 问题 | 答案 |
| --- | --- |
| 一个 `SceneView` 几个引擎？ | 至多一个（`setEngine` 借来的，N 个视图可以共享一个引擎）。 |
| 一个 `Viewer` 几个引擎？ | 恰好一个（构造时绑定）；它管的就是"这块区的那条请求"。 |
| 一个窗口几幅画面？ | **一幅**（一块区一条呈现）。第二幅要么自己接管（先把 `viewer()->release(view)`），要么另开一个窗口。 |
| 一个窗口几个区/目标？ | 一个区、一把目标（一块窗口一条在场上交换链）。 |
| 多个窗口几个引擎/设备？ | 今天：每窗口一个引擎、一个设备；S10b 后：引擎仍是每窗口一个，**设备可由多窗口共享**。 |
| 一个视图能同时画在两块窗口里吗？ | 不能（它从自己呈现的那块区读尺寸）。要两处都画就两个视图、共享内容 Scene。 |
| 相机 / 内容能共享吗？ | 内容（`Scene`）可以（`setScene`）；相机不共享，是每个视图自带的。 |
| 宿主自建了主 pass，默认画面去哪了？ | 让位：`viewer->isActive() == false`，`takeArea()` 什么都不建；已经上线的要先 `viewer->release(view)` 再声明（一块区一次只画一幅画，第二条呈现会被拒并说出来）。 |
| 怎么知道"谁在画这块窗口"？ | `surface->presentingPass()`（哪条 pass）与 `surface->presentedView()`（哪个视图，宿主自建 pass 时为 null）。 |
| 点击选中 / 高亮怎么接？ | 输入只到**操纵器**（`SceneView::setManipulator`）：换一个操纵器，把点击变成 `Camera::screenToWorldRay` + `RayIntersection::intersectScene` 的拾取。**选中态与高亮是业务**（框架里没有这个概念），参考实现见 `meshstudio`；用法与坑见 `graphics.md` §3.16。 |
