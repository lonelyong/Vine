#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Imports a device package as one robot of a scene document's workcell.
 *
 * @details
 * - THE SCENE'S MISSING HALF: a scene could import parts (`add_rigid_object`) but not the robots it assembles, because
 *   nothing placed a device definition into a workcell. A device read from its package IS a `SceneObject`, so this is
 *   the same edit as a part's: read, then install through the document's structure edit (`2.38`, `G1`).
 * - `input` is the device package, `name` is the instance's name (empty keeps the package's) and `parent` names the
 *   object to mount on; an empty `parent` is the world frame. A name the scene already uses is refused with a sentence.
 * - The read is the long part, so it runs on a worker with the command's progress; the workcell edit runs back on the
 *   document's thread, and the added device is selected so the other panels show it.
 * - The device's link and joint frames join the scene's frame tree, so the edit is a STRUCTURE edit: the state is
 *   re-set on the world frame and the surviving devices' pose is carried across (`2.19`, `P10`).
 */
class AddDeviceCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(AddDeviceCommand, u8"add_device")

  public:
    vn::String group() const override;

    vn::String description() const override;

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::LongRunning;
    }

    vn::appfw::CommandRequirements requirements() const override;

    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace robotstudio
