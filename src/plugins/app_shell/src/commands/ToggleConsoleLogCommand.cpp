#include "ToggleConsoleLogCommand.hpp"

#include "ConsoleLogRouter.hpp"

#include <vine/appfw/Application.hpp>
#include <vine/appfw/ConfigManager.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/UserIO.hpp>

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(ToggleConsoleLogCommand, vn::appfw::Command)

vn::async::Task<vn::appfw::CommandResult> ToggleConsoleLogCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app = context ? context->application() : nullptr;
    auto* io  = app ? app->userIO() : nullptr;
    auto* cfg = app ? app->configManager() : nullptr;

    if (!cfg) {
        if (io) {
            io->putString(vn::appfw::translate("app_shell", "The configuration manager is unavailable"));
        }
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::appfw::translate("app_shell", "The configuration manager is unavailable"));
    }

    const String key     = consoleLogConfigKey();
    const bool   enabled = !cfg->getBool(key, true);
    cfg->setBool(key, enabled); // 触发 changed，AppShellPlugin 同步 sink 的原子开关

    // The state is already owned by the configuration key (`list_config` reads it); this sentence is its human
    // presentation, not a second declaration of the fact.
    if (io) {
        io->putString(enabled ? vn::appfw::translate("app_shell", "Logging to the console: on")
                              : vn::appfw::translate("app_shell", "Logging to the console: off"));
    }

    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::app_shell
