#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::app_shell
{

/**
 * @brief Shows the about dialog with this application's content.
 */
class AboutCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(AboutCommand, u8"about")

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Help");
    }

    String description() const override
    {
        return vn::appfw::translate("app_shell", "Show the about information");
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    /**
     * @brief Opens the about dialog: a console host refuses it with MissingHostCapability before the body runs.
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
