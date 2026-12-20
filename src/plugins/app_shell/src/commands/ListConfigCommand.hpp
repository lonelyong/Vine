#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::app_shell
{

/**
 * @brief Lists the registered configuration items and their current values through the application UserIO.
 *
 * @details
 * - The text counterpart of `show_config`: the settings window edits the same registry, while this command is what a
 *   console host can use to ask "what is this key set to".
 * - Values are rendered from the item's declared type; a choice is stored as text or a number and is printed as such.
 * - `--filter` matches a configuration key or item label, case-insensitively.
 */
class ListConfigCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ListConfigCommand, u8"list_config")

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Plugins");
    }

    String description() const override
    {
        return vn::appfw::translate("app_shell", "List the configuration keys and their values");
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
