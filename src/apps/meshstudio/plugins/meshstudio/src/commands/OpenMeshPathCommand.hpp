#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::meshstudio
{

/**
 * @brief Opens a mesh file into a document, taking the path as an argument.
 *
 * @details
 * - The scriptable counterpart of the prompting `open_mesh_file`: it takes the path directly, so a CLI or a
 *   REPL can open a document without a file dialog. It uses the same registered `MeshFilePayload` opener the
 *   GUI path uses, so what a file becomes is one answer.
 * - It declares no document requirement: opening is what CREATES the target other commands act on.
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
        return vn::appfw::CommandFlags::None;
    }

    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace vn::meshstudio
