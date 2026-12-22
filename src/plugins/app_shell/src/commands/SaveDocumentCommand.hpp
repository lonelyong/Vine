#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::app_shell
{

/**
 * @brief Writes the dispatched document back to its source.
 *
 * @details
 * - It acts on the target the dispatch resolved (`CommandRequirements::needs_document`), not on "whatever is current at run
 *   time": a command that awaits must not save a document the user has meanwhile switched away from.
 * - "No source" is a context answer, not a write failure: a scratch or generated document has nowhere to be written
 *   back to, so the result is NotApplicable with a message. The answer for that case is the sibling command,
 *   `save_document_as`, which asks the user for a file and records it as the source.
 * - What "write back" means belongs to the format registry (DocumentManager::canSave() / save()); this command only
 *   decides what the user is told. It is the console shape of the same call a host makes before closing a dirty
 *   document.
 */
class SaveDocumentCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SaveDocumentCommand, u8"save_document")

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Document");
    }

    String description() const override
    {
        return vn::appfw::translate("app_shell", "Save the current document to its source");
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
     * @brief Saves the dispatch target through DocumentManager::save().
     *
     * @param context Execution context; its application supplies the document manager, its target the document.
     * @return Success when the source now holds the document's state; NotApplicable when there is no target, the
     *         document has no source or it has no writable format for that source; Failed when the write failed.
     */
    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace vn::app_shell
