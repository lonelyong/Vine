#pragma once

#include <vector>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::app_shell
{

/**
 * @brief Lists the registered command-output formats and what each one produces.
 *
 * @details
 * - The answer to "what can `--format` name": the built-in `json` plus whatever a plugin registered, with the owner
 *   and a one-line description. It reads the manager's registry, which caches each description at registration, so
 *   the listing instantiates nothing.
 * - The command id is `list_cmd_formats` (a command-output format is what is listed); the class states the subject
 *   in full.
 * - `--filter` matches a name, an owner or a description, case-insensitively.
 */
class ListCommandFormatsCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ListCommandFormatsCommand, u8"list_cmd_formats")

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Plugins");
    }

    String description() const override
    {
        return vn::appfw::translate("app_shell", "List the output formats --format can name");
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
     * @brief Declares the row shape: name, owner and description.
     *
     * @return One `rows` output: one record per registered format.
     */
    std::vector<vn::appfw::CommandOutput> outputs() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace vn::app_shell
