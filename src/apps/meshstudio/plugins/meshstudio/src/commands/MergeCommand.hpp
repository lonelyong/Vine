#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace meshstudio
{

/**
 * @brief Flattens the selected node subtrees, or the whole model, into one node (`merge`).
 *
 * @details
 * - `--scope model` flattens the root and needs no view; `--scope selection` (the default) flattens the node
 *   subtree the view has selected, so it declares `needs_view` and refuses without one.
 * - The operation bakes each placement's transform into the vertices, groups triangles by material identity,
 *   and writes one entry per material. This command announces the change once and selects the merged node.
 * - Replace-only, as the document's shallow-snapshot undo rule requires, and flagged `Undoable`: the document's
 *   history restores the prior model structure.
 */
class MergeCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(MergeCommand, u8"merge")

  public:
    vn::String group() const override;

    vn::String description() const override;

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::LongRunning | vn::appfw::CommandFlags::Undoable;
    }

    vn::appfw::CommandRequirements requirements() const override;
    vn::appfw::CommandAvailability availability(const vn::appfw::CommandAvailabilityContext& context) const override;
    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace meshstudio
