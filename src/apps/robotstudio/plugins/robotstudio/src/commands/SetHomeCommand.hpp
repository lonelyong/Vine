#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Stores one device's current joint values as the home configuration a scene stores.
 *
 * @details
 * - The command is the edit; the teaching panel only names the subject (`C8`). It asks `robotstudio::kit::setHome` for
 *   the change and lets `WorkcellDocument::applyContentEdit` announce it, so the scene dirties exactly when the home
 *   really changed (2.7).
 * - `device` names the motion device; when it is absent the picture's selected object is used, the same rule the other
 *   scene commands share. A selection that is not a motion device of the scene is refused with a sentence rather than
 *   silently editing nothing.
 */
class SetHomeCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetHomeCommand, u8"set_home")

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
