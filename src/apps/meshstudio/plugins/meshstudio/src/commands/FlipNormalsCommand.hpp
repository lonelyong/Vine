#pragma once

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace meshstudio
{

/// Flips every face's winding and negates the normal channel (`flip_normals`).
class FlipNormalsCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(FlipNormalsCommand, u8"flip_normals")

  public:
    vn::String group() const override;
    vn::String description() const override;
    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::LongRunning | vn::appfw::CommandFlags::Undoable;
    }
    vn::appfw::CommandRequirements requirements() const override;
    vn::appfw::CommandAvailability availability(const vn::appfw::CommandAvailabilityContext& context) const override;
    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace meshstudio
