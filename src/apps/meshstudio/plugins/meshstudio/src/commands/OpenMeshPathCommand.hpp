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
 * - It uses the same registered `MeshFilePayload` opener the old prompting command used, so what a file becomes is
 *   one answer, and a source without vertex normals still gets the smooth channel the forward stage reads.
 * - It declares no document requirement: opening is what CREATES the target other commands act on.
 * - It is `LongRunning`: the read is the slow half of opening, so it runs on a worker while the bar reports and offers
 *   cancel, and the document itself is created back on the application thread through the `LoadedModelPayload` opener
 *   (meshstudio.md 2.17). The loader has no interruption seam, so a cancel lands once the read has returned.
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

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace meshstudio
