#pragma once

#include <memory>

#include <QVBoxLayout>
#include <QWidget>

#include <vine/async/DetachedTask.hpp>

#include <vine/appfw/Document.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/RenderControl.hpp>
#include <vine/appfw/gui/View3D.hpp>

#include "DemoDocument.hpp"
#include "DemoScene.hpp"

namespace vn::demo
{

/**
 * @brief 演示文档的视图：**自带渲染面**（一个文档 = 一个视图 = 它自己那份资源）。
 *
 * 今天的外壳不再在启动时建中央区那块 `RenderControl`，演示的整条编排搬到这里：
 *
 *  - 第一次上屏（`activate()`）时造骨架 —— 场景、相机、pass、管线（`DemoScene::install()`，**必须在 attach
 *    之前**，管线是照已登记的 pass 建的）；
 *  - 然后 `RenderControl::init()` 建会话（宿主给时机、控件维护会话：布局还没跑出来时它会返回 false，下次
 *    `activate()` 再试）；
 *  - 会话起来之后才去装贴图（`assembleDemoContentLater()`，它自己等 attach 结束），重活仍在别的线程上。
 *
 * 这块控件由视图自己回答（实现 `gui::View3D`：本视图只有一个窗格），派发时解析的目标就是本视图 —— 别的插件
 * （`test_plugin` 的实时渲染演示就是）不必认识任何具体视图类；视图不往窗口上发布任何东西（没有发布槽，见
 * ADR-2026-10-24-command-target.md）。
 */
class DemoView final : public vn::appfw::gui::DocumentView, public vn::appfw::gui::View3D {
  public:
    /**
     * @brief 造一份演示视图（连同它自己的渲染面）。
     *
     * @param document 演示文档（生命周期长于本视图）。
     */
    explicit DemoView(DemoDocument& document)
      : DocumentView(document, new QWidget())
    {
        control_     = new vn::appfw::gui::RenderControl();
        auto* layout = new QVBoxLayout(impl<QWidget>());
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(control_->impl<QWidget>());
    }

  public:
    /**
     * @brief 本视图自己（连带它自己的渲染控件）：一实例一页。
     *
     * @return 本视图。
     */
    vn::appfw::gui::UIElement* content() override
    {
        return this;
    }

    /**
     * @brief 上屏：首次造骨架，并把"建会话 + 开内容"安排到**下一拍**（见 activate 的注释）。
     */
    void activate() override;

    /**
     * @brief 下屏：没有窗口级状态要收（会话与场景留着，切回来就接着用）。
     */
    void deactivate() override;

    /**
     * @brief `gui::View3D` 的实现：本视图只有一个窗格，画面请求与一帧请求都转给它自己的控件。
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

  private:
    vn::appfw::gui::RenderControl* control_ = nullptr;
    std::shared_ptr<DemoScene>     scene_;
    bool                           attach_posted_   = false;
    bool                           content_started_ = false;
};

inline void DemoView::activate()
{
    if (scene_ == nullptr) {
        scene_ = std::make_shared<DemoScene>(control_);
        scene_->install();
    }

    // 会话**立刻**开始建（不排到下一拍）：`initAsync()` 不挂起（`co_return init()`，见它的契约与用例
    // `InitAsyncCompletesWithoutSuspending`），而 `DetachedTask` 是急的 —— 所以 attach 就在这一拍、在应用线程上
    // 跑完（设备 + 管线 + 那一帧）。这一拍文档刚被打开、表面还没上屏（容器要到 Presenting 才显示出来），所以
    // 那几百毫秒不会以"半成品"的样子露在屏上；真正被挪到池上的是**资源**（十二张面，见 assembleDemoContentLater()）。
    // TODO(生命周期)：这一支捕获 this —— 文档在 attach 途中被关掉时会悬空（视图与它的控件都随文档消失）。
    // 要定的是"谁替这个异步负责"：宿主驱动（宿主拥有视图，天然知道它什么时候死）或让视图/场景共享控件所有权。
    if (!attach_posted_) {
        attach_posted_ = true;
        [](DemoView* self) -> vn::async::DetachedTask {
            const bool attached = co_await self->control_->initAsync();
            if (attached && !self->content_started_) {
                self->content_started_ = true;
                // Dev switch: the first frame is rendered (by the attach), so the plan's per-pass record costs are
                // real - this is the moment "what does this pipeline draw" can be answered with numbers.
                self->scene_->logFrameTable();
                assembleDemoContentLater(self->scene_);
            }
        }(this);
    }

    // 发布"当前 3D 视图"已取消：窗口**派生**回答（当前文档视图 → 活动窗格），视图不再往窗口里写任何东西 ——
    // 单槽发布会让两个可见区域互相覆盖（见 ADR-2026-10-24-command-target.md）。
}

inline void DemoView::deactivate()
{
    // 下屏的收尾：视图不持有任何窗口级状态，所以这里没有要收的东西（场景与会话留着，切回来接着用）。
}

/**
 * @brief 视图工厂：登记给 `"demo"` 类型。
 *
 * @param document 要呈现的文档。
 * @return 新的视图（调用方通过返回的指针持有它），或空指针（不是演示文档）。
 */
inline std::unique_ptr<vn::appfw::gui::DocumentView> createDemoView(vn::appfw::Document& document)
{
    auto* demo = dynamic_cast<DemoDocument*>(&document);
    if (demo == nullptr) {
        return nullptr;
    }
    return std::make_unique<DemoView>(*demo);
}

} // namespace vn::demo
