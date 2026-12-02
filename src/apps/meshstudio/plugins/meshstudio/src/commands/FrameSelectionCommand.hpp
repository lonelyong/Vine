#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::meshstudio
{

/**
 * @brief Frames the part the view has selected (`frame_selection`).
 *
 * @details
 * - The selection is VIEW state addressed by model index (`ModelRenderView::selectedNode()`), so this command
 *   declares `needs_view` and reads the view the dispatch resolved - never the document. It refuses with
 *   `NotApplicable` when the target view is not a model view, or when nothing is selected.
 * - The framing rule itself belongs to the manipulator (`OrbitCameraManipulator::fitToBox`); this command only
 *   decides which box the user means.
 */
class FrameSelectionCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(FrameSelectionCommand, u8"frame_selection")

  public:
    vn::String group() const override;

    vn::String description() const override;

    /**
     * @brief A view command changes no content: it moves the camera, so it is not Undoable and takes no foreground.
     *
     * @return `CommandFlags::None`.
     */
    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::appfw::CommandRequirements requirements() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace vn::meshstudio
