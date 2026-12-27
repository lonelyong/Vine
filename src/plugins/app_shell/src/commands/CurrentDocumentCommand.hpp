#pragma once

#include <vector>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::app_shell
{

/**
 * @brief Prints the current document as the same numbered row `list_documents` shows.
 *
 * @details
 * - "Which document is current" is the fact a command without a target acts on; this is the console query for it,
 *   including the current document's source and file path.
 * - The row carries the list's number, so its answer can be passed straight to `switch_document <number>`.
 * - No document selected answers `No document is current` and succeeds: an empty selection is a legal state, not a
 *   failure.
 */
class CurrentDocumentCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(CurrentDocumentCommand, u8"current_document")

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Document");
    }

    String description() const override
    {
        return vn::appfw::translate("app_shell", "Show the current document");
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    /**
     * @brief Declares the one row this query answers (`document`), absent when no document is current.
     *
     * @return The `document` record, the same fields `list_documents` rows carry.
     */
    std::vector<vn::appfw::CommandOutput> outputs() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace vn::app_shell
