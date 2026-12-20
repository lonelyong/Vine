#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::app_shell
{

/**
 * @brief Lists every runnable registered command (command name: list_commands, alias gcm).
 *
 * @details
 * - A command this host cannot run at all (`MissingHostCapability`, `NotInteractive`) is not listed: the same declared
 *   requirement the binding greys out and `--list-commands` reports as a reason. A momentary refusal (no document, no
 *   view, busy) stays listed, because it applies again as soon as the state changes.
 * - The optional filter matches a name, alias, group or description, case-insensitively.
 * - Outputs the command names through the application UserIO (console in GUI, stdout headless).
 */
class ListCommandsCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ListCommandsCommand, u8"list_commands")
    VN_DECLARE_COMMAND_ALIAS(u8"gcm", u8"list_commands")

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Help");
    }

    String description() const override
    {
        return vn::appfw::translate("app_shell", "List every command and its alias");
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    /**
     * @brief Declares the optional filter text.
     *
     * @return One default parameter set with the optional `filter` parameter.
     */
    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override;

    /**
     * @brief Declares the one scalar the listing answers with.
     *
     * @return One `count` output: the rows this run listed after its filter; the rows themselves stay text.
     */
    std::vector<vn::appfw::CommandOutput> outputs() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace vn::app_shell
