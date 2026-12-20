#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::test_plugin
{

/**
 * @brief Live-render demo command.
 *
 * Adds two demo triangles to the primary render view and drives a timer that
 * cycles node/drawable opacity & visibility, node transform, and material
 * colour — validating the real-time update path of the graphics backend.
 */
class TestRenderLiveCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(TestRenderLiveCommand, u8"test_render_live")

  public:
    String group() const override
    {
        return u8"测试";
    }

    String description() const override
    {
        return u8"实时渲染演示：循环透明度/可见性/颜色/位移";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::appfw::CommandRequirements requirements() const override
    {
        vn::appfw::CommandRequirements declared;
        declared.needs_view = true;
        return declared;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace vn::test_plugin
