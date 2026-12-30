#pragma once

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace meshstudio
{

/**
 * @brief Re-reads the current mesh document's source and installs the model it produced.
 *
 * @details
 * - It acts on the document the dispatch resolved and on that document's recorded source (`Document::source()`),
 *   never on a path parameter: "reload" means "read where this content came from", so the target names both the
 *   document and the file (`meshstudio-reload.md` 2.6 / `C1`).
 * - Availability is "a mesh document", not "a dirty one": a clean document still reloads, because the file may have
 *   changed outside the application (`N5`). A document with no source - one opened from memory - answers
 *   `NotApplicable` and says so; the dynamic availability check greys the Reload button with the same reason before
 *   the click, and also when the source has no readable format.
 * - It reads first and installs second (`readMeshFormatPayload()`, then `MeshDocument::adoptSourceModel()`), so a failed
 *   read leaves the model, the dirty flag and the source exactly as they were (`C3`).
 * - It is `LongRunning`, like the shell's open flow: the format `read` is the slow half, so it runs on a worker
 *   while the bar reports and offers cancel, and the model is installed back on the application thread. The worker
 *   hop and the two-stage scale are the same command shape `open_document` uses (`meshstudio.md` 2.17) -
 *   this command supplies only the install. A loader that reports no fraction leaves the bar in its indeterminate
 *   (busy) form - the presenter's `position == 0` rule (`appfw-progress.md` 2.7) - so a reload is never a silent
 *   freeze, and a fast one stays under the bar's show delay.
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
        return vn::appfw::CommandFlags::LongRunning;
    }

    vn::appfw::CommandRequirements requirements() const override;

    vn::appfw::CommandAvailability availability(const vn::appfw::CommandAvailabilityContext& context) const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace meshstudio
