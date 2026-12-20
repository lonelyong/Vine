#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Creates one coordinate (reference frame) in a scene document's workcell.
 *
 * @details
 * - A COORDINATE IS THE SCENE'S THIRD KIND OF OBJECT: a device and a rigid object are the bodies a cell is assembled
 *   from, and a coordinate is a pose the cell states on purpose (a pedestal, a tool position, a measuring point) with
 *   no body standing in for it (`2.19`, `G1`).
 * - `name` is required, because a coordinate's name is its whole identity; `parent` names the object to mount on, and an
 *   empty `parent` is the world frame. The edit is the kit's (`kit::addCoordinate`), so the workcell's name and mount
 *   rules are the only ones that decide, and a refusal states which object could not be added (`C8`).
 * - A coordinate's frame joins the scene's frame tree, so the edit goes through the document's STRUCTURE edit, which
 *   re-sets the state on the world frame and carries the surviving devices' pose across (`2.19`, `P10`).
 * - The added coordinate is selected, which is what makes every panel show it.
 */
class AddCoordinateCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(AddCoordinateCommand, u8"add_coordinate")

  public:
    vn::String group() const override;

    vn::String description() const override;

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::appfw::CommandRequirements requirements() const override;

    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace robotstudio
