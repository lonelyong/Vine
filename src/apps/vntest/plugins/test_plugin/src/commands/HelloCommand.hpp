#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::test_plugin
{

/**
 * @brief A trivial command contributed by the test plugin.
 */
class HelloCommand : public vn::appfw::Command {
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

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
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
    vn::appfw::CommandRequirements requirements() const override
    {
        vn::appfw::CommandRequirements value;
        value.host_capabilities = vn::appfw::HostCapability::Widgets;
        return value;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace vn::test_plugin
