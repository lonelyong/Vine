#pragma once

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace meshstudio
{

/**
 * @brief Switches the active view to the default click selection tool (`click_select`).
 *
 * @details
 * - The click tool is the view's default interaction: click selects an element of the active domain and a drag past
 *   the click slop orbits the camera. The command is the explicit way back from the Box tool (the Box command itself
 *   toggles, and its `B` shortcut enters and leaves the Box tool); it mutates no selection, never dirties the
 *   document and never records history.
 * - A `mesh` document with a view is required. The tool is view state, so its availability does not depend on what
 *   the scene currently shows.
 */
class ClickSelectCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ClickSelectCommand, u8"click_select")

  public:
    vn::String group() const override;
    vn::String description() const override;
    vn::appfw::CommandFlags flags() const override { return vn::appfw::CommandFlags::None; }
    vn::appfw::CommandRequirements requirements() const override;
    vn::appfw::CommandAvailability availability(const vn::appfw::CommandAvailabilityContext& context) const override;
    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace meshstudio
