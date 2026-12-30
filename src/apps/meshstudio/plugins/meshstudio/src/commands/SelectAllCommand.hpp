#pragma once

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace meshstudio
{

/**
 * @brief Selects every effectively visible element of the active selection domain (`select_all`).
 *
 * @details
 * - In the `Node` domain it selects every node not hidden by itself or an ancestor; in the `Triangle` domain it
 *   selects every triangle of the entries drawn by those visible nodes. Selection is view state, so the command
 *   declares `needs_view`, never dirties the document and never enters history.
 * - An empty visible population (no model, or everything hidden) answers `NotApplicable` with a reason; availability
 *   reports that refusal before the click, greying Select All when nothing is visible in the active domain.
 */
class SelectAllCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SelectAllCommand, u8"select_all")

  public:
    vn::String group() const override;
    vn::String description() const override;
    vn::appfw::CommandFlags flags() const override { return vn::appfw::CommandFlags::None; }
    vn::appfw::CommandRequirements requirements() const override;
    vn::appfw::CommandAvailability availability(const vn::appfw::CommandAvailabilityContext& context) const override;
    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace meshstudio
