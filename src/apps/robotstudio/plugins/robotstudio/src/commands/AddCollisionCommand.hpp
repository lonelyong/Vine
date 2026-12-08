#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Appends one collision geometry to a rigid body of the current robot document.
 *
 * @details
 * - ONE COMMAND, BOTH DOCUMENT TYPES: the two documents share one family (`RoboticsDocument`), and the family answers
 *   what "add a geometry to this owner" means for its own content - a device installs a new definition for a LINK, a
 *   scene commits one content change for a RIGID OBJECT. The command states the geometry and never asks which type it
 *   holds (`2.33`, `2.27`, `G9`).
 * - `shape` names a row of `kit::geometryTypes()`: a primitive (`box`, `cylinder`, `sphere`) or a `mesh` file. The row
 *   decides which values matter - a primitive reads `size`, a mesh reads `input`; the two fields are both optional in
 *   the declaration and the body answers `InvalidArguments` when the chosen row's field is missing, because the
 *   declaration cannot express a requirement that depends on another parameter (`G4`).
 * - `offset` / `rotation` place it in the owner's base frame - the same convention `set_joint` states.
 * - `LongRunning` because a mesh source reads a file; a primitive completes without suspension, so a synchronous caller
 *   still gets its answer at once.
 * - The command declares the product's type list, so both documents offer it and the framework can explain a refusal
 *   on a document that has neither a definition nor a workcell (`R9`).
 */
class AddCollisionCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(AddCollisionCommand, u8"add_collision")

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
