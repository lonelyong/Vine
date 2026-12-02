#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::app_shell
{

/**
 * @brief Opens the command manager dialog (view and manage registered commands).
 */
class ShowCommandsCommand : public vn::appfw::Command {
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

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    /**
     * @brief Opens a dialog: a console host refuses it with MissingHostCapability before the body runs.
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
