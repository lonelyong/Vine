#include "TestNestedProgressCommand.hpp"

#include <chrono>

#include <vine/appfw/OperationProgress.hpp>
#include <vine/async/Sleep.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <vine/progress/ProgressScope.hpp>

namespace vn::test_plugin
{

VN_OBJECT_META_IMPL(TestNestedProgressCommand, vn::appfw::Command)

std::vector<vn::appfw::CommandOutput> TestNestedProgressCommand::outputs() const
{
    using vn::appfw::CommandOutput;
    using vn::appfw::CommandParameterKind;

    // 成功时转发子命令的完成步数；子命令失败/取消时整份子结果原样返回，
    // 所以本命令声明同样的输出（转发即声明，见 appfw-command-arguments.md 6.9）。
    return { CommandOutput{ .name = u8"steps_completed", .shape = vn::appfw::CommandShape::leaf(CommandParameterKind::Integer) } };
}

vn::async::Task<vn::appfw::CommandResult> TestNestedProgressCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    if (!context) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, String(u8"无执行上下文"));
    }
    vn::appfw::OperationProgress progress = context->progress();
    if (!progress.isObserved()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, String(u8"无进度宿主"));
    }

    // 父命令驱动整体进度（0→40% → 子命令顶替 → 40→100%）。
    // 每步 50ms：前段约 2s 走到 40%，子命令约 1.5s 顶替驱动整条进度条，
    // 结束后恢复父命令，后段约 3s 从 40% 走完到 100%。
    progress.setLabel(u8"父:导出");
    vn::progress::ProgressScope root = progress.scope(u8"父:导出", 100);
    for (int i = 0; i < 40; ++i) {
        if (root.isCancelled()) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled);
        }
        root.next(1);
        co_await vn::async::sleepFor(std::chrono::milliseconds(50));
    }

    // 嵌套运行耗时子命令：按名字创建并带上计算好的值（类型化传参，子命令不必再解析文本），
    // 子命令有独立前台宿主（顶替父命令），共享取消 token，绕过串联门。
    // 子命令退出后自动恢复父命令前台。
    const auto child_result = co_await context->executeChild(u8"test_nested_child", vn::appfw::CommandArguments::fromValues({ { u8"steps", 30 } }));
    if (!child_result.succeeded()) {
        // 子结果原样返回：本命令声明了同名输出，所以转发合法。
        co_return child_result;
    }

    // 按名字读子命令声明的输出，而不是猜 data() 里装了什么。
    const int child_steps = child_result.output<int>(u8"steps_completed").value_or(0);

    for (int i = 0; i < 60; ++i) {
        if (root.isCancelled()) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled);
        }
        root.next(1);
        co_await vn::async::sleepFor(std::chrono::milliseconds(50));
    }

    vn::appfw::CommandResult result(vn::appfw::CommandStatus::Success);
    result.setOutput(u8"steps_completed", vn::appfw::CommandValue(child_steps));
    co_return result;
}

} // namespace vn::test_plugin
