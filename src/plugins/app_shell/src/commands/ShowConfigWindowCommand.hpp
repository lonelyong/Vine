#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief Opens the configuration window (ConfigWindow, hosted by this plugin).
 */
class ShowConfigWindowCommand : public Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ShowConfigWindowCommand, u8"show_config")

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Plugins");
    }

    String description() const override
    {
        return vn::appfw::translate("app_shell", "Open the configuration window");
    }

    CommandFlags flags() const override
    {
        return CommandFlags::None;
    }

    /// Opens a window: a console host refuses it with MissingHostCapability before the body runs.
    CommandRequirements requirements() const override
    {
        CommandRequirements value;
        value.host_capabilities = HostCapability::Widgets;
        return value;
    }

    vn::async::Task<CommandResult> execute(CommandExecutionContext* context) override;
};

VN_APPFW_NS_END
