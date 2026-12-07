#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Appends a link, and the joint that carries it, to a device document's definition.
 *
 * @details
 * - The command is the edit; the panels only read. It asks `robotstudio::kit::addLink` for a complete new definition
 *   and hands it to `DeviceDocument::installDefinition`, which re-inits the device and announces one content change
 *   (`2.16`, `C8`).
 * - CREATION STATES IDENTITY, NOT PLACEMENT: a link is named, hung on a parent link and given the kind of joint that
 *   carries it, and nothing else. The joint's axis, limits and pose are `set_joint`'s facts - the Joint page and its
 *   form state them once the link exists - so creation is not a second answer to where a joint sits (`3.15`, `G1`).
 * - `parent` names a link. When it is absent, the selected link is used; with nothing selected, the definition's base
 *   link is, because a chain is grown from its root. A definition with no links accepts no parent at all: the new link
 *   becomes its base link, the only link that has none.
 * - `joint` is command vocabulary (`fixed` / `revolute` / `prismatic`), not UI text: the generated parameter form shows
 *   the declared spellings and the dispatcher matches them case-insensitively.
 */
class AddLinkCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(AddLinkCommand, u8"add_link")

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
