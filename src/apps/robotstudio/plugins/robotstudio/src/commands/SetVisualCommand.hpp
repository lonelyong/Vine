#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Replaces one visual geometry of a rigid body in the current robot document.
 *
 * @details
 * - The visual counterpart of `set_collision`: the same complete-geometry grammar, the same owner vocabulary and the
 *   same family verb, addressing the row in the owner's visual list - the order the panel lists (`2.37`, `G4`).
 * - A visual KEEPS ITS MATERIAL: the edit writes the shape and the placement only, because the library entry a visual
 *   draws with belongs to `assign_visual_material` and its own usage rule (`G1`, `G6`).
 * - `LongRunning` for the same reason `set_collision` is: a mesh source reads a file.
 */
class SetVisualCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetVisualCommand, u8"set_visual")

  public:
    vn::String group() const override;

    vn::String description() const override;

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::LongRunning;
    }

    vn::appfw::CommandRequirements requirements() const override;

    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace robotstudio
