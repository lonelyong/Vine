#pragma once

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace meshstudio
{

/**
 * @brief Replaces the active domain's selection with its visible complement (`invert_selection`).
 *
 * @details
 * - The population is every effectively visible node or every triangle of the entries drawn by visible nodes,
 *   matching `select_all`. Selection is view state: the command declares `needs_view`, never dirties the document
 *   and never enters history.
 * - An empty visible population answers `NotApplicable` with a reason; availability reports that refusal before the
 *   click.
 */
class InvertSelectionCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(InvertSelectionCommand, u8"invert_selection")

  public:
    vn::String group() const override;
    vn::String description() const override;
    vn::appfw::CommandFlags flags() const override { return vn::appfw::CommandFlags::None; }
    vn::appfw::CommandRequirements requirements() const override;
    vn::appfw::CommandAvailability availability(const vn::appfw::CommandAvailabilityContext& context) const override;
    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace meshstudio
