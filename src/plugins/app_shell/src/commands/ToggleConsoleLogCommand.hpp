#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::app_shell
{

/**
 * @brief Toggles routing of the default logger to the console panel.
 */
class ToggleConsoleLogCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ToggleConsoleLogCommand, u8"log_to_console")

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Console");
    }

    String description() const override
    {
        return vn::appfw::translate("app_shell", "Turn logging to the console on or off");
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace vn::app_shell
