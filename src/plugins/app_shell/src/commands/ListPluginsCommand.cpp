#include "ListPluginsCommand.hpp"

#include <optional>
#include <utility>
#include <vector>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/PluginManager.hpp>
#include <vine/appfw/UserIO.hpp>

#include "ListSupport.hpp"

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(ListPluginsCommand, vn::appfw::Command)

std::vector<vn::appfw::CommandParameterSet> ListPluginsCommand::parameterSets() const
{
    return { detail::filterParameterSet(
        vn::appfw::translate("app_shell", "Text to match in a plugin name or description (case-insensitive)")) };
}

std::vector<vn::appfw::CommandOutput> ListPluginsCommand::outputs() const
{
    using vn::appfw::CommandOutput;
    using vn::appfw::CommandParameterKind;

    return { CommandOutput{ .name  = u8"rows",
                            .shape = detail::rowsShape({ { u8"name", CommandParameterKind::String },
                                                         { u8"display_name", CommandParameterKind::String },
                                                         { u8"state", CommandParameterKind::String },
                                                         { u8"version", CommandParameterKind::String },
                                                         { u8"description", CommandParameterKind::String } }) } };
}

vn::async::Task<vn::appfw::CommandResult> ListPluginsCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app = context ? context->application() : nullptr;
    auto* pm  = app ? app->pluginManager() : nullptr;
    auto* io  = app ? app->userIO() : nullptr;
    if (pm == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The plugin manager is not ready"));
    }

    const String                          filter = context->arguments().value<String>(u8"filter").value_or(String{});
    std::vector<vn::appfw::CommandValue> rows;
    for (const vn::appfw::PluginEntry& entry : pm->pluginEntries()) {
        const String state = detail::pluginStateLabel(entry.state);
        if (!detail::matchesFilter(filter, { entry.info.name, entry.info.display_name, entry.info.description, state })) {
            continue;
        }

        // The row is gathered ONCE: the same facts paint the human line and fill the declared record. The record
        // carries the stable state spelling, because a document consumer never reads a translated word.
        rows.push_back(detail::rowValue({ vn::appfw::CommandValue(entry.info.name),
                                          vn::appfw::CommandValue(entry.info.display_name),
                                          vn::appfw::CommandValue(vn::appfw::pluginStateName(entry.state)),
                                          vn::appfw::CommandValue(entry.info.version),
                                          vn::appfw::CommandValue(entry.info.description) }));

        if (io != nullptr) {
            // 每行：名称 (显示名) [状态] 版本  描述；空字段不占位，所以一行就是一条可读的记录。
            String line = entry.info.name;
            if (!entry.info.display_name.empty() && entry.info.display_name != entry.info.name) {
                line += String(u8" (") + entry.info.display_name + String(u8")");
            }
            line += String(u8"  [") + state + String(u8"]");
            if (!entry.info.version.empty()) {
                line += String(u8"  ") + entry.info.version;
            }
            if (!entry.info.description.empty()) {
                line += String(u8"  ") + entry.info.description;
            }
            io->putString(line);
        }
    }
    if (io != nullptr && rows.empty()) {
        io->putString(filter.empty() ? vn::appfw::translate("app_shell", "No plugin is installed")
                                     : vn::appfw::translate("app_shell", "No plugin matches '") + filter + String(u8"'"));
    }

    vn::appfw::CommandResult result(vn::appfw::CommandStatus::Success);
    result.setOutput(u8"rows", vn::appfw::CommandValue(std::move(rows)));
    co_return result;
}

} // namespace vn::app_shell
