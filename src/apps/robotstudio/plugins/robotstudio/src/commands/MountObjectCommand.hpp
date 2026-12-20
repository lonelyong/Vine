#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Re-parents one scene object onto another object's base frame, or onto the world.
 *
 * @details
 * - The command is the edit; the object tree panel only names the row (`C8`). It asks
 *   `robotstudio::kit::mountObject`, which decides through `Workcell::changeObjectParent`: the frame must belong to the
 *   workcell and must not be the object's own frame or one inside its subtree, so a mount can never make a cycle.
 * - `object` names what moves (absent uses the picture's selection); `parent` names what it mounts on, and an empty
 *   `parent` is the world frame. The parent is a name because it travels as an argument, and a name is what a form and
 *   a script can both state.
 * - A mount that would change nothing answers `changed == false`, so a repeated request does not dirty the scene.
 */
class MountObjectCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(MountObjectCommand, u8"mount_object")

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
