#include "ShowConfigWindowCommand.hpp"

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/ConfigWindow.hpp>

#include <vine/appfw/Application.hpp>

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(ShowConfigWindowCommand, vn::appfw::Command)

vn::async::Task<vn::appfw::CommandResult> ShowConfigWindowCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app = context ? context->application() : nullptr;
    if (!app) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::appfw::translate("app_shell", "The application is not ready"));
    }
    auto* win = new vn::appfw::gui::ConfigWindow(app->configRegistry(), app->configManager());
    win->setWindowTitle(vn::appfw::translate("app_shell", "Settings"));
    win->resize(480, 360);
    win->exec();
    delete win;
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::app_shell
