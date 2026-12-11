#include "ListCommandsCommand.hpp"

#include <optional>
#include <utility>
#include <vector>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandAvailability.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/UserIO.hpp>

#include "ListSupport.hpp"

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(ListCommandsCommand, vn::appfw::Command)

std::vector<vn::appfw::CommandParameterSet> ListCommandsCommand::parameterSets() const
{
    return { detail::filterParameterSet(
        vn::appfw::translate("app_shell", "Text to match in a command name, alias, group or description (case-insensitive)")) };
}

std::vector<vn::appfw::CommandOutput> ListCommandsCommand::outputs() const
{
    using vn::appfw::CommandOutput;
    using vn::appfw::CommandParameterKind;

    return { CommandOutput{ .name  = u8"rows",
                            .shape = detail::rowsShape({ { u8"name", CommandParameterKind::String },
                                                         { u8"description", CommandParameterKind::String },
                                                         { u8"enabled", CommandParameterKind::Integer } }) } };
}

vn::async::Task<vn::appfw::CommandResult> ListCommandsCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app = context ? context->application() : nullptr;
    auto* cm  = app ? app->commandManager() : nullptr;
    auto* io  = app ? app->userIO() : nullptr;
    if (!cm) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The command manager is not ready"));
    }

    // The admission value this run was checked with: the same host capabilities and interactive answer the dispatch
    // used, so "the host cannot run it" is judged once, by the evaluator every surface shares.
    const vn::appfw::CommandAvailabilityContext admission = context->admission();
    const String                                  filter    = context->arguments().value<String>(u8"filter").value_or(String{});
    std::vector<vn::appfw::CommandValue>          rows;
    // 每行输出：完整命令名 [别名] 描述；commandInfos() 已按命令名字母序排列。
    for (const auto& info : cm->commandInfos()) {
        const vn::appfw::CommandAvailability availability = info.requirements.evaluate(admission);
        if (availability.reason == vn::appfw::CommandAvailabilityReason::MissingHostCapability
            || availability.reason == vn::appfw::CommandAvailabilityReason::NotInteractive) {
            continue;
        }

        bool matched = detail::matchesFilter(filter, { info.name, info.group, info.description });
        if (!matched) {
            for (const String& alias : info.aliases) {
                if (detail::matchesFilter(filter, { alias })) {
                    matched = true;
                    break;
                }
            }
        }
        if (!matched) {
            continue;
        }

        // One row serves both answers: the painted line and the record a data consumer reads. `enabled` is a 1/0
        // fact, never the translated marker the line carries.
        rows.push_back(detail::rowValue({ vn::appfw::CommandValue(info.name),
                                          vn::appfw::CommandValue(info.description),
                                          vn::appfw::CommandValue(info.enabled ? 1 : 0) }));

        if (io) {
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
    if (io && rows.empty()) {
        io->putString(filter.empty() ? vn::appfw::translate("app_shell", "No command is registered")
                                     : vn::appfw::translate("app_shell", "No command matches '") + filter + String(u8"'"));
    }

    vn::appfw::CommandResult result(vn::appfw::CommandStatus::Success);
    result.setOutput(u8"rows", vn::appfw::CommandValue(std::move(rows)));
    co_return result;
}

} // namespace vn::app_shell
