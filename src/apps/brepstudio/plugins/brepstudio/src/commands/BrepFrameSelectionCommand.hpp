#pragma once

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace brepstudio
{

/**
 * @brief Frames the selected part/body context in the view (`frame_selection`).
 *
 * @details
 * - Reads view selection: every selected occurrence path, every selected placed body's occurrence path and every
 *   occurrence containing selected elements is framed as one union box. Commands only move the camera and change no
 *   document content.
 */
class FrameSelectionCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(FrameSelectionCommand, u8"frame_selection")

  public:
    vn::String group() const override;

    vn::String description() const override;

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::appfw::CommandRequirements requirements() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace brepstudio
