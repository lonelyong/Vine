#include "ShowHelpCommand.hpp"

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/UserIO.hpp>

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(ShowHelpCommand, vn::appfw::Command)

vn::async::Task<vn::appfw::CommandResult> ShowHelpCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app = context ? context->application() : nullptr;
    auto* io  = app ? app->userIO() : nullptr;

    // Prose, not a contract: the help is words for a person, so it is painted on the human channel rather than declared
    // as a value (`G1`); a format run turns that channel off and answers with its status only.
    if (io) {
        io->putString(vn::appfw::translate("app_shell", "Vine help"));
        io->putString(vn::appfw::translate("app_shell", "  Type list_commands to list every command"));
        io->putString(vn::appfw::translate("app_shell", "  Type clear to clear the console"));
        io->putString(vn::appfw::translate("app_shell", "  Type a command name in the console and press Enter to run it"));
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::app_shell
