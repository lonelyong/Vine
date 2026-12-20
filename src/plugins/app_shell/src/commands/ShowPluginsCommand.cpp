#include "ShowPluginsCommand.hpp"

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/PluginManagerDialog.hpp>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/PluginManager.hpp>

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(ShowPluginsCommand, vn::appfw::Command)

vn::async::Task<vn::appfw::CommandResult> ShowPluginsCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app = context ? context->application() : nullptr;
    auto* pm  = app ? app->pluginManager() : nullptr;
    if (!pm) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::appfw::translate("app_shell", "The application is not ready"));
    }

    auto* dlg = new vn::appfw::gui::PluginManagerDialog(pm);
    dlg->setWindowTitle(vn::appfw::translate("app_shell", "Plugin manager"));
    dlg->resize(780, 500);
    dlg->exec();
    delete dlg;
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::app_shell
