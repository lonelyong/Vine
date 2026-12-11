#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::app_shell
{

/**
 * @brief Lists the live progress hosts through the application UserIO (the text counterpart of `show_tasks`).
 *
 * @details
 * - The task list is a control surface (a row can cancel); this command is its read-only snapshot, which is what a
 *   console host or a script can use.
 * - The foreground chain is marked with `*`; every row carries its title, its current stage and its position.
 * - `--filter` matches a task title or stage, case-insensitively.
 */
class ListTasksCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ListTasksCommand, u8"list_tasks")

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Help");
    }

    String description() const override
    {
        return vn::appfw::translate("app_shell", "List the running tasks");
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
