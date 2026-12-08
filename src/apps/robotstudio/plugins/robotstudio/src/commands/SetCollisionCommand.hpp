#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Replaces one collision geometry of a rigid body in the current robot document.
 *
 * @details
 * - THE EDIT PAIR'S FIRST HALF: `add_collision` appends a geometry and this rewrites one at its index, so a body a user
 *   got wrong is repaired in place instead of removed and appended back at the end of the list (`2.37`, `G4`).
 * - ONE COMMAND, BOTH DOCUMENT TYPES: the family answers what the owner means - a device installs a new definition for
 *   a LINK, a scene commits one content change for a RIGID OBJECT - and the command never asks which type it holds
 *   (`2.27`, `2.33`, `G9`).
 * - `shape` names a row of `kit::geometryTypes()`, so the call states the complete geometry: the same grammar
 *   `add_collision` declares, plus the row it replaces. A stored mesh does not remember its file, so replacing a mesh
 *   states the file again (`N` in `robotstudio.md`).
 * - `LongRunning` because a mesh source reads a file; a primitive completes without suspension.
 */
class SetCollisionCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetCollisionCommand, u8"set_collision")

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
