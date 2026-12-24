#include "ToggleConsoleLogCommand.hpp"

#include "ConsoleLogRouter.hpp"

#include <vine/appfw/Application.hpp>
#include <vine/appfw/ConfigManager.hpp>
#include <vine/appfw/Translation.hpp>

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(ToggleConsoleLogCommand, vn::appfw::Command)

vn::async::Task<vn::appfw::CommandResult> ToggleConsoleLogCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app = context ? context->application() : nullptr;
    auto* cfg = app ? app->configManager() : nullptr;

    if (!cfg) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The configuration manager is unavailable"));
    }

    const logging::LogLevel current    = consoleLogLevelFromConfig(*cfg);
    const bool             turning_on = current == logging::LogLevel::Off;
    setConsoleLogLevel(*cfg, turning_on ? logging::LogLevel::Info : logging::LogLevel::Off);

    // The state is already owned by the configuration key (`list_config` reads it); this sentence is the run's WORDS
    // about what it did, so it travels in `message` and every host shows it.
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success,
                                       turning_on ? vn::appfw::translate("app_shell", "Logging to the console: on")
                                                  : vn::appfw::translate("app_shell", "Logging to the console: off"));
}

} // namespace vn::app_shell
