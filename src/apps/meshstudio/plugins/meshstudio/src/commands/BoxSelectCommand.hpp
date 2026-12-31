#pragma once

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace meshstudio
{

/**
 * @brief Switches the active view to the box selection tool (`box_select`), or back to the click tool.
 *
 * @details
 * - The command toggles the view's `SelectionTool`: executing it switches to `Box`; executing it while the Box tool
 *   is already active returns the view to the default `Click` tool, so the ribbon's checkable button and the `B`
 *   shortcut enter and leave the tool with one action. Switching the tool mutates no selection, never dirties the
 *   document and never records history.
 * - A `mesh` document with a view is required. The tool is view state, so its availability does not depend on what
 *   the scene currently shows; the view's pick tool owns the gesture and applies the result through the standard
 *   selection path when the rectangle is released.
 */
class BoxSelectCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(BoxSelectCommand, u8"box_select")

  public:
    vn::String group() const override;
    vn::String description() const override;
    vn::appfw::CommandFlags flags() const override { return vn::appfw::CommandFlags::None; }
    vn::appfw::CommandRequirements requirements() const override;
    vn::appfw::CommandAvailability availability(const vn::appfw::CommandAvailabilityContext& context) const override;
    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace meshstudio
