#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace meshstudio
{

/**
 * @brief Simplifies the current model in memory.
 *
 * @details
 * - It acts on the document the dispatch resolved, never on a file: opening, processing and exporting are
 *   three separate operations (open / simplify / export), so the same body runs from the GUI ribbon and
 *   from `meshstudio-cli` in a REPL sequence.
 * - `--ratio` is the fraction of triangles to keep, in (0, 1]; a ratio outside that range is refused with
 *   `InvalidArguments`.
 * - A run that reduces nothing answers `Success` with the operation's reason and does NOT mark the document
 *   dirty: the counts a user sees describe the model, and an edit that did not happen must not claim one.
 */
class SimplifyCommand : public vn::appfw::Command
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SimplifyCommand, u8"simplify")

  public:
    vn::String group() const override;

    vn::String description() const override;

    vn::appfw::CommandFlags flags() const override
    {
        // The manager builds the ambient progress host for this run, which is what the body reports into and what makes
        // the task visible in the status bar and the task list (appfw-progress.md F5).
        return vn::appfw::CommandFlags::LongRunning | vn::appfw::CommandFlags::Undoable;
    }

    vn::appfw::CommandRequirements requirements() const override;

    vn::appfw::CommandAvailability availability(const vn::appfw::CommandAvailabilityContext& context) const override;

    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace meshstudio
