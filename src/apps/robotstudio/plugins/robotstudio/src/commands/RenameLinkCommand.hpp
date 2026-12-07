#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Renames one link of a device document's definition.
 *
 * @details
 * - The command is the edit; the panels only read (`C8`). It asks `robotstudio::kit::renameLink` for a complete new
 *   definition and lets the shared install path announce one content change (`2.16`).
 * - `link` names the link; when it is absent the picture's selected link is used. `name` is the new name and is
 *   required: an empty one is an `InvalidArguments`, not a silent no-op.
 * - A name that already exists is refused by the kit with its sentence, so the definition never holds two links with
 *   one name (a file's `<link>` name references the link).
 */
class RenameLinkCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(RenameLinkCommand, u8"rename_link")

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
