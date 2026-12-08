#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Appends one visual geometry to a rigid body of the current robot document.
 *
 * @details
 * - THE VISUAL COUNTERPART OF `add_collision`: the same `shape` / `size` / `input` / `offset` / `rotation` / `owner`
 *   declaration, the same worker read for a mesh source, and the same document verbs - only the receiving list differs
 *   (`G1`, `G6`).
 * - A visual states no material. Binding one is `assign_visual_material`'s separate edit, with its own library-usage
 *   rule, so creating the geometry never silently binds an entry (`G1`).
 * - `LongRunning` because a mesh source reads a file; a primitive completes without suspension.
 */
class AddVisualCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(AddVisualCommand, u8"add_visual")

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
