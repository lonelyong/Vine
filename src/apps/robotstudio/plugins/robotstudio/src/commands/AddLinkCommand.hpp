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
 * - `parent` names a link. When it is absent, the selected link is used; with nothing selected, the definition's last
 *   link is, so a serial chain grows where a builder would expect. A definition with no links accepts no parent at all:
 *   the new link becomes its base link.
 * - `joint` and `axis` are command vocabulary (`fixed` / `revolute` / `prismatic`, `x` / `y` / `z`), not UI text: the
 *   generated parameter form shows the declared spellings and the dispatcher matches them case-insensitively.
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
