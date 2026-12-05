#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::app_shell
{

/**
 * @brief Opens the running-tasks panel (every live progress host, its stage, progress and cancel button).
 *
 * @details
 * - The panel is docked once and reused: a second invocation brings the existing dock back instead of creating a
 *   duplicate, because the dock id (`vine.dock.tasks`) is the panel's identity - the same rule the console follows.
 * - It declares no document target, so the busy policy admits it while a foreground task runs - which is exactly when a
 *   user wants to see the list. It requires a windowed host: a console host has no dock to open.
 */
class ShowTasksCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ShowTasksCommand, u8"show_tasks")

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Help");
    }

    String description() const override
    {
        return vn::appfw::translate("app_shell", "Show the running tasks");
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    /**
     * @brief Opens a dock: a console host refuses it with MissingHostCapability before the body runs.
     */
    vn::appfw::CommandRequirements requirements() const override
    {
        vn::appfw::CommandRequirements value;
        value.host_capabilities = vn::appfw::HostCapability::Widgets;
        return value;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace vn::app_shell
