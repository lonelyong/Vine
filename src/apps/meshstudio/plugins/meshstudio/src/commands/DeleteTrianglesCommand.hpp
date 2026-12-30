#pragma once

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace meshstudio
{

/**
 * @brief Removes the triangles the view has selected (`delete_triangles`).
 *
 * @details
 * - The selection is VIEW state addressed by `(entry index, triangle ordinal)`, so this command declares
 *   `needs_view` and reads the model view the dispatch resolved - never a path or a document alone.
 * - The operation rebuilds each affected entry's index stream from its survivors, prunes an entry whose last
 *   triangle went, and remaps the node references; this command only announces the change once.
 * - Replace-only, as the document's shallow-snapshot undo rule requires, and flagged `Undoable`: the document's
 *   history restores the prior model structure. Availability greys the button with the selection reason before the
 *   click when no triangle is selected.
 */
class DeleteTrianglesCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(DeleteTrianglesCommand, u8"delete_triangles")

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
