#include "ListCommandsCommand.hpp"

#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/UserIO.hpp>

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(ListCommandsCommand, vn::appfw::Command)

vn::async::Task<vn::appfw::CommandResult> ListCommandsCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app = context ? context->application() : nullptr;
    auto* cm  = app ? app->commandManager() : nullptr;
    auto* io  = app ? app->userIO() : nullptr;
    if (!cm) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::appfw::translate("app_shell", "The command manager is not ready"));
    }

    if (io) {
        // 每行输出：完整命令名 [别名] 描述；commandInfos() 已按命令名字母序排列。
        for (const auto& info : cm->commandInfos()) {
            String line = info.name;

            if (!info.aliases.empty()) {
                line += String(u8" (");
                bool first = true;
                for (const auto& alias : info.aliases) {
                    if (!first) {
                        line += String(u8", ");
                    }
                    line += alias;
                    first = false;
                }
                line += String(u8")");
            }

            if (!info.description.empty()) {
                line += String(u8"  ") + info.description;
            }

            // Disabled commands stay registered and listed; the marker explains why
            // they cannot be started.
            if (!info.enabled) {
                line += vn::appfw::translate("app_shell", "  [disabled]");
            }

            io->putString(line);
        }
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::app_shell
