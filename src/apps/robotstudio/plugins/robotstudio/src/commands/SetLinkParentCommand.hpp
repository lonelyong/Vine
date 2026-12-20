#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Moves one link under another parent link.
 *
 * @details
 * - The command is the edit; the link information panel only states which parent (`C8`). It asks
 *   `robotstudio::kit::setLinkParent` for a complete new definition and installs it through the shared definition
 *   path, so a refusal leaves the live device untouched and an applied edit commits once.
 * - `parent` is the new parent's name; `link` defaults to the link the picture selected. The kit owns the rules (no
 *   base link, no cycle) and the joint that carries the link keeps its placement numbers, now read in the new parent's
 *   frame (`2.22`).
 */
class SetLinkParentCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetLinkParentCommand, u8"set_link_parent")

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
