#include "ListPluginsCommand.hpp"

#include <optional>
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
    return { vn::appfw::CommandOutput{ .name = u8"count", .kind = vn::appfw::CommandParameterKind::Integer } };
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

    const String filter  = context->arguments().value<String>(u8"filter").value_or(String{});
    int          shown   = 0;
    if (io != nullptr) {
        for (const vn::appfw::PluginEntry& entry : pm->pluginEntries()) {
            const String state = detail::pluginStateLabel(entry.state);
            if (!detail::matchesFilter(filter, { entry.info.name, entry.info.display_name, entry.info.description, state })) {
                continue;
            }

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
            ++shown;
        }
        if (shown == 0) {
            io->putString(filter.empty() ? vn::appfw::translate("app_shell", "No plugin is installed")
                                         : vn::appfw::translate("app_shell", "No plugin matches '") + filter + String(u8"'"));
        }
    }

    vn::appfw::CommandResult result(vn::appfw::CommandStatus::Success);
    result.setOutput(u8"count", vn::appfw::CommandValue(shown));
    co_return result;
}

} // namespace vn::app_shell
