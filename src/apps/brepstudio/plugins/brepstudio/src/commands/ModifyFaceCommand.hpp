#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/appfw/command_export.hpp>

namespace brepstudio
{

/**
 * @brief Offsets one selected planar face along its outward normal (`modify_face`).
 *
 * @details
 * - Declares one required `distance` parameter (a finite number; positive grows material, negative recesses it) and a
 *   one-selected-planar-face rule. The command is `LongRunning`: it captures `BrepDocument::editRequest()`, runs
 *   `brepstudio::Kit::offsetFaceInAssembly()` and the paired projection on a worker with progress/cancellation, and
 *   commits the validated result on the application thread through `BrepDocument::commitEdit()`. Editing a shared
 *   part definition changes every occurrence path reaching it; refusal or cancellation leaves document and view intact.
 */
class ModifyFaceCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ModifyFaceCommand, u8"modify_face")

  public:
    vn::String group() const override;

    vn::String description() const override;

    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override;

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::LongRunning;
    }

    vn::appfw::CommandRequirements requirements() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace brepstudio
