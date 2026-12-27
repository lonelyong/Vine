#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace meshstudio
{

/**
 * @brief Flattens the selected node subtree, or the whole model, into one node (`merge`).
 *
 * @details
 * - `--scope model` flattens the root and needs no view; `--scope selection` (the default) flattens the node
 *   subtree the view has selected, so it declares `needs_view` and refuses without one.
 * - The operation bakes each placement's transform into the vertices, groups triangles by material identity,
 *   and writes one entry per material. This command announces the change once and selects the merged node.
 * - `CommandFlags::None` until the document's undo stack lands (`M5`), for the same reason as deleting
 *   triangles: the operation is replace-only, but no history entry restores it yet.
 */
class MergeCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(MergeCommand, u8"merge")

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

} // namespace meshstudio
