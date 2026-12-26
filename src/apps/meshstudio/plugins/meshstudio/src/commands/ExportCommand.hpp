#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace meshstudio
{

/**
 * @brief Exports the current model to a file in a chosen format.
 *
 * @details
 * - It serializes the document's in-memory model; it does not read a file. The FORMAT belongs to this
 *   request (the document holds a format-agnostic model), so the caller picks STL, OBJ, PLY, glTF and so
 *   on here.
 * - `scope` chooses the whole model or the current view selection (selected node subtree, selected triangles or
 *   selected faces); an edge-only selection is refused because mesh formats carry triangles.
 * - Export is not save: it writes a NEW file and leaves the document's source and dirty state alone.
 */
class ExportCommand : public vn::appfw::Command
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ExportCommand, u8"export")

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

} // namespace meshstudio
