#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Recolours one material of a device document's library.
 *
 * @details
 * - The command is the edit; the material panel only states the row and its four fields (`C8`). It asks
 *   `robotstudio::kit::setMaterialColor`, which copies the material object and rebinds every visual that referenced it,
 *   so the installed definition draws the new colour while the live one stays untouched (`P11`).
 * - `material` names the entry; `red` / `green` / `blue` / `alpha` are 0..255 channels. All four travel because a colour
 *   is four values - a partial channel update would need a second meaning for "absent".
 * - A material that is not a `models::ColorMaterial` is refused by the kit with its sentence.
 */
class SetMaterialColorCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetMaterialColorCommand, u8"set_material_color")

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
