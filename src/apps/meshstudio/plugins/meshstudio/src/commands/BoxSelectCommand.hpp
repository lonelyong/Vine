#pragma once

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace meshstudio
{

/**
 * @brief Arms the active view's one-shot box-selection gesture (`box_select`).
 *
 * @details
 * - A `mesh` document with a view whose scene has a visible triangle-bearing placement is required; the action is
 *   unavailable with no box-selectable placement and is gated by the product command policy like every other View
 *   tab command. Arming changes no selection, never dirties the document and never records history.
 * - The command only arms the view; the view's pick tool owns the gesture and applies the result through the
 *   standard selection path when the rectangle is released.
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
