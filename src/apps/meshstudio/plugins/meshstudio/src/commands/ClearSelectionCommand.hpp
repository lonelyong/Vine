#pragma once

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace meshstudio
{

/**
 * @brief Clears the current node and triangle selection (`clear_selection`).
 *
 * @details
 * - Keeps the active selection domain, the same rule `Escape` follows. Selection is view state: the command
 *   declares `needs_view`, never dirties the document and never enters history.
 * - Nothing selected answers `NotApplicable` with a reason; availability reports that refusal before the click.
 */
class ClearSelectionCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ClearSelectionCommand, u8"clear_selection")

  public:
    vn::String group() const override;
    vn::String description() const override;
    vn::appfw::CommandFlags flags() const override { return vn::appfw::CommandFlags::None; }
    vn::appfw::CommandRequirements requirements() const override;
    vn::appfw::CommandAvailability availability(const vn::appfw::CommandAvailabilityContext& context) const override;
    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace meshstudio
