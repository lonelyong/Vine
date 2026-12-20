#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace meshstudio
{

/**
 * @brief Opens a mesh file into a document, taking the path as a declared parameter.
 *
 * @details
 * - The product's ONE open door: a CLI or REPL passes `input` on the command line, and the GUI's Backstage Open
 *   entry answers the same declared parameter through the framework's generated form (its Browse button is the file
 *   picker) - the same mechanism `export` uses from its page, so no command hand-writes a prompt
 *   (meshstudio.md 2.12).
 * - It reads through the same `readModelFile()` the file payload opener and `reload_document` use, so what a file
 *   becomes is one answer - including the viewer's acceptance rule (`prepareModelForViewer()`, `ModelRead.hpp`).
 * - It declares no document requirement: opening is what CREATES the target other commands act on.
 * - It is `LongRunning`: the read is the slow half of opening, so it runs on a worker while the bar reports and offers
 *   cancel, and the document itself is created back on the application thread through the `LoadedModelPayload` opener
 *   (meshstudio.md 2.17). The worker hop and the two-stage scale are `readAndInstallModelFile()`
 *   (`ModelFileStage.hpp`), the same command shape `reload_document` uses - this command supplies only the install.
 *   The loader observes the stop between read slices and the build between meshes, so a cancel lands inside a large
 *   file rather than at its end.
 */
class OpenMeshPathCommand : public vn::appfw::Command
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(OpenMeshPathCommand, u8"open_mesh")

  public:
    vn::String group() const override;

    vn::String description() const override;

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::LongRunning;
    }

    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override;

    /**
     * @brief Declares what a successful open reports: the created document's title and type id.
     *
     * @details
     * - `document` is the name a user calls the document by and `type` the identity later commands name
     *   (`document_types`); both are part of the result, so the CLI prints them as `name: value` and a parent command
     *   can read them by name (`appfw-command-arguments.md` F15). The CLI has no special case for opening.
     *
     * @return The two declared outputs.
     */
    std::vector<vn::appfw::CommandOutput> outputs() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace meshstudio
