#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Replaces one joint's axis, travel and dynamic limits and fixed transform in a device document's definition.
 *
 * @details
 * - The command is the edit; the panels only read (`C8`). It starts from the joint's current state
 *   (`kit::jointSpec`) and overlays the values the caller supplied, so a call may change one field or all of them.
 * - `joint` names the joint; when it is absent the joint that carries the picture's selected link is used.
 * - `axis` is a direction (normalized by the kit), `offset` is millimetres in the parent link's base frame, and
 *   `rotation` is degrees, extrinsic XYZ. `lower` / `upper` are in the variable's own unit; the untouched pair keeps
 *   the model's unbounded sentinel. `velocity` / `acceleration` are the degree of freedom's dynamic limits in that unit
 *   per second (and per second squared); zero is the model's "unset".
 * - The joint's TYPE is not an argument: the reference builder shows it read-only, and changing it would change the
 *   degree-of-freedom count, which is a different edit with its own rules.
 */
class SetJointCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetJointCommand, u8"set_joint")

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
