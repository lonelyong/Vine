#pragma once

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace meshstudio
{

/**
 * @brief Reapplies the most recently undone mesh document snapshot (`redo_edit`).
 *
 * @details
 * - The document owns the history; this command only asks it to redo and maps an empty stack to `NotApplicable`
 *   ("nothing to redo"), which is not a failure. Its availability reports the same refusal before the click so the
 *   Redo button greys out when no undone edit waits.
 */
class MeshRedoEditCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(MeshRedoEditCommand, u8"redo_edit")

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
