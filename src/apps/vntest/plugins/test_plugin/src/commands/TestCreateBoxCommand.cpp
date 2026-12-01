#include "TestCreateBoxCommand.hpp"

#include <cmath>

#include <vine/Format.hpp>
#include <vine/math/Point3.hpp>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/UserIO.hpp>

namespace vn::test_plugin
{

VN_OBJECT_META_IMPL(TestCreateBoxCommand, vn::appfw::Command)

std::vector<vn::appfw::CommandParameterSet> TestCreateBoxCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;

    // One table per spelling. The size set is the default one: bare numbers keep working, and the
    // discriminant itself is optional for it. Both spellings converge on the same box.
    return {
        CommandParameterSet{ .name        = u8"size",
                             .is_default  = true,
                             .description = u8"按长宽高",
                             .parameters  = {
                                 CommandParameter{ .name = u8"length", .kind = CommandParameterKind::Double, .position = 0, .required = true, .description = u8"长度" },
                                 CommandParameter{ .name = u8"width", .kind = CommandParameterKind::Double, .position = 1, .required = true, .description = u8"宽度" },
                                 CommandParameter{ .name = u8"height", .kind = CommandParameterKind::Double, .position = 2, .required = true, .description = u8"高度" },
                             } },
        CommandParameterSet{ .name        = u8"corners",
                             .description = u8"按两个对角点",
                             .parameters  = {
                                 CommandParameter{ .name = u8"first", .kind = CommandParameterKind::Point3d, .position = 0, .required = true, .description = u8"第一个对角点 (x,y,z)" },
                                 CommandParameter{ .name = u8"second", .kind = CommandParameterKind::Point3d, .position = 1, .required = true, .description = u8"第二个对角点 (x,y,z)" },
                             } },
    };
}

vn::async::Task<vn::appfw::CommandResult> TestCreateBoxCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app = context ? context->application() : nullptr;
    auto* io  = app ? app->userIO() : nullptr;
    if (!io) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, String(u8"用户 I/O 未就绪"));
    }

    // The framework parsed and validated the invocation against parameterSets(), so the body reads
    // CONVERTED values and never re-parses text. A value that is missing here can only mean the
    // instance entry was used (the manager logs the warning for that case, see C7).
    const vn::appfw::CommandArguments& args = context->arguments();

    math::Point3d first;
    math::Point3d second;

    if (const auto length = args.value<double>(u8"length"); length.has_value()) {
        const auto width  = args.value<double>(u8"width");
        const auto height = args.value<double>(u8"height");
        if (!width.has_value() || !height.has_value()) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, String(u8"参数不完整：命令不是通过参数声明调用的？"));
        }
        if (*length <= 0.0 || *width <= 0.0 || *height <= 0.0) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, String(u8"长宽高必须为正"));
        }
        first  = math::Point3d(0.0, 0.0, 0.0);
        second = math::Point3d(*length, *width, *height);
    }
    else {
        const auto first_corner  = args.value<math::Point3d>(u8"first");
        const auto second_corner = args.value<math::Point3d>(u8"second");
        if (!first_corner.has_value() || !second_corner.has_value()) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, String(u8"参数不完整：命令不是通过参数声明调用的？"));
        }
        first  = *first_corner;
        second = *second_corner;

        // Two corners that share a coordinate on an axis describe a flat box: refuse instead of
        // producing a degenerate one, which is the same rule the size mode applies to its numbers.
        if (std::abs(second.x - first.x) <= 0.0 || std::abs(second.y - first.y) <= 0.0 || std::abs(second.z - first.z) <= 0.0) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, String(u8"两个对角点不能在任何一轴上重合"));
        }
        io->putString(vn::format(u8"对角点: ({}, {}, {}) - ({}, {}, {})", first.x, first.y, first.z, second.x, second.y, second.z));
    }

    io->putString(vn::format(u8"长: {} 宽: {} 高: {}", std::abs(second.x - first.x), std::abs(second.y - first.y), std::abs(second.z - first.z)));

    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::test_plugin
