#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::app_shell
{

/**
 * @brief Clears the application console (visual console panel or terminal).
 */
class ClearCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ClearCommand, u8"clear")

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Console");
    }

    String description() const override
    {
        return vn::appfw::translate("app_shell", "Clear the console");
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace vn::app_shell
