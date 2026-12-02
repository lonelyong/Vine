#pragma once

#include <vine/appfw/Plugin.hpp>

#include "MeshStudioBackstage.hpp"

namespace vn::appfw
{

class Application;

} // namespace vn::appfw

namespace vn::meshstudio
{

/**
 * @brief Mesh Studio 产品插件：一种模型文档类型 + 一个模型信息面板。
 *
 * 它把文档模型端到端跑一遍，作为**可点的**参考实现：
 *   - 登记文档类型 `"model"`；
 *   - 登记**两个打开器**（内存里的网格 / 磁盘上的网格文件）—— 一种类型吃多种载荷。编辑器要把 mesh 与 b-rep
 *     分成两个类型（操作逻辑不同），那只是登记方式不同，框架不需要为这两种应用分叉；
 *   - 把自己的面板挂到右侧 dock 上，并让它跟着当前文档走（面板自己听 `currentChanged`，见 ModelInfoPanel）：
 *     一个是模型信息面板（类型 / 标题 / 三个数），一个是结构面板（节点树、显隐、当前选择、尺寸读数 ——
 *     选择与显隐是视图状态，面板只是它的读者，见 StructurePanel）；
 *   - 往外壳的 Ribbon 里加一个 Edit tab（简化 / 法线 / 对准选中），并把打开 / 导出放进外壳 Backstage 的
 *     Open / Export 页：条目和按钮都只绑定**命令名**，能不能点由命令注册表回答，于是"没有模型文档时灰掉"
 *     不需要这一层知道文档是什么（见 MeshStudioRibbon / MeshStudioBackstage）。
 *
 * 文档只拿数据、不碰渲染（appfw-document-model.md 3.1.5）：这里没有渲染会话 —— 把模型画出来是视图层（3.1.5）的事，
 * 而一块视图自带一份资源（每个 3D 文档一个 `RenderControl` = 一个设备）；没有设备数量上限（旧的 4 设备天花板
 * 随参考后端一起退役），服务不了的那一次 attach 仍**以理由失败**（`RenderControl` 进 `Failed` 并给出
 * `failureReason()`），不是把异常丢进事件循环。
 *
 * 面板"谁该看见"今天是插件自己建自己挂（框架还没有面板注册表，§12）；有了之后这一段变成一条声明。
 */
class MeshStudioPlugin : public vn::appfw::Plugin {
    VN_OBJECT_META_DECL;

  public:
    MeshStudioPlugin();

  public:
    vn::async::Task<void> load(vn::appfw::PluginLoadContext* context) override;

    /**
     * @brief 随着插件卸载撤回本产品的 Backstage 页，别留下指向已注销命令的条目。
     *
     * @param context 本次卸载的上下文。
     */
    void unload(vn::appfw::PluginLoadContext* context) override;

  private:
    /**
     * @brief 登记文档类型与两个打开器（不碰 UI）。
     *
     * @param app 宿主应用。
     */
    void registerDocumentSurface(vn::appfw::Application& app);

    /**
     * @brief 登记"文档类型 → 视图"（只有 GUI 宿主才有视图注册表）。
     *
     * @param app 宿主应用。
     */
    void registerView(vn::appfw::Application& app);

    /**
     * @brief 建模型信息面板并挂到右侧 dock；没有主窗口（无头运行）时什么也不做。
     *
     * @param app 宿主应用。
     */
    void installInfoPanel(vn::appfw::Application& app);

    /**
     * @brief 建结构面板（当前文档的节点树 + 显隐 + 选择读数）并挂到右侧 dock；没有主窗口时什么也不做。
     *
     * @param app 宿主应用。
     */
    void installStructurePanel(vn::appfw::Application& app);

    /**
     * @brief 往 Ribbon 加本产品的 Edit tab；没有主窗口（无头运行）时什么也不做。
     *
     * @param app 宿主应用。
     */
    void installRibbon(vn::appfw::Application& app);

    /**
     * @brief 往外壳 Backstage 加本产品的 Open / Export 页；没有窗口或没有 Backstage 时什么也不做。
     *
     * @param app 宿主应用。
     */
    void installBackstage(vn::appfw::Application& app);

    /// Backstage 页的拥有者；页 widget 由 Backstage 持有，这里持有包装对象直到卸载。
    MeshStudioBackstage backstage_pages_;
};

} // namespace vn::meshstudio
