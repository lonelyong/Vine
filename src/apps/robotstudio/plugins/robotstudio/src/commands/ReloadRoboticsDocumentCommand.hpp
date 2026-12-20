#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Re-reads the current robotics document from the source it was opened from.
 *
 * @details
 * - THE COMMAND IS ABOUT THE DOCUMENT FAMILY (`2.27`): every registered type reads its own format through
 *   `RoboticsDocument::reload()`, so this class answers both a device and a scene without naming either.
 * - Its class name says "robotics document" because the product's document family is `RoboticsDocument`; the
 *   registered command name stays `reload_document`, which is the word the ribbon and the shell use.
 */
class ReloadRoboticsDocumentCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ReloadRoboticsDocumentCommand, u8"reload_document")

  public:
    vn::String group() const override;

    vn::String description() const override;

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override
    {
        return {};
    }

    vn::appfw::CommandRequirements requirements() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace robotstudio
