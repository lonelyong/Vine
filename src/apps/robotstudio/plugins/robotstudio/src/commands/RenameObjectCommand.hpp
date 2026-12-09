#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Renames one object of a scene document's workcell.
 *
 * @details
 * - The command is the edit; the object tree panel only names the row (`C8`). It asks `robotstudio::kit::renameObject`
 *   for the change and lets `WorkcellDocument::applyContentEdit` announce it, so a rename dirty the scene exactly when the
 *   name really changed.
 * - `object` names the object; when it is absent the picture's selected object is used. `name` is the new name and is
 *   required: an empty one is an `InvalidArguments`, not a silent no-op.
 * - A name another object already holds is refused by the workcell with the kit's sentence, because a name is how a
 *   package, a command and a frame tree address one object.
 */
class RenameObjectCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(RenameObjectCommand, u8"rename_object")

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
