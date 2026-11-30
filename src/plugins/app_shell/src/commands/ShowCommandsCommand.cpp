#include "ShowCommandsCommand.hpp"

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CommandManagerDialog.hpp>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandManager.hpp>

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(ShowCommandsCommand, vn::appfw::Command)

vn::async::Task<vn::appfw::CommandResult> ShowCommandsCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app = context ? context->application() : nullptr;
    auto* cm  = app ? app->commandManager() : nullptr;
    if (!cm) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::appfw::translate("app_shell", "The command manager is not ready"));
    }

    auto* dlg = new vn::appfw::gui::CommandManagerDialog(cm);
    dlg->resize(640, 420);
    dlg->exec();
    delete dlg;
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::app_shell
