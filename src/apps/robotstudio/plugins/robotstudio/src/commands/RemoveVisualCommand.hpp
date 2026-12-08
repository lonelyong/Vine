#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Removes one visual geometry from a rigid body of the current robot document.
 *
 * @details
 * - The visual counterpart of `remove_collision`: the same owner vocabulary and the same family verb, addressing the
 *   geometry by its index in the owner's visual list - the order the panel lists (`2.33`, `G9`).
 * - The command declares the product's type list, so both documents offer it and the framework explains a refusal on a
 *   document that has neither a definition nor a workcell (`R9`).
 */
class RemoveVisualCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(RemoveVisualCommand, u8"remove_visual")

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
