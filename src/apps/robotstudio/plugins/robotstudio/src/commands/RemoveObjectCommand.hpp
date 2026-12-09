#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Removes one object from a scene document's workcell.
 *
 * @details
 * - The command is the edit; the object tree panel only names the row (`C8`). It asks
 *   `robotstudio::kit::removeObject`, whose re-parenting rule keeps every object mounted on the removed one alive on
 *   the removed object's own parent frame.
 * - `object` names the object; when it is absent the picture's selected object is used. An unknown name is a no-op with
 *   a sentence, so a repeated request reports what happened instead of failing.
 * - A removed object's row and selection disappear with the content change: the view rebuilds from the document and
 *   drops a selection whose object is gone (`P6`).
 */
class RemoveObjectCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(RemoveObjectCommand, u8"remove_object")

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
