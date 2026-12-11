#include "ListTasksCommand.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/ProgressHost.hpp>
#include <vine/appfw/UserIO.hpp>

#include "ListSupport.hpp"

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(ListTasksCommand, vn::appfw::Command)

std::vector<vn::appfw::CommandParameterSet> ListTasksCommand::parameterSets() const
{
    return { detail::filterParameterSet(
        vn::appfw::translate("app_shell", "Text to match in a task title or stage (case-insensitive)")) };
}

std::vector<vn::appfw::CommandOutput> ListTasksCommand::outputs() const
{
    using vn::appfw::CommandOutput;
    using vn::appfw::CommandParameterKind;

    return { CommandOutput{ .name  = u8"rows",
                            .shape = detail::rowsShape({ { u8"foreground", CommandParameterKind::Integer },
                                                         { u8"title", CommandParameterKind::String },
                                                         { u8"label", CommandParameterKind::String },
                                                         { u8"percent", CommandParameterKind::Integer } }) } };
}

vn::async::Task<vn::appfw::CommandResult> ListTasksCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app = context ? context->application() : nullptr;
    auto* io  = app ? app->userIO() : nullptr;

    const String filter = context->arguments().value<String>(u8"filter").value_or(String{});
    const std::vector<vn::appfw::ProgressHost::Snapshot> active = vn::appfw::ProgressHost::activeSnapshots();
    const std::vector<vn::appfw::ProgressHost::Snapshot> foreground = vn::appfw::ProgressHost::foregroundSnapshots();
    std::vector<vn::appfw::CommandValue>                  rows;
    for (const vn::appfw::ProgressHost::Snapshot& snapshot : active) {
        if (!detail::matchesFilter(filter, { snapshot.title, snapshot.label })) {
            continue;
        }

        const bool foreground_row = std::ranges::any_of(
            foreground, [id = snapshot.id](const vn::appfw::ProgressHost::Snapshot& row) { return row.id == id; });
        const int percent = static_cast<int>(snapshot.position * 100.0 + 0.5);

        // The row keeps `title` and `label` apart (the line joins them when both exist) and states the percentage as
        // the number it is, never as the rendered `NN%`.
        rows.push_back(detail::rowValue({ vn::appfw::CommandValue(foreground_row ? 1 : 0),
                                          vn::appfw::CommandValue(snapshot.title),
                                          vn::appfw::CommandValue(snapshot.label),
                                          vn::appfw::CommandValue(percent) }));

        if (io != nullptr) {
            String line = foreground_row ? String(u8"* ") : String(u8"  ");
            const String title = snapshot.title.empty() ? snapshot.label : snapshot.title;
            line += title.empty() ? vn::appfw::translate("app_shell", "(unnamed task)") : title;
            if (!snapshot.title.empty() && !snapshot.label.empty()) {
                line += String(u8"  ") + snapshot.label;
            }
            line += String(u8"  ") + String::fromUtf8(std::to_string(percent)) + String(u8"%");
            io->putString(line);
        }
    }
    if (io != nullptr && rows.empty()) {
        io->putString(filter.empty() ? vn::appfw::translate("app_shell", "No task is running")
                                     : vn::appfw::translate("app_shell", "No task matches '") + filter + String(u8"'"));
    }

    vn::appfw::CommandResult result(vn::appfw::CommandStatus::Success);
    result.setOutput(u8"rows", vn::appfw::CommandValue(std::move(rows)));
    co_return result;
}

} // namespace vn::app_shell
