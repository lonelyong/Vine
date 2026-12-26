#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace brepstudio
{

/**
 * @brief Converts one B-rep file to a mesh format (`convert`).
 *
 * @details
 * - The command is the shared surface of the conversion: the same body runs from the GUI command palette and from
 *   `brepstudio-cli convert model.step model.stl`, because it takes paths rather than a document.
 * - The input is read through the product's assembly reader (STEP, IGES or BREP) and exported as a derived mesh
 *   through `brepstudio::Kit`; conversion is a lossy mesh artifact, not a round-trip save of the B-rep source.
 * - The output format defaults to the one the output extension names; `--format` overrides it, and `--encoding text`
 *   asks for a text variant where the format offers both - a format without one refuses the text value instead of
 *   ignoring it.
 * - The success result names what it wrote: `output` (the path) and `format` (the format the run resolved, which is
 *   the extension's answer when `--format` is omitted).
 * - A run the execution stopped answers `Cancelled` (the CLI's exit 130), not `Failed`: the command reads its own stop
 *   source after the kit returns, so a stop the user asked for is never reported as a broken conversion.
 * - It declares no target requirement, so it is available in a console host with no document open.
 */
class BrepConvertCommand : public vn::appfw::Command
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(BrepConvertCommand, u8"convert")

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

} // namespace brepstudio
