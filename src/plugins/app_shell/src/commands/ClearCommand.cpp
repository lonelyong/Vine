#include "ClearCommand.hpp"

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/UserIO.hpp>

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(ClearCommand, vn::appfw::Command)

vn::async::Task<vn::appfw::CommandResult> ClearCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app = context ? context->application() : nullptr;
    auto* io  = app ? app->userIO() : nullptr;
    if (!io) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::appfw::translate("app_shell", "User I/O is not ready"));
    }

    io->clear();
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::app_shell
