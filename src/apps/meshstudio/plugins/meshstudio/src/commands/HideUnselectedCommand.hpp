#pragma once

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace meshstudio
{

/**
 * @brief Hides every node outside the selected nodes' subtrees (`hide_unselected`).
 *
 * @details
 * - Visibility is view state and never dirties the document. The command declares `needs_view` and refuses with
 *   `NotApplicable` when no node is selected; its availability reports that refusal before the click. Selected
 *   nodes keep their whole subtree, the ancestor paths that lead to them stay visible, and every other branch is
 *   hidden at its topmost unselected node. Hiding prunes selected triangles whose entry no visible node draws.
 */
class HideUnselectedCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(HideUnselectedCommand, u8"hide_unselected")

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
