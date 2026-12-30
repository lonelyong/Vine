#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace meshstudio
{

/**
 * @brief Frames the view's selection (`frame_selection`).
 *
 * @details
 * - The selection is VIEW state addressed by model index or triangle refs, so this command declares `needs_view`
 *   and reads the view the dispatch resolved - never the document. A selected node set frames its union world box;
 *   with no
 *   node selected a triangle selection frames that selection's world box. It refuses with `NotApplicable` when the
 *   target view is not a model view, or when nothing is selected; availability reports the empty-selection refusal
 *   before the click.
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

    vn::appfw::CommandAvailability availability(const vn::appfw::CommandAvailabilityContext& context) const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace meshstudio
