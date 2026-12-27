#pragma once

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace brepstudio
{

/**
 * @brief Deletes the selected faces from their active body (`delete_face`).
 *
 * @details
 * - The selection is view state addressed by occurrence path + stable `PartId`/`BodyId`/`ElementId`; the command
 *   declares `needs_view`, collects the selected face set (regardless of the active pick domain) and requires every
 *   selected address to name one part/body definition.
 * - The command is `LongRunning`: it captures `BrepDocument::editRequest()`, runs the kit edit and paired projection
 *   on a worker with progress/cancellation, and commits the validated result on the application thread through
 *   `BrepDocument::commitEdit()`. Shared part definitions are edited as definitions, so every occurrence path reaching
 *   that definition updates; the view reconciles selection after the change.
 */
class DeleteFaceCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(DeleteFaceCommand, u8"delete_face")

  public:
    vn::String group() const override;

    vn::String description() const override;

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::LongRunning;
    }

    vn::appfw::CommandRequirements requirements() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace brepstudio
