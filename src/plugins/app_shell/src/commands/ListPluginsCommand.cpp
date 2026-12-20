#include "ListPluginsCommand.hpp"

#include <optional>
#include <utility>
#include <vector>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/PluginManager.hpp>
#include <vine/appfw/Translation.hpp>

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
        // The row keeps the fields APART and in the declared order: the declaration states the columns and their
        // headers, and the host owns the layout (2.25). The stable state spelling, never a translated label, is the
        // fact a document consumer reads.
        const String state = vn::appfw::pluginStateName(entry.state);
        if (!detail::matchesFilter(filter, { entry.info.name, entry.info.display_name, entry.info.description, state })) {
            continue;
        }

        rows.push_back(detail::rowValue({ vn::appfw::CommandValue(entry.info.name),
                                          vn::appfw::CommandValue(entry.info.display_name),
                                          vn::appfw::CommandValue(state),
                                          vn::appfw::CommandValue(entry.info.version),
                                          vn::appfw::CommandValue(entry.info.description) }));
    }

    // No rows is a WORD, not an empty table: the host renders a table only when there is one, so the command says why
    // the answer is empty - and a format run carries the sentence in the document instead of losing it.
    const String message =
        rows.empty() ? (filter.empty()
                            ? vn::appfw::translate("app_shell", "No plugin is installed")
                            : vn::appfw::translate("app_shell", "No plugin matches '") + filter + String(u8"'"))
                     : String{};

    vn::appfw::CommandResult result(vn::appfw::CommandStatus::Success, message);
    result.setOutput(u8"rows", vn::appfw::CommandValue(std::move(rows)));
    co_return result;
}

} // namespace vn::app_shell
