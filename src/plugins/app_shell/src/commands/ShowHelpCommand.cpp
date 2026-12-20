#include "ShowHelpCommand.hpp"

#include <utility>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Translation.hpp>

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(ShowHelpCommand, vn::appfw::Command)

vn::async::Task<vn::appfw::CommandResult> ShowHelpCommand::execute(vn::appfw::CommandExecutionContext*)
{
    // The help is prose, so it is the run's WORDS: `message` carries it, both hosts show it, and a format run puts the
    // same text in its document instead of dropping it. Nothing is declared: a sentence is not a contract (`G1`).
    String text = vn::appfw::translate("app_shell", "Vine help");
    text += String(u8"\n  ") + vn::appfw::translate("app_shell", "Type list_commands to list every command");
    text += String(u8"\n  ") + vn::appfw::translate("app_shell", "Type clear to clear the console");
    text += String(u8"\n  ") + vn::appfw::translate("app_shell", "Type a command name in the console and press Enter to run it");

    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success, std::move(text));
}

} // namespace vn::app_shell
