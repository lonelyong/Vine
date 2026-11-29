#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief Opens the command manager dialog (view and manage registered commands).
 */
class ShowCommandsCommand : public Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ShowCommandsCommand, u8"show_commands")

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Help");
    }

    String description() const override
    {
        return vn::appfw::translate("app_shell", "Inspect and manage the registered commands");
    }

    CommandFlags flags() const override
    {
        return CommandFlags::None;
    }

    /// Opens a dialog: a console host refuses it with MissingHostCapability before the body runs.
    CommandRequirements requirements() const override
    {
        CommandRequirements value;
        value.host_capabilities = HostCapability::Widgets;
        return value;
    }

    vn::async::Task<CommandResult> execute(CommandExecutionContext* context) override;
};

VN_APPFW_NS_END
