#pragma once

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace brepstudio
{

/**
 * @brief Reapplies the B-rep document snapshot most recently undone (`redo_edit`).
 *
 * @details
 * - Invokes `BrepDocument::redo()`; `NotApplicable` means there is no undone snapshot to reapply.
 */
class RedoEditCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(RedoEditCommand, u8"redo_edit")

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

} // namespace brepstudio
