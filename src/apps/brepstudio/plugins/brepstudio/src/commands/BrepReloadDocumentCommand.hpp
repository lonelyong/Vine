#pragma once

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace brepstudio
{

/**
 * @brief Re-reads the current `brep` document's recorded source (`reload_document`).
 *
 * @details
 * - Acts on the resolved document and its recorded source, never a path parameter. It resolves the document's reader
 *   through the format registry, runs the read on a worker with progress/cancellation, and installs the resulting
 *   source + paired display only after success through `BrepDocument::adoptSource()`. A failed read leaves the
 *   document source, projection, dirty state, history and selection untouched.
 */
class ReloadDocumentCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ReloadDocumentCommand, u8"reload_document")

  public:
    vn::String group() const override;

    vn::String description() const override;

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::LongRunning;
    }

    vn::appfw::CommandRequirements requirements() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace brepstudio
