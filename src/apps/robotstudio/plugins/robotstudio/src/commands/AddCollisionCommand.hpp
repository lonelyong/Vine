#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Appends one collision body to a rigid body of the current robot document.
 *
 * @details
 * - ONE COMMAND, BOTH DOCUMENT TYPES: the two documents share one family (`RoboticsDocument`), and the family answers
 *   what "add a body to this owner" means for its own content - a device installs a new definition for a LINK, a scene
 *   commits one content change for a RIGID OBJECT. The command states the body and never asks which type it holds, the
 *   same shape `reload_document` has (`2.33`, `2.27`, `G9`).
 * - `owner` is the rigid body's owner in the CURRENT document's vocabulary (a link name in a device, a scene object name
 *   in a scene). When it is empty the picture's selection decides, so a click needs no argument while a script can
 *   address an owner without touching the view.
 * - `shape` names the primitive (`box`, `cylinder`, `sphere`), `size` states its full dimensions in millimetres, and
 *   `offset` / `rotation` place it in the owner's base frame - the same convention `set_joint` states.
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
        return vn::appfw::CommandFlags::None;
    }

    vn::appfw::CommandRequirements requirements() const override;

    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace robotstudio
