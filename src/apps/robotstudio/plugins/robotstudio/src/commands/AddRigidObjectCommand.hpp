#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Imports a mesh file as one rigid object of a scene document's workcell.
 *
 * @details
 * - The command is the edit; the object tree panel only offers the file (`C8`). The mesh is read by
 *   `robotstudio::kit::readRigidObject` before the workcell is touched, so a missing or unsupported file cannot leave a
 *   half-added object behind; `robotstudio::kit::addRigidObject` then installs it and the document commits once.
 * - `input` is the mesh file and `name` is the new object's name (empty asks for the file's stem). `parent` names the
 *   object to mount on, and an empty `parent` is the world frame.
 * - The read is the long part of the command, so it runs on a worker with the command's progress; the workcell edit runs
 *   back on the document's thread.
 */
class AddRigidObjectCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(AddRigidObjectCommand, u8"add_rigid_object")

  public:
    vn::String group() const override;

    vn::String description() const override;

    vn::appfw::CommandFlags flags() const override;

    vn::appfw::CommandRequirements requirements() const override;

    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace robotstudio
