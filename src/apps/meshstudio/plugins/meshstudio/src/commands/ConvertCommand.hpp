#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace meshstudio
{

/**
 * @brief Converts one mesh file to another format (STL, OBJ, PLY, glTF, ...).
 *
 * @details
 * - The command is the shared surface of the operation: the same body runs from the GUI command palette
 *   and from `meshstudio-cli convert a.obj b.stl`, because it takes paths rather than a document.
 * - The output format defaults to the one the output extension names; `--format` overrides it, and
 *   `--encoding text` asks for a text variant where the format offers both - a format without one refuses
 *   the text value instead of ignoring it.
 * - `--simplify <ratio>` and `--normals <none|smooth|flat>` are the batch composition of the document
 *   commands: they run the SAME operations, in the fixed order simplify then normals, on the loaded model.
 * - The success result names what it wrote: `output` (the path) and `format` (the format the run resolved,
 *   which is the extension's answer when `--format` is omitted).
 * - A run the execution stopped answers `Cancelled` (the CLI's exit 130), not `Failed`: the command reads its own
 *   stop source after the kit returns, so a stop the user asked for is never reported as a broken conversion.
 * - It declares no target requirement, so it is available in a console host with no document open.
 */
class ConvertCommand : public vn::appfw::Command
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ConvertCommand, u8"convert")

  public:
    vn::String group() const override;

    vn::String description() const override;

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override;

    std::vector<vn::appfw::CommandOutput> outputs() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace meshstudio
