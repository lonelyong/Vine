#pragma once

#include <chrono>
#include <iostream>
#include <stop_token>

#include <vine/async/Cancellation.hpp>
#include <vine/async/Sleep.hpp>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::test_plugin
{

/**
 * @brief Long-running fixture command: waits 30 s and reports whether a cancellation reached it.
 *
 * @details
 * - The SIGINT test needs a command that is still running when the signal arrives and that observes the execution's stop
 *   token, so "cancelled" is a positive observation instead of "the process died with 130".
 * - Its two markers go to stdout (`test_wait: started`, `test_wait: cancelled`); the CLI's own log goes to stderr, which
 *   is what lets the test script tell the two exit paths apart.
 * - Test only: it ships in `test_plugin`, never in a product plugin.
 */
class WaitCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(WaitCommand, u8"test_wait")

  public:
    String group() const override
    {
        return u8"测试";
    }

    String description() const override
    {
        return u8"等待 30 秒；用于 SIGINT 取消用例";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::LongRunning;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override
    {
        std::cout << "test_wait: started" << std::endl;
        try {
            co_await vn::async::sleepFor(std::chrono::milliseconds(30000),
                                         context != nullptr ? context->stopToken() : std::stop_token{});
        }
        catch (const vn::async::TaskCancelledException&) {
            std::cout << "test_wait: cancelled" << std::endl;
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled);
        }
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }
};

} // namespace vn::test_plugin
