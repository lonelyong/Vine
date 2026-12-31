# Vine graphics 模块：架构与使用

> **状态**：现行 ｜ **最后核对**：2026-11-23

graphics 模块是 Vine 的**场景图 + 渲染资源 + 渲染引擎**。它自己**不碰 GPU**：它驱动一个
`RenderBackend`，具体后端是插件。当前实现是 `gfx_backend_vk`（名字 `"vk"`，直连 Vulkan，
宿主默认跑的就是它）——见 [`graphics-backends.md`](graphics-backends.md)。
参考后端（`vsg`）已于 2026-11-23 退役，历史记录在 `.ai/design/vsg-backend.md`，最后一个能构建的树是
tag `retained/vsg-final`。

- 公开头：`src/viz/graphics/sdk/vine/graphics/`（target `vn::Graphics`）
- 实现：`src/viz/graphics/src/`
- 后端插件与它自己的说明：`src/plugins/gfx_backend_vk/`

本文写的是**今天的实际行为**；凡属占位（还没实现）的地方都已明确标注。

## 1. 分层

```mermaid
graph TB
    Host["宿主 / 应用<br/>（src/apps/vntest/gui/src/main.cpp、app_shell 插件）"]
    UI["应用框架<br/>（appfw RenderControl、graphics SceneView）"]
    Engine["RenderEngine<br/>pass · target · 接线校验 · 诊断"]
    Scene["场景模型<br/>Node / Group / MatrixTransform / PositionAttitudeTransform / AutoTransform / StateNode / Geometry"]
    Builder["BuiltinPipeline::build<br/>配方：forward · deferred · 离屏+PiP"]
    BackendIface["RenderBackend（聚合：设备 + 执行器，产出 WindowPresentTarget）"]
    Plugin["后端插件（按名创建）<br/>gfx_backend_vk：Device · FrameDriver"]
    VKAPI["Vulkan"]

    Host --> UI --> Engine
    Host --> Scene
    Host --> Builder --> Engine
    Engine --> Scene
    Engine --> BackendIface
    BackendIface -. 按名字创建 .-> Registry["RenderBackendRegistry"]
    Plugin --> BackendIface
    Plugin --> VKAPI
```

`RenderEngine` 从不直接调用 Vulkan：它把这一帧**编译成一个值**（每条 pass 的目标、状态、绘制与解析好的接线），
再把**整个值一次**交给后端（`RenderFrameExecutor::executeFrame`）。
后端**按名字**创建，因此宿主对后端及其第三方库没有编译期依赖：

```cpp
auto backend = vn::graphics::RenderBackendRegistry::instance().create(u8"vk");  // 需插件已加载
engine->setDevice(backend);
```

## 2. 场景模型

### 2.1 节点

| 类 | 职责 | 要点 |
| --- | --- | --- |
| `Node` | 所有节点共有的身份：`name()`、`isVisible()`、`opacity()`、`parent()` | `boundingBox()`（世界空间）、`worldMatrix()`、`localTransformMatrix()`（非变换节点恒为单位阵） |
| `Group` | 聚合子节点 | `addChild()` / `removeChild()` 会维护 parent 链 |
| `MatrixTransform` | `Group` + **矩阵形式**的变换节点（`matrix()` / `setMatrix()`） | 嵌套变换沿 root→leaf 相乘 |
| `PositionAttitudeTransform` | `Group` + **TRS 形式**的变换节点（`position()` / `attitude()` / `scale()` / `pivot()`） | 矩阵按 `T * R * S * T(-pivot)` 自动合成；`setTransform()` 直接吃 `Isometry3d` |
| `AutoTransform` | `Group` + **面向屏幕/相机**的 billboard（OSG 同名） | `RotateToScreen` / `RotateToCamera` / `RotateToAxis`；`setAutoScaleToScreen` 保持恒定像素大小 |
| `StateNode` | 给子树施加渲染状态，并可覆盖 material / program | 越深的节点优先；**拓扑不在状态里**（它随 `Primitive` 走） |
| `Geometry` | 叶子：**借用**的属性缓冲 + 图元列表（每条图元是一次 draw） | `setPositions/setNormals/setTexcoords2`、`addBuffer` 加自定义通道、`addPrimitive` / `setPrimitive`（形状 setter 自己推进 `revision()`；`setRevision()` / `bumpRevision()` 只用于外部报告）；索引片段、实例流都写在 **Primitive** 上；`setMaterial()` / `setProgram()` 是这份资产的**几何级默认**，图元自己的值优先 |
| `Scene` | 根 + 灯光 + 每帧命令收集 | `setRoot()`、`addLight()`、`collectDrawItems(camera)`（**共享不可变表**：一次遍历，多个 pass 共用；要改写就自己 `*list` 复制一份） |

### 2.2 属性沿树折叠的规则

一次烘焙（`DrawListBake` 的 `buildRows`：发布时把场景图压平成行）把属性沿路径折叠，帧里每个视图再跑一次
`selectSnapshot` 取自己的 `DrawItem` 列表；`Scene::collectDrawItems` 是不经发布、直接问内容的查询。
规则**故意各不相同**：

| 属性 | 规则 |
| --- | --- |
| 变换 | **相乘**；折好的结果烘焙进 `DrawItem::model_matrix` |
| `opacity` | **相乘**：scene × 各层祖先 × 自身。每个 setter 都夹取到 `[0, 1]`（`Node::setOpacity` / `Scene::setOpacity`），所以乘积不会越界也不会因两个负值相乘翻回正值；**折出 0 的子树不产生命令、也不被拾取**。它是透明度的**幅度**：材质的 alpha 模式决定它怎么用（Opaque 只用它、Mask 把它当阈值、Blend 乘上材质与贴图的 alpha 当输出 alpha），排序与混合开关读**同一个**分类（`DrawItem::isTransparent`） |
| 渲染状态（blend / depth / cull / polygon） | **最深者覆盖**（折叠进 `DrawItem::authored_state`，**每项 optional**：没有 StateNode 说过某一项，那它在这里就是"没人说"，而不是"设成了默认值"） |
| 拓扑 | **不是状态**：每条 `Primitive` 自己说（数据事实，见 §3.21）；`RenderPass` 的 `topology` 可以把整片当点/线看，覆盖值由 `resolveRenderState` 报 `Pass` |
| material / program | **图元**自己的优先 → `Geometry` 的几何级默认 → 最近的祖先 `StateNode` |
| `isVisible` | **硬门**：不可见子树整棵不收集 |
| 层（`Node::setLayers`） | **最深者覆盖**：最近的声明赢，`clearLayers()` 回到继承；没声明过的节点在 `kDefaultLayer`（bit 0）。判定在**可绘制节点**上（容器是结构，不是内容），所以 `Group` 上的声明管的是它下面的内容 |
| 画序（`Node::setDrawOrder`） | **最深者覆盖**：最近的声明赢，`clearDrawOrder()` 回到继承，默认 0。**高 = 后画**（压在上面）；它是 pass 内那张列表的**外键** —— 同序之内仍是"不透明 前→后、透明 后→前"，所以它能越过透明批次、也能被同序的深度规则保护 |
| 实例（不是折叠，随 `Primitive` 走） | **属于一条 draw**：每个 `Primitive` 自己带一段实例矩阵和可见前缀；没有流就是普通单次 draw。多个 primitive 可以共享同一个缓冲的不同切片；实例矩阵在**该 draw 的几何局部空间**里乘 |

`cmd.isTransparent` 由 opacity 与**材质解析后的 alpha 模式**一起推出（Blend 总是透明；Mask 永远不透明 —— 它裁剪而不是淡化），它决定这个 drawable 走管线的透明部分，也决定混合是否打开：透明队列里**没有自己声明 blend 的命令**由 `resolveRenderState(..., transparent)` 解析成默认组合（`SrcAlpha` / `OneMinusSrcAlpha`）**打开**，自己声明了 blend 的（哪怕是显式关掉）保持自己的话。
整个折叠是**一次自顶向下**的遍历（世界矩阵 / 透明度 / 状态 / material / program 一起往下传），
`StateNode.hpp` 的 `effectiveRenderState/effectiveMaterial/effectiveProgram`（从叶子往上走）是同一规则的
公开拼写，两者由测试钉住一致。

**折叠出来的只是"内容作者写的那份"**：一条命令画出来是什么状态，还要加上**画它的那条 pass** 说的
（depth 策略 + 光栅化覆盖）—— 两者由**一个函数**合并，`resolveRenderState(cmd.authored_state,
pass.state(), cmd.topology, cmd.isTransparent())`（`StateResolution.hpp`），它一次答出"最终值 + 实际装配（拓扑）"；
第三个参数是**数据的拓扑**（命令所属的 `Primitive`），pass 只能覆盖它，`StateNode` 不能；
第四个参数是**透明分类**（`DrawItem::isTransparent`，排序用的同一个问题），没自己声明 blend 的透明命令在这里打开默认混合。
优先级一句话：**pass 的光栅化覆盖赢过内容，内容的 depth 赢过 pass 的 depth 策略**（pass 给的是"没写过
depth 的那些的默认"），其余没有别的层 —— 视图的模式在**建管线时**就已经变成 pass 级覆盖（那是配方的事）。

**实例化**不是子树状态，而是 **`Primitive` 的 draw 参数**：每个 `Primitive` 可以带一段列主序 `mat4`
（每实例 16 个 float），收集时把切片、`first_instance`、`instance_count` 写进该 primitive 的命令，
后端以 binding 4 的逐实例顶点流喂给 `#ifdef VN_INSTANCED` 的顶点阶段。可见前缀只改 draw 参数，
不重传缓冲；包围盒和拾取按 primitive 的可见实例展开，命中结果给
`geometry + primitiveIndex + instanceIndex`。逐实例材质/颜色/排序不在这一层：一条 draw 里它们必须相同。

### 2.3 资源

- `Material` —— metallic-roughness PBR 因子（`baseColor / emissive / metallic / roughness / occlusion /
  alphaMode / alphaCutoff`）+ 五个语义纹理槽（`TextureSlot`：base colour / metallic-roughness / normal /
  occlusion / emissive，每槽一个 `Sampler`；`setTexture(slot, texture, sampler)` / `resolved().textures[slot]`）。Phong 资产由
  导入器（`SceneBuild.cpp` 的 `materialFrom`）按固定表转换，引擎内只有一套材质语义；着色是 GGX / Smith /
  Schlick 一套（`shaders/vine_brdf.glsl`），前向与延迟读同一份表面（`vine_material.glsl` 定纹理槽的通道打包与
  缺槽代价）。颜色改动是
  **动态**的：材质自己数自己的改动（`revision()`，每个 setter 先比较再决定要不要 ++，所以反复赋同值是零成本），
  后端每帧只比这一个数字，改了就在下一帧就地刷新 —— 改材质不需要任何重建，也不需要“通知后端”的调用。
- `MaterialInstance` —— 一份材质上的**稀疏覆盖**（“这只盒子是红的、粗糙度 0.9”）：`MaterialInstance(asset)` 然后
  `setBaseColor(...)` / `setRoughness(...)` / `setTexture(slot, ...)`，只有说过的那几项不跟随资产；`clearOverride(item)`
  回到继承，`overrideMask()` 回答“我覆盖了哪几项”。它的 `revision()` 是父与自身的**合成**：改资产自动让所有
  未覆盖该项的实例重写一次，不需要遍历实例。挂接侧用 `MaterialBinding` 表示"资产或实例"这一选择，所以
  `setMaterial()` 接受 `Material` / `MaterialInstance`，`DrawItem` / `Geometry` / `Primitive` / `StateNode` 存的都是
  `MaterialBinding`；`MaterialParameters` 是唯一的参数载荷值，`MaterialDescription` 是按 revision 缓存的不可变发布值。
- **alpha 模式**（`Material::setAlphaMode`）：有效 alpha = `opacity × 材质 baseColor.a × base 贴图 alpha`。
  `Opaque` 忽略后两个（默认，也是旧的“材质不贡献 alpha”规则）；`Mask` 拿它当阈值，低于 `alphaCutoff` 的片元
  `discard`，活下来的**当作不透明**、仍留在不透明队列（剪切叶子必须自遮挡）；`Blend` 拿它当输出 alpha 并进透明
  队列 —— 延迟路径的 G-buffer 不写 Blend 内容（没有单一颜色可存），要混合的内容只能出现在前向 overlay。
- **槽的契约会自己报一次**：cube map 只允许进 base colour 槽（其余四个用 UV 参数化表面），颜色槽要 sRGB 格式、
  数据槽要线性格式。不符时画面照画（在一次材质修改后报一次 `DiagnosticCategory::MaterialSlot`），不会因为一个
  gamma 错就丢 drawable。
- `ShaderProgram` —— 一个或多个 stage，带 `revision()`，所以"同一个对象、改了源码"能被发现；`addStage` 总会推进，`setStage` / `clearStages` / `replaceStages` 只在列表真变化时推进，`setStage` 越界抛 `std::out_of_range`。
  **stage 列表是程序的自由**（`clearStages()` 后再 `addStage()` 是合法编辑状态，只有片段阶段的文件也是合法值）；
  **"一次绘制需要哪些 stage"属于那次绘制**：内容绘制的管线同时声明顶点与片段两个 stage（所以两者都得有模块），
  全屏绘制自己带引擎的顶点阶段（所以片段-only 程序对它是完整的）。缺阶段时报**程序自己的**成因：
  `vk.content.program_stage_missing`（而不是"驱动拒绝了某个状态"）；`Compute` 阶段本后端未实现，也是显式拒绝
  而不是悄悄丢掉（见 `.ai/design/vk-backend.md` §2.22）。
- `Texture` —— 2D / Cube，按层填充（`setImage()` / `setFaceImage()` / `setLayer()`；编号一律用 `layer` 词汇）。每次填充都会
  `revision()++`，后端据此区分"同一张纹理、新像素"与"同一张纹理、同样像素"（只看指针做不到）。
- `Light` —— ambient / directional / point / spot，带 `castShadow()` 与 `ShadowSettings{resolution, bias, strength}`
  （没有 filter 字段：阴影 term 自己做 3×3 采样；`bias` 是**常量那一半**，另一个斜率高差项由 term 按接收面自身的深度
  梯度算出来，见 §4.3）。`LightRig::castShadow()` 是灯架的同一个意思（标第一条方向光）。
- `ImageRef` —— **一张图的身份**（某个 target 的某个附件，颜色或深度），pass 接线的对象形式，见 §3.7。

### 2.4 渲染对象

- `RenderEngine` —— 帧泵 + 账本：`initialize()` / `shutdown()`、`setDevice()`、`applyPlan(plan)` / `plan()`、
  `frame()`（返回 `FrameCallOutcome`：`Ran` / `Submitted`；引擎没起来时 `NotReady` + `EngineNotReadyReason`）、
  `createArea()`（尺寸走 `RenderArea::resize()`）、`publish/resolve`（命名输出）、
  `frameTable()` / `frameDescription()` / `frameReport()` / `frameResult()` / `diagnostics()` / `releaseContent()`。
  - **发布与绑定**：`Scene::publish()` 回答 `Posted` / `Unchanged` / `InsideBatch`，并把**这一份**快照
    （`SceneSnapshotRef`，可用 `valid()` / `revision()` 查）交回来；`bindSnapshot(scene, ref)` 说“这个引擎画这一份”，
    `unbindSnapshot(scene)` 撤回它、帧重新画该场景最新发布的那一份。空句柄绑的是**空画面**（每个 view 答空列表），
    不是撤回。覆盖按 `Scene::id()` 记账，所以场景销毁时它随之消失：同一地址上新建的场景不会继承旧画面。
    帧只画**已发布**的内容：宿主每帧先 `publishContent()`（或自己调用 `Scene::publish()`），未发布的场景不画并报一次
    `ContentSkipped`；`bindSnapshot` 是覆盖，不是必须步骤。
  - **pass 计划是值**：`applyPlan(plan)` 按名字差分（新增 / 同名原地更新 / 消失的删除，一次调用完成），返回
    `PlanResult` 三态（`Applied` / `Invalid` + 问题表 / `Refused` + `PlanRefusal`）；`plan()` 把它读回成同一个类型，
    `Plan::describe()` 打出人能读的表。`addPass` / `removePass` 已删，计划是唯一的声明形式。
  - **预热**：`prepare()` 不提交任何帧，只把下一帧要编译 / 上传的身份建好，返回 `PrepareReport`（这次调用建了什么）；
    预热过的帧再录制时 `builds` / `uploads` 增量为 0。
  - **线程与帧的回读**：没有独立的 content thread 线程对象——**谁调用 `frame()` / `prepare()`（通常是 GUI 线程），谁就是这一帧的 content thread**；content half（钩子、发布、compile/describe、把绘制绑到不可变发布物）永远在调用线程，`EngineThread` 只把 engine half（展开——含从不可变发布物**收集**每个视图的绘制列表——以及 execute/present）交给引擎线程。
    `setFrameThreading(Inline | EngineThread)`（生命周期决定，不是每帧开关；**在帧之间调用**——
    帧正在编译期间从别的宿主线程改模式会被拒绝并报 `engine.threading.refused_in_flight`）、
    `waitForFrame(n)`（唯一显式等待，“这一帧上屏了”）、`frameResult()`（上一帧的完整值：`query.snapshot` /
    `query.view`（`View`：相机快照 + 设备像素区域 + 层掩码）/ passes / draw_packets / draws / 诊断 / present）、`presentRecord()` / `presentedCamera()`（后者的相机半边与两个简写）。
    这些已发布答案是**上一帧回答时刻的快照**（可能比内容晚一帧），成对读取时按帧号对齐。
    拾取 / 锚点 / fit 一律用 `frameResult().query`，不要用活相机或活场景。
- `RenderPass` —— 相机 + 渲染目标 + 渲染状态 + 清屏/深度策略。**没有 renderTarget 的 pass 画进窗口**，
  order 决定先后。
  - **扩展点只有一个：`describe(scene, out)`**。这一条 pass 要"发什么"
    写在 `describe`（引擎编译这一帧时调它一次，填 target / viewport / 清屏 / 状态 / 绘制调用）；要"先做什么"
    （写内容，比如 HUD 自更新）是对象自己的 `FrameUpdate::onFrame()`（链/宿主在帧之前调用，见 §3.6）。**`execute()` 不是扩展点**（2026-10-19 起它不再是
    `virtual`）：它是"宿主自己驱动一条 pass"（或测试）时的拼写，内部就是"描述 → 把只含这一条 pass 的帧值交给
    后端"（`singlePassFrame`），与引擎整帧交出去的是**同一个形状**。子类想改变画什么，覆写 `describe()`；
    它宣告的"写不写自己的 target"同理由 pass 自己回答（`writesTarget()`，见 `.ai/design/graphics-rendering.md` §2.16）。
  - **没有相机 = 不发绘制，但清屏照旧发生**：一条有 content、有 target、没有相机的 Scene pass 是一条
    **clear-only pass** —— 它宣告的清屏就是它对 target 的全部作用，所以它仍算**写入者**：读这个 target 的
    pass 会被排在它之后。反过来，**没有 content 的 Scene pass 什么都不宣告**（连 target 都不宣告），
    读它 target 的 pass 会收到"没人写它"的接线报告。
- 全屏 pass（`RenderPass` 且 `kind == DrawKind::Fullscreen` —— 不是子类：pass 是 `PassDesc` 值，`kind` 决定读法）—— 全屏 / 画中画。**必须命名 program**（没有隐式着色，也没有
  隐式拷贝）：
  - 把源的**每一张**彩色附件按 binding 0..N-1 绑成采样纹理，用它画一个全屏三角形；想读哪张附件，
    就在 program 里写 `layout(binding = N)`（`fullscreenCopyProgram(N)` 就是这个）；
  - **纯拷贝 = `BuiltinShaders::fullscreenCopyProgram()`**（SDK 的命名程序，不是后端默认）；
  - **必须有相机**（否则什么都不画，引擎在接线期报一次）；**没有 program 也不画**（同样接线期报一次）。
- `Camera` —— 观看（eye / target / up）+ 投影**参数**（fov / near / far、类型、正交盒）**与画面的形状**：
  `lookAt()`、`setPerspective(fov, near, far)`、`setOrthographic(...)` / `orthographicWindow()`、
  `setAspect(w / h)` / `aspect()` / `pictureAspect()`（**当前投影投出的画面宽高比**：透视用 `aspect()`，
  正交用窗口宽高的绝对值比，镜像窗口照样成立）、`projectionMatrix()`（**每次现算**）、`screenToWorldRay(pos)`。
  正交窗口是**一个值** `Camera::OrthographicWindow`（四边 + 带符号的 `width()` / `height()`），
  `orthographicWindow()` 一次读回全部四条边。
  **参数造不出矩阵时会抛 `std::invalid_argument`**（2026-12-03 起）：画面形状 `aspect` 必须有限且大于 0；fov 严格在 (0, 180) 度、`0 < near < far`；
  正交窗口必须有宽高、深度两端不能重合（**镜像窗口与 `near = 0` 是合法的**，平行画面没有眼睛）；`lookAt` 要求
  有限值、eye ≠ target、up 长度非 0。被拒的调用**什么都不改**，相机保持上一次的投影与机位；up 的**长度不参与**
  视图（`(0, 1e-12, 0)` 就是 `(0, 1, 0)`）。
  **一台相机 = 一张画面**（2026-10-11 定，见 §3.11）：形状是相机自己的状态，投影、剔除、拾取射线读的都是
  同这一个数，于是"矩形变了投影没跟上"这类错在结构上不存在。同一台相机放进**形状不同**的两块矩形不再被
  悄悄拉伸，而是被引擎在编译期**报出来**（`RenderEngine` 的 frame plan 诊断：pass 的矩形 vs 相机的画面形状）；
  想要同一机位两种形状，用两台相机（`SceneView` 按自己窗格的形状 push 给相机，HUD 子视口相机自己声明形状）。
- `CameraManipulator` / `OrbitCameraManipulator` —— 导航：把输入翻成机位。**两个所有主**：操纵器拥有*机位*（轨道
  中心、眼到中心距离、偏航/俯仰/滚转），相机拥有*画面*（投影；正交时就是那个窗口）。`apply()` 只写 `lookAt`，
  **从不写投影** ⇒ 宿主手写的偏心正交窗口不会被任何手势抹掉，正交画面的大小也不会再由"眼到中心的距离 × fov"推出来。
  - **滚轮 = 缩放，只有一种实现**：`dolly(factor)`。透视下它乘"眼到中心距离"（每格同一比例，所以世界步长随画面缩放
    而缩）；正交下它乘**窗口**（平行投影与眼睛在视轴上的位置无关，眼睛的距离只是裁剪摆放，`clampEyeOutsideBounds`
    只动眼睛）。`setDollyToCursor(true)`（默认）让光标下的拾取点在画面上不动：透视滑动轨道中心，正交滑动窗口；
    透视缩放会**停在拾取点**之前，不会穿过去。
  - **"飞过去"是另一个动词**：`moveForward` / `moveRight` / `moveUp`（第一人称下 WASD 平移、Q/E 升降），滚轮不再穿模 ——
    这样缩放之后的下一次旋转仍绕"刚逼近的那块区域"，而不是绕眼睛前方某个没人在意的点。
  - **"看"也是一个动词，而且只有一个实现**：`look(deltaYaw, deltaPitch)` 绕**眼睛**转视线（眼睛不动，目标保持在同一
    距离上，所以轨道状态仍然有意义）；正偏航向左转、正俯仰抬头。第一人称的鼠标左键拖拽和方向键都只把自己的单位
    （像素 / 一个键步）换算成它 —— 两个设备不会各有一套"看"的算法。`orbit()` 仍是**转台**的动词（绕轨道中心转机位，
    眼睛会沿弧线走），要绕中心转就别用 `look()`；`orbitAbout(pivot, ...)` 是绕任意锚点的通用转台动词。
  - **旋转绕鼠标位置**：`Orbit` 左键拖拽把整个相机机位（眼睛、目标、前向、上方向）绕**按下时的锚点**刚性旋转 ——
    锚点就是光标下的拾取点（没拾取到时退回场景中心/世界原点），因此抓取点始终钉在光标下；偏航绕世界 Z 轴、俯仰绕
    画面右轴，俯仰限制在 ±90°，地平线保持水平、不会翻滚。若相机带着 `Trackball` 的滚转进入 `Orbit`，先绕穿过锚点的
    视轴把机位调平，锚点同样保持不动。`Trackball` 左键拖拽也绕按下锚点，但绕画面自身的上/右轴自由翻滚，可以越过
    极点；`tumble()` / `tumbleAbout(pivot, ...)` 与 `orbit()` / `orbitAbout(pivot, ...)` 分别是绕轨道中心和绕任意锚点
    的程序化动词。
  - **平移**读画面自己的尺度：正交用 `Camera::orthographicWindow()->height()`，透视用锚点深度 × fov；眼睛的距离不参与正交平移。
  - **`Mode` 只说隐喻**：`Orbit`（绕指针锚点的水平转台）/ `Trackball`（绕指针锚点的自由翻滚）/ `FirstPerson`（绕**眼睛**看 +
    键盘移动，眼睛本身不动）；拖哪个键是 `DragAction` 的事，`Pan` / `Zoom` 两个模式已删（没有任何代码比较过它们）。
  - **指针 = 事件说的那个像素**：位置是像素索引，取样本走像素中心（`index + 0.5`）；按下、移动、滚轮各自带位置，
    锚点一律从手里这个事件解析（不再用"上一次移动"或画面中心猜）。
  - **世界约定**：右手、**Z 轴向上**（机器人惯例：X 前、Z 上），世界单位随内容、引擎不规定。水平线、默认平行光方向、
    默认 billboard 轴都是 Z。**引擎不做轴转换**，也不提供 `setWorldUp`：Y 轴向上的内容（glTF 规范）由宿主用一个根节点
    的 `MatrixTransform` 摆进 Z 世界（对 +Y 内容绕 X 转 +90°，`y → z`），导入边界只报告、不代改——旋转留在树里，
    拾取和包围盒仍按世界坐标回答。
- `RenderTarget` —— 若干彩色附件 + 可选深度：`attachColor(fmt)` / `attachDepth(fmt)` / `setSize(w,h)`，
  以及 `shareDepth(DepthView)`（借别人的深度；`DepthView` 是个值，命名一张 target 的深度图并保活它）与
  `setDepthPromotion(bool)`（深度是否变成可采样）。借来的深度也可以由**画它的那条 pass** 声明：
  `PassDesc::depth_view = depthViewOf(other)`（`depthViewOf()` 是由持有 target 的 `sptr` 构造 view 的简写，view 保活它）。
  **样本数也是目标的属性**：`setSamples(n)`（默认 1，0 当 1）—— 离屏目标会自建多重采样图并把**颜色**
  解析成一张单采样图，那张图就是它的彩色内容；上限问 `capabilities().limits.max_samples`，用法与三条限制见 §3.20。
- `BuiltinPipeline::build(engine, const BuiltinPipelineDesc&)` —— 配方层（结构选择只有一个：
  `ShadingPath::Forward | Deferred`，其余是效果与选项，见 `.ai/design/graphics-architecture.md`）、
  `addOffscreenToScreen(chain, ...)`（把离屏 + PiP 两行声明到链上，随链提交/撤下），并暴露延迟所需的公有件（`defaultGbufferTarget()`、
  `defaultGbufferGeometryProgram()`、`defaultDeferredLightProgram()`）。它装配出来的就是**你手写也会写的
  那些对象**，返回值 `PassChain` 句柄持有它们（`presentingPass()`、`target(BuiltinPipeline::kGBufferTarget)`、`resize(w,h)`），
  **并持有它们的注册**：丢掉句柄 = 那些 pass 从帧里撤下来（链自己就是注册范围：引擎的槽位表把链的
  `PassScope` 记为这些 pass 的 scope，链的析构按 scope 交还，见 §3.18；引擎的槽位表自己另持引用，
  只持有引用会让被丢掉的 pass 继续每帧执行）。
- **顺序用阶段说**（`PassStage` + `passStageOrder`）：阴影深度、几何、效果、着色、透明、
  呈现、HUD、预览各占一个档位，效果按"我在谁之前"进入，不去抢别人的魔数。
- `RenderBackend` —— **三面一体的聚合**（工厂返回、引擎收、测试双实现，2026-10-11 S10a 起）：整帧 `executeFrame()`
  在 `RenderFrameExecutor` 那面，**窗口是可选的另一半** → `RenderDevice::createSurfaceTarget(handle)` 交出一个
  `SurfaceTargetResult`（状态 + 借用的 `WindowPresentTarget`：`PresentTarget` + 窗口自己的两个问题：句柄重公告、
  读回句柄；尺寸跟随与 `present()` 在基类 `PresentTarget` 上）。**句柄带 API 标签**（`NativeWindowHandle` = 值 + `NativeApi`），后端只服务自己认得的
  API（xcb / Xlib / Win32），不猜。**帧只认基类** —— `executeFrame(frame, present_to)` 收
  `PresentTarget*`，所以"呈递端"不必是窗口（编码器 / 网络出口是另一个实现）；只画离屏的设备**继承默认答案**
  （`NoPresentation`，一个呈现端都不实现）；`RenderDevice` 还有能力（`capabilities()`，含 `presentation`）、资源公告与诊断。
  `RenderBackendRegistry` / `RenderBackendFactory` 让插件自注册、宿主按名字创建。

### 2.5 每帧数据流

1. 宿主调 `RenderEngine::frame()`。
2. **先编译这一帧**（`compileFrame`）：按声明算出"谁先谁后、每条 pass 声明的输入解析到什么、这一组声明有什么问题"，
   并**顺手产出这一帧的值**（`FrameDescription`：每条启用的 pass 的身份 / order / 解析后的输入 + 它自己描述出来的
   绘制），`RenderEngine::frameDescription()` 可以读它。**帧跑的是这个值**，不是"逐条 pass 再问一遍"。
   编译**只描述每条 pass**（HUD 自更新那类"先写内容"的活是对象自己的 `FrameUpdate::onFrame()`，由链/宿主在帧之前跑完）——
   于是**内容收集**发生在编译里，`Scene::collectDrawItems(camera)` 对 **(scene, camera, mask)** 只走一次树，
   结果被记忆下来并**跨帧复用**——只有图里真的改了东西才会重走（每个节点改动都通过
   `Node::announceContentChange()` 公告，规则见 §2.2；公告沿父链走到根，所以只作废**这个场景**的记忆体，
   别的场景照常命中；直接写缓冲这类 Scene 看不见的改动要宿主自己调 `Scene::invalidateContent()`）。
   相机自带画面的形状（见 §2.1 的 `Camera` 段），剔除用的视锥与画面用的投影是从
   **同一个数**推出来的：改相机的形状就是改整个视图（memo 以整个相机值——projection / view / eye /
   target / up——为键，天然区分两种形状，不会拿一个形状的走树结果去回答另一个）。返回的是**视锥剔除后**的列表：
   `isVisible()` 是硬门，包围盒完全在视锥外（p-vertex 测试）的节点**整棵子树**被剪掉，被剔除的几何体
   根本不在列表里；后端的保留节点则从根上摘下但不销毁，回来时直接复用 —— 离开多久都不会被回收
   （只有宿主自己放手才算删除，细节见 [`.ai/design/graphics-content-lifecycle.md`](../../.ai/design/graphics-content-lifecycle.md)）。
   > **一条 pass 每帧只被描述一次**，而且**引擎不会调它的 `execute()`**：想让引擎跑自己的活，就把"发什么"
   > 放进 `RenderPass::describe()`、把"先做什么"放进对象的 `FrameUpdate::onFrame()`（见 §2.4 的 `RenderPass` 段与 §3.6）。
3. 然后把这个值**整帧交给后端**（`RenderFrameExecutor::executeFrame(frame, present_to)`，`present_to` = 本区那把目标）：后端拿到的就是全部 —— 每条 pass 的身份、
   order、解析好的输入，以及它发出的 target / viewport / 清屏 / 状态与每一条绘制调用。**没有 per-call 的平坦入口、
   也没有"没开 scope 时设置是惰性"这套顺序规则**：值的形状就是帧的形状，宣告不出岔子。
   后端把每个 `DrawItem` 物化成自己的 GPU 对象：管线按 `PipelineKey`（kind、program 身份与 revision、顶点布局、
   附件形状、变体、拓扑）缓存，描述符集按（视图集、阴影图）缓存，只在其输入（`geometry->revision()`、
   material、texture、resolved state、program）变化时重建（`vk-backend.md` F5 / F9）。
4. 顶点数据是**别名，不是拷贝**：后端直接读 geometry 自己的 buffer，于是模型与
   渲染侧每个通道只占一份分配（位置 / 法线 / UV / 作者颜色 / 自定义通道 / 索引都是）。契约见
   [`docs/guides/graphics-backends.md`](graphics-backends.md)；`vk` 侧的服务与拒绝见
   [`.ai/design/vk-backend.md`](../../.ai/design/vk-backend.md)（F5 / F7）。

### 2.6 生命周期与变更契约

- Vine 对象全部共享所有权（`sptr`）：节点由父节点持有，target 由渲染它的 pass 持有，buffer 由
  geometry 持有。
- `DrawItem` 是**每帧的值**：它借用 geometry、material、program、camera。后端想留什么，就自己
  取一份引用（见 `RenderBackend.hpp` 的 "WHAT MAY BE RETAINED"）。
- geometry **借用**别人交给它的顶点字节（mesh 把自己的 buffer 交过来），所以：**先建模型、再接线**。
  之后的变化按“谁看得见”各自公告：
  - **形状变化**（通道增删换、图元 / 索引 / 实例流改动）：`Geometry` 的形状 setter 自己推进
    `Geometry::revision()`（`setPositions()`、`addPrimitive()` 等）；重复赋同一个值不推进。通道设为空缓冲 /
    零分量等价于移除该通道。图元索引越界抛 `std::out_of_range`，实例流不满足整矩阵抛 `std::invalid_argument`。
    `setMaterial()` / `setProgram()` 的几何级默认和 Node 属性不属于形状描述，只推进 `contentEpoch()`。
  - **字节变化**（`Buffer::edit()` 填已有缓冲）：由 `Buffer::revision()` 公告，geometry revision 不动；
    渲染侧按 geometry revision 重建描述 / 事实行，按 buffer revision 重传字节与刷新场景盒/拾取。
  - `Geometry::setRevision()` / `bumpRevision()` 只作为“外部报告”的逃生口（例如版本号由外部模型决定）；
    `setRevision()`（含 `Buffer` / `Shape`）不接受回退，回退抛 `std::invalid_argument`，重报当前值是无操作。
  - **模型侧形状**（`Box` / `Cone` / `Cylinder` / `Sphere` / `Ellipsoid`、`Mesh`、`PointCloud`）也由值 setter
    自己推进 `revision()`：重复赋相同数组 / 数值不推进、保留原 buffer 和缓存；`Mesh::setPositionsBuffer()` 等
    接共享缓冲时对空 / 长度不合法的缓冲抛 `std::invalid_argument`，重复接同一句柄是无操作。缓存写入
    （`computeAabb` / `buildBvh`）和 `setName()` 不动 `revision()`。`BrepShape` 是唯一例外：它的版本是不可变
    body 修订，由生产者通过 `setRevision()` 显式配对报告。
  - **BVH 采纳是受检的缓存写入**：`Mesh::setBvh()` / `Geometry::adoptBvh()` 返回 `void`，网格无效、树未构建、
    树与当前三角形流数量不符或 draw 下标越界会抛 `std::invalid_argument` / `std::out_of_range`，且保留原缓存；
    `buildBvh()` / `restoreBvh()` / `prepareBvh()` 仍返回 `bool`，因为无效网格、非有限顶点、线/空 draw 或损坏的
    持久化形状是“没有树”的数据状态，调用方回退到线性遍历或重建即可。
- **显式放掉 GPU 驻留**：`RenderEngine::releaseContent(...)`（或设备上的同名入口）有五个**类型化**重载：
  `Geometry` / `ShaderProgram` / `Texture`，以及几何/实例流所读的 `Buffer<float>` / `Buffer<uint32_t>`；
  都返回 `void`，材质没有 per-material GPU 表，所以没有 material 重载，传错类型在编译期就被拒绝。
  释放的是后端手里的 GPU 副本，**不是对象**：对象仍然有效、`revision()` 不变，下一次画到它时重新上传/编译；
  释放 buffer 只放那一条流的 GPU 副本，**读它的 geometry 不动**（行和表都留着），想把一个 geometry 的全部流
  都放掉，放这个 geometry。设备未初始化、或引擎还没有绑定设备时没有可放的驻留，调用是无操作。
  释放是**排队的**（行与编译产物走 in-flight 窗口，纹理立即出图像缓存），不会 `deviceWaitIdle`；宿主仍在画的热内容不建议释放，
  纹理释放后马上复用会短暂出现新旧两份。

### 2.7 顶点数据：整块缓冲，或者缓冲里的一段（arena）

一个通道可以只读缓冲的**一段**（`AttributeChannel::offset` / `scalarCount`，都按**标量**计）——"一个大缓冲、
每个 geometry 一段"。顶点因此只存在一份，不重打包：

| 想要 | 写法 |
| --- | --- |
| 整块缓冲就是通道 | `setPositions / setNormals / setTexcoords2`（= `AttributeChannel::shared(values, components)`） |
| 缓冲里的一段 | `addBuffer(0, AttributeChannel::slice(arena, 3, first_vertex, vertex_count))`（自定义通道、法线、UV 同理） |
| 索引也是缓冲的一段 | `Primitive::IndexSpan::whole(index_arena)`，或 `Primitive::IndexSpan::slice(index_arena, first_index, index_count)`（`index_count == 0` 表示"到缓冲末尾"）；把 span 写进图元后 `addPrimitive` / `setPrimitive` |

规则与后果：

- **单位**：`slice()` 用**顶点**说（`first_vertex` / `vertex_count`），`shared(...)` 用**标量**说
  （`offset` / `scalarCount`，`components` 就是步长）；`0` 长度表示"从起点到缓冲末尾"，所以没有固定长度的通道
  会**跟着缓冲增长**。
- **索引是段内相对的**：索引 0 指这一段自己的第一个顶点；越界检查按**这一段的顶点数**判 ——
  一段的索引读不到邻居的数据。
- **包围盒 / 拾取 / 视锥剔除只覆盖这一段**（它们都经 `AttributeChannel` 的访问器）。
- **一段就是一条流**：共享绑定缓存按 `缓冲地址 + Buffer::revision() + offset + 长度` 分辨，同缓冲的相邻两段
  绝不互借设备缓冲；索引侧相反 —— 索引绑定别名**整段缓冲**，切片写在 draw 命令里（`firstIndex` / `indexCount`），
  所以一个索引 arena 的所有 geometry 共享一次索引上传。
- **一份顶点也可以有多条 draw**：顶点通道挂在 `Geometry` 上，一次 draw 挂在 `Primitive` 上，所以"一个对象、
  几段索引"是一条几何体 + 几条图元（见 §3.21），不需要拆成多个几何体。
- **改这一段要公告**：`auto edit = buffer->edit();` 填字节（**作用域结束即公告**，一次编辑一次公告，无需再手工
  `setRevision`）；只挪 `offset`（同缓冲换一段）走 `addBuffer` / `setPositions(..., first, count)`，形状 setter 自己推进
  `Geometry::revision()`。
- **边界**：`offset` 越过缓冲末尾、或段长超过剩余长度 ⇒ 访问器一律当**空**处理（不会读越界）。

## 3. 使用

### 3.1 最小可跑：一个三角形 + forward

这段代码**是编译过的**：`tests/test_graphics/GuideExample.cpp` 就是它的可编译副本，构建时会编它，
`scripts/check_doc_symbols.py` 还会逐条核对本文代码块里的语句在那份文件里确实存在 —— 所以它不会像
"文档里写着、代码里早没有"那样烂掉。第 ①②③ 步没有设备，由 `GuideExampleTest` **实际执行**并断言
这一场景收集出 1 个 draw item；第 ④⑤ 步需要窗口和已加载的后端插件，只在编译期校验。

```cpp
// example: tests/test_graphics/GuideExample.cpp
using namespace vn::graphics;

// ① 模型：一个三角形。packAttribute 把 Vec3f 打成 Buffer<float>，models 借它（不拷贝）。
// 在没有任何 primitive 的 geometry 上装第一批位置，同时就声明了那一个 draw —— 所以这里不用再 addPrimitive。
vn::models::Vec3fArray positions = {
    vn::math::Vec3f(0.0f, 0.0f, 0.0f),
    vn::math::Vec3f(1.0f, 0.0f, 0.0f),
    vn::math::Vec3f(0.0f, 1.0f, 0.0f),
};
auto geometry = vn::make_shared<Geometry>();
geometry->setPositions(packAttribute(positions));

auto material = vn::make_shared<Material>();
material->setBaseColor(vn::Colorf(0.8f, 0.4f, 0.2f, 1.0f));

// ② 场景图：transform → state → geometry（三层是惯例：位置 / 状态 / 叶子）。
auto state = vn::make_shared<StateNode>();
state->setMaterial(material);
state->addChild(geometry);

auto transform = vn::make_shared<MatrixTransform>();
transform->setMatrix(Mat4d());          // 默认构造 = 单位阵
transform->addChild(state);

auto scene = vn::make_shared<Scene>();   // 引擎/场景都是共享所有权对象：`make_shared` 在 `vn` 里，不在 `vn::graphics` 里
scene->setRoot(transform);
scene->addLight(Light::createAmbient());                   // 环境光
scene->addLight(Light::createDirectional({ 0.0, 0.0, -1.0 }));  // 一盏方向光

// ③ 相机。
auto camera = vn::make_shared<Camera>();
camera->lookAt({ 0.0, 0.0, 3.0 }, { 0.0, 0.0, 0.0 }, { 0.0, 1.0, 0.0 });
camera->setPerspective(45.0, 0.1, 100.0);
camera->setAspect(16.0 / 9.0);                               // 投影的**形状**就在这里：它是相机自己的状态
                                                             // （一台相机 = 一张画面，see Camera）

// ④ 引擎 + 后端 + 预设链。
// 引擎是**共享所有权**对象，链**强持**它（`BuiltinPipeline::build` 的参数就是 `sptr<RenderEngine>`）：句柄只能在工厂里造，
// 栈/成员对象冒充不了 —— 它和别的 SDK 对象一样由 `sptr` 持有。
auto engine = vn::make_shared<RenderEngine>();
engine->setDevice(RenderBackendRegistry::instance().create(u8"vk"));  // 需插件已加载

// 窗口与尺寸归**区**（一块表面的表）：窗口那一半由**设备**造（S10a），尺寸在这里报一次 —— 引擎不收裸句柄。
// 区**只能由引擎造**（`RenderEngine::createArea`）：一个引擎一块区，关系有主；第二次 createArea() 答 null 并报一次。
auto area = engine->createArea(engine);
if (area == nullptr) { return false; }
// 句柄带 API 标签（`NativeWindowHandle`）：Qt 窗口 = Xcb / Win32，`windowing::createWindow()` 造的 = Xlib
const vn::graphics::SurfaceTargetResult answer = engine->device()->createSurfaceTarget(window_handle);
if (!answer.ok()) { return false; }       // 无呈现能力 / 服务不了这块 surface / 窗口已被占用（见 answer.status）
area->bindTarget(answer.target);          // 区持有目标对象；平台重建窗口 = target->setWindowHandle(new_handle)
area->resize(width, height, dpr);         // 帧上下文 + 目标（窗口那一半）+ 每个呈现的视图，一次说清

// 设备**属于它的创建者**（RenderDevice::initialize）：引擎只借用，绝不 bring up / tear down —— 这正是两个引擎
// 能共用一个设备的原因。目标与尺寸是设备的**创建输入**，所以它们排在前面。
if (!engine->device()->initialize()) { return false; }   // 平台重建窗口后再调一次 = 跟随新句柄
if (!engine->initialize()) { return false; }       // 引擎附着：就绪、记尺寸、向设备要它自己的目标

BuiltinPipelineDesc options;                            // 默认 = forward 路径
options.content = scene;
options.camera  = camera;
auto pipeline = BuiltinPipeline::build(engine, options);   // 或 options.path = ShadingPath::Deferred
if (pipeline == nullptr) { return false; }

// ⑤ 帧循环。引擎**不收时间输入**：`frame()` 没有 dt —— 它自己读一次时钟，把两帧之间的间隔放进
// `FrameContext`（`update()` 的入参）；宿主不需要交时钟，要动画就按自己的时钟改变换（见 `PositionAttitudeTransform`）。
pipeline->resize(width, height, dpr);   // 离屏/合成 target 按 device 像素，HUD 叠加按逻辑像素（ratio 一次说清）
engine->frame();                        // 收集 → 录制 → 提交 → present

engine->shutdown();
```

**`shutdown()` 是"帧间动词"**：它释放 transient、解绑表面并 join 帧线程，所以**在一帧内部调用会被拒绝**
（诊断 sink 跑在帧线程上，这很常见）——报告 `engine.shutdown.refused_from_frame`，**什么都不会拆**；
等这一帧返回后再调用即可（规则见 `.ai/design/graphics-threading.md` 2.20 / C25）。
拒绝原因按**调用者自己的线程**判定：即使另一宿主线程已经占住帧区间并在等这一帧的回答，帧线程回调里的
`frame()` / `prepare()` / `setFrameThreading()` / `shutdown()` 仍分别回答 `Reentrant` / `RefusedFromFrame` /
`refused_from_frame`，不会误报成 `Concurrent` / `refused_in_flight`（规则见同文档 2.17 / 2.25 / C29）。

**`initialize()` 也是帧间动词**：它在同一帧区间里附着表面目标并置就绪——从另一宿主线程调用会等在途帧结束，
从帧线程回调里调用则被拒绝（报告 `engine.initialize.refused_from_frame`，返回 false，什么都不改）。
`RenderArea` 的呈现、尺寸和目标绑定是内容线程状态：帧头把它们作为值抓进帧里，帧回答期间 `resize` / `bindTarget`
影响的是下一帧；`resize` 触发的链布局提交按 pass 表规则等待在途帧区间（不会直接调用设备动词）。
规则见 `.ai/design/graphics-threading.md` 2.24 / C28。

**live 内容只在内容线程读写（写和读都算，Buffer / Texture 也不从别的线程动）**：`Scene` / `Node` / `Geometry` / `Material` /
`Camera` / `RenderPass` 节点 / `RenderArea` / `SceneView` / `PassChain` 以及 live 的 `Buffer` 字节、`Texture` 层都是内容线程状态——
没有内部锁，别的线程**读取 live 内容同样会和内容线程的编辑竞争**，不是只有写不行。`Buffer::Edit` / `Texture::setLayer` 必须由内容线程在帧边界调用。
需要从别的线程委托更新时，宿主把请求放进自己的线程安全队列，再在 `RenderEngine::addFrameUpdate` 注册的
`FrameUpdate::onFrame()` 里（或直接调用 `frame()` 前）由内容线程取出、修改并 `publish`。这个引擎级 frame-start 回调在
`frame()` 开头、上一帧回答结束并拿到帧区间之后、本帧编译之前运行；`prepare()` 不运行它，回调里改的内容要发布才进入本帧。
跨线程**可读**的只有：不可变 `SceneSnapshotRef`、受锁保护的 `description()` / `cachedDescription()`（`Geometry` / `Material` /
`MaterialInstance` / `ShaderProgram`）、`Buffer::revision()` / `Texture::revision()` 原子计数，以及引擎已发布答案
（`presentRecord()` / `frameResult()` / `presentedCamera()` / `frameReport()` / `frameTable()` 等）；`frameDescription()` 要先等该帧回答。
引擎半上传时会在引擎线程读取 live 的 `Buffer` 字节 / `Texture` 层，这只看帧边界规则保证（内容线程不在帧回答期间改它们），
因此 live 字节不会和正在渲染的引擎半并发读写；这也是为什么不需要改 `Buffer`（规则见 `.ai/design/graphics-threading.md`
2.4 / 2.23 / 2.26 / C30）。

**所有权边界**：`RenderEngine` 是宿主持有的根对象，必须在所有依赖它的对象（`RenderArea` / `SceneView` / `PassChain` /
句柄 / 回调闭包）之后销毁。诊断 sink、overlay worker、layout / resize 回调都是**借用**的同步回调：可以按文档修改
自己的状态（例如链的 row、resize step），但不能销毁引擎或正在调用回调的对象，也不能释放引擎最后一个持有句柄。
异步帧（`EngineThread` 模式）里 `frame()` 返回 `Submitted` 后，宿主可以在**非帧线程**释放最后一个引用：析构会等待
在途帧完成并 join 引擎线程；在帧线程回调里释放最后引用属于契约外调用（规则见 `.ai/design/graphics-threading.md`
2.21 / 2.23 / C26）。

**要一个四边形或盒子时，先看 `geometryFromShape`。** `models` 那边的形状已经够用，转换会**一并声明好 indexed
 triangle draw**，所以不存在「`setPositions` 顺带声明了默认 draw、必须用 `setPrimitive(0, …)` 覆盖」这一步。
只有需要自定义通道（例如 cube map 的方向 texcoord3）或要原地改写顶点时，才走 `packAttribute` 的裸数组路径。

```cpp
// example: tests/test_graphics/GuideExample.cpp
// 四边形：四个角 + 四个角索引；三角化与 indexed draw 都由转换一步给出。
auto quad = vn::make_shared<vn::models::QuadMesh>();
quad->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 1.0f, 0.0f), vn::math::Vec3f(0.0f, 1.0f, 0.0f) });
quad->setIndices({ 0u, 1u, 2u, 3u });
const sptr<Geometry> quad_geometry = geometryFromShape(*quad);
// 盒子：解析实体，六个面 / 逐面法线都来自 geom 的三角化，不写一个顶点。
auto box = vn::make_shared<vn::models::Box>(2.0f, 2.0f, 2.0f);
const sptr<Geometry> box_geometry = geometryFromShape(*box);
```

### 3.2 改数据

```cpp
geometry->setPositions(packAttribute(new_positions));   // 换掉 geometry 读的那块 buffer；setPositions 自己推进 revision
```

- 形状变化（通道 / 图元 / 索引 / 实例流）由形状 setter 自己推进 `Geometry::revision()`，重复赋同一个值不推进。
- 只改已有缓冲里的字节：`auto edit = buffer->edit(); ...`，作用域结束自动推进 `Buffer::revision()`，geometry revision 不变；
  场景盒和拾取读同一份实时派生行，不需要再调用一次形状 setter。
- 只有“外部版本号”（例如镜像模型自己的版本）才需要手工 `setRevision()` / `bumpRevision()`；版本只能前进。

首次渲染不受影响（那是从零建）。材质颜色**不需要**公告（动态）；重新填过的 `Texture` 自己会通过
`Texture::revision()` 公告。

### 3.3 例：纯手动 2 pass —— 离屏渲染 + 全屏合成到窗口

> **注册拼写（W9d，2026-11-13）**：一条 pass 的**唯一作者形状**是 `PassDesc` 值——`RenderPass` 结点是只读的
> （`declaration()` / `name()` 与各项读取器），没有 setter。把字段填进 `PassDesc`，一次
> `engine->applyPlan(vn::graphics::Plan{ { desc } })` 注册；改一个字段也是同一条路（一次显式差分，见 §3.13）。

不写任何 shader：一个全屏 pass（`DrawKind::Fullscreen`）配 `BuiltinShaders::fullscreenCopyProgram()` 就是"把一张彩色图拷到目标
子视口"——**要显式命名**它（没有隐式拷贝），并且这条 pass 需要有相机。

§3.3 / §3.4 / §3.5 三个例子**也是编译过的**：`tests/test_graphics/GuideExamplePasses.cpp` 是它们的可编译副本，
`scripts/check_doc_symbols.py` 逐条核对语句（§3.1 用的同一套机制；这三个例子都需要设备和窗口，只在编译期校验）。

```cpp
// example: tests/test_graphics/GuideExamplePasses.cpp
using namespace vn::graphics;

// ① 离屏目标：一张 RGBA8 彩色 + D24 深度。
auto scene_rt = vn::make_shared<RenderTarget>();
scene_rt->setName(u8"scene_rt");
scene_rt->attachColor(RenderTarget::ColorFormat::RGBA8);
scene_rt->attachDepth(RenderTarget::DepthFormat::D24);
scene_rt->setSize(surface_w, surface_h);

// ② 场景 pass：画进 scene_rt。order < 0 ⇒ 先于主 pass 执行。
PassDesc scene_pass;
scene_pass.name          = u8"scene_into_rt";
scene_pass.kind          = DrawKind::Scene;
scene_pass.order         = -1;                                  // -1 < 0：排在主 pass 之前
scene_pass.camera        = camera;
scene_pass.content       = scene;
scene_pass.target        = Target::explicitTarget(scene_rt);
scene_pass.attachments   = AttachmentPolicy(vn::Color(26, 26, 31).toLinear(), true); // 自己是第一笔：清色 + 清深度，颜色用 vn::Color 0..255 构造
scene_pass.state.depth   = DepthPolicy::TestAndWrite;             // 不透明内容：测 + 写
scene_pass.output        = Output::wholeTarget(u8"SceneColor"); // 命名输出（每帧进名字表）+ 对象级承诺：它是这张 target 的唯一写者

// ③ 合成 pass：作为**窗口 pass**（target 留默认 ⇒ 画进窗口），order 0。
PassDesc compose_pass;
compose_pass.name          = u8"compose_to_window";
compose_pass.order         = 0;
compose_pass.kind          = DrawKind::Fullscreen;
compose_pass.camera        = camera;                            // 窗口 pass 的相机决定窗口视角
compose_pass.program       = fullscreenCopyProgram();            // 画面是**命名**的：纯拷贝用 SDK 的这个程序
compose_pass.inputs        = { ImageInput::byTarget(scene_rt) };   // 声明的输入：这条线就是这张 target

// 一个计划，两行：一条 pass 读另一条产出的名字，整份校验通过才生效 —— 答案是三态的值。
const PlanResult applied = engine->applyPlan(Plan{ { scene_pass, compose_pass } }, scope, PlanScope::Merge);
return applied;
```

想把它变成**右下角画中画**（而不是全屏），在提交前给合成 pass 一个子视口即可：

```cpp
compose_pass.viewport = vn::graphics::Viewport{ surface_w - 320 - 8, 8, 320, 180 };
// 已经提交过就重述计划（同名原地更新）：engine->applyPlan(engine->plan(), scope, PlanScope::Merge)
```

这条子视口只决定"画在哪"：画面的**形状**是相机自己的（一台相机 = 一张画面，见 `Camera`），所以给这条 pass
一个子视口时，也把它的相机设成那块矩形的形状（`compose_camera->setAspect(320.0 / 180.0)`）—— 否则引擎会在
编译期报"pass 的矩形与相机的画面形状不一致 = 画面被拉伸"。同一台相机要同时全屏呈现 + 画中画，就用两台相机
（各自一个形状），或者两条 pass 各画进与相机同形的一块矩形。

| pass | 相机 | renderTarget | order | 清屏 | 深度 | 输出/输入 |
| --- | --- | --- | --- | --- | --- | --- |
| `scene_into_rt` | `camera` | `scene_rt` | -1 | 是（清色+深） | `TestAndWrite` | 输出 `SceneColor` + 承诺 `scene_rt` |
| `compose_to_window` | `camera` | 无（= 窗口） | 0 | 否（默认） | 默认（只清/画覆盖层） | 输入 `SceneColor` / `scene_rt` |

### 3.4 例：纯手动 4 pass —— 手搭一条延迟管线

（同样是 `GuideExamplePasses.cpp` 里的编译副本，见 §3.3 的说明。）

```cpp
// example: tests/test_graphics/GuideExamplePasses.cpp
using namespace vn::graphics;

// ① 规范 G-buffer：告警里说的 4 张彩色附件（base colour / 八面体法线+粗糙度+金属度 /
//    emissive+遮挡 / view position）+ D24 深度，全部 16F。几何 program 必须写这 4 个输出。
//    打包契约只有一家：shaders/vine_gbuffer.glsl（写侧 encode、读侧 decode 在同一文件）。
//    附件 0 装**基础色**（不是漫反射项），附件 1 的 rg 是八面体法线、b/a 是 roughness/metallic；
//    反射率 f0 **不存**：两条路径都用 mix(0.04, base, metallic) 推 —— 存派生值是两条路开始分歧的起点。
//    附件 2 的 rgb 是自发光（HDR，所以这张升到 16F），a 是遮挡因子（只缩放 ambient，直接光不受）。
//    位置的 w 是**契约的一半**：写过的像素写 1（清除留下的透明黑是 0），光照 program 用它区分
//    "背景" 与 "几何"；距离判据做不到 —— 相机贴住的像素视图位置就是 ~0（2026-09-25 修）。
auto gbuffer = defaultGbufferTarget(width, height);

// ② G-buffer pass（order < 0）：一个场景遍历写 MRT。
auto gbuffer_program = defaultGbufferGeometryProgram();
PassDesc gbuffer_pass;
gbuffer_pass.name            = u8"gbuffer";
gbuffer_pass.order           = -3;
gbuffer_pass.kind            = DrawKind::Scene;
gbuffer_pass.camera          = camera;
gbuffer_pass.content         = scene;
gbuffer_pass.target          = Target::explicitTarget(gbuffer);
gbuffer_pass.program          = gbuffer_program;   // 场景 pass 也可以带自己的 program
gbuffer_pass.output          = Output::wholeTarget(u8"GBuffer"); // 唯一写者 ⇒ 承诺整张 target

// ③ 延迟光照 + 前向透明的共同落点：一张离屏 composite，它**借** G-buffer 的深度，
//    于是不透明场景只光栅化一次，前向内容能正确地被不透明物体遮挡。
gbuffer->setDepthPromotion(false);               // 不把深度提升为可采样（省一次布局往返）
auto composite = vn::make_shared<RenderTarget>();
composite->setName(u8"composite");
composite->setSize(width, height);
composite->attachColor(RenderTarget::ColorFormat::RGBA8);
composite->shareDepth(depthViewOf(gbuffer));     // 借深度（也可以由那条 pass 自己声明：PassDesc::depth_view）

// ④ 全屏延迟光照（带 program）：读 G-buffer 的全部彩色附件，写进 composite。
PassDesc light_pass;
light_pass.name          = u8"deferred_lighting";
light_pass.order         = 0;
light_pass.kind          = DrawKind::Fullscreen;
light_pass.camera        = camera;                  // program 路径**必须**有相机
light_pass.target        = Target::explicitTarget(composite);
light_pass.inputs        = { ImageInput::byTarget(gbuffer) };   // 读整捆：program 按 binding 自己挑
light_pass.program       = defaultDeferredLightProgram();

// ⑤ 前向透明：不清屏（压在光照结果上），只测深度不写。
PassDesc forward_pass;
forward_pass.name          = u8"forward_transparent";
forward_pass.order         = 1;
forward_pass.kind          = DrawKind::Scene;
forward_pass.camera        = camera;
forward_pass.content       = transparent_scene;
forward_pass.target        = Target::explicitTarget(composite);
forward_pass.attachments   = AttachmentPolicy::drawOver();
forward_pass.state.depth   = DepthPolicy::TestOnly;
forward_pass.output        = Output::wholeTarget(u8"Composite");

// ⑥ 呈现：把烘好的 composite 拷到窗口（窗口 pass，target 留默认）。
PassDesc present_pass;
present_pass.name          = u8"present";
present_pass.order         = 2;
present_pass.kind          = DrawKind::Fullscreen;
present_pass.camera        = camera;
present_pass.program       = fullscreenCopyProgram();
present_pass.inputs        = { ImageInput::byTarget(composite) };

// 四条声明一个计划：名字是身份，差分由引擎做（新增 / 同名原地更新 / 消失的移除）。
const PlanResult applied = engine->applyPlan(Plan{ { gbuffer_pass, light_pass, forward_pass, present_pass } }, scope, PlanScope::Merge);
return applied;
```

| # | pass | renderTarget | order | 清屏 | 深度 | 输出 → 输入 |
| --- | --- | --- | --- | --- | --- | --- |
| ① | `gbuffer`（场景，program override） | `gbuffer`（MRT 4 色 + D24） | -3 | 是 | `TestAndWrite` | `GBuffer` |
| ② | `deferred_lighting`（全屏 pass + program） | `composite` | 0 | 是 | 默认 | 读 `GBuffer`（整捆） |
| ③ | `forward_transparent`（场景） | `composite`（借 gbuffer 深度） | 1 | **否** | `TestOnly` | `Composite` |
| ④ | `present`（全屏 pass + `fullscreenCopyProgram()`） | 无（窗口） | 2 | 否 | 默认 | 读 `Composite`（整捆） |

要点：

- **顺序**：负数在窗口 pass 之前。G-buffer 必须在光照之前 ⇒ `-3`。
- **谁清屏**：每个 target 的**第一笔**清屏（`gbuffer` 清自己、`composite` 由④的 light 清），后面压上去的
  必须 `clear_enabled = false`。
- **深度**：不透明 `TestAndWrite`；压在不透明结果上的半透明 `TestOnly`；HUD/覆盖层 `Disabled`。这是 pass 的
  **策略**：内容自己用 `StateNode::setDepth` 写过 depth 的命令不吃它（见 §2.2 的合并规则与
  `resolveRenderState`）。
- **MRT**：目标侧 `attachColor()` 调四次；程序侧输出按附件序号写；全屏 pass 的 program 会把源的每张
  彩色附件绑成纹理 0..N-1。

### 3.5 例：同样的几张图，用 builder 一次写成

（同样是 `GuideExamplePasses.cpp` 里的编译副本，见 §3.3 的说明。）

```cpp
// example: tests/test_graphics/GuideExamplePasses.cpp
using namespace vn::graphics;

// 请求是一个值：写它，交给静态 build。
BuiltinPipelineDesc options;
options.content = scene;
options.camera  = camera;

// 结构只有两选：forward / deferred。阴影**有两半** —— 哪盏灯要投影由灯说（`Light::setCastShadow()`），
// 这张画面要不要显示由配方说（`options.shadows`，默认 true；false 则不建 pass、不挑灯、也不报缺口）。
// 预设为内容里第一盏可建的方向光/聚光建一条 depth-only 的 shadow pass；第二盏投射灯与点光没有图，会在
// 诊断通道里各报一条（见 §4.3）。
// `options.samples`（仅 forward）把画面改成离屏多重采样、再用 present 拷贝上屏（见 §3.20）。
options.path = ShadingPath::Deferred;
options.offscreen_width  = 0;          // 0 = 用当前 surface 尺寸，未知时回退 640x360
options.offscreen_height = 0;
options.gbuffer_program  = nullptr;    // 空 = 用内置的临时 G-buffer 几何 program
options.lighting_program = nullptr;    // 空 = 用内置的临时延迟光照 program
auto pipeline = BuiltinPipeline::build(engine, options);   // 拿到的就是这条链：后面加叠层也找它
pipeline->resize(surface_w, surface_h, device_pixel_ratio);  // 同时管离屏 / 合成 target（device 像素）与 HUD 叠加（逻辑像素）

// 内容着色：必须**显式指定**程序。没有 shader preset 枚举，也没有兜底 ——
// 引擎默认用的是命名的 forward 程序（flat 是它的同一对 stage + `#define VN_FLAT 1`）。
// 这个默认值是**设备的帧那一半**的设置（一台设备可以驱动不止一个引擎），所以经 executor 设：
engine->device()->executor().setDefaultContentProgram(flatForwardProgram());   // 会话默认：没写 program 的 drawable 用它
engine->device()->executor().setDefaultContentProgram(forwardProgram());       // 回到默认前向着色

// 离屏 + 画中画（内部就是 §3.3 的两个 pass）。注意最后那个矩形是 VIEWPORT ⇒ **device 像素**
// （surface_w 是逻辑像素，所以高 DPI 下要各自乘 dpr；见 RenderPass::setViewport）。
// 配方把两行声明到这条链上，不立刻提交：返回值只回答"声明是否被链收下"（角色冲突/空名时 false）；
// PiP 行以 `output_name` 为角色，之后通过 `pipeline->pass(u8"preview")` 取它的声明，再用 `restate()` 重锚。
if (!addOffscreenToScreen(*pipeline, camera, scene, u8"preview", 512, 288,
                          RenderTarget::ColorFormat::RGBA8,
                          RenderTarget::DepthFormat::D24,
                          Viewport{ viewport_x, viewport_y, 320, 180 })) {
    return nullptr;
}

// 也可以自己加 HUD：叠层是**内容对象**（自己带 scene + 取景相机 + 盒子），画的是一条普通 pass 声明。
auto gizmo = vn::make_shared<AxisGizmo>();
gizmo->setSourceCamera(camera);
gizmo->onSurfaceResized(surface_w, surface_h);
PassDesc hud;
hud.name = u8"axis_gizmo"; hud.stage = PassStage::Overlay; hud.order = 10;
hud.camera = vn::sptr<Camera>(gizmo->camera());
hud.content = vn::sptr<Scene>(gizmo->content());
hud.viewport = gizmo->boxViewport();
hud.attachments = AttachmentPolicy::depthOnly(); // 画在上面的画面保留，盒子里的深度归箭头自己
hud.state.depth = DepthPolicy::TestAndWrite;     // 所以三根轴像实体一样互相遮挡
// 叠层自己更新（FrameUpdate）：注册给链，链在每帧之前调 gizmo->onFrame(context) 镜像源相机朝向。
// 登记是**声明**：加叠层也是往链的同一张行表里放一行，由下表这次 apply 一起提交
// （所以叠层可以读后面那条 pass 发布的名字）。
pipeline->addOverlay(u8"gizmo", gizmo.get(), hud);
if (!pipeline->apply().applied()) { return nullptr; }

return pipeline;
```

**手动 vs builder 对照**

| 你要做的事 | 手写 | builder |
| --- | --- | --- |
| 主窗口 forward | 一个无 target、order 0 的 `RenderPass` + 相机 + 内容 | `build(Forward)` |
| 延迟管线 | §3.4 的 6 步（target / 4 个 pass / program / 借深度） | `build(Deferred)` |
| G-buffer 布局与 program | 自己 `attachColor` × 4 + 写 MRT program | `defaultGbufferTarget()` / `defaultGbufferGeometryProgram()` |
| 离屏 + PiP | §3.3 + `setViewport()` | `addOffscreenToScreen(chain, ...)` |
| 尺寸跟随窗口 | 逐个 `setSize()` | `PassChain::resize(w, h)` |
| 任意自定义 pass | `engine->applyPlan(Plan{ { desc } })`（`PassDesc` 数据，§3.13） | `builder.addPass(desc, role)` |

### 3.6 例：HUD 叠加与"叠加场景"

- **HUD**：`AxisGizmo` / `FpsOverlay` 是**内容对象**（自带 scene、取景相机与盒子），画它们的是一条 HUD 档的
  pass 声明（`stage = Overlay`、不洗屏、`state.depth = Disabled`），而"每帧自己更新"是对象实现 `FrameUpdate`
  ——配方自己就这么声明（`BuiltinPipelineDesc::gizmo` / `fps`）。访问路径只有一条：角色常量 + 一次查找——
  `overlayContent(BuiltinPipeline::kGizmoRole)` 拿对象（摆位、尺寸、内容），`pass(BuiltinPipeline::kGizmoRole)`
  拿 pass（可见性开关读的就是它的 `enabled`）；`resize()` 会顺带通知它们窗口尺寸并重述盒子。
- **半透明叠加场景**：`builder.setTransparentContent(overlay_scene)`。forward 下它是在主 pass 之后、
  同一窗口 pass 里**带深度**的一笔；deferred 下它先与不透明结果在离屏 composite 里合成再呈现 ——
  于是"半透明物体被不透明物体挡住"是正确的，而不是无深度地画在最上面。

### 3.7 pass 接线：一份声明，四种身份

一个 pass 读什么，写在**一个有序列表** `PassDesc::inputs` 里：每个条目只声明**一种身份**，由你手里有什么决定。
解析、调度边、接线检查、帧表和 `Plan::describe` 读的都是这**同一个列表的同一个顺序**，所以一条线声明一次、
解析一次、报一次。

| 你手里有 | 写法 | 谁检查它 |
| --- | --- | --- |
| 自己的 `RenderTarget` | `ImageInput::byTarget(t)` | 编译期接线（对象恒可检查） |
| 生产者的 `ImageRef`（某一张附件） | `ImageInput::byImage(ref)` | 编译期接线（未 bind 报 `image_unbound`） |
| 一个发布名、宿主绑定、transient | `ImageInput::byName("X")` | `applyPlan` 校验（plan 无帧，只能查名字）+ 帧解析 |
| 导入贴图 | `ImageInput::byTexture(tex, sampler?)` | 不需要生产者 |

- **粒度**：`byImage` 到**某一张附件**（`ImageRef` 带颜色/深度与附件号），`byTarget` / `byName` 是**整捆**
  （带 program 的全屏 pass 读的就是整捆）。全屏 ABI：source 的彩色附件占 `binding 0..C-1`、depth 跟随，
  导入图按**声明顺序**填程序里已经声明的其余 sampler binding（升序）；数量对不上由后端拒绝并报一次，
  不会静默绑错图。
- **名字是晚绑定的身份，也是备选列表**：声明多个 `byName` 时按顺序解析，第一个解析成功的就是它读的，其余不报错；
  全都解析不出来才报一次 `engine.compile.input_not_produced`。
- **导入贴图的采样状态属于这次声明**：同一张纹理在不同 pass（或同一 pass 的两次声明）可以用不同的 wrap/filter/mip
  设置；不写 sampler 时用后端的输入采样器。后端的上传仍按 `(texture, revision)` 共享，sampler 按状态值缓存。
  - **采样器有两个设备上限**：`lod_bias` 会被夹到设备报告的 `Capabilities::limits.max_sampler_lod_bias`
    （`anisotropy` 同理，夹到 `max_anisotropy`）；每个不同的状态值占一个设备采样器，超过
    `Capabilities::limits.max_sampler_count` 的状态会被拒绝（`vk.content.sampler_skipped`），该槽回落到默认采样器。
    非有限值或 `min_lod > max_lod` 的状态同样被拒绝——它们无法合法交给驱动，写错不会被悄悄改写。
  - **cube 也能作 pass 输入**：`byTexture(cube)` + 程序在该 binding 声明 `samplerCube`（上传/绑定都按
    kind 走，建六层 cube view）；不完整的 cube 会绑**白 cube**并报一次。材质贴图路径同样支持 cube
    （`Material::setTexture(TextureSlot::BaseColor, cube)`，demo 天空盒即此路径）。
- **一条线不要写两遍**：`byName("X")` 和 `byTarget(同一张)` 同时写就是**两个输入**——旧的三字段设计正是
  这样让名字被静默丢弃，而校验、调度和帧表又各自读到不同答案。
- 帧表把每个条目拼成可读文本：`name:X` / `target:X` / `image:label#N` / `texture:D2 WxH`
  （`ImageInput::description()`），所以按对象声明的输入（shadow 贴图、MRT 某一附件）也看得见。

**帧编译**（`PassTable::compile`，`RenderEngine::frame` 每帧跑一次）校验结构，并把每个问题**只报一次**
（同一句话在下一帧不重复；消失后再出现算新情节）：

| 检查 | 什么时候报 |
| --- | --- |
| 同一张图被两个 pass 声明为输出 | 两个不同 pass 声明同一 (target, 附件)；同名不同 target 走名字侧 |
| 消费者声明了输入，但本帧没人产出 | 该图没有生产者/生产者排在其后/生产者禁用 |
| 全屏 pass 完全没有可用输入 | 没声明任何输入（图像 / target / 名字都没有，它没有东西可采样） |
| 全屏 pass 没有 program | 它的画面是**命名**的（没有隐式拷贝），所以没有 program 就永远不画 ⇒ 报一次 |
| 全屏 pass 有 program 但没有相机 | 全屏路径必须先建 view（光源也按这个 view 空间推），否则一个像素都不画 |
| 承诺的是"这个 pass 并不画进去的 target" | 声明与 `renderTarget()` 对不上（报在真实的那条线上） |

### 3.8 自己写 shader：location 契约与绑定顺序

**单 pass 还是多 pass 与这件事无关**：只看这个 pass 有没有 program —— 场景与全屏都写
`PassDesc::program`，它的含义由 pass 的 `kind` 决定：场景 pass 是覆盖每条命令自己的 program，
全屏 / 后处理是它画那个三角形所用的 program。

**先分清三个数字**（后文只用这三个词）：

| 词 | 是什么 | 谁决定 |
| --- | --- | --- |
| **通道 location** | 你在 Geometry 里填的编号，也就是 `Geometry::attributes_` 的键 | **你**：`setPositions` 0、`setNormals` 1、`setTexcoords2`/`setTexcoords3` 8（**同一个槽的两种宽度**）；自定义通道 `addBuffer(L, …)`，L ≥ 3 且 ≠ 8 |
| **shader location** | shader 里的 `layout(location = N)` —— 下表比的就是它 | **写 shader 的人**：内建与自定义 program 用同一套模块契约（0 / 1 / 2 / 8） |
| **数组下标 = Vulkan binding** | 喂入列表里的位置（`VkVertexInputBindingDescription.binding`） | **后端**；你既不写、也看不到，GLSL 里没有这个概念 |

**走哪条路径由 pass 决定，不由 geometry 决定** —— 同一个 geometry 可以在 A pass 走内建、在 B pass 走自定义：

| | 内建路径 | 自定义 program 路径 |
| --- | --- | --- |
| 触发条件 | 该 draw 的 program 为空 | `PassDesc::program` 给了 program |
| program 谁提供 | 内容的**默认 program**（`RenderEngine::setDefaultContentProgram`，默认 `forwardProgram()`） | 宿主自己写的 `ShaderProgram` |
| shader location 从哪来 | **模块契约的编号**（0/1/2/8，见下表） | **通道 location 一一对应**（canonical 的 0/1/2/8 也是常量） |
| 顶点数据从哪取 | 固定 `buffer(0)` / `buffer(1)` / `buffer(2)` / `buffer(8)` + 自定义通道 | **完全相同**（两条路径取的是同一批数据） |
| 换路径时重建 | 按新的 `PipelineKey` 取/建管线；几何与缓冲不动 | 同左（唯一例外见下面的边角表） |
| 同一份 program、布局不同 | —— | **两条不同的管线**（cache key = program + layout） |

**shader location 只有一套编号**（逐通道对照；binding 那列是后端排的）：

| 通道 | 通道 location（你在 Geometry 填的） | `layout(location=…)`（两条路径相同） | 数组下标/binding |
| --- | --- | --- | --- |
| 位置 | 0 | **0** | 0 |
| 法线 | 1 | **1** | 1 |
| 颜色 | 2 | **2** | 3 |
| texcoord | **8** | **8** | 2 |
| 自定义 | L ≥ 3 且 ≠ 8 | **L**（内建 set 不声明它，喂了也不被读） | 4+i |

> texcoord 槽在 SDK 侧只陈述**宽度**，**用途属于采样器**（`Geometry` 从不下结论）：`setTexcoords2`（2 分量）、`setTexcoords3`（3 分量）、`texcoordComponents()` 查宽度。唯一的解释者是**引擎自己的 forward 程序**（`forwardProgram()`）：
>
> | 槽宽度 | 内建 forward 程序的读法 | 采样器 |
> | --- | --- | --- |
> | 2 | UV 对 | `sampler2D`（材质纹理必须是 2D；否则**报一次** + 绑白色 2D） |
> | 3 | cube **方向** | `samplerCube`（材质纹理必须是 cube；否则**报一次** + 绑白色 cube） |
>
> 所以"同一个 3 分量通道"配自定义 program 完全可以读成体积坐标（`sampler3D`）——引擎不拦；将来真加 volume，内建 forward 程序要改成**按纹理种类**选变体（宽度名照样成立）。

> **一套编号（2026-09-13 起）**：引擎自己的 location 就是唯一的 location 契约（0 位置 / 1 法线 / 2 颜色 / 8 texcoord）。
> 以前内建路径用的是参考后端内建 set 的密集编号（texcoord 在 2、颜色在 **6**），所以按那套习惯写的 shader 在自定义
> program 路径上会**静默读错**——那条路已经删掉了：现在没有任何一条路径按那套编号绑定。 <!-- drift-ok -->

自定义通道**沿用自己的源 location**（转发范围 `L ≥ 3 且 L ≠ 8`）——保留规则来自早期那套 0..11 密集编号
（避开才不撞号）；即使现在只剩一套编号，这个规则也不变（`L == 8` 的通道不转发）。

> 另一个常见误记：`enableArray("vn_TexCoord0", …, 8)` 里的 **8 是数组下标（喂入顺序里的位置，= Vulkan binding）**，
> 不是 `layout(location=)`。数组下标与 shader location 是两套数字。

**四个 canonical location 为什么是 0 / 1 / 2 / 8**：自定义路径下“通道 location = shader location”，而自定义通道的转发范围是
`L ≥ 3 且 L ≠ 8` —— 所以 canonical 只有 `0/1/2` 三个位置能用，texcoord 必须去 `≥ 3` 区里占一个**保留号**：

| 位置 | 给谁 | 为什么是这个号 |
| --- | --- | --- |
| 0 / 1 | 位置、法线 | 最常见的顶点属性序号；只读位置/法线的 shader 最易复用 |
| 2 | 颜色 | `< 3` 的最后一个空位（本模块的 set 用 `vn_Color`(2) 与 `vn_TexCoord0`(8)，见上面的表） |
| 8 | texcoord | `≥ 3` 里由模块**显式保留**：通道 location == 8 的通道**不转发**，用户占不掉它（`Geometry::kTexCoordLocation`） |
| 3..7、9.. | 自定义通道 | 全留给你 |

**怎么写**（Geometry 侧只选 location，其余全自动）：

```cpp
// 自定义通道：L >= 3 且 != 8，分量数决定数组类型/格式（1→float 2→vec2 3→vec3 4→vec4）
geometry->addBuffer(5u, AttributeChannel::packed(tangent_scalars, 3u));
geometry->addBuffer(9u, AttributeChannel::packed(tint_scalars,    4u));
```

```glsl
layout(location = 0) in vec3 inPosition;   // 位置（固定）
layout(location = 1) in vec3 inNormal;     // 法线（固定；缺失时由位置推导）
layout(location = 2) in vec4 inColor;      // 颜色（固定）
layout(location = 8) in vec2 inUV;         // texcoords（固定；模块保留的 location）
layout(location = 5) in vec3 inTangent;    // 自定义：就是 Geometry 的 loc 5
layout(location = 9) in vec4 inTint;       // 自定义：就是 Geometry 的 loc 9

layout(set = 0, binding = 0) uniform VineMaterialBlock { /* 与内建路径同一个材质值 */ };
layout(set = 0, binding = 1) uniform sampler2D vn_baseColorMap;  // 五槽之一（1–5），需 VN_TEXTURED
layout(push_constant) uniform PC { /* 顶点阶段 128 字节 */ };
```

**四件要自己对齐的事**（多数错了是静默的）：

| 事项 | 规则 | 错了会怎样 |
| --- | --- | --- |
| location 覆盖 | shader 只能声明 geometry 真有数据的 location | 声明了没有的 ⇒ 不喂数据：Vulkan 合法、读到未定义值、**无任何诊断** |
| 分量数 | geometry 的 3 分量 ↔ shader 的 `vec3` | 两边都能接受，只在绘制时表现为“属性读错/缺失” |
| 反方向 | 数组喂了、但管线不声明那个名字 | 报一条 `ContentSkipped` 的 Warning（`vertex binding '%s' (array %zu, %s) was not matched by the pipeline…`） |
| 绑定顺序 | **不用管、也改不了**：后端按**几何自己的通道顺序**（location 升序）排 binding；你能控的只有 location | 机制与理由见后端设计页（[`.ai/design/vk-backend.md`](../../.ai/design/vk-backend.md) F5） |

**边角**：

**后端侧的事**（绑定下标怎么算、变体与缓存怎么组织、切路径要不要重建、编译失败怎么答）不在这里重复——
唯一权威是后端文档：

> [`.ai/design/graphics-shader-params.md`](../../.ai/design/graphics-shader-params.md)（L0/L1 块与打包）、
> [`.ai/design/vk-backend.md`](../../.ai/design/vk-backend.md) §3.1.5（vk 侧的服务与拒绝）。

**内建 program 的 GLSL 从哪来**（自己写 shader 时想对照/改写它们）：

| 内容 | 位置 |
| --- | --- |
| 内建前向着色（引擎默认内容程序，`forwardProgram()`；同一段文本 + 一个 `#define` 出 `flatForwardProgram()` / `unlitForwardProgram()` / `normalsForwardProgram()` 三种查看模式，见 `vn::graphics::ShadingMode`，线框 = 无光照 + `PassDesc::state.polygonMode = PolygonMode::Line`） | `src/viz/graphics/shaders/builtin_forward.*` |
| 延迟管线的 G-buffer 几何 / 全屏光照 | `src/viz/graphics/shaders/builtin_gbuffer.*` / `builtin_deferred_lighting.frag` |
| 天空盒（`skyboxProgram()`，无光照 cube map 方向采样） | `src/viz/graphics/shaders/builtin_skybox.*` |
| 纯深度（`depthOnlyProgram()`：内容自己的顶点段 + 一个**不写任何输出**的片元段；阴影 pass 用它，深度图没有颜色附件） | `src/viz/graphics/shaders/builtin_depth.frag` |
| 全屏三角形顶点段 / 纯拷贝（`fullscreenVertexProgram()` / `fullscreenCopyProgram()`） | `src/viz/graphics/shaders/builtin_fullscreen.vert` / `builtin_fullscreen_copy.frag` |

**命名规则**：`builtin_<角色>.<阶段>`，例如 `builtin_deferred_lighting.frag`。`builtin_` 前缀是"这段文本归引擎"
（宿主自己的 shader 永远不会出现在这个目录里），角色是**渲染器**的词（`forward` / `gbuffer` / `deferred_lighting` /
`skybox` / `fullscreen_copy` / `fullscreen`，也是别的引擎里同一个位置会有的词），阶段就是后缀 —— 角色里不重复阶段或
目标（`gbuffer` 已经说了它写 G-buffer，不必再写 `_geometry`），也不带产品名或 C++ 的词（`vn_` / `vsg_` /
`std_forward` 都试过并改掉了：后者读起来是 `std::forward`）。生成常量按同一条规则推导
（`builtin_forward.vert` → `kBuiltinForwardVert`），**内建 program 也叫这个名字**（`builtin_forward`，同一份文件
出多个 program 时加后缀：`builtin_forward_flat`、`builtin_forward_unlit`、`builtin_forward_normals`、
`builtin_deferred_lighting_shadowed`），所以一条报出 program
名的 diagnostic 直接告诉你去读哪个文件。默认管线的 pass 用**角色词**（`gbuffer` / `deferred_lighting`，见
`BuiltinPipeline::build`）而不带前缀：一个 pass 画的是**宿主给它的** program，管它叫"内建"是错的。

**所有 GLSL 都归 SDK**：后端**没有**自己的 shader 目录（曾经有，2026-09-13 收回来了），它只决定怎么编译和绑。
| 文件怎么进二进制、怎么加一个、有哪些门禁 | [`.ai/design/graphics-shader-params.md`](../../.ai/design/graphics-shader-params.md) §3.3；`cmake/VineEmbedShaders.cmake` / `scripts/vn_shader_check.sh` |

> 这些 shader 是**真文件**（不是 C++ 字符串）：改了 `.glsl` 直接重编，`bash scripts/vn_shader_check.sh`
> 会先把每个 shader（含各 define 变体）过一遍 glslangValidator，再核对嵌入副本与文件是否逐字节一致。

### 3.9 颜色空间：内部一律线性，编码只发生在两头

引擎**整条管线都在线性光里**：`vn::core::Colorf` 的通道是线性值，材质、灯光和 shader 里每一次乘加都发生在
线性值上，G-buffer 与离屏 target 存的也是线性值（`RGBA16F`/`RGBA32F`，或者 `*_UNORM` 的 8 位）。
**没有任何一个内建 program 自己套 gamma**（`builtin_*` 里没有"输出前 pow(1/2.2)"这种代码）——
编码和解码只发生在管线的**两头**，而且两头都在硬件里：

| 编码发生在哪 | 谁做 | 宿主怎么参与 |
| --- | --- | --- |
| 纹理读入（sRGB → 线性） | 采样器（硬件） | 把颜色贴图的 `vn::imaging::PixelFormat` 声明成 `*Srgb` 拼写 |
| 窗口写出（线性 → sRGB） | 输出的 surface 格式（硬件） | 不用做事：窗口 target 的格式由后端按 surface 的实际格式决定（本机是 `B8G8R8A8_SRGB`） |
| 离屏 target | ——（不编码） | `RenderTarget::ColorFormat` 取线性拼写：`RGBA8` 在后端投影成 `R8G8B8A8_UNORM`；浮点格式没有 sRGB 拼写 |

**这张表就是显示管线的全部**（`graphics-rendering.md` §2.14、[ADR](../../.ai/decisions/ADR-2026-11-26-linear-light-is-encoded-by-the-target-format.md)）：
离屏 8 位 target 存的是**线性值**，所以它是**数据格式**（遮罩、权重、像素测试要比的字节）；要给人看的图、又必须过一道离屏
target 时用 `RGBA16F`，到窗口写出那一步才由硬件编码。三个后果：暗部在这 8 位里会 banding（线性 0.5 编码后是 188，暗部
只占很少的码值）；**没有 tonemap / exposure** —— 超过 1 的线性值在写窗口时被裁掉，要"风格"就自己提供一个全屏 program
（`fullscreenCopyProgram` 的注释就是这么说的）；**回读拿到的是存储的字节**，不是窗口上的样子 —— 两者差的就是这条传递函数，
所以在 8 位离屏 target 上做的像素比较是在比数据，不是在比用户看到的画面。

于是宿主只有一个问题要回答：**这条路里的字节是"颜色"还是"数据"**。
* 是颜色（albedo、emissive、天空盒、环境贴图 —— PNG/JPG 的字节本来就是 sRGB 编码的）⇒ 声明成 `*Srgb`。
* 是数据（法线、粗糙度、金属度、遮罩 —— 它们不是"给人看的亮度"，不能被解码）⇒ 声明成 `*Unorm`。

说错的两个方向都是**静默**的，症状都是"整体差一个 gamma"：

**"给一个颜色"只有一个说法：`vn::core::Colorf`（线性值）**。宿主手里的 8 位颜色是 sRGB 编码的（调色板、PNG、
`QColor`、主题表都是这个），所以两个颜色类型之间只有一对转换，而且名字里带方向：

| 你手上的值 | 引擎要的 | 写法 |
| --- | --- | --- |
| `Color(51, 51, 51)`（sRGB 字节，#333333） | 线性光 | `Color(51, 51, 51).toLinear()` ≈ (0.0331, …) |
| `Colorf(0.5F, …)`（线性光） | 8 位 sRGB | `Colorf(...).toColor()` = **188**，不是 128 |

* **清屏色也是线性值**：`AttachmentPolicy::color` / `AttachmentPolicy::extra_colors` 都取
  `Colorf`，后端不再 `/255`。默认清屏色是"#333333 在屏幕上看起来的样子"解一次
  （`AttachmentPolicy::defaultClearColor()`），所以窗口背景就是设计师写下的那个灰。
* **alpha 不参与编码**：它是覆盖率，两个方向都只是 `/255` 与 `×255`。编码 alpha 会让每一次混合与透明读回全错。
* **“反色”是两个数**：`Colorf::inverted()` 补的是**光**（`1 - channel`），`Color::inverted()` 补的是**屏幕上的样本**
  —— 线性 0.2 的反色是 0.8，而它显示出来的那个灰（#333333）的反色是 #cccccc = 0.6039 的线性光。要屏幕上的反色，
  走 `toColor().inverted().toLinear()`。就地版是 `invert()`（与 `Matrix4x4` 的 `invert()` / `inverted()` 同一对约定）。
* **插值就是 shader 里的 `mix`**：`Colorf::lerp(from, to, t)` 逐通道插值，alpha 一起淡，`t` 不夹紧。黑白中点是
  **0.5 的光（188）**，不是 128 —— 淡入淡出发生在光上，不在屏幕的样本上。
* **常用颜色有名字**：`Colorf::kWhite` / `kBlack` / `kTransparent` / `kRed` / `kGreen` / `kBlue`（与 `Color` 同名同义）。
  只收这几个是因为它们的**数字与空间无关**（0 与 1 是 sRGB 曲线的定点）；灰不行，所以没有预设灰。
* **颜色的文本只有一种语法**（CSS hex：`#rgb[a]` 与 `#rrggbb[aa]`）：`Color::toString()` 写出（不透明时**不带**
  alpha 对，所以一个值只有一份文本），`Color::parse()` 读入（3/4/6/8 位、大小写都收；短式逐位重复，`#CCC` 就是
  `#CCCCCC`；失败返回空的 `std::optional`）。文本永远属于**编码那一半** —— 要给线性值写文本，先 `toColor()`
  （线性 0.5 是 `#bc0000`，不是 `#800000`）；`0xRRGGBBAA`、`rgba(...)`、2/5/7 位这类拼法一律不接受。
* **打包整数的顺序写在名字里**：`Color(uint32_t)` 是 `0xRRGGBBAA`，`Color::fromArgb()` 是 `0xAARRGGBB`（Qt
  `ARGB32` / Win32 `ARGB`），`Color::fromBgr()` 是 `0x00BBGGRR`（Win32 `COLORREF`，高字节忽略、结果不透明）。
  同一个 `0x80FF0000` 在前两种里是**两个颜色** —— 所以入口按顺序命名，不做通用移位。
* 曲线是 **sRGB 分段曲线**（IEC 61966-2-1），不是 `pow(x, 2.2)`：两者在中间调差两个量化级（128 解码成 0.2159，
  不是 0.2195），差得出来的那点"略微偏亮"就是它。
* 帧报表把空间写出来：`clear=linear(0.033,0.033,0.033,1.000)` —— `rgba(...)` 那种写法在两种空间下都读得通，
  正是这一轮要消灭的歧义。

再回答第二个问题：**这一帧里的颜色给对了空间吗**。宿主调色板里的字节直接 `/255` 交给引擎（而不是
`toLinear()`），画面就**亮一个 gamma**，而它和"颜色图声明成 `*Unorm`"是同一个错误的两种写法。

| 说错的方向 | 症状 | 为什么 |
| --- | --- | --- |
| sRGB 颜色图声明成 `*Unorm` | 画面**偏亮、发灰** | 编码过的字节被当成线性值（线性 0.2 ≈ 编码 0.48） |
| 线性数据图声明成 `*Srgb` | 画面**偏暗** | 采样器把数据当颜色解码了一遍 |

**这个声明不是注释，是真起作用的**：后端把 `Rgba8Srgb` 映射成 `VK_FORMAT_R8G8B8A8_SRGB` 上传
（格式映射在 `gfx_backend_vk` 的 `internal/` 里），采样器因此会解码。引擎**没有**运行时兜底 ——
它看不到文件名，只能看你给的格式。

| 契约 | 写在哪 |
| --- | --- |
| 浮点颜色是线性值；8 位颜色是 sRGB 编码，两者只由 `toLinear()` / `toColor()` 往来 | `vn::core::Colorf` / `vn::core::Color` 的类注释 |
| 颜色文本是 CSS hex（`#rgb[a]` / `#rrggbb[aa]`）；打包整数的顺序写在入口名字里 | `vn::core::Color::toString` / `parse` / `fromArgb` / `fromBgr` 的注释 |
| 清屏色是线性值（默认色写成它显示时的样子，解一次） | `vn::graphics::AttachmentPolicy` 的注释 |
| 颜色图 `*Srgb`、数据图 `*Unorm` | `vn::imaging::PixelFormat` 的文件注释 |
| target 格式是"投影"，离屏取线性拼写 | `vn::graphics::RenderTarget::ColorFormat` 的枚举注释 |
| 内建 program 不自己套 gamma | `vn::graphics::forwardProgram` 等工厂所在的 `sdk/vine/graphics/BuiltinShaders.hpp` 文件注释 |

**离屏 target 的格式是「通道数 × 数值族」，与颜色空间无关**：`ColorFormat` 一共九个值 = 1 / 2 / 4 个通道 ×
8 位 UNORM / 16 位浮点 / 32 位浮点（没有三通道值——没有任何 API 家族提供三通道彩色附件；也没有整数族，那需要
整数片段输出，是另一套 shader 契约）。产品直接对着它选：**灰度 / 覆盖率掩码用 `R8`**，**亮度、SSAO、深度切片用
`R16F` / `R32F`**，**速度缓冲、八面体法线用 `RG16F`**。着色器照旧写 `vec4`，附件只保留自己声明的通道，多出的分量被丢掉。

读回的两半规则不同（`colorBytesPerTexel` 就是那张表），而**答案是一个值**：`readColorImage` / `readDepthImage` 返回
`ColorReadback` / `DepthReadback`（`ReadbackResult<T>`）——`status`（`Ok` / `Unsupported` / `NotReady` / `Invalid` / `Failed`）
和它分类的那张图一起回来，`values` 只在 `Ok` 时有内容，所以被拒绝的读回不可能让调用者的旧缓冲区被当成这一帧的画面
（`.ai/design/graphics-rendering.md` 2.9、`ADR-2026-11-25-readback-answer-is-one-value`）：

* **8 位族一个通道一个字节**，所以一个 texel 是 1 / 2 / 4 字节——`R8` 的掩码和 `RGBA8` 的颜色一样能读回，`read.values.size()`
  等于 `width * height * 通道数`。按 `* 4` 去索引一个 `R8` 目标会读错步长（见 `.ai/design/graphics-rendering.md` `P4`）。
* **浮点族能画能采、暂时不能读回**：读回是「原样拷贝 texel、不做转换」，而一个字节数说不清半浮点/全浮点，所以
  `colorBytesPerTexel` 对这个族返回 `std::nullopt`，动词的答案是 `Unsupported`；浮点读回要等自己的解码器（不是把字节硬塞进 8 位契约）。
* **设备说不能建就是不能建**：后端在会话打开时问一次设备（彩色附件 + 可采样 + 可拷出三项都要），缺哪项就按名字拒绝那个
  target（`vk.target.color_format_unsupported`），不会先建再在 pipeline 里莫名其妙地失败。

仓库里**第一个按契约改过来的读者是 demo 自己**：`test_data/images` 的六张 JPG 天空面是颜色图，声明从
`Rgba8Unorm` 改成 `Rgba8Srgb` 后天空回到正确亮度（视口带 mean 122.7 → 80.8，门禁判据一行未动）——
读数与变异证明见 [`.ai/memory/graphics.md`](../../.ai/memory/graphics.md)（颜色空间那一条）。
完整形状、判据与"不做"的四条见 [`.ai/design/graphics-rendering.md`](../../.ai/design/graphics-rendering.md)。

### 3.10 省事的视图：`BuiltinPipeline` 是两条内建配方，`PassChain` 是可组装的链（appfw 的 `ViewerOptions` 是宿主那一层）

上面几节都是"自己搭链"。**图形层把"内建的两条配方"收进 `BuiltinPipeline`**（请求是 `BuiltinPipelineDesc`，
结果是 `PassChain`），但 `PassChain` 本身是**通用的**：`addPass` / `apply` / `setWindowPass` / `setPicturePass` /
`addTarget` / `rebindContent` 都在宿主手里，所以"自己搭"与"要一条现成的"用的是同一个句柄。宿主**建**它、
**采纳**它（`SceneView::setChain`），视图从此画的就是它 —— 视图自己不记配方，也没有"默认链"
这回事（不采纳就不画）。

> **名字的坑**：这个 `PassChain` **不是**图形 API 的 pipeline state（Vulkan 的 `VkPipeline`，通常叫 PSO）——它是**一条
> pass 链条的编译产物**（帧图编译的结果：谁画、按什么顺序、读谁写谁），一个视图/一块区一份。后端那种"管线状态"在本仓另
> 有一套：`gfx_backend_vk` 内部按 `PipelineKey`（`DrawState.hpp`：draw kind、程序与其 revision、顶点槽位
> （location + 分量数）、渲染通道兼容性、采样颜色/深度数、拓扑类…，键里还带 `ProgramVariant` 着色器变体）
> 缓存 `VkPipeline`；cull / 多边形模式 / 深度 / 混合都是动态状态命令，不进这个键。这些键是后端的实现词汇，
> 不在宿主 SDK 里。两个名字像，层次完全不同。

> 这一层往上的一整套（`Viewer` 管什么、一个视图的 surface 是谁、多窗口怎么办、基数关系）见
> [`render-views.md`](render-views.md) —— 那份是**模块说明**（架构图 / 类关系图 / 简单 demo），本文是逐个入口的参考。

```cpp
// 这个视图怎么画：选项 → 建 → 采纳（结构变了才有第二次建链）
vn::graphics::BuiltinPipelineDesc options;
options.path = vn::graphics::ShadingPath::Forward;               // 或 Deferred
// 挡（ShadingMode）不是配方字段：它是运行期样式，建完链后在链上调 setShadingMode（见下）。
options.gizmo.source_camera = view->camera();                    // 有源相机 = 有这个档
options.fps.enabled = true;                                      // 帧率读数档
options.content = view->scene();
options.camera  = view->camera();
view->setChain(vn::graphics::BuiltinPipeline::build(engine, options));

// 运行期：都是**那条链**上的开关/覆盖，零重建、零重新注册
vn::graphics::PassChain* chain = view->chain();
chain->setPassEnabled(BuiltinPipeline::kStatsRole, false);           // 就是那条 pass 声明的 enabled，经链的一次重述生效——没有这一档时如实拒绝 + 报一次
chain->setPassEnabled(BuiltinPipeline::kGizmoRole, true);
chain->setShadingMode(vn::graphics::ShadingMode::Wireframe);  // 见下

// 几何（改它**不重建**）：视图的画面就是它呈现的那块区 —— 尺寸归区（`RenderArea::resize` 一次扇出），
// 相机宽高比与管线尺寸都从它推；**不设** pass 的设备像素视口 ⇒ 全幅（要多幅画面自己给 pass 设子视口）
view->resize(w, h, dpr);                  // 只喂**表面**尺寸 + 比例；"这一块"是视图自己算的
                                          // （视图挂在表面上时这句转发给 RenderArea::resize，见 §3.11）
```

- **建链的选项 vs 链上的开关**：`PipelineRecipe`（appfw 的宿主面，落到 `BuiltinPipelineDesc`）回答"这条链**有没有**这个档、
  走哪条链"（变更 = 一次重建），`ViewStyle` 回答"现在画成什么样"（`setStyle` / `setShadingMode`，永不重建）。**"有没有"与"看不看得见"是两件事**：
  一条链没有读数档时 `setPassEnabled(BuiltinPipeline::kStatsRole, true)` 返回 false 并报出来（静默的开关最坏）。
  这个开关是给**叶子 pass** 的（没有任何别的 pass 读它的产出：HUD 档、背景）；结构 pass（阴影 / G-buffer / 光照 / 画面）
  由请求值选，不靠开关 —— 关掉生产者会让消费者绑在一条不再跑的 pass 上。`shadows`（这张画面显不显示阴影）与
  `samples`（画面画几个样本，仅 forward）也是**recipe 字段**：阴影图是被采样 pass 声明的输入，样本数是画面 target 的形状，
  改其中任何一个都 = 一次重建（View 页的两个按钮就是它们）。
- **档（`ShadingMode`）是 pass 属性，不是重建**：`Lit` 用内容自己的 program，`Flat/Unlit/Normals` 是同一段
  fragment 文本的另一个 `#define`（声明的 `program`），`Wireframe` 再加
  `PassDesc::state.polygonMode = PolygonMode::Line`。链自己用 `restate()` 把这一条差分交回计划（见 E-04）。**档不决定链**：
  一份 recipe 建哪条链只看 recipe 字段（`path` / `shadows` / `samples` / overlay 是否存在），所以"延迟请求 + 非 Lit 档"
  是一个**被拒绝**的请求（全屏画面没有几何可着色），不是一条悄悄改成前向的画面 —— 请求怎么写的，画的就是什么。
  链自己不再记"我是哪条链"：它只按结构回答 ——画面 pass 的 `kind` 是 `DrawKind::Scene` 才吃得了着色档；全屏画面
  （延迟光照、烘焙结果的特写）会如实拒绝，`PassChain::canExpress(mode)` 是不带副作用的那个问法（按钮的可用性问它）；
  想在**建链之前**问同一件事（默认画面的对齐、按钮变灰）就问建链器那一侧：`BuiltinPipeline::canExpress(path, mode)`。
  样本数同理：`BuiltinPipeline::canSample(path, samples)` 是"这条路径能不能画这么多样本"的问法（AA 按钮靠它变灰），
  `engine.recipe.samples_refused_on_deferred_path` 是同一个谓词的另一扇门。
- **重建之后谁把 style 搬过去**：`ViewStyle` 就是那份记忆（档 + 每个已声明 overlay 显不显示），`Viewer::setRecipe`
  在新链上重放整份 style —— 关掉的读数因此不会被重建点亮，"recipe 撤掉又装回来"的 overlay 也还记得自己关着。
  直接在链上调 `setPassEnabled` 只是那条链的当下状态，不进 style（要"记住"就走 `setStyle`）。
- **灯是场景的，不是面的**：`scene->addLighting(vn::graphics::LightRig::studio())`（零灯只有后端
  `ambient=0.15` 的常量填充 ⇒ 一片平色，看起来像"没装灯"）。预设**不投影**；要投影就标出主光：
  `LightRig::studio().castShadow()`（只标第一条方向光，见 §4.3）。
- **谁呈现这块表面是声明的**（`RenderArea`，见 §3.11）：表只**解析**声明（视图的声明 → 它采纳的那条链的窗口
  pass），它不建任何东西。宿主自建主 pass 时声明自己那条，视图那条就一句都不建（**不采纳就没有默认链**：
  "没有任何声明就建默认链"这条兜底归 appfw 的 `Viewer::takeArea()`）。
- **宿主那一层（appfw）**：`RenderControl::viewer()`（`vn::appfw::gui::Viewer`）管**这块区画成什么样** ——
  两条请求：`PipelineRecipe`（链 / 阴影 / 样本数 / 两个 overlay 在不在 / 离屏尺寸 / 内容分层）与 `ViewStyle`
  （档 + 两个 overlay 显不显示），建链时再补上上下文字段（gizmo 的源相机 = 视图的相机、两个 HUD 的像素比 = 区比例）。
  `setRecipe(recipe)` = 先校验两者相容、建链 + 采纳 + 在区上声明 + 重放 style（**一块区只画一幅画**：第二条呈现会被拒
  并报一次）；`setStyle(style)` / `setShadingMode(mode)` = 只改跟当前不同的字段、一次提交（一个 plan），永不重建（链表达不了这个档就拒绝，
  什么都不改）；`release(view)` 把视图还给宿主。`isActive()` / `view()` 读的是**区**（`presentedView()`），查看器自己
  不存第二份答案。
  `RenderControl` 上的同名入口（`viewerOptions()/setRecipe()/setStyle()/setShadingMode()`）就是它的转发。
- 配方/几何/开关三层与"两处同名 vs 一处覆盖"的完整理由见
  [`.ai/design/appfw-render-view.md`](../../.ai/design/appfw-render-view.md) §3、§5、§6，链与 pass 的历史
  沿革见 [`.ai/design/graphics-architecture.md`](../../.ai/design/graphics-architecture.md) 的 S7/S8 记录。

### 3.11 一块窗口由谁画：`RenderArea`

`SceneView` 回答"**怎么画**"，`RenderArea` 回答"**这块窗口由哪条 pass 画、多大、挂在哪个窗口上**"
（一块区 = 一个交换链 / 宿主的一个原生窗口）。它**不是** framebuffer，一个像素都不持有（窗口的图像属于目标，
离屏的属于 `RenderTarget`）。它记三件事：

1. **一条呈现**：哪条 pass 画这块窗口 —— 视图版的 `present(*view)`（解析成它采纳那条链的窗口 pass）或宿主
   自己那条 pass 的 `present(pass)`；**一块区只画一幅画**，第二条会被拒并报一次；
2. **尺寸与像素比**（`resize`）：唯一的 owner，一次公告扇出给视图、帧上下文与窗口那半；
3. **窗口**（`bindTarget`/`target`）：设备为这个原生窗口造的那把目标，借用。

```cpp
// 默认呈现：控件自己的视图（appfw 的 Viewer::takeArea() 在每次 attach 时这么兜底 —— 有宿主自建的 pass 就让位）
auto* surface = control->surface();
if (!surface->hasPresentation()) {
    surface->present(*control->view());   // 先建链、先采纳，才有东西可指
}

// 窗口那一半由**设备**造（S10a）：句柄是造目标时的输入（值 + API 标签），区收的是那把目标对象（借用）；设备"不呈现"就答
// NoPresentation，窗口已被占用就答 WindowOccupied（各有一句话），宿主照着 failAttach。
const vn::graphics::SurfaceTargetResult answer = device->createSurfaceTarget(handle);
if (answer.ok()) {
    surface->bindTarget(answer.target);
}
// 平台重建窗口：在**同一把目标**上重公告（设备、缓存与已编译管线都留），不是第二把目标
surface->target()->setWindowHandle(new_handle);

// 接管这块窗口：宿主自建主 pass 时声明自己的那条（attach 之前声明，默认链一条都不建；已经上线的先让查看器
// release(view)，再声明 —— 一块区一次只画一幅画）
auto pipeline = builder.build(options);
surface->present(pipeline->presentingPass());
```

```cpp
// 读回来：哪条 pass、哪个视图（宿主自建的 pass 没有视图，所以 presentedView() 为 null）
vn::rptr<vn::graphics::RenderPass> which = surface->presentingPass();   // 视图重建后自动跟上（每次读都重解析）
vn::rptr<vn::graphics::SceneView> who    = surface->presentedView();

// 撤掉呈现（视图的管线仍然是视图的，pass 仍然归引擎）
surface->dismiss(surface->presentedView());
```

- **为什么要有它**：以前"谁呈现"是**推断**出来的（视图问引擎"有没有哪条 pass 携带我这台相机且没有 render target"），
  推断是全局的、顺序敏感的，而且会**静默跳过**共用一台相机的第二个视图（HUD 那种没 target 的 pass 也分不出来）。
  现在它是宿主的一句话，写在唯一有资格回答的对象上。
- **一块区只画一幅画**：一帧里**可以**有多条 pass 画同一个窗口（叠层就是这么画的：窗口这一帧的第一条 pass 无条件清
  两个附件，后面声明 `clear_enabled = false` 的保留前面的画面），但"这幅画是哪一条"只有一个答案——谁吃输入、谁拥有
  尺寸、`presentingPass()` 报谁。以前"谁呈现"是**静默**推断的（第二个共用相机的视图被默默吞掉），所以第二条呈现被拒 +
  报一次；**要多幅画面**（分屏 / PiP / 叠加）由应用自己说清接线：自己算矩形、在声明里给子视口
  （`desc.viewport = Viewport{...}`，设备像素）、自己决定哪条清屏（清屏是整张附件的 load op，后清的那条会把前面
  画的整幅擦掉）。见 `render-views.md` §6。
- **顺序的真相在引擎**：`RenderEngine::passOrder(pass)` 返回某条已注册 pass 的执行序（同时回答了"它还在不在"）。
- **尺寸与窗口也归它**：一块区只有一个尺寸，报一次就够，其余是扇出（`SceneView::resize` 只是转发）。
  挂上之前视图用自己的公告，摘下来时区把尺寸**交还**给视图（`setSurface(nullptr)` 快照）。设备像素那一层仍是视图
  算的（按区的尺寸 × 比例），而**形状**是视图相机的（`SceneView::applySurfaceGeometry` 把区的形状 push 给相机）。
  宿主自建的 pass **没有**视图可喂：它在自己的声明里给 `viewport` 设备像素（它本来就知道尺寸）。
- **两个协作对象，视图只当门面**：输入路由在 `SceneView::inputRouter()`（`InputRouter`：无按钮=移动、
  有按钮=按下/松开、按键=down/up，直接交给操纵器）；布局参与在视图私有的 `ResizeParticipant`（`resize_`：
  记住“不呈现时”的尺寸/比例、保存宿主注册的步骤，并按“视图自己的步骤 → 两步步骤 → 带比例步骤”的固定顺序执行）。
  `pushEvent()` / `resize()` / `addSurfaceResizeHandler()` 仍是门面入口，行为不变。
- **输入只有一个去处**：这块区的那条呈现有视图时就是它（`SurfaceWindow::routedView()`）；没有视图（宿主自建 pass）
  时 input 什么也不做。按下**总是**捕获（拖出控件不断线），松手之前那次拖拽一直是同一个视图 —— 见
  `RenderControlTest.TheViewReceivesInputAndADragKeepsSteeringIt`。
- **清屏不归它管**：区不碰呈现者的清屏策略（一条呈现没有"谁第一"的歧义）。清成什么颜色、要不要清深度由那条 pass
  的声明说；换背景色就把 `PassDesc::attachments` 的 `color` 改掉、把声明重述一次。
- **生命周期**：视图与区互相**借用**（都不是对方的所有者）—— 视图先死就自己从区上退出去（区回到"还没有呈现"），
  区先死就把视图那一侧指回清掉（并把尺寸交回视图）。所以扔掉视图 = 撤掉它的呈现，`dismiss()` 是显式写法。
- **谁让引擎活着**：视图与管线**借**引擎（视图持 `wptr<RenderEngine>`，链只持有注册表与诊断句柄，它们也各持 `wptr<RenderEngine>`），都不持有它 —— 引擎活
  多久由创建它的人决定。你放掉引擎之后 `view->engine()` 回答空句柄、`pipeline->isValid()` 回答 false（而不是留一个悬垂
  指针），此后视图与管线的操作不再碰引擎；视图自己的尺寸、相机形状、布局步照旧可用。
- **声明的答案**：`present(view/pass)` 返回 `PresentationOutcome` —— `Declared`（这次新声明）、`AlreadyPresented`
  （同一幅画已经呈现，不是失败）、或 `Refused` + `Refusal`（说明要改什么：绑定同一引擎、建链/adopt 链、声明窗口 pass、
  注册 pass、先撤掉已有呈现）。**被拒的声明**会记一条 `PassProtocolViolation`，不静默：视图挂在**别的引擎**上（它的 pass
  注册在另一帧上，永远画不到这块区）；区上**已经有**别的呈现（一块区只画一幅画）；视图没有链或链里没有窗口 pass；
  视图已经服务着**另一块**区。

### 3.12 看一眼这一帧：`RenderEngine::frameTable()`

"这个管线到底画了什么、按什么序、清在哪"以前只能靠数 `passCount()` 或者翻日志猜。现在引擎能把它交出来
（结构与字段的权威是 `FrameTable.hpp` 与 [`.ai/design/graphics-architecture.md`](../../.ai/design/graphics-architecture.md) §4.3；本节只说怎么读）：

```cpp
// 结构是 FrameTable::passes（一组 PassRow）
for (const vn::graphics::PassRow& pass : engine->frameTable().passes) { ... }

// 文本：一行一 pass 的表，直接丢进日志
VN_LOGI("{}", engine->frameTable().describe().as_std_str());
```

```
frame table: 11 pass(es)
  [0] order=-100 name='shadow' target=0x2815952fe20 camera=0x281550ad220 content=0x281550b0270 clear=linear(0.200,0.200,0.200,1.000,depth) viewport=full inputs=- output='-' last=436us
  [1] order=-40  name='gbuffer' target=0x2815952ff60 camera=0x281550ada60 content=0x281550b0270 clear=linear(0.200,0.200,0.200,1.000,depth) viewport=full inputs=- output='GBuffer' last=376us
  ...
  [4] order=40   name='present' target=window     camera=0x281550ada60 content=-               clear=- viewport=full inputs=Composite output='-' last=7us
```

- `target=window` = 画到窗口（没有离屏目标）；`clear=-` = 这条 pass 不清屏；`viewport=full` = 铺满目标。
- `layers=` 只在 pass 说了非默认的层掩码时出现（`layers=0x2`）：这是这条 pass 画的**内容选择**（见 §3.14）。
- `last=` 是**上一帧**这条 pass 的记录耗时（微秒）：计划讲的是下一帧会发生什么，只有这个数讲过去，所以它单独标出来；
  没跑的 pass 是 0。
- 自 M7 起这张表是**编译出来的那一帧**（`RenderEngine::compileFrame`）：帧循环执行的就是它，所以"表里写的"与"这一帧画的"
  是同一个答案，而不是事后的观察。
- 五个 `Frame*` 值各自回答什么问题（这张表 / 喂后端的值 / 调用结果 / 帧结果 / 帧所见），见 §5.3。
- demo 有现成开关：`VN_FRAME_PLAN=1` 会在 attach 那一帧之后把它打进日志（见 §4.2）。

### 3.13 一条描述符声明一个 pass：`PassDesc`（含 transient 目标）

一条 pass 的声明是**一个值**：填 `PassDesc` 交给引擎，不必派生类、不必按顺序调十几个 setter——

```cpp
vn::graphics::PassDesc desc;
desc.name          = u8"compose";              // 诊断与计划表里的名字
desc.stage         = PassStage::Transparent;    // 位置由意图决定：passStageOrder() 变成 order
desc.kind          = DrawKind::Fullscreen;         // 怎么执行：Scene（画一个内容场景）/ Fullscreen（全屏三角形 + program）
desc.camera        = camera;
desc.program       = vn::graphics::fullscreenCopyProgram();
desc.inputs        = { vn::ImageInput::byName(u8"Composite") };   // 声明的输入：名字 / target / ImageRef / Texture 四种身份
desc.output.name   = u8"Presented";
engine->applyPlan(vn::graphics::Plan{ { desc } });   // 注册 = 把声明交给计划（W9d 起唯一的路）
```

- **位置**由 `stage` 决定；要精确插到某个数就用 `desc.order`（逃生口，见 `PassStage` 的刻度）。
- **`FrameUpdate::onFrame(const FrameContext&)`** 是"内容每帧自己更新"的唯一入口（FPS 读数、镜像的坐标轴）：它写**内容**，
  由链/宿主在帧之前调一次（`SceneView::update(engine->frameContext())`；`SurfaceWindow::renderFrame` 每帧已经这样做）。
  入参是这一帧的**上下文**：帧号、上一帧的间隔、表面尺寸与像素比（FPS 读数就用它，**不再自己读时钟**）。
  跳过它，那一帧就画上一份发布——引擎不会替对象更新（BC-08）。
- **transient 目标**：不写 `desc.target` 而是声明你需要哪张图、什么形状，帧的编译就替你分配、复用、并在没人再声明时释放：

```cpp
vn::graphics::TransientShape shape;
shape.colors = { RenderTarget::ColorFormat::RGBA8 };
shape.depth  = RenderTarget::DepthFormat::D24;
desc.target = vn::graphics::Target::transient(u8"gbuffer", shape);
// 不写 extent ⇒ 跟着这一帧呈现的区域尺寸（RenderArea::resize 报的那个）
```

  计数/复用可以用 `RenderEngine::transientTargetCount()` 直接断言（一张声明一张目标；稳态帧不重建；形状变则**替换**而不是新增）。
  **要拿回自己声明的那张图**（做预览、回读，或自己组一条声明表达不了的接线）：`engine->transientTarget(u8"gbuffer")`
  —— 它回答**此刻活着**的那一张；形状一变实例就被替换，所以跨 resize 留着的句柄是作废的，要重新问。
  这就是"机制在底层、组合在应用层"的分界：SDK 给声明、按身份取回、`RenderTarget::shareDepth`、
  `RenderPass` 的输入解析这些**机制**；像"composite 借 G-buffer 的深度"这种**组合**由你自己的配方搭
  （在自己的 `FrameUpdate::onFrame()` 里把借用重述到当前实例，或干脆自己持有那些 target）。
- **清屏是一件事，写成一个值**：`PassDesc::attachments` 是 `std::optional<AttachmentPolicy>` —— 不写就跟随 kind
  （`Fullscreen` 是叠在已有内容上的全屏档，从不洗、也不洗深度；`Scene` 档洗两个附件，默认洗到 `51,51,51,255`）。
  要覆盖就写一个策略值，三个名字各说清一种：`AttachmentPolicy::depthOnly()`（保留画面、只要深度）、
  `AttachmentPolicy::colorOnly(color)`（只洗颜色、保留深度）、`drawOver()`（什么都不洗，等于“我什么都不说”）。
- **MRT 每个附件自己的清屏色**：`color` 只管 attachment 0；其余附件用 `extra_colors`（按附件 1..N-1 的顺序）。没写的附件仍清成**透明黑**（那是“没画”的值），所以 G-buffer 想让
  法线附件清成 `(0,0,1,0)` 就只写那一格，不必把所有附件涂成同一种颜色。
- **每个附件可以各自 load / store**：`clear_color` / `clear_depth` 两个组开关只回答“洗不洗”；要“这个附件保留、那个附件丢弃”就在
  `AttachmentPolicy::color_ops` 里按附件顺序写 `AttachmentOps{ load, store }`（深度用 `depth_op`）。没写到的附件仍按
  `clear_color` / `clear_depth` 两个组开关走；target 上没有旧内容时，写 `Load` 会被后端退化成 `Clear`（没有东西可留）。
- **返回的是结点**：`applyPlan` 是唯一的注册入口；要拿已注册的执行结点按名字回读（`engine->pass(desc.name)`），
  于是"我声明了什么"与"我接下来要调什么"是同一个对象。builder 内部正是这样写的 ——
  它的普通 pass（shadow / gbuffer / lighting / transparent / present / preview）全是描述符，order 一律由 `stage` 决定。
- 计划只表达 `DrawKind`（`Scene` / `Fullscreen`）：手搭的**子类** pass 不再是可注册的形状，自定义写成 `PassDesc` 的**数据**
  （program / viewport / depth band）。


### 3.14 分层：让一条 pass 只画它要的内容

**两个值，一条 AND**：内容声明自己在哪一层（`Node::setLayers`），pass 说它要哪几层（`PassDesc::layer_mask`）。
一条命令被收集的条件是 `节点可见 && (层集合 & 掩码) != 0`。

```cpp
// 内容侧：标出少数"另属一层"的东西（子树继承，最近的声明赢）
caster->setLayers(1u << 1);        // 这根子树归 layer 1
group->clearLayers();              // 撤掉声明，改回继承祖先

// pass 侧：这条 pass 只要 layer 1
vn::graphics::PassDesc shadow_pass;
shadow_pass.layer_mask = 1u << 1;

// 配方侧：整条链一次给（builder 会盖在这条链的每个内容 pass 上；HUD / 全屏灯照不盖）
vn::graphics::BuiltinPipelineDesc options;
options.layer_mask = 1u << 1;                       // appfw 里就是 ViewerOptions::layer_mask
```

- **默认什么都不用管**：节点不声明 ⇒ 在 `kDefaultLayer`（bit 0）；pass 不声明 ⇒ 掩码是 `kAllLayers`。
  两者相乘，今天的行为**逐位不变**，所以分层是"需要时才声明少数节点"的能力，而不是给每个物体贴标签。
- **为什么要两层**：一行内容要被两条 pass 用不同方式画（阴影只画 caster、主 pass 画全部），
  掩码就是**这条 pass 的内容选择**；只想要一幅画的投影，用 `setVisible` 就够。
- **掩码进收集的记忆化键**：同一相机、两条不同掩码的 pass 各自走一次树（同掩码才复用）——
  自己驱动收集时（`Scene::collectDrawItems(camera, mask)`）注意这一点：掩码是参数，也是键。
  记忆体跨帧存活，只有图发生变化时才作废（见 §2.2 / `Node::announceContentChange`）。
- **写 0 会空画**：掩码 0（或整棵树的层集合与掩码不相交）⇒ 这条 pass 一条命令都不发出。那是合法声明，
  但内容 pass 的掩码 0 会被引擎**报一次**（帧计划问题，`ContentSkipped`），因为那几乎总是笔误。
- **判定在可绘制节点上**：`Group` 上的声明管的是它下面的内容。遍历可以先跳过一整棵子树，但前提是
  **子树层并集**与掩码不相交（并集把后代重声明的层也算进来，只会少剪不会误剪）——所以不会出现
  “没声明层的组把声明了层的子内容剪掉”。这个并集是私有缓存；`setLayers` / `clearLayers` / `addChild` /
  `removeChild` 会失效，`setVisible` / opacity / 变换 / 内容编辑不会。
- **同一个选择还给拾取和包围盒用**：`RayIntersection::intersectScene` / `intersectSceneAll` 与 `Scene::boundingBox`
  都收 `layer_mask`（默认 `kAllLayers` = 逐位老行为）——“这条 pass 画什么”“拾取拾什么”“包围盒量什么”共用同一份声明与同一条判定。
- 看一眼结果：`engine->frameTable()` 里 `PassRow::layer_mask` 是这条 pass 的选择，`describe()` 只在非默认时打 `layers=0x..`。


### 3.15 同一 pass 内的画序：`Node::setDrawOrder`（描边 / 贴花 / 高亮）

一条 pass 的列表默认按"内容作者写的形状"排：不透明 前→后，然后透明 后→前（透明要画家序）。要让某件东西**压在已经画好的
上面**（选中描边、贴花、高亮遮罩），给它一个更**高**的画序就够了，不必为它单开一条 pass：

```cpp
outline->setDrawOrder(1);   // 高 = 后画 = 压在上面（子树继承；clearDrawOrder() 回到继承；默认 0）
```

- **它是 pass 内那张列表的外键**：画序先分档，档内还是老画面。所以一个**不透明**的描边可以越过**透明**批次画在最后 ——
  这正是"同一 pass 内覆盖式绘制"能做到、而"为它多加一条 pass"又要重开清屏 / 深度的地方。
- **与 pass 的顺序无关**：谁先谁后是配方的事（`PassDesc::order` / `PassStage`），这个值不会把内容搬到别的 pass 里。
- **要不要关深度看目的**：想"永远压在上面"就给那条 pass `DepthPolicy::Disabled`（或给几何一点偏移）；想"被挡住就不该看见"
  就让它照常测深度。**共面**的两件东西若开着深度，后画的那件会被深度拒绝（同深度 `LESS` 不成立）—— 那时量到的是深度，不是画序。
- 自己驱动收集 / 后处理命令表时，`DrawItem::draw_order` 就是这个命令的档。
- 默认 0 ⇒ 不声明就与老画面逐位相同；判据是 `test_graphics` 的 `DrawOrderTest` 四条（外键 / 越过透明批次 / 继承 / 叶子声明）
  加真设备像素用例 `SdkPixelTest.ADrawOrderDecidesWhichOfTwoCoplanarQuadsIsOnTop`。


### 3.16 点中谁：一条射线 + `RayIntersection`

相机能把屏幕上的一个点变成世界里的**射线**（`Camera::screenToWorldRay` 收 **[0, 1] 的屏幕坐标** —— 归一化是调用方的事，
相机读自己的画面形状），场景能回答"这条射线先撞到谁"（`RayIntersection::intersectScene` 返回最近的命中，
`intersectSceneAll` 要全部命中、每条带 `geometry` / `distance` / `normal`）：

```cpp
const vn::geometry::Rayd ray = camera->screenToWorldRay(vn::math::Vec2d(nx, ny));  // nx / ny ∈ [0, 1]
const vn::graphics::RayIntersectionResult hit = vn::graphics::RayIntersection::intersectScene(ray, scene.get());
if (hit.hit) { /* hit.geometry / hit.distance / hit.normal */ }
```

- **只拾某一层**：`intersectScene` / `intersectSceneAll` 收 `layer_mask`（默认 `kAllLayers`）——判定与收集同一条公式
  `可见 && (层集合 & 掩码) != 0`，在被画的 Geometry 上判定；“只拾地形”这类工具模式就是这么表达的（见 §3.14）。

- **"选中"不在框架里**：没有选中集合、没有描边/高亮 pass、没有框选 —— picker / intersector 在行业里也是**库**而不是核心
  （VTK 的 `vtkCellPicker` 用的是同一套射线数学、OSG 的 intersector 住在 `osgUtil`、three.js 是 `Raycaster` + 用户代码）。
  "谁被选中、选中长什么样"是业务：参考实现见
  [MeshRenderView.hpp](../../src/apps/meshstudio/plugins/meshstudio/src/MeshRenderView.hpp)（点击选中 + 换高亮材质）。
- **落空是一个合法答案**：点空白 = 取消选择。用例若要量"点的是空白"，得先确认那条射线**真的落空**（相机站位留够余量），
  否则量到的是"点中了别的东西"。
- **换材质不用通知谁**：后端每帧逐条命令重新读材质（比较出差异才重建那份状态），运行期换一次材质不需要 bump revision、
  也不需要额外的"通知渲染器"调用；要让这一笔上屏仍然得走帧驱动（按需出帧的控件是 `RenderControl::renderFrame()`）。
- **想让它压住共面的内容**：给高亮那件 `Node::setDrawOrder` 一个更高的档，或给那条 pass `DepthPolicy::Disabled`（见 §3.15）。
- **输入进到视图只有一条通道：操纵器**（`SceneView::setManipulator`）。想在画面上做交互就换一个操纵器，把点击变成上面的射线
  与拾取：`meshstudio` 的 `MeshPickTool` 就是"导航原样转发给轨道操纵器 + 按下与松开落在同一点附近才算点击"。


### 3.17 资产 → 场景：`sceneFromModel`

加载器（`meshio`）产出的是一棵树，不是一块摊平的网格：`geometry::Model` 有节点、每节点的局部矩阵、每节点引用哪些
（网格, 材质）。把它变成能画的东西只要一跳 —— `vn::graphics::sceneFromModel`（`vine/graphics/SceneBuild.hpp`）：

```cpp
#include <vine/graphics/SceneBuild.hpp>

auto model = loader.load(path);                                       // 保留节点树与材质
const vn::graphics::SceneBuild converted = vn::graphics::sceneFromModel(*model);
if (converted.root != nullptr) {
    scene->setRoot(converted.root);                                   // 内容场景是调用方的
}
```

- **形状就是模型的形状**：单位矩阵的节点 → `Group`，带矩阵的节点 → `MatrixTransform`（两者都带节点名）；每个
  `Model::Entry` → 一个 `Geometry`（名字取网格名），节点的子节点按模型里的顺序挂上。
- **顶点数据共享、节点不共享**：每个 `Geometry` 是独立的叶子（场景图是严格树，见 `Group::addChild`），但缓冲来自
  `geometryFromShape` —— 一个网格挂十个节点是十个叶子、一份内存。
- **材质按源对象缓存**：同一份 `geometry::Material` 被两个 entry 引用时，只生成一个 `graphics::Material`（后端的批次
  靠这一点才成立）。Color/Phong 直译；PBR 是**显式近似**（详见头文件注释），要真 PBR 需要渲染侧的 PBR 通路。
- **法线不会被发明出来**：来源带了就用，没带就是没有 —— STL 这类只有面法线的格式要在转换前自己补（查看器的打开器
  就是这么做的，见 `MeshRead.hpp` 的 `ensureSmoothNormals`）。
- **坏模型是计数，不是修复**：`SceneBuild` 回报 `geometries` / `skipped_meshes` / `skipped_nodes`；越界索引、
  没有网格的 entry、成环的引用都被跳过并计数，剩下部分照样转换。
- **它不做的三件事**：不建 `Scene`（根节点归调用方）、不做单位换算（加载选项已经折进根变换）、不配灯（灯属于场景）。

### 3.18 注册归链自己

`applyPlan` 是**唯一的注册入口**（顺序、scope 与资源都在引擎的槽位表里；内容属于 pass 的声明 `PassDesc::content`），
而"这些 pass 是我的、我走的时候要撤掉"不需要第二份列表：**作用域就是注册范围** ——
`applyPlan(plan, scope, mode)` 把 `PassScope` 记在它声明的每一行上，`PassRegistry::clearOwnedBy(scope)` 一次交还它声明过的全部 pass。
`PassChain` 自己持有 `passScope()`（默认由链铸造；视图重建时把 `view->passScope()` 交给 `BuiltinPipeline::build`，同名行原地更新）。
**交还绝不落空**：它由析构函数发起（没有"稍后再试"），所以即使交还那一刻有一帧正在构建或绘制，引擎也只
会把它**记下来**、在下一帧开头撤掉（连同每个 pass 的后端释放）；析构函数既不用等待、也不会收到"被拒绝"
（规则见 `.ai/design/graphics-threading.md` 2.19 / C24）。

```cpp
{
    auto chain = BuiltinPipeline::build(engine, options); // 建链 = 把 pass 注册到引擎，链持有自己的 PassScope
    chain->addOverlay(                                 // 加一层 HUD 也是一次声明（role 是名字）
        vn::String(u8"corner"),                        // role：也是那条 pass 在链里的名字
        corner_readout.get(),                          // 内容（非拥有，见 §3.19）
        desc,                                          // HUD pass 的声明（同 §3.13）
        [corner_readout](int w, int h, double ratio) { // 布局**回答**矩形（不碰 pass）
            corner_readout->setPixelRatio(ratio);
            corner_readout->onSurfaceResized(w, h);
            return corner_readout->boxViewport();
        });
    chain->apply();                                    // 一次提交：所有行一起进引擎的表
    engine->passCount();                               // 链活着，这些 pass 就在帧里
}                                                      // 链走完作用域 → 它注册的 pass 全部撤下
```

同一张引擎表面上的另外两件事也有同样的窄句柄：**`engine.outputs()`**（`publish` / `resolve` / `unpublish` /
transient）与 **`engine.diagnostics()`**（计数 + sink + 以引擎名义报告）。引擎自己的平铺方法
（`engine->publish(...)`、`engine->diagnosticCount()` …）与句柄**同名同结果**，存储与实现都只有一份；
链依赖的是句柄，不是整个引擎 —— 所以引擎先死时链只会答 `isValid() == false`，不会碰失效内存。

- **为什么不是句柄列表**：`std::vector<sptr<RenderPass>>` 记着"我注册了什么"会和引擎的表各说一套 ——
  "注册了却没人记着撤"正是它们能对不上的那类缺陷。scope 写在引擎的槽位上，就只有一份真相。
- **role 是名字，不是字段**：配方（HUD 的两条 overlay pass 就是这么登记的）把一个 pass 登记在一个名字下，
  读的人按名字问（`passByRole(role)` / `overlayContent(role)`；注意 `RenderEngine::pass(name)` 查的是 plan name），于是"再加一层 HUD"是**多登记一条**，
  而不是给某个类多加一个字段。配方自己的两个 role 是公开常量：
  `passByRole(BuiltinPipeline::kGizmoRole)` / `passByRole(BuiltinPipeline::kStatsRole)`。**一个 role 只对应一条 pass**：
  同一 role 下再声明另一条会被拒绝并报一次（同一个名字再声明是修改那一行）。
- **引擎先死也不炸**：链依赖的是注册表与诊断句柄的弱句柄（`wptr`）—— 引擎没了，`isValid()` 回答 false，
  析构时没有表可动（表跟着引擎一起没了），注册调用回答 null。
- **谁在用**：`PassChain` 自己就是"注册范围 + 若干句柄"（`presentingPass()` / `target(BuiltinPipeline::kGBufferTarget)` /
  角色表里的那一行），它自己的析构不再有一条 for 循环，`passes` 也不再有第二份存储 —— 链的**行表**就是它的声明。

### 3.19 overlay 是值：`addOverlay`（加第三层 HUD 不用改类）

一条 HUD 叠加由三件东西组成：画它的 pass、它"是什么"（内容对象）、以及表面尺寸变了它怎么重新摆放。这三件作为**值**
登记在管线里，键就是那个 role：

```cpp
pipeline->addOverlay(
    vn::String(u8"corner"),                        // role：也是那条 pass 在链里的名字
    corner_readout.get(),                          // 内容（非拥有，见下）
    desc,                                          // HUD pass 的声明（同 §3.13）
    [corner_readout](int w, int h, double ratio) { // 布局**回答**矩形（不碰 pass）
        corner_readout->setPixelRatio(ratio);
        corner_readout->onSurfaceResized(w, h);
        return corner_readout->boxViewport();
    });
(void)pipeline->apply();                           // 一次提交：链的每一行一起生效

pipeline->pass(vn::String(u8"corner"));            // 画它的那条 pass
pipeline->overlayContent(vn::String(u8"corner"));  // 内容对象（裸指针，要类型就 obj_cast）
pipeline->setPassEnabled(vn::String(u8"corner"), false); // 开关（就是 pass 的 enabled）
pipeline->isPassEnabled(vn::String(u8"corner"));
```

- **第三层 HUD 是一次调用**：`resize()` 只跑每条 overlay 自己的 layout（并且是**一次** apply 提交全部矩形），
  不再特判 gizmo / 读数，所以 host 加自己的 HUD
  不需要碰 `PassChain`。配方里的两条（坐标轴 gizmo、帧率读数）走的就是同一条路，读它们只要
  `obj_cast<AxisGizmo>(overlayContent(BuiltinPipeline::kGizmoRole))` 一行。
- **内容不归管线拥有**：登记方自己持有（上面的 lambda 捕获了 `sptr`），表里存的是 `rptr<Object>` ——
  `Object` 是所有 graphics 对象的公共基类，读侧用 `obj_cast<T>` 回到具体类型（`appfw::DocumentManager` 存 payload
  同理）。
- **每帧干活的不一定是内容本身**：`addOverlay` 会看内容有没有实现 `FrameUpdate`，实现了就把它作为这层 overlay 的
  每帧 worker；如果刷新内容的是另一个对象（CONTROLLER 改的是自己并不拥有的内容），用
  `pipeline->setOverlayUpdater(vn::String(u8"corner"), controller)` **声明** worker，不必为了继承钩子去派生 Scene。
  后声明的赢：再次调用替换前一个，传 `nullptr` 把这层变回静态；worker 与内容一样是**借用**，登记方负责让它
  活到 overlay 注销。
- **开关不重建**：可见性就是 pass 的 `enabled`，与 §3.10 的其它运行时开关一致；问一个没登记过的 role 会得到 false
  并报一次问题 —— 静默无效比拒绝更难查。

### 3.20 抗锯齿：采样数是**目标**的属性（`RenderTarget::setSamples`）

抗锯齿不挂在 pass 或 program 上，它挂在**你要画进去的那张 target** 上 —— 因为一个样本数同时决定三件必须一
致的事：图像的样本数、渲染通道每个附件的样本数、管线编译时的 `rasterizationSamples`。所以只有一处设置：

```cpp
// 与 §3.3 同一个形状，只多一行。
auto scene_rt = vn::make_shared<RenderTarget>();
scene_rt->attachColor(RenderTarget::ColorFormat::RGBA8);
scene_rt->attachDepth(RenderTarget::DepthFormat::D24);
scene_rt->setSize(w, h);
scene_rt->setSamples(4);              // 默认 1；0 也当 1（不存在“零样本”的目标）

// 画法一个字都不用改：场景 pass 画进 scene_rt，屏幕 pass 把它的彩色图拷到窗口。
// 后端替你做的是：scene_rt 自建多重采样图，并把**颜色**解析（resolve）成一张单采样图；
// 那张解析图就是 target 的彩色内容 —— 后面的 pass 采它、readColorImage() 读它，拿到的都是它。
```

- **先问设备**：`capabilities().limits.max_samples` 是上限（彩色与深度两个上限的**较小值**：一张 target 只有一个样本
  数，两种附件都得支持）。超过它的描述会被后端**拒绝并报一次**，不会悄悄降级 —— `initialize()` 之后读
  `capabilities()` 再选值。
- **窗口仍是单采样**：交换链的样本数归平台。要让窗口抗锯齿，就把场景画进多重采样离屏目标，再用一个全屏 pass
  把解析后的图呈现到窗口 —— 也就是 §3.3 的 2 pass 形状，一行不改。
- **深度也解析**（规则与颜色一致）：被 shader 采样的、被别的 pass 借走的、被 `readDepthImage()` 读的，
  都是那张**单采样解析图**，多重采样那张只当绘制目标。解析方式是 `sample0`（取第一个样本的值）——所以
  打开多重采样**不会改变**深度值：深度要么是某个样本的值，要么是清除值，永远不会"平均"出中间值。
- **借深度的一侧仍是单采样**：`shareDepth()` 借到的就是出借方的解析图（单采样），而一个帧缓冲里的附件
  共用一个样本数，所以**多重采样目标不能借入**深度（这条会报一次）。出借方可以是多重采样。
- **换样本数是换形状**：活目标把 `setSamples` 改成另一个数，下一帧会重建它的图像、帧缓冲与通道；正在被别人借
  深度时不能重建（与 `shareDepth` 那条拒绝同源）。
- **配方里只需一个字段**：`BuiltinPipelineDesc::samples`（Forward 路径；1 = 关）。`> 1` 时配方自己建上面这种离屏多重
  采样画面（线性 **RGBA16F** + 自有 D24），把内容 / 背景 / 透明内容都画进去，再用一条 `present` 全屏拷贝呈现到窗口
  —— 窗口本身永远是单采样。颜色是 16F 而不是 8 位：这是一张要**跨一次离屏 hop 的受光中间图**，线性光存 8 位会在暗部
  banding，等于“开抗锯齿”顺带改了颜色（§2.14 那条规则的第二个消费者，另一个是延迟的 composite）。
  这张图的**深度声明为不可读**（`setDepthPromotion(false)`）：拷贝只显示颜色，所以只建样本缓冲、不做深度解析，也就
  不向设备要 depth-resolve 特性（`TargetDesc::sampled_depth` 决定解析；阴影图那种真的被采样的深度照旧解析）。链的“画面 pass”仍是**画几何那条**（`setPicturePass`），所以切着色模式打到的是它，不是拷贝。
  **Deferred 路径拒绝**这个字段（`engine.recipe.samples_refused_on_deferred_path`）：几何只栅格化一次进 G-buffer、光照是
  全屏 pass，解析后的 G-buffer 不是逐样本着色；延迟路径的答案是 SSAA 2× 或后处理（backlog `S9`）。设备上限在**构建时**
  就检查（有设备时）：`capabilities().limits.max_samples`（`engine.recipe.samples_above_limit`）与
  `limits.max_target_extent`（`engine.recipe.extent_above_limit`）各带 requested / supported 两个数，超过就返回 null
  并报一次 —— “这个设备能不能建我正要建这个形状”是同一个问题，两个项都得问。
- **代价**：显存与带宽大致随样本数成倍增长，颜色还要每帧多一次全图“读 + 写”（解析）。4× 在 1080p 上已经很可
  观 —— 先量再定，`VN_FRAME_PLAN=1` 与 `frameReport()` 能看每帧时间。

### 3.21 一个几何体多个图元：一份顶点，几条 draw

`Geometry` 是**数据**（顶点通道），`Primitive` 是**一次 draw**（拓扑 + 索引片段 + 材质 + 程序）。一个资产的
"网格 + 去重边线 + 选中点集"因此是一份顶点 + 三条图元，而不是三个几何体：

```cpp
auto mesh = vn::make_shared<Geometry>();
mesh->setPositions(positions);        // 数据即绘制：语句本身就给了默认图元（三角形、非索引）
mesh->setNormals(normals);

// 同一份顶点、一个索引 arena 切三段：三角形 / 边线 / 点集
Primitive triangles;
triangles.topology = Topology::Triangles;
triangles.indices  = Primitive::IndexSpan::slice(arena, 0u, tri_count);
triangles.material = lit_material;                 // 材质/程序也是"每次 draw"的

Primitive edges;
edges.topology = Topology::Lines;
edges.indices  = Primitive::IndexSpan::slice(arena, tri_count, edge_count);
edges.material = edge_material;

Primitive points;
points.topology = Topology::Points;                // 非索引：直接消费顶点流
points.program  = vertex_marker_program;

mesh->setPrimitive(0u, std::move(triangles));      // 第 0 条：setPositions 建的那条
mesh->addPrimitive(std::move(edges));
mesh->addPrimitive(std::move(points));             // setPrimitive / addPrimitive 已各自推进形状 revision
root->addChild(mesh);                              // 一个对象、一次挂载
```

规则（每条都能在 API 里查到）：

- **数据即绘制**：装位置通道时若还没有图元，会自动有一条默认图元（三角形、非索引）。所以绝大多数几何体
  仍然只是 `setPositions(...)` 一行；`primitiveCount() == 0` 只在你显式 `clearPrimitives()` 之后出现。
- **收集器一条图元一条命令**，排序、透明度、`drawOrder` 按命令走（所以透明的部件不会被不透明的挡住顺序）。
  计划里带 `(primitive, topology)`，后端按行取索引片段。
- **材质/程序**：图元自己写的优先；否则用 `Geometry::setMaterial()` / `setProgram()` 设的**几何级默认**；
  再否则用最近的 `StateNode` 的。几何级默认不会覆盖图元自己的值——多图元资产可以给边线、点集各自一套，
  其余 draw 共享默认。
- **拾取只打三角形图元**（线/点不是面），命中结果带 `primitiveIndex` 说明打中的是哪一份。
- **线框不要做成"另一条 Lines 图元"**：那要自己生成边表。`PolygonMode::Line`（子树或 pass override）是画法，
  不重编管线、不重传字节；只有需要**独立线宽/独立颜色/只画轮廓**时才值得做数据级线框。
- **点图元对程序有要求**：`Points` 的管线要求顶点阶段静态写 `gl_PointSize`，否则管线与它的每次 draw 都是
  无效用法（Vulkan 的规则，`maintenance5` 没开时）。内置程序写 1.0，所以任何几何体直接当点画都合法；想要
  大于一个像素的点，就给它一个自己写尺寸的程序（演示里的点云就是）。
- **代价**：N 条图元 = N 次 draw，管线按拓扑 class 各一条；顶点**只上传一次**（缓存键是
  `buffer + revision + 切片`）。索引按 buffer 共享：一个 arena 一次上传，改任一段整段重传；想让选中点集改一次
  只传它自己，就给它单独的索引 buffer。

想确认"真的画了三条"，`RenderEngine::frameTable()` 的 pass 行会给出 draw 数；测试里读 `StreamUploads` 的
uploads/aliases 计数可以钉住"顶点只传一次"。

### 3.22 逐帧驱动变换：`PositionAttitudeTransform`（位置 / 姿态 / 缩放）

`MatrixTransform` 收一个矩阵；`PositionAttitudeTransform`（OSG 同名）收**四个属性**，并在每次 set 时
自动合成 `T(position) * R(attitude) * S(scale) * T(-pivot)`。需要插值、回放或从机器人学那边直接搬一份
位姿时，用它不必每帧自己拼矩阵：

```cpp
#include <vine/graphics/PositionAttitudeTransform.hpp>

auto joint = vn::make_shared<PositionAttitudeTransform>();
joint->setPosition(Point3d(0.0, 0.0, 0.4));
joint->setAttitude(Quatd(angle, Vec3d(0.0, 0.0, 1.0)));  // 绕关节轴
joint->setPivot(Point3d(0.0, 0.0, 0.0));                 // 默认原点
joint->setScale(Vec3d(1.0, 1.0, 1.0));
root->addChild(joint);
link->addChild(link_mesh);       // 子树跟着关节走

// 机器人学那侧的位姿可以直接交过来（只改平移 + 姿态，缩放与 pivot 保持不变）
joint->setTransform(kinematics.frameInWorld(joint_frame, state));
```

规则：

- **合成顺序是 `T * R * S * T(-pivot)`**：缩放发生在节点自己的轴上，再旋转，最后平移；`pivot` 是
  局部空间中**落在 position 上的那个点**（默认原点）。四个属性都是普通值，读回来就是设进去的那份；
  `matrix()` 是只读的合成结果，与 `MatrixTransform::matrix()` 同一种拼写。
- **`setTransform(Isometry3d)` 不动缩放和 pivot**：等距变换里没有这两项；先用 `setScale()` / `setPivot()`
  设好，再逐帧只更新位姿。`transform()` 也只返回平移 + 姿态。
- **每次 set 都公告**：`announceContentChange()` 让场景的派生行和收集记忆体失效，所以回放时下一帧
  会重新收集；不要绕过 setter 去改字段。
- **零/负缩放**：0 让该轴塌成一片，负值镜像该轴（三角形绕序会翻转）。要镜像又不想翻面，就在数据侧
  做，不要在这里取负。
- **何时仍用 `MatrixTransform`**：矩阵本身就是结果（反射、投影、从外部系统整块搬来的 4×4），或者
  只有一次性的静态摆放。

### 3.23 面向屏幕：`AutoTransform`（OSG 同名 billboard）

`PositionAttitudeTransform` 的姿态来自属性；`AutoTransform` 的姿态来自**画它的那台相机**。三种模式：

- `RotateToScreen`：抵消相机旋转，子树始终与屏幕平面平行（标签 / 文字 / sprite 的经典 billboard）；
- `RotateToCamera`：局部 +Z 指向 eye（球形 billboard，偏离画面中心时会跟着转）；
- `RotateToAxis`：只绕固定轴转（默认局部 +Z），正面（默认 -Y）尽量朝向 eye —— 圆柱面 billboard，
  轴本身不动，像立在场景里的路牌。

```cpp
#include <vine/graphics/AutoTransform.hpp>

auto label = vn::make_shared<AutoTransform>();
label->setPosition(Point3d(0.0, 1.0, 0.0));
label->setAutoRotateMode(AutoTransform::AutoRotateMode::RotateToScreen);
label->setAutoScaleToScreen(true);        // OSG 的恒定像素大小
label->setMinimumScale(0.01);
label->setMaximumScale(10.0);
label->addChild(text_geometry);
root->addChild(label);
```

规则：

- **每个视图一次**：收集表按相机视图 memo（整个相机值 projection / view / eye / target / up + publication
  revision）。只有节点声明了
  `ViewDependence::ViewAndViewport`（自动缩放）时，设备像素 viewport 才进 memo 键；普通场景即使画到两个
  不同矩形也仍是一次收集。
- **viewport 从哪来**：`RenderPass` 自动填——子视口优先，其次 target 尺寸，最后是窗口 pass 的 surface
  设备像素尺寸（`PassChain::resize` 按 pixel ratio 写 `setDrawSize`，引擎每帧兜底）。直接调
  `Scene::collectDrawItems` 的宿主传 `const Viewport*`；不传就保持作者 `scale()`。
- **恒定像素大小的口径**：照 OSG，局部半径 `0.48` 覆盖 1 像素；透视/正交都按
  `projection * view` 的 `clip.w` 与 `viewport` 求像素密度，结果 clamp 到
  `[minimumScale, maximumScale]`。计算出的 scale **不写回** `scale()`（同节点可能被两个 viewport 画）。
- **`NoRotation` 也能自动缩放**：它只关掉自动旋转，屏幕缩放仍生效；没有 viewport 时退回静态摆放。
- **父变换会继承（OSG 语义）**：自动旋转是在父坐标系里算的——父旋转会被局部结果抵消（世界结果仍面向
  屏幕/相机），父缩放会进入 billboard 的最终大小。建议父缩放保持**均匀**；非均匀父缩放 + billboard
  旋转会产生拉伸/剪切。要完全静态地继承父变换，用 `NoRotation` 或 `PositionAttitudeTransform`。
- **`rotation` 在自动姿态之后应用**：可以在自己的屏幕平面里旋转 sprite；`scale` / `pivot` 与 PAT 同义。
- **`RotateToAxis` 的轴与前向**：`setAxis()` 归一化后把已有 front 重新投影到垂直平面，`setNormal()` 把
  front 投影到轴上；两者始终正交，零向量或与轴平行的 front 会被忽略。eye 落在轴上时没有唯一朝向，
  保持原姿态（identity），不会产生 NaN。轴是**局部**轴，随父节点旋转。
- **`NoRotation` 就是 PAT 的静态摆放**：`worldMatrix()`、拾取与 `Scene::boundingBox()` 看到的是它。
- **包围盒是保守的球盒**：覆盖任意朝向，所以 culling 与场景框不会因为相机换了就“跳”。自动缩放时用
  `maximumScale`（有限时）算上界；场景框允许偏大，不允许偏小。

## 4. 现成例子：怎么构建、怎么跑
### 4.1 构建

```bash
cmake -S . -B build -G Ninja            # 第三方依赖走 FetchContent（VN_USE_FETCHCONTENT=ON，默认）
cmake --build build                     # 性能跑用 -DCMAKE_BUILD_TYPE=Release
cmake --build build --target VnTest       # 只建 demo 应用
```

要求：C++20 编译器（本仓库用 `clang++-22` 开发）、CMake ≥ 3.21、Qt 6（应用与 appfw），运行需要
Vulkan loader + ICD。`scripts/gfx_lavapipe_check.sh` 可以无头跑在 **lavapipe**（软件 Vulkan）上，也可以用
真 GPU；门禁会打开 Khronos 校验层。

### 4.2 demo 应用的开关

`./build/bin/vntest` 启动应用；`app_shell` 插件搭外壳（窗口、停靠布局、控制台），`demo_plugin` 插件负责注册 demo 场景与管线。
**demo 是启动后打开的一份文档**：`vntest --open demo` 在启动时打开它，或者启动后在控制台跑 `open_demo` 命令
（`app_shell` 的唯一命令行参数就是 `--open <文档类型>`）—— 不打开就只有一个空外壳：没有场景、没有管线，也就没有画面。
下面每个开关都是**环境变量**（除 `--open` 外应用不接受其它命令行参数）：

| 环境变量 | 取值 | 作用 |
| --- | --- | --- |
| `VN_PIPELINE` | `forward` / `deferred` / `forward_shadowed` / `deferred_shadowed` | 选主窗口**路径**（`forward` / `deferred`）。**默认 `deferred`**；`*_shadowed` 两个取值只为兼容旧脚本保留，选的是与**同名无后缀**完全相同的那条路径 —— 阴影现在两条路径都会建（`addDemoLighting` 给主方向光设了 `castShadow`），后缀不再代表"另一条管线" |
| `VN_SHADER_PRESET` | 任意值 | 把内容程序换成 `flatForwardProgram()`（验证平直着色通路） |
| `VN_FRAME_PLAN` | 任意值 | attach 那一帧之后把**帧计划**打进日志：一行一 pass（顺序、目标、相机、清屏、视口、输入输出、**上一帧各自的记录耗时**）—— 见 §3.12 |
| `VN_VSG_GBUFFER` | 任意值 | 加一个 G-buffer 彩色附件（base colour / normal+factors / emissive+occlusion / view position）的 PiP 预览 |
| `VN_VSG_DEFERRED` | 任意值 | 加一条独立的"全屏延迟光照"pass（读 G-buffer 显示光照结果），用于 A/B 对照 |
| `VN_VSG_OFFSCREEN_MULTISLOT` | 任意值 | 把一个离屏 target 烘成两个内容槽（主场景 + 顶层叠加）并以 PiP 显示 |
| `VN_VSG_OFFSCREEN` | 任意值 | 加一条普通的离屏 target 配方（单槽），用于对照 |
| `VN_VSG_EXTRA_SUNS` | 任意值 | 再加两盏方向光（验证灯块与阴影槽的容量边界） |
| `VN_VSG_SLOT_DEMO` | 任意值 | 在主相机上再叠一个 (相机, 内容槽) 的 overlay pass，验证同视角多槽绘制 |
| `VN_BENCH_FRAMES` / `VN_BENCH_WARMUP` | 整数 | 基准取帧数与预热帧数（`runFrameBenchmark`）；不给就用默认值 |
| `VN_TEST_DATA_DIR` | 目录 | demo 与各测试共用的**资产根目录**。不给时的查找顺序是 `<exe>/test_data` → `<exe>/../test_data`（源码树、build 树、安装树三种布局都覆盖）；demo 的 cube map 就从这里读，找不到时**跳过那只盒子并报一行**，而不是贴一张白图 |

默认 demo（不给任何环境变量）的画面：不透明堆叠 + 主方向光投在 6×6 地面上的**阴影** + 一只**贴 cube map 的盒子** `env_box`。
它的材质纹理按**方向**采样（texcoord 通道是 3 分量，引擎据此编译 `samplerCube` 变体，见 `Geometry::setTexcoords3()`），六张面图是
`test_data/images/posx.jpg … negz.jpg`，读入后盒式滤波到 256²/面、再交给 `CubeMap::setFaceImage()` 的**具名**面（`posx` → `+X` … `negz` → `-Z`，
不靠目录排序：六个名字排出来是 -X 在 +X 前面）。盒子放在**不透明场景**里：G-buffer 的几何阶段现在和
前向阶段一样**采样材质的纹理**（2D 或 cube，按 texcoord 通道宽度选 sampler kind，见 `builtin_gbuffer.frag`），
所以带贴图的盒子可以画在**写深度**的那一趟里、自己遮挡住背面。**纹理采样由 `VN_TEXTURED` 门控，而后端只在材质的五个纹理槽
至少有一个真有可用贴图时才发这个 define** ⇒ 无纹理的不透明内容（demo 整堆盒子）连 sampler 都不声明、也没有纹理取样，
和加这个能力之前一样便宜。

那只盒子是**立方体探针（cube probe）**的样子，**不是**镜面反射：texcoord 通道里装的是"盒心 → 该片元"的**向量**（在面图
自己的坐标系里），逐片元插值后由 `samplerCube` 归一化 —— 于是每个面都是正确的探针投影，环境看起来像"贴/投在盒子上"（也
就是容易被读成"看到盒子里面"的那种观感）。这是 cube probe 的定义，不是缺陷；想要 `reflect(view_dir, n)` 的镜面观感需要
另一条着色规则，即给这只盒子自己的 `ShaderProgram`（引擎的 set 只有"按顶点给的方向采样"这一条规则，见 `addCubeMappedBox`
的注释）。另外 cube map 在这里当 base colour 用、照片本身的天空是白的，所以太阳的明暗在它身上很淡。

延迟（默认）路径还在左上角画**四格 G-buffer 预览**：按顺序是 base colour、法线（八面体编码在 rg，b/a 是 roughness /
metallic）、遮挡（附件 2 的 **alpha**）、视图位置。每格是一次全屏复制（`fullscreenCopyProgram(n)`，n 就是**附件下标**），
源是那条管线自己的 G-buffer；第三格用的是 `FullscreenCopyChannels::Alpha` 那个变体 —— 附件 2 的 rgb 是自发光，而自发光是
HDR 且这个场景不发光，直接拷 rgb 会得到一块**读起来像"没画"的黑矩形**，所以这一格显示的是它的遮挡因子：写过的像素
是 1（白）、清屏处是 0（黑），这正是"这张附件到底写了没有"的证据。判"有没有画"看法线格和基础色格：法线格对着一面
正对相机的表面应是**纯蓝**（八面体 (0,0) 在 rg、粗糙度在 b），基础色格应是场景的颜色。位置格**天生就暗**——视图位置
的 z 是负的（视图朝向的那根轴），复制进 8 位窗口时钳成 0 ——那不是"没画"。任一格**整格透明黑/全黑**（`(0,0,0,0)`，
即附件的清屏值）才是接线断了：G-buffer 那道几何 pass 必须带 `program`（见 §3 的"配方与 pass 属性"一节），
否则每个物体用自己的/前向的程序画，只写基础色一张附件，其余三张就停在清屏值上（2026-10-11 修掉的那个：默认 demo 的
后三格全黑）。

叠加场景（延迟路径 `DemoScene::buildScene()` 的覆盖层）现在只放**会混合**的内容：半透明盒子和星点 sprite。它的那趟**不写深度**
（`DepthPolicy::TestOnly`，半透明内容的规则），因此 pass 内的 drawable **无法自遮挡** —— 一只不透明的封闭盒子放进去会
透出自己的背面（看起来像挖了个洞、能看穿进去）。需要不透明封闭体就放进不透明场景（写深度）。

**天空盒**（`skyboxProgram()` + 第二组 cube map）。默认 demo 的背景是一个**天空盒**：一个**相机站在里面**的大盒子
（`kSkyRadius = 400`），材质纹理是**另一组** cube map（`test_data/images/right/left/top/bottom/front/back.jpg`，
月夜海面与群山），程序是 SDK 的内建 `skyboxProgram()`（**无光照**，就是 `texture(samplerCube, dir)`：天空不是被太阳
照的表面，太阳在它里面）。方向仍然走那唯一的规则 —— texcoord 通道装"盒心 → 该片元"的向量，`samplerCube` 归一化
（`makeDirectionBox`，与 `env_box` 同一段代码）。

两个面向使用者的要点：

- **画在哪**：`PassStage::Transparent` 那趟（叠加场景），也就是**不透明结果之后**、测深度但不写深度的 pass。
  天空的片元都很远 ⇒ 只在"还没人画过"的背景像素上通过深度测试，别处全部失败 —— 这正是"天空在所有东西后面"。
  它也顺带避开两件事：pass 级 program override（延迟 G-buffer）会盖掉它自己的程序；阴影 pass 的光相机按内容
  包围盒取景，这么大的盒子会把 shadow map 分辨率摊薄成几百个单位一格。**前向预设**同样把它放在自己的
  sky-only 叠加场景里（前向路径的覆盖层只装天空），理由相同。
- **尺寸是静态的**：盒子固定在原点。跟随相机需要每帧回调（demo 没有），按**视方向**采样需要 view 旋转
  （内容 push constant ABI 不带），所以飞得离原点很远时会看到盒子的外面。demo 的轨道相机从 ~10 单位的距离
  乘性缩放，要飞出去得很远。

shader 本身是**真文件**（`src/viz/graphics/shaders/builtin_skybox.vert/.frag`，构建期嵌入，`vn_shader_check.sh` 逐 define
组合编译），`BuiltinShaders::skyboxProgram()` 只是它的命名入口 —— 和 `forwardProgram()` / `gbufferGeometryProgram()`
同一条路。

### 4.3 两条路径各装配什么（阴影不是路径）

| 路径 | 装配内容 |
| --- | --- |
| `ShadingPath::Forward` | 一个 `PassStage::Shading` 的窗口场景 pass 画内容（可选叠加场景是同一窗口 pass 里带深度的第二笔，`PassStage::Transparent`）。 |
| `ShadingPath::Deferred` | `PassStage::Geometry` 的 pass 把内容画进**规范 G-buffer**（4 张彩色：base colour RGBA16F、八面体法线+roughness+metallic RGBA16F、emissive+occlusion RGBA16F、view position RGBA16F，加 D24 深度；发布为 `"GBuffer"`），再用一个 `Shading` 阶段的全屏光照 pass（`DrawKind::Fullscreen`）作为窗口 pass。有叠加场景时，光照结果先与离屏 composite 合成再呈现（`Transparent` → `Present`）。 |

**demo 的内容是一套词汇表、两条装配线。** 两个示例（forward / deferred）画同一批**切片**，各自只加自己确实画得对的
那些（规则写在 `DemoScene::buildScene()` 一处，见 `src/apps/vntest/plugins/demo_plugin/src/DemoScene.hpp`）：

| 切片 | forward | deferred |
| --- | --- | --- |
| 不透明底（地面 + 绿盒 + `env_box`） | 主场景 | 主场景 |
| 额外不透明盒子（颜色/深度/遮挡样本） | —— | 主场景 |
| 特性展示（线框 / 背面剔除 / 自写程序 / 点云 / 嵌套变换） | 主场景 | —— |
| 会混合的一对（半透明盒 + 星点云） | 主场景 | 叠加场景 |
| 天空盒 | 叠加场景 | 叠加场景 |

延迟路径画不了会混合的一对（G-buffer 那趟没有可混合的目标，它写的是 base colour / normal / …，不是合成结果），也画不了特性展示
（几何阶段会替换每个 drawable 自己的程序），所以那对走叠加场景；前向路径则在一个场景里画完，只要一个 sky-only 的覆盖层。
结论：**一个 `Scene` 对象无法同时服务两条路径，但“词汇表”可以** —— 共享的部分只写一次，路径差异只有一处表达。

**阴影有两半**：**哪盏灯要投影**由灯说（`Light::setCastShadow()` + `ShadowSettings{resolution, bias, strength}`），
**这张画面要不要显示阴影**由配方说（`BuiltinPipelineDesc::shadows`，默认 true；`false` 不建 pass、不挑灯、也不报"有 caster
没建 pass"，因为那是调用方自己要的）。默认灯架**不投影**，要投影就显式标出主光：
`scene.addLighting(LightRig::studio().castShadow())`（`castShadow()` 只标**第一条方向光** —— 一条链只建一张图）。
不建阴影的理由有**四条**，各报各的：内容里第二个 caster / 内容里的点光 / 这条链没有可着色的受光面（宿主自己的光照程序，
或 Unlit / Normals / Wireframe 这种没有光项的档）/ **透明场景里的 caster**（图是从不透明内容渲染的，所以混合内容被它
遮蔽、但投不进它）。
**两条路径都会**为它建一条 depth-only 的阴影 pass（`PassStage::Depth`，默认 1024²，`directionalShadowMatrix()` 从光那一侧
框住内容）。内容集合**无条件**声明阴影 ABI（内容 set：材质 0、五个纹理槽 1–5、灯 6、`vn_shadow_map` 7、`VineShadowBlock` 8；
全屏光照程序把源颜色放在 0..C-1、源深度在 C、灯在 6、阴影对同样是 map / 块），`vn_shadow.params.x` 是开关 ——
没有可用阴影时程序一次都不采那张图。阴影边缘是**着色器**算出来的，MSAA 解析不到它，所以那个 term 自己平均 **3×3**
个采样（步长取 `textureSize(vn_shadow_map, 0)`，ABI 块不用加字段）：开抗锯齿不会让阴影更软 —— 九个硬比较只把阶梯
摊成约三个纹素的九级过渡，**不是软阴影**（再软要旋转泊松 / 硬件比较核，backlog `S8`）。比较的偏移是**两项之和**：灯自己的
常量 `bias`，加上接收面逐像素扫过的深度（`dFdx`/`dFdy`）—— 透视阴影图的 reverse-Z 深度是 z² 非线性的，一个常量在远端是
米、近端是微米，不是近端 peter-pan 就是远端 acne。遮蔽强度取**投射灯自己的** `strength`
（`ShadowSettings::strength`，`params.z`）。透明内容也会带同一张图（`kTransparentRole` 那条 pass 声明它）：站在不透明
场景阴影里的玻璃会被一起压暗。宿主自己的程序声明了
`vn_shadow_map` 却没带上它时，会**按 drawable** 报一条 `DiagnosticCategory::UnsupportedRequest`，而不是画出一张"没有阴影
的阴影"。两个约定不同、且都写在 ABI 里：矩阵是**SDK 裁剪约定**（y 向上、z 0 近 → 1 远），纹理是**后端约定**
（reverse-Z、near = 1 → far = 0、v = 0 是世界的"上"），着色器里各转一次。判据见
`.ai/design/graphics-rendering.md` §2.7（五个归属）、`N16` 与 §8 T5 / T11。内容着色侧**没有保留项**：程序就是唯一入口
（见 §3），未实现的着色需要宿主自己写一个 `ShaderProgram`。

```bash
./build/bin/vntest --open demo                                # deferred（默认）
VN_PIPELINE=forward  ./build/bin/vntest --open demo         # forward
VN_VSG_GBUFFER=1     ./build/bin/vntest --open demo         # + G-buffer 预览
VN_VSG_DEFERRED=1    ./build/bin/vntest --open demo         # + 独立延迟光照 pass
VN_VSG_OFFSCREEN_MULTISLOT=1 ./build/bin/vntest --open demo # 离屏 + PiP
VN_PIPELINE=forward_shadowed ./build/bin/vntest --open demo # 接受；与 forward 完全相同（阴影已是默认）
```

### 4.4 无头验证（仓库门禁跑的就是这些）

```bash
./build/bin/test_graphics            # 设备无关的模块契约
./build/bin/test_vk                  # 后端契约 + 真设备像素判据（无 GPU 的用例 SKIP 并说明）
./build/bin/test_core                # buffer、math、io

bash scripts/vn_shader_check.sh     # 每个 shader × define 变体过 glslangValidator + 嵌入副本同步
ctest --test-dir build                # CTest 视角（见下面那段的口径）
```

**卫生脚本**（也可以单独跑）：`scripts/check_include_hygiene.py`、`check_diagnostic_formats.py`、
`check_doc_symbols.py`、`check_cross_refs.py`、**`check_public_docs.py`**（公开 SDK 头的 `@brief` / `@param` /
`@return` 基线门禁：新增的公开声明必须带文档，补文档只会让基线条目变 `stale` 而不变红，`--update` 才是降基线的那一步）、
`check_ai_docs.py --strict`、`check_export_annotations.py`、`check_vk_exposure.py`。

**设备证据在 `test_vk` 里**：离屏像素判据（`VkContentTargetTest` 的线框用例、`VkDeferredTest`、`VkContentDrawTest`
的混合/全屏用例、`VkShadowTest` 与 `VkMsaaTest`）都在真设备上画一帧、`readColorImage` 读回、逐像素判；宿主窗口的
读像素在 `VkWindowPresentTest` / `VkHostWindowReadTest`，夹具是 `tests/test_vk/TestHostWindow.hpp`（X11 走
`XGetImage`、Win32 走 `PrintWindow` 合成器读回），平台不提供窗口时据此 `SKIP` 并说出原因。

**后端自检已退役**：`vsg_backend_selftest` 与 `scripts/vsg_selftest_evidence.sh` 随旧渲染器一起删除（它们是那个渲染器自己的 <!-- drift-ok -->
相位门禁）。今天的端到端证据是 `test_vk` 与 `test_graphics` 两套设备/引擎套件加上 `scripts/` 的十道门禁；`vk_exposure` 作为 ctest 门禁
钉住“插件外壳不出现 `Vk*`”与“公开头不点名后端”（V5）。

仓库有 **33 个 CTest 套件**（`ctest --test-dir build -N`；2026-11-23 计数）。判定看失败的是哪一条：
`test_vk` 的宿主窗口用例在 WSLg 下对 500 ms 的 resize 期限敏感——**同一二进制**直接跑绿、`ctest` 偶发红，
用 `--repeat until-pass:3` 复验（backlog T36 同族）。早先在这里登记为"既有失败"的 `test_cppstd`（5）/
`test_runtime`（28）/ `test_system`（12 + 1 skip）现在都是绿的。
`test_gui` 在 CTest 下用 `QT_QPA_PLATFORM=offscreen`（见 `tests/test_gui/CMakeLists.txt`）：那条**脚本化真实文件对话框**的
用例（`UserIOTest.PickingFilesFillsTheLineWithoutSubmitting`）在无头平台自动 `GTEST_SKIP`，因为无头平台没有
可脚本化的模态窗口；offscreen 插件由测试目标自己部署（Release 树里 windeployqt 只带宿主平台插件，
少了它 Qt 会在任何用例跑起来之前 abort）。手跑这个套件时（**Windows 原生对话框**下那条用例今天仍会红，
脚本拿不到 `QFileDialog`）按约定加
`--gtest_filter=-UserIOTest.PickingFilesFillsTheLineWithoutSubmitting`：`test_gui` 259 条全绿。

## 5. 词汇：同一个东西，各家怎么叫

这一章只为一件事故：读代码时**词对不上**。Vine 有几个词与 Filament / O3DE / UE 同形却指向别的东西，也有几个
词是对的、只是名字比业界少说了一半。表里"没有对应"就写没有——不硬凑一个近似词，那样只是把对不上的地方藏起来。
英文拼写与旧中文页的对照在 [`.ai/memory/glossary.md`](../../.ai/memory/glossary.md)。

### 5.1 译名表

| 概念 | Vine | Filament | O3DE（Atom / RPI） | UE |
| --- | --- | --- | --- | --- |
| GPU 设备、队列的所有者 | `RenderDevice`（后端实现的设备接口） | `Engine` | `RHI::Device` | `FDynamicRHI` 及其 RHI 模块 |
| 一扇窗口的帧循环 | `RenderEngine` | `Renderer` | `RPI::Scene` 的帧（`OnFrameUpdate` / `Render`） | `FSceneViewport` 的宿主，没有单一名词 |
| 作者树 | `Scene` | `Scene`（实体部分） | `RPI::Scene` 的实体部分 | `UWorld` |
| 相机 + 画面区域 | `View`（一帧内的值）/ `SceneView`（窗口控制器，见 §5.6） | `View` | `RPI::View` | `FSceneView` |
| 一条 pass 的声明 | `PassDesc`（注册后的对象是 `RenderPass`） | 没有（`Renderer` 自己决定 pass） | `RPI::Pass` | RDG 的 pass |
| 一个可画项 | `DrawItem` | `Renderable` / `RenderableManager` | `RPI::DrawItem` | `FMeshBatch` |
| 一次绘制调用（一次提交） | `DrawItem`（一次提交就是一个项） | `RenderPass::Command` <!-- drift-ok --> | `RPI::DrawItem` | `FMeshDrawCommand` |
| 一个 pass 对一个视图的绘制包 | `DrawPacket`（包住 N 个 `DrawItem`） | 没有同名值（`RenderPass` 的 command list 是相近角色） | `RPI::DrawPacket` | 没有同名值（`FParallelMeshDrawCommandPass` 持有逐视图命令） |
| 编译后的整帧 | `FrameDescription`（喂后端）/ `FrameTable`（给人看，见 §5.3） | 没有 | pass 树 + `RPI::FrameGraph` | `FRDGBuilder` 建出来的图 |
| 帧结束的答案 | `FrameResult` | 没有一一对应 | 没有一一对应 | 没有一一对应 |

最后一行本来是"帧结束的答案"，它**没有对应**——而这正是信息：业界把这一层切成了更多块，Vine 只有一扇窗口一份
（一区一引擎，见 [`.ai/decisions/ADR-2026-11-13-one-engine-one-surface.md`](../../.ai/decisions/ADR-2026-11-13-one-engine-one-surface.md)）。

### 5.2 假朋友：不是那个

| 词 | 在这里是 | 不是 |
| --- | --- | --- |
| `RenderEngine` | 一扇窗口的帧循环 + 编译 | Filament / UE 的 `Engine`（那是设备所有者——在这里叫 `RenderDevice`） |
| `RenderPass` | 引擎层的一个渲染**阶段**（render stage / view + target + clear policy 那一类；`RenderPass.hpp` 的类注就写了这句） | 不是 `VkRenderPass`；同一个 framebuffer 上的几条 pass 录进后端的**一个** render pass |
| `RenderPassKey` / `RenderPassCompatibility` | 后端内部（`gfx_backend_vk`）才是"Vulkan 形状"的那两个词：兼容性 = 管道 key 的 render-pass 那一半 | 不是引擎的 pass |
| `DrawItem` | 场景里**一个可画的项**（一个 drawable） | 不是 command buffer，也不是"一次绘制调用" |
| `DrawPacket` | **一个 pass 对一个视图的整包请求**（里面是 N 个 `DrawItem`） | 不是一条 GPU 命令，也不是一次绘制调用（那是 `DrawItem`）；真正把命令记下去的是后端的录制 |
| command buffer | 后端内部的录制对象 | 前端（SDK）没有这个名字 |
| `target` | 画到哪：`RenderTarget` = 宿主的画布，`Target` = pass 的声明，`TargetDecision` = 该做什么（见 §5.4） | 不是 `GPUTexture`，也不是 `VkFramebuffer`（那两个在 `TargetObjects` 里） |
| `residency` | GPU 对象存不存在（`Use` / `Build` / `Copy` 三态） | 不是内存压力或驱逐策略 |
| `content` | 引擎持有的场景 / 材质 / 几何 / 程序 / 光源 | 不是 GPU 上的字节 |
| `DepthPolicy` | pass 对“内容自己没说深度”时的**决定**（`Disabled` / `TestOnly` / `TestAndWrite`） | 不是 `DepthState`（那一笔画自己的 test / write / compare 值）；2026-11-23 从 `DepthMode` 改名（`BC-34`） |
| `SceneBuild` | `sceneFromModel()` 的**结果**：节点树 + 转换计数（`root` / `geometries` / `skipped_*`） | 不是 `Scene`（根节点挂到哪个场景由调用方决定）；2026-11-23 从 `ModelScene` 改名（`BC-35`） |

`DrawItem` 与 `DrawPacket` 是同一句话说两次的两个阶段：`DrawItem` 于 2026-11-18 从 `RenderCommand` 改名（说出它是“一个项”），
`DrawPacket` 于 2026-11-20 从 `DrawCall` 改名（说出它是一包请求，而不是一次绘制调用）。行业里“一次绘制调用”就是一次提交，
也就是一个 `DrawItem`；整包请求在 O3DE 叫 `DrawPacket`（同样的逐视图包），UE 没有同名类型（`FMeshDrawCommand` 是逐项那条命令）。
迁移说明在 [`graphics-rendering.md`](../../.ai/design/graphics-rendering.md) §2.10。

**三个"推导"动词按输入分，不按返回分**（规范见 `graphics-scene.md` §2.12）：`collect*` 只吃**节点**，沿树折叠出
一种**作者值**（`collectRenderState` 答的还是"没人说过"的空档，不是默认值）；`resolve*` 吃**一个已有值 + 一个上下文**，
套用优先级表（`resolveRenderState(authored, pass, topology, transparent)`，并告诉你每一项是谁定的）；`effective*` 吃**节点**，
一步给出"这个节点最终用什么"（`effectiveRenderState` = 前两步的合成，`effectiveProgram` / `effectiveMaterial` 同理）。
所以看到 `resolve` 就别再去找它有没有先爬树，看到节点加上下文一起传的就是 `effective`。

### 5.3 五个帧值：一句问题，一个答案

| 值 | 回答的问题 | 生命周期 | 谁读 |
| --- | --- | --- | --- |
| `FrameDescription` | **这一帧是什么**：每条启用 pass 的身份 / order / 解析后的输入，加上 pass 自己描述的绘制 | 每帧重建；后端用完即弃 | `RenderFrameExecutor::executeFrame`（整帧传参）；宿主可读 `frameDescription()` |
| `FrameTable` | **这一帧由哪些 pass 组成**，成行 | 每帧重建，是值 | `frameTable()`、日志、HUD（§3.12） |
| `FrameCallOutcome` | **这一次 `frame()` 做了什么** | 一次调用 | 调用点 |
| `FrameResult` | **上一帧回答了什么**：图、它看到的世界、花了多少 | 每答完一帧换一次 | `frameResult()` |
| `FrameQuery` | **那张图看到的是哪个世界**：画的是哪份快照、用哪个 `View` | `FrameResult::query` 这个字段 | 拾取 / 锚点 / 对准（`FrameResult::query`） |

`FrameQuery` 不是第六个答案：它是 `FrameResult::query` 的类型，因为"哪份快照 + 哪个视图"永远一起被问，
分开放就会有一半过期。`FrameCallOutcome` 的 `NotReady` 也不是第三种结局——它是"这次调用什么都没驱动"，
理由在 `EngineNotReadyReason`（和 `prepare()` 共用同一个原因枚举）。

### 5.4 目标：六个角色，另加后端内部三个

| 角色 | 类型 | 谁拥有 | 一句话 |
| --- | --- | --- | --- |
| 宿主的画布 | `RenderTarget` | 宿主 | 一块离屏画布（颜色 / 深度附件），跨帧存在；"画到哪里"的身份就是它的地址 |
| 窗口的出口 | `WindowPresentTarget`（`PresentTarget` 的一种） | 设备发、`RenderArea` 持有 | swapchain + present；**不是画布**。平台重建窗口时它是被"移动"而不是重建，所以管道都还在 |
| pass 要画到哪 | `Target`（`Window` / `Explicit` / `Transient`） | pass 的声明（`PassDesc::target`） | 一份值，三种形状互斥；`Transient` 只说要什么，不说谁来建 |
| 兼容性与想要的尺寸 | `RenderPassCompatibility`（`TargetDesc::shape`，后端内部） | 值 | 重建**管道**看形状（格式 / 采样 / 通道结构），重建**图像**看尺寸 |
| 后端手上有什么 | `TargetInstance`（后端内部） | 后端 | 现在这组附件是按哪个 `TargetDesc` 建的、还能用么 |
| 该做什么 | `TargetDecision`（`planTarget()` 的返回，后端内部） | 后端 | `None` / `Repair`（+ 理由）/ `ResizeInPlace` / `Rebuild` |

名字的三处别混：`TargetPlan.hpp` 是这块实现的家（现在役后端的 `internal/`），`planTarget()` 是**动词**，`TargetDecision` 才是**结论**——
别用"`TargetPlan`"当"结论"说。宿主看不到的还有三个同族词：`TargetObjects`（图像 / 视图 / framebuffer，也就是
上一节说的"GPU 对象"）、`TargetTable`（一张表答 map / 形状 / 认领），以及各后端自己的 `WindowTarget`
（`WindowPresentTarget` 的实现）。

### 5.5 引擎是 frame compiler，不是 render graph

- **它做什么**：pass 声明 `(目标, 状态, 输入名)`；编译解析输入名、排序、按名字 + 形状分配 transient，产出一个
  `FrameDescription`；后端照着这个值录。**没有**那一层"从资源依赖推出 pass 顺序、自动插屏障、别名内存"的东西。
- **为什么不做**：今天的消费者不需要它——一条链就那么几条 pass，顺序由配方写明（§3.10），transient 靠声明共享
  （§3.13），屏障是后端自己的一张表。render graph 的机制（隐式资源生命周期、自动屏障、别名分配）会成为**第二个**
  决定"这帧长什么样"的地方，而没有任何证人要求它；同步本来就归后端。
- **借词不借语义**：`Transient` 用了 render graph 的词，但它只说"这条 pass 要一块什么形状的画布"，编译按
  名字 + 形状共享，**不表达读写依赖**；接线就是输入名系统本身（§3.7 / §3.13）。所以这里的 "pass" / "target" /
  "transient" 比 UE 的 RDG、Frostbite 的 FrameGraph、O3DE 的 pass 树**少做很多事**——这是有意的。
- **什么时候重开**：真的出现"资源生命周期需要推导而不是声明"的消费者（pass 多到手写顺序与共享不再可读）时，
  先写 ADR，再动手。

### 5.6 `SceneView` 是什么：每窗口的控制器

- **它是什么**：一扇窗口的那份视图状态 + 它采纳的配方——相机、内容场景、导航器、输入、跟随的表面尺寸，
  以及它 `setChain()` 采纳的 `PassChain`；它回答"哪条 pass 画我"（转发表面的问题）。
- **它不是什么**：不是帧描述里的 `View` **值**（那个是相机快照 + 设备像素区域 + 层掩码，一帧内有效）；
  不是引擎（引擎不认识相机与内容）；不是 pass 的拥有者（pass 归链）；也不决定"谁上屏"——那是表面
  （`RenderArea::present`）的声明，不是视图的猜测。
- **几个视图可以借同一个引擎，但一个区域只画一个视图**（一区一图）。要一个窗口里并排两幅画面，是宿主自己的布局：
  自己的 pass + 自己的 `PassDesc::viewport` + 清屏策略，引擎不管布局。

## 6. 延伸阅读

| 内容 | 位置 |
| --- | --- |
| 渲染视图模块说明（架构图 / 类关系图 / 简单 demo） | [`render-views.md`](render-views.md) |
| 后端契约、宿主可见事实、支持矩阵、构建与证据 | [`graphics-backends.md`](graphics-backends.md) |
| vk 的设计、契约、坑与实施记录 | [`.ai/design/vk-backend.md`](../../.ai/design/vk-backend.md) |
| vsg 的历史记录（已退休，不维护） | [`.ai/design/vsg-backend.md`](../../.ai/design/vsg-backend.md)、[`.ai/design/vsg-pitfalls.md`](../../.ai/design/vsg-pitfalls.md) |
| 设计文档（渲染管线 / 状态 / 阴影 / 延迟 / overlay） | `.ai/design/*.md` |
| 简明模块笔记（坑清单、实测结论、变异证据） | `.ai/memory/graphics.md` |
| 可执行的契约 | `tests/test_graphics/`、`tests/test_vk/` |
| 后端自己的设备无关低层单元 | `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/`（`vk-backend.md` C10） |
