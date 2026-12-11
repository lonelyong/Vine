#include "ShowRenderBackendsCommand.hpp"

#include <utility>
#include <vector>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/UserIO.hpp>

#include <vine/graphics/RenderBackendRegistry.hpp>

#include "ListSupport.hpp"

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(ShowRenderBackendsCommand, vn::appfw::Command)

std::vector<vn::appfw::CommandOutput> ShowRenderBackendsCommand::outputs() const
{
    using vn::appfw::CommandOutput;
    using vn::appfw::CommandParameterKind;

    return { CommandOutput{ .name  = u8"rows",
                            .shape = detail::rowsShape({ { u8"name", CommandParameterKind::String },
                                                         { u8"display_name", CommandParameterKind::String },
                                                         { u8"api", CommandParameterKind::String },
                                                         { u8"description", CommandParameterKind::String },
                                                         { u8"version", CommandParameterKind::String },
                                                         { u8"vendor", CommandParameterKind::String } }) } };
}

vn::async::Task<vn::appfw::CommandResult> ShowRenderBackendsCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app = context ? context->application() : nullptr;
    auto* io  = app ? app->userIO() : nullptr;

    const auto entries = vn::graphics::RenderBackendRegistry::instance().entries();
    std::vector<vn::appfw::CommandValue> rows;
    // 每行输出：名称 (显示名) [技术] 描述 [版本, 厂商]；entries() 已按名字母序排列。
    for (const auto& entry : entries) {
        const auto& info = entry.info;

        // The row is gathered once: the same facts paint the line and fill the declared record, and the record keeps
        // the fields APART rather than the line's bracketed composition.
        rows.push_back(detail::rowValue({ vn::appfw::CommandValue(info.name),
                                          vn::appfw::CommandValue(info.display_name),
                                          vn::appfw::CommandValue(vn::graphics::renderApiToString(info.api_flags)),
                                          vn::appfw::CommandValue(info.description),
                                          vn::appfw::CommandValue(info.version),
                                          vn::appfw::CommandValue(info.vendor) }));

        if (io == nullptr) {
            continue;
        }

        String line = info.name;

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
    if (io != nullptr && rows.empty()) {
        io->putString(vn::appfw::translate("app_shell", "No render backend is registered"));
    }

    vn::appfw::CommandResult result(vn::appfw::CommandStatus::Success);
    result.setOutput(u8"rows", vn::appfw::CommandValue(std::move(rows)));
    co_return result;
}

} // namespace vn::app_shell
