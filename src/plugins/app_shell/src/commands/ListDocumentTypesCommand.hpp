#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::app_shell
{

/**
 * @brief Lists the registered document types through the application UserIO.
 *
 * @details
 * - The text counterpart of the type list in `show_document_types`: `create_document` takes a type id, and a console
 *   caller needs a way to see which ids are registered before asking for one.
 * - A type that has a create factory is marked `[new]`; one that can only be opened from a payload is marked
 *   `[open-only]`, which is the same distinction `create_document` refuses on.
 * - `--filter` matches a type id, display name or description, case-insensitively.
 */
class ListDocumentTypesCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ListDocumentTypesCommand, u8"list_document_types")

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Document");
    }

    String description() const override
    {
        return vn::appfw::translate("app_shell", "List the registered document types");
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
