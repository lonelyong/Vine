#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Removes one unused material from a device document's material library.
 *
 * @details
 * - The command is the edit; the material panel only names the row (`C8`). `robotstudio::kit::removeMaterial` refuses a
 *   material a link visual still references and names the link, because removing it would leave that visual pointing at
 *   an entry the device no longer contains.
 * - The name is required: the material library is not the picture's selection, so an empty argument cannot be filled
 *   from a view state the product does not have.
 */
class RemoveMaterialCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(RemoveMaterialCommand, u8"remove_material")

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
