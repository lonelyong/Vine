#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::test_plugin
{

/**
 * @brief Simulates a long-running child command, run nested via executeChild().
 *
 * It joins the parent's chain - so it shares the chain's cancellation token - and owns its own progress host: while it
 * runs it sits on top of the foreground stack and drives the bar with its own scale, while the parent's position stays
 * frozen underneath.
 */
class TestNestedChildCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(TestNestedChildCommand, u8"test_nested_child")

  public:
    String group() const override
    {
        return u8"测试";
    }

    String description() const override
    {
        return u8"模拟耗时子命令（嵌套）";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::LongRunning;
    }

    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override;

    std::vector<vn::appfw::CommandOutput> outputs() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace vn::test_plugin
