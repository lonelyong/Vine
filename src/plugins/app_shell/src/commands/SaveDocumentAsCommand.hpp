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
 * - THE DOCUMENT TYPE STATES THE FORMAT: the picker's filter and the suggested name come from
 *   Document::saveExtensions() and Document::title(), so this command carries no extension of its own and a product
 *   with a new document type gets a correct save-as without touching the shell (`G1`, `G7`).
 * - A type that states no save format is answered NotApplicable before anything is asked: "there is nothing to save
 *   this as" is a context answer, not a failure, and asking a question with no possible answer would be worse.
 * - The question itself is one UserIO read (UserIO::askFileAsync with `require_existing = false`, the "save as" half
 *   of FileReadOptions), so the console prompts, a visual host opens a save dialog, and neither needs anything else
 *   from this command. Choosing nothing is Cancelled, not Failed: no file was written and nothing went wrong.
 * - What "write there" means stays the type's (Document::saveAs()); this command only decides what is asked and what
 *   the user is told. Saving is not "save a copy": the document's source becomes the chosen file, and the next
 *   save_document writes there.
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
     * @brief Asks for a file, then writes the dispatch target there through Document::saveAs().
     *
     * @param context Execution context; its application supplies the UserIO, its target the document.
     * @return Success when the chosen file holds the document's state; NotApplicable when there is no target or the
     *         document states no save format; Cancelled when no file was chosen; Failed when the write itself failed.
     */
    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace vn::app_shell
