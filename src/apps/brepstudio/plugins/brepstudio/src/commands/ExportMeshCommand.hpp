#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace brepstudio
{

/**
 * @brief Exports the current B-rep document as a mesh file (`export_mesh`).
 *
 * @details
 * - The command serializes the document's current display projection through `brepstudio::Kit`'s derived mesh
 *   export; it never mutates the source assembly, display projection, revision or dirty state.
 * - One parameter set per writable mesh format names the format as the set discriminant; `scope` chooses all
 *   occurrences, visible occurrences (respecting the view's hidden occurrence paths) or the current selection
 *   (selected occurrences, placed bodies and faces); `materials` chooses one material for the whole export or one
 *   derived material per part occurrence so flat formats such as OBJ expose one `usemtl` group per part. Edge-only
 *   selection is refused because mesh formats carry triangles, not B-rep edges.
 * - Export is not save: it writes a new file and leaves the document's recorded source unchanged.
 */
class ExportMeshCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ExportMeshCommand, u8"export_mesh")

  public:
    vn::String group() const override;

    vn::String description() const override;

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::appfw::CommandRequirements requirements() const override;

    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override;

    std::vector<vn::appfw::CommandOutput> outputs() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace brepstudio
