#include "ShowRenderBackendsCommand.hpp"

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/UserIO.hpp>

#include <vine/graphics/RenderBackendRegistry.hpp>

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(ShowRenderBackendsCommand, vn::appfw::Command)

vn::async::Task<vn::appfw::CommandResult> ShowRenderBackendsCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app = context ? context->application() : nullptr;
    auto* io  = app ? app->userIO() : nullptr;

    const auto entries = vn::graphics::RenderBackendRegistry::instance().entries();
    if (io) {
        if (entries.empty()) {
            io->putString(vn::appfw::translate("app_shell", "No render backend is registered"));
        }
        // 每行输出：名称 (显示名) [技术] 描述 [版本, 厂商]；entries() 已按名字母序排列。
        for (const auto& entry : entries) {
            const auto& info = entry.info;
            String      line = info.name;

            if (!info.display_name.empty() && info.display_name != info.name) {
                line += String(u8" (") + info.display_name + String(u8")");
            }
            if (info.api_flags != vn::graphics::RenderApi::None) {
                line += String(u8"  [") + vn::graphics::renderApiToString(info.api_flags) + String(u8"]");
            }
            if (!info.description.empty()) {
                line += String(u8"  ") + info.description;
            }
            if (!info.version.empty() || !info.vendor.empty()) {
                line += String(u8"  [");
                if (!info.version.empty()) {
                    line += String(u8"v") + info.version;
                }
                if (!info.vendor.empty()) {
                    if (!info.version.empty()) {
                        line += String(u8", ");
                    }
                    line += info.vendor;
                }
                line += String(u8"]");
            }
            io->putString(line);
        }
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::app_shell
