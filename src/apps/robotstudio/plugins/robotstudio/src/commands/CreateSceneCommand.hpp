#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Creates a new, empty scene document and makes it current.
 *
 * @details
 * - A scene is the OTHER document type: a workcell that devices and rigid objects are assembled into. It starts
 *   empty and grows through its own edits (`2.19`), which is why its creation declares no choice.
 * - Creating is not opening: the new document has NO source, so a save has to choose one first.
 */
class CreateSceneCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(CreateSceneCommand, u8"create_scene")

  public:
    vn::String group() const override;

    vn::String description() const override;

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override
    {
        return {};
    }

    /**
     * @brief Creating needs neither a document nor a view: it makes one.
     *
     * @return No prerequisite.
     */
    vn::appfw::CommandRequirements requirements() const override
    {
        return {};
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace robotstudio
