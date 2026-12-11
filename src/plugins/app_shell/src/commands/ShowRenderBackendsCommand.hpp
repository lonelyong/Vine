#pragma once

#include <vector>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::app_shell
{

/**
 * @brief Lists every registered render backend and its metadata.
 *
 * Queries graphics::RenderBackendRegistry and prints one line per backend
 * (name, display name, description, version, vendor) through the application
 * UserIO (console in GUI, stdout headless). One plugin may register several
 * backends, so each entry is listed individually.
 */
class ShowRenderBackendsCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ShowRenderBackendsCommand, u8"show_render_backends")

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Plugins");
    }

    String description() const override
    {
        return vn::appfw::translate("app_shell", "Show the registered render backends");
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    /**
     * @brief Declares the listed backends as `rows`, one record per registered backend.
     *
     * @return The `rows` list-of-records output.
     */
    std::vector<vn::appfw::CommandOutput> outputs() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace vn::app_shell
