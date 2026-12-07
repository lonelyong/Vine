#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Binds one visual of a link to an entry of the device's material library.
 *
 * @details
 * - The command is the edit; the link information panel only states which visual and which entry (`C8`). It asks
 *   `robotstudio::kit::assignVisualMaterial` for a complete new definition and installs it through the shared
 *   definition path, so a refusal leaves the live device untouched and an applied edit commits once.
 * - `visual` is the visual's index in the link's list (0 is the first), `material` names a library entry, and `link`
 *   defaults to the link the picture selected.
 * - The library entry is not changed here: adding or recolouring a material is `add_material` / `set_material_color`,
 *   so an assignment can never alter another link's surface (`2.20`, `2.21`).
 */
class AssignVisualMaterialCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(AssignVisualMaterialCommand, u8"assign_visual_material")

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

} // namespace robotstudio
