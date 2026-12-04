#pragma once

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::meshstudio
{

/**
 * @brief Re-reads the current model document's source and installs the model it produced.
 *
 * @details
 * - It acts on the document the dispatch resolved and on that document's recorded source (`Document::source()`),
 *   never on a path parameter: "reload" means "read where this content came from", so the target names both the
 *   document and the file (`meshstudio-reload.md` 2.6 / `C1`).
 * - Availability is "a model document", not "a dirty one": a clean document still reloads, because the file may have
 *   changed outside the application (`N5`). A document with no source - one opened from memory - answers
 *   `NotApplicable` and says so.
 * - It reads first and installs second (`readModelFile()`, then `ModelDocument::adoptSourceModel()`), so a failed
 *   read leaves the model, the dirty flag and the source exactly as they were (`C3`).
 * - The console and the GUI share this command; the Backstage's Open page carries the one GUI entry bound to it.
 */
class ReloadDocumentCommand : public vn::appfw::Command
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ReloadDocumentCommand, u8"reload_document")

  public:
    vn::String group() const override;

    vn::String description() const override;

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::appfw::CommandRequirements requirements() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace vn::meshstudio
