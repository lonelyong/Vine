#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::app_shell
{

/**
 * @brief Writes the dispatched document to a file the user names, and makes that file its source.
 *
 * @details
 * - It acts on the target the dispatch resolved (`CommandRequirements::needs_document`), exactly like save_document: a command
 *   that awaits the user's answer must not save a document the user has meanwhile switched away from.
 * - THE FORMAT REGISTRY STATES THE CANDIDATES: the picker's named filters come from
 *   `DocumentFileFlow::saveFilters()` - the type's writable formats with a file suffix, the document's recorded format
 *   first (`appfw-document-model.md` 2.6, C16). This command carries no extension of its own, and a plugin-registered
 *   format is offered without touching the shell (`G1`, `G7`, `G9`).
 * - A type with no writable format having a file suffix is answered NotApplicable before anything is asked: "there is
 *   nothing to save this as" is a context answer, not a failure.
 * - The question is one UserIO read (`UserIO::askFileAsync` with `filters`, `require_existing = false` and the
 *   suggested name from the first filter's preferred suffix). Choosing nothing is Cancelled, not Failed.
 * - THE PICKED PATH'S SUFFIX IS THE ONE SELECTOR: it resolves through `DocumentFileFlow::writableFormatForPath()`
 *   and must name a writable format of the type; otherwise the command fails naming the writable suffixes before
 *   anything is written. The resolved format's name goes to `DocumentManager::saveAs()`, which records source +
 *   format and clears dirty only on a successful write. A success is recorded in the recent list
 *   (`RecentDocuments::remember()`), because no manager event announces a source that moved under a live document.
 */
class SaveDocumentAsCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SaveDocumentAsCommand, u8"save_document_as")

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Document");
    }

    String description() const override
    {
        return vn::appfw::translate("app_shell", "Save the current document to a new file");
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::appfw::CommandRequirements requirements() const override
    {
        vn::appfw::CommandRequirements declared;
        declared.needs_document = true;
        return declared;
    }

    /**
     * @brief Asks for a file, resolves its suffix to a writable format, then writes the dispatch target there.
     *
     * @param context Execution context; its application supplies the document manager, UserIO and recent list, its
     *                target the document.
     * @return Success when the chosen file holds the document's state; NotApplicable when there is no target or the
     *         type has no writable file format; Cancelled when no file was chosen; Failed when the suffix names no
     *         writable format or the write itself failed.
     */
    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace vn::app_shell
