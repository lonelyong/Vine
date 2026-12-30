#pragma once

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace meshstudio
{

/**
 * @brief Hides every selected node's subtree in the view (`hide_selected`).
 *
 * @details
 * - Visibility is view state and never dirties the document. The command declares `needs_view` and refuses with
 *   `NotApplicable` when no node is selected; its availability reports that refusal before the click. Hiding prunes
 *   the hidden nodes (and any selected triangles no visible node draws) from the view's selection.
 */
class HideSelectedCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(HideSelectedCommand, u8"hide_selected")

  public:
    vn::String group() const override;

    vn::String description() const override;

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::appfw::CommandRequirements requirements() const override;

    vn::appfw::CommandAvailability availability(const vn::appfw::CommandAvailabilityContext& context) const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace meshstudio
