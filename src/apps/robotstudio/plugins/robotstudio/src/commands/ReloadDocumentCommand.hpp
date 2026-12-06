#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Re-reads the current document from the source it was opened from.
 */
class ReloadDocumentCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ReloadDocumentCommand, u8"reload_document")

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
