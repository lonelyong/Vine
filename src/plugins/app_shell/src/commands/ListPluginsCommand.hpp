#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::app_shell
{

/**
 * @brief Lists every discovered plugin and its state through the application UserIO.
 *
 * @details
 * - The text counterpart of `show_plugins`: the same catalog that dialog shows, in a form a console host can run.
 *   A plugin the product denied, the user disabled or discovery found shadowed is listed with that state, because
 *   "why is this plugin not there" is exactly what a console query is asked.
 * - `--filter` matches a plugin name, display name or description, case-insensitively.
 */
class ListPluginsCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ListPluginsCommand, u8"list_plugins")

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Plugins");
    }

    String description() const override
    {
        return vn::appfw::translate("app_shell", "List the plugins and their state");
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
