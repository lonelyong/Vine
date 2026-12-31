#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace meshstudio
{

/**
 * @brief Authors normals on the current model in memory.
 *
 * @details
 * - It acts on the document the dispatch resolved, never on a file: opening, processing and exporting are
 *   three separate operations, so the same body runs from the GUI ribbon and from `meshstudio-cli` in a
 *   REPL sequence.
 * - `--mode smooth` keeps one vertex per corner and replaces the normal channel; `--mode flat` rebuilds each
 *   mesh as a triangle soup so each face can carry its own normal, which changes the vertex count the panel
 *   shows.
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
        return vn::appfw::CommandFlags::LongRunning | vn::appfw::CommandFlags::Undoable;
    }

    vn::appfw::CommandRequirements requirements() const override;

    vn::appfw::CommandAvailability availability(const vn::appfw::CommandAvailabilityContext& context) const override;

    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace meshstudio
