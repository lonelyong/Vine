#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::app_shell
{

/**
 * @brief Lists the open documents through the application UserIO, marking the current one.
 *
 * @details
 * - The text counterpart of the document list in `show_document_types`: `switch_document` and `close_document`
 *   name a document, and a console caller needs a way to see which names exist and which one a bare command acts on.
 * - Each row carries its 1-based position in the manager's open order; `switch_document` resolves the same number, so
 *   a listed row is a copyable argument. The row also carries the document's `source` and file `path` (the path is
 *   empty for a non-file source), so a listing and `current_document` answer the same document facts.
 * - `--filter` matches a document title or type id, case-insensitively; the number stays the full-set position, so a
 *   filtered row still names the document the switch command will select.
 */
class ListDocumentsCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ListDocumentsCommand, u8"list_documents")

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Document");
    }

    String description() const override
    {
        return vn::appfw::translate("app_shell", "List the open documents");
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
