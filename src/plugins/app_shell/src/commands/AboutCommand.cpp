#include "AboutCommand.hpp"

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/AboutDialog.hpp>
#include <vine/appfw/gui/Backstage.hpp>
#include <vine/appfw/gui/MainWindow.hpp>

#include <vine/appfw/Application.hpp>

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(AboutCommand, vn::appfw::Command)

vn::async::Task<vn::appfw::CommandResult> AboutCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app = context ? context->application() : nullptr;
    if (!app) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::appfw::translate("app_shell", "The application is not ready"));
    }

    // “关于”是 Backstage 的一页：命令只是把它打开，内容由外壳在装配时填进 AboutPanel。
    if (auto* window = vn::appfw::gui::MainWindow::current(); window != nullptr) {
        if (auto* backstage = window->backstage(); backstage != nullptr) {
            if (auto* page = backstage->findPage(vn::appfw::gui::BackstagePageRole::About); page != nullptr) {
                backstage->setCurrentPage(page);
                backstage->open();
                co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
            }
        }
    }

    // 没有 Backstage 的宿主（或没装那页）：退回对话框；它读的也是 Application::appInfo()，与页面同一份内容。
    auto* dlg = new vn::appfw::gui::AboutDialog();
    dlg->resize(460, 360);
    dlg->exec();
    delete dlg;
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::app_shell
