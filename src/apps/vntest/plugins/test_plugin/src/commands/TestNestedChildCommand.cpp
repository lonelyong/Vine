#include "TestNestedChildCommand.hpp"

#include <chrono>

#include <vine/appfw/ProgressHost.hpp>
#include <vine/async/Sleep.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <vine/progress/ProgressScope.hpp>

namespace vn::test_plugin
{

VN_OBJECT_META_IMPL(TestNestedChildCommand, vn::appfw::Command)

std::vector<vn::appfw::CommandParameterSet> TestNestedChildCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;
    using vn::appfw::CommandValue;

    // 父命令按名字运行本命令并传值；直接调用时步数取默认值 30。
    return { CommandParameterSet{ .parameters = {
                                      CommandParameter{ .name          = u8"steps",
                                                        .kind          = CommandParameterKind::Integer,
                                                        .position      = 0,
                                                        .default_value = CommandValue(30),
                                                        .description   = u8"进度步数" },
                                  } } };
}

std::vector<vn::appfw::CommandOutput> TestNestedChildCommand::outputs() const
{
    using vn::appfw::CommandOutput;
    using vn::appfw::CommandParameterKind;

    // 父命令按名字读取本命令实际完成的步数：声明输出让结果可检查、可按类型取值。
    return { CommandOutput{ .name = u8"steps_completed", .kind = CommandParameterKind::Integer } };
}

vn::async::Task<vn::appfw::CommandResult> TestNestedChildCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    // 步数由声明提供（默认值在 dispatch 时补齐），父命令可以按名字传一个不同的值。
    const int steps = context != nullptr ? context->arguments().value<int>(u8"steps").value_or(30) : 30;

    // 实际完成的步数随结果声明输出；取消时也带着已完成的数量，父命令可以读取部分结果。
    int completed = 0;

    // 子命令是独立宿主（前台栈顶），上报自己的进度；父命令进度冻结在栈中。
    // 每步 50ms，30 步约 1.5s，足够看清子命令顶替父命令驱动整条进度条。
    if (auto* host = vn::appfw::ProgressHost::current()) {
        host->setLabel(u8"子:压缩");
        vn::progress::ProgressScope scope = host->scope(u8"子:压缩", steps);
        for (int i = 0; i < steps; ++i) {
            if (context && context->isCancelled()) {
                vn::appfw::CommandResult cancelled(vn::appfw::CommandStatus::Cancelled);
                cancelled.setOutput(u8"steps_completed", vn::appfw::CommandValue(completed));
                co_return cancelled;
            }
            scope.next(1);
            ++completed;
            co_await vn::async::sleepFor(std::chrono::milliseconds(50));
        }
    }
    else {
        // 无宿主（父命令非 LongRunning）：仅做耗时 + 取消检查。
        for (int i = 0; i < steps; ++i) {
            if (context && context->isCancelled()) {
                vn::appfw::CommandResult cancelled(vn::appfw::CommandStatus::Cancelled);
                cancelled.setOutput(u8"steps_completed", vn::appfw::CommandValue(completed));
                co_return cancelled;
            }
            ++completed;
            co_await vn::async::sleepFor(std::chrono::milliseconds(50));
        }
    }

    vn::appfw::CommandResult result(vn::appfw::CommandStatus::Success);
    result.setOutput(u8"steps_completed", vn::appfw::CommandValue(completed));
    co_return result;
}

} // namespace vn::test_plugin
