#pragma once

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace brepstudio
{

/**
 * @brief Restores the previous B-rep document snapshot (`undo_edit`).
 *
 * @details
 * - Product document history owns the snapshot pairs (source + paired projection); the command only invokes
 *   `BrepDocument::undo()` and reports whether a prior revision existed. `NotApplicable` means there is nothing to
 *   undo, not a failure.
 */
class UndoEditCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(UndoEditCommand, u8"undo_edit")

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
