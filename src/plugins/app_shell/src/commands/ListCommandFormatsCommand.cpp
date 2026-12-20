#include "ListCommandFormatsCommand.hpp"

#include <utility>
#include <vector>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/Translation.hpp>

#include "ListSupport.hpp"

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(ListCommandFormatsCommand, vn::appfw::Command)

std::vector<vn::appfw::CommandParameterSet> ListCommandFormatsCommand::parameterSets() const
{
    return { detail::filterParameterSet(
        vn::appfw::translate("app_shell", "Text to match in a format name, owner or description (case-insensitive)")) };
}

std::vector<vn::appfw::CommandOutput> ListCommandFormatsCommand::outputs() const
{
    using vn::appfw::CommandOutput;
    using vn::appfw::CommandParameterKind;

    return { CommandOutput{ .name  = u8"rows",
                            .shape = detail::rowsShape({ { u8"name", CommandParameterKind::String },
                                                         { u8"owner", CommandParameterKind::String },
                                                         { u8"description", CommandParameterKind::String } }) } };
}

vn::async::Task<vn::appfw::CommandResult> ListCommandFormatsCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app = context ? context->application() : nullptr;
    auto* cm  = app ? app->commandManager() : nullptr;
    if (cm == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The command manager is not ready"));
    }

    const String                                               filter = context->arguments().value<String>(u8"filter").value_or(String{});
    std::vector<vn::appfw::CommandValue>                       rows;
    for (const vn::appfw::CommandOutputSerializerInfo& info : cm->commandOutputSerializers()) {
        if (!detail::matchesFilter(filter, { info.name, info.owner, info.description })) {
            continue;
        }
        // The row keeps the fields APART and in the declared order, like every other listing: the declaration states
        // the columns and the host owns the layout (2.25).
        rows.push_back(detail::rowValue({ vn::appfw::CommandValue(info.name),
                                          vn::appfw::CommandValue(info.owner),
                                          vn::appfw::CommandValue(info.description) }));
    }

    const String message =
        rows.empty() ? (filter.empty()
                            ? vn::appfw::translate("app_shell", "No output format is registered")
                            : vn::appfw::translate("app_shell", "No output format matches '") + filter + String(u8"'"))
                     : String{};

    vn::appfw::CommandResult result(vn::appfw::CommandStatus::Success, message);
    result.setOutput(u8"rows", vn::appfw::CommandValue(std::move(rows)));
    co_return result;
}

} // namespace vn::app_shell
