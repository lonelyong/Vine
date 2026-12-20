#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Removes one link, and the joint that carries it, from a device document's definition.
 *
 * @details
 * - The command is the edit; the panels only read (`C8`). The kit refuses the base link and a link that still has
 *   child links, so the definition stays a single connected chain (`2.16`).
 * - `link` names the link; when it is absent the picture's selected link is used.
 * - A removed link cannot stay selected: after a successful install the view selects the device itself, which the
 *   builder panels answer as its base link.
 */
class RemoveLinkCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(RemoveLinkCommand, u8"remove_link")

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
