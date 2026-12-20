#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Adds one colour material to a device document's material library.
 *
 * @details
 * - The command is the edit; the material panel only states the values (`C8`). It asks
 *   `robotstudio::kit::addMaterial` for a complete new definition and installs it through the shared definition path,
 *   so a refusal leaves the live device untouched and an applied edit commits once.
 * - `name` is the entry's identity (non-empty and unique); `red` / `green` / `blue` / `alpha` are 0..255 channels, the
 *   spelling the reference builder's create dialog uses.
 * - A new material is not assigned to any visual: choosing what a link draws is `assign_visual_material`, so adding an
 *   entry never changes a surface (`2.21`).
 */
class AddMaterialCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(AddMaterialCommand, u8"add_material")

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
