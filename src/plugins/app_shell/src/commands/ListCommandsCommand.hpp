#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::app_shell
{

/**
 * @brief Lists every registered command (command name: list_commands, alias gcm).
 *
 * Outputs the command names through the application UserIO (console in GUI,
 * stdout headless).
 */
class ListCommandsCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ListCommandsCommand, u8"list_commands")
    VN_DECLARE_COMMAND_ALIAS(u8"gcm", u8"list_commands")

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Help");
    }

    String description() const override
    {
        return vn::appfw::translate("app_shell", "List every command and its alias");
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace vn::app_shell
