#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Removes one collision body from a rigid body of the current robot document.
 *
 * @details
 * - The counterpart of `AddCollisionCommand`: one command for both document types, with the family deciding whether the
 *   owner is a link (a definition install) or a rigid object (one scene content change) (`2.33`, `G9`).
 * - `collision` is the body's index in the owner's collision list, the order a surface lists; `owner` follows the same
 *   rule as the add - the current document's vocabulary, and the picture's selection when it is empty.
 */
class RemoveCollisionCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(RemoveCollisionCommand, u8"remove_collision")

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
