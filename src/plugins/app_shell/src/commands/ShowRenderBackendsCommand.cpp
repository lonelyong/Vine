#include "ShowRenderBackendsCommand.hpp"

#include <utility>
#include <vector>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Translation.hpp>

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

vn::async::Task<vn::appfw::CommandResult> ShowRenderBackendsCommand::execute(vn::appfw::CommandExecutionContext*)
{
    const auto                          entries = vn::graphics::RenderBackendRegistry::instance().entries();
    std::vector<vn::appfw::CommandValue> rows;
    // 每行：名称、显示名、技术、描述、版本、厂商；entries() 已按名字母序排列，字段保持分开由声明决定列。
    for (const auto& entry : entries) {
        const auto& info = entry.info;
        rows.push_back(detail::rowValue({ vn::appfw::CommandValue(info.name),
                                          vn::appfw::CommandValue(info.display_name),
                                          vn::appfw::CommandValue(vn::graphics::renderApiToString(info.api_flags)),
                                          vn::appfw::CommandValue(info.description),
                                          vn::appfw::CommandValue(info.version),
                                          vn::appfw::CommandValue(info.vendor) }));
    }

    const String message = rows.empty() ? vn::appfw::translate("app_shell", "No render backend is registered") : String{};

    vn::appfw::CommandResult result(vn::appfw::CommandStatus::Success, message);
    result.setOutput(u8"rows", vn::appfw::CommandValue(std::move(rows)));
    co_return result;
}

} // namespace vn::app_shell
