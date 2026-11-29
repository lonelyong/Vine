#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief A trivial command contributed by the test plugin.
 */
class HelloCommand : public Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(HelloCommand, u8"test_hello")

  public:
    String group() const override
    {
        return u8"测试";
    }

    String description() const override
    {
        return u8"测试命令";
    }

    CommandFlags flags() const override
    {
        return CommandFlags::None;
    }

    /**
     * @brief Declares the widget requirement of the message box the body opens.
     *
     * @details
     * - The command shows a QMessageBox, so a console host must refuse it with NotApplicable instead of running a body
     *   that cannot work there. The declaration is what makes `--list-commands` answer the same way before the click.
     *
     * @return Requirements carrying the Widgets capability.
     */
    CommandRequirements requirements() const override
    {
        CommandRequirements value;
        value.host_capabilities = HostCapability::Widgets;
        return value;
    }

    vn::async::Task<CommandResult> execute(CommandExecutionContext* context) override;
};

VN_APPFW_NS_END
