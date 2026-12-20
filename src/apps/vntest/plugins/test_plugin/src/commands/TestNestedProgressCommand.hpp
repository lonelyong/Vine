#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::test_plugin
{

/**
 * @brief Simulates a long-running parent command that runs a child via
 *        context->executeChild().
 *
 * Each long-running command owns its own foreground progress host. The parent
 * advances to 40%, the child is pushed on top (taking over the bar), then on
 * child exit the parent resumes to 100%. The presenter shows a breadcrumb
 * while the chain is deeper than one.
 */
class TestNestedProgressCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(TestNestedProgressCommand, u8"test_nested_progress")

  public:
    String group() const override
    {
        return u8"测试";
    }

    String description() const override
    {
        return u8"模拟耗时父命令并嵌套调用耗时子命令";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::LongRunning;
    }

    std::vector<vn::appfw::CommandOutput> outputs() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace vn::test_plugin
