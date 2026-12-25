#pragma once

#include <vine/Signal.hpp>
#include <vine/appfw/Plugin.hpp>

#include "MeshStudioBackstage.hpp"

namespace vn::appfw
{

class Application;

} // namespace vn::appfw

namespace vn::appfw::gui
{

class MainWindow;

} // namespace vn::appfw::gui

namespace meshstudio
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
 *     选择与显隐是视图状态，面板只是它的读者，见 ModelStructurePanel）；
 *   - 往外壳的 Ribbon 里加一个 Edit tab（简化 / 法线 / 对准选中），并把打开 / 导出放进外壳 Backstage 的
 *     Open / Export 页：条目和按钮都只绑定**命令名**，能不能点由命令注册表回答，于是"没有模型文档时灰掉"
 *     不需要这一层知道文档是什么（见 MeshStudioRibbon / MeshStudioBackstage）。
 *
 * 文档只拿数据、不碰渲染（appfw-document-model.md 3.1.5）：这里没有渲染会话 —— 把模型画出来是视图层（3.1.5）的事，
 * 而一块视图自带一份资源（每个 3D 文档一个 `RenderControl` = 一个设备）；没有设备数量上限（旧的 4 设备天花板
 * 随参考后端一起退役），服务不了的那一次 attach 仍**以理由失败**（`RenderControl` 进 `Failed` 并给出
 * `failureReason()`），不是把异常丢进事件循环。
 *
 * 面板和其它贡献一样是注册：load() 把面板交给窗口的 DockPanelManager（createPanel，id = meshstudio.dock.*），
 * 管理器拥有它并按 id 查找；何时创建由产品自己决定（能力守卫之后），不是缺一张注册表。
 */
class MeshStudioPlugin : public vn::appfw::Plugin {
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
     * @brief 把本产品的全部界面贡献装到 load() 解析出的那个窗口上。
     *
     * @details
     * - 顺序有意义：文档表面（类型、打开器、命令）先登记，这里绑命令名的 Ribbon 按钮与 Backstage 条目才能解析；
     *   面板、Ribbon、Backstage 各自仍是独立函数，测试可以直接调用（见 MeshStudioRibbon/MeshStudioBackstage）。
     * - 窗口由调用方传入而不是在安装函数里再查一遍 `MainWindow::current()`：贡献依赖的是本次 load 找到的窗口，
     *   不是环境里的当前窗口（apps-product-template.md 2.11）。
     *
     * @param app    宿主应用（文档管理器提供面板跟随的文档）。
     * @param window 接收面板、Ribbon 页与 Backstage 页的主窗口。
     */
    void installGuiContributions(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window);

    /**
     * @brief 建模型信息面板并挂到右侧 dock。
     *
     * @param app    宿主应用。
     * @param window 接收 dock 面板的主窗口。
     */
    void installModelInfoPanel(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window);

    /**
     * @brief 建结构面板（当前文档的节点树 + 显隐 + 选择读数）并挂到右侧 dock。
     *
     * @param app    宿主应用。
     * @param window 接收 dock 面板的主窗口。
     */
    void installModelStructurePanel(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window);

    /**
     * @brief 往 Ribbon 加本产品的 Edit tab；宿主没建 Ribbon 时什么也不做。
     *
     * @param app    宿主应用（产品命令策略决定哪些按钮出现在界面上）。
     * @param window 接收 tab 的主窗口。
     */
    void installRibbon(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window);

    /**
     * @brief 往外壳 Backstage 加本产品的 Export 页（Open / Save 由外壳的 FilePages 从注册表构建）；宿主没建 Backstage 时留下空的拥有者。
     *
     * @param app    宿主应用（产品命令策略决定哪些页出现）。
     * @param window 接收页的主窗口。
     */
    void installBackstage(vn::appfw::Application& app, vn::appfw::gui::MainWindow& window);

    /**
     * @brief Opens the files this process was launched with, once the boot is over.
     *
     * @details
     * - The boot is over where a top-level command is first admitted (`Application::bootFinished()`), and a launched
     *   file is opened by dispatching the shell's `open_document` command with the `model` type id - so the
     *   launch gets the command's progress bar, cancel button, history entry and failure sentence instead of a second
     *   reading path.
     * - The handler starts a detached coroutine that holds no plugin state (`openLaunchedFiles()`,
     *   `LaunchedFiles.hpp`), so the work survives the plugin being disabled mid-run and needs no bookkeeping beyond
     *   the connection.
     * - Called from `load()`'s `HostCapability::Widgets` branch, which OWNS the windowed-host question: a console host
     *   loads this plugin too and names its file as a command argument, so subscribing there would open it twice.
     *   This function does not re-ask a capability its caller already established.
     *
     * @param app The application whose boot is observed; borrowed for the connection's lifetime.
     */
    void subscribeLaunchedFiles(vn::appfw::Application& app);

    /// Backstage 页的拥有者；页 widget 由 Backstage 持有，这里持有包装对象直到卸载。
    MeshStudioBackstage backstage_pages_;

    /// The connection to `Application::bootFinished()`; cancelled in unload() so a reloaded plugin adds its own.
    vn::Connection boot_finished_;
};

} // namespace meshstudio
