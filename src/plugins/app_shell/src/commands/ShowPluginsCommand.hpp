#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::app_shell
{

/**
 * @brief Shows the currently loaded plugins and their library paths.
 */
class ShowPluginsCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ShowPluginsCommand, u8"show_plugins")

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Plugins");
    }

    String description() const override
    {
        return vn::appfw::translate("app_shell", "Show the loaded plugins");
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
