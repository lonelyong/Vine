#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::meshstudio
{

/**
 * @brief Authors normals on the current model in memory (declared, not implemented yet).
 *
 * @details
 * - It acts on the document the dispatch resolved, never on a file: opening, processing and exporting are
 *   three separate operations, so the same body runs from the GUI palette and from `meshstudio-cli` in a
 *   REPL sequence.
 * - The algorithm is not built yet, so `execute()` reports `NotApplicable` with the operation's diagnostic.
 */
class GenerateNormalsCommand : public vn::appfw::Command
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(GenerateNormalsCommand, u8"generate_normals")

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

} // namespace vn::meshstudio
