#include <vine/appfw/cli/CliFrontEnd.hpp>

#include <atomic>
#include <cstdlib>
#include <exception>
#include <memory>
#include <span>
#include <stop_token>
#include <utility>

#include <vine/String.hpp>

#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/AppInfo.hpp>
#include <vine/appfw/ConsoleProgressReporter.hpp>
#include <vine/appfw/OperationProgress.hpp>
#include <vine/appfw/ProgressHost.hpp>
#include <vine/appfw/cli/CliAppBuilder.hpp>
#include <vine/appfw/cli/CliApplication.hpp>
#include <vine/appfw/cli/CliOptions.hpp>

#include <vine/logging/Log.hpp>
#include <vine/logging/LogSink.hpp>

#include "../CommandGrammar.hpp"
#include "CliActionStopWatcher.hpp"
#include "CliProcess.hpp"
#include "CliResult.hpp"
#include "TerminalColumns.hpp"

VN_APPFW_NS_BEGIN

namespace
{

/**
 * @brief Finds a declared product action by its exact name in the validated table.
 */
const CliProductAction* findProductAction(const String& name, std::span<const CliProductAction> actions)
{
    for (const CliProductAction& action : actions) {
        if (action.name == name) {
            return &action;
        }
    }
    return nullptr;
}

/**
 * @brief Installs the console log policy of a CLI run before product services or the host log anything.
 */
void installCliLogging(const CliInvocation& invocation)
{
    vn::logging::LogLevel level = vn::logging::LogLevel::Warn;
    if (invocation.quiet) {
        level = vn::logging::LogLevel::Error;
    }
    else if (invocation.debug) {
        level = vn::logging::LogLevel::Debug;
    }
    else if (invocation.verbose) {
        level = vn::logging::LogLevel::Info;
    }
    vn::logging::initDefault(vn::logging::LogConfig{
        .level = level,
        .sinks = { vn::logging::LogSink::console() },
    });
}

/**
 * @brief Returns the action-neutral fallback message for a non-success result whose handler said nothing.
 */
String actionStatusFallback(CommandStatus status)
{
    switch (status) {
    case CommandStatus::NotApplicable: return String(u8"the action does not apply here");
    case CommandStatus::Cancelled: return String(u8"the action was cancelled");
    case CommandStatus::InvalidArguments: return String(u8"the action line does not match the action's parameters");
    case CommandStatus::Failed:
    case CommandStatus::Success: return String(u8"the action failed");
    }
    return String(u8"the action failed");
}

/**
 * @brief Runs one declared standalone action with its pre-host lifecycle and renders its result.
 */
int runProductAction(const String&                      program,
                     const CliProductAction&            action,
                     const CliInvocation&               invocation)
{
    std::stop_source  stop_source;
    std::atomic<int>  stop_signal{ 0 };
    CliActionStopWatcher watcher([&](int signal_number) {
        const int previous = stop_signal.exchange(signal_number, std::memory_order_acq_rel);
        if (previous != 0) {
            // A second request is the caller insisting on stopping; a pre-host action has no event loop to unwind
            // through, so leave with the shell status instead of waiting for a token the handler may ignore.
            std::_Exit(signal_number == 15 ? static_cast<int>(CliExitCode::Terminated)
                                           : static_cast<int>(CliExitCode::Cancelled));
        }
        stop_source.request_stop();
    });

    ProgressHost host(stop_source, action.summary);
    host.setForeground(true);

    ConsoleProgressReporter reporter([](const String& line) { detail::cliWriteStderr(line); });
    reporter.start();

    CliActionContext context;
    context.program    = program;
    context.stop_token = stop_source.get_token();
    context.progress   = OperationProgress(&host);

    CliActionResult result;
    try {
        result = action.run(context, invocation.product_arguments);
    }
    catch (const std::exception& error) {
        String message = String::fromUtf8(error.what());
        if (message.empty()) {
            message = String(u8"the action threw an exception");
        }
        result = CliActionResult(CommandStatus::Failed, std::move(message));
    }
    catch (...) {
        result = CliActionResult(CommandStatus::Failed, String(u8"the action threw an unknown exception"));
    }
    reporter.stop();

    if (const String problem = detail::outputsProblem(action.outputs, result.outputs()); !problem.empty()) {
        result = CliActionResult(CommandStatus::Failed, String(u8"action result is invalid: ") + problem);
    }

    if (result.status() == CommandStatus::InvalidArguments) {
        String message = result.message().empty() ? actionStatusFallback(result.status()) : result.message();
        message += String(u8"\n") + commandUsageText(action.name, action.parameters);
        result = CliActionResult(result.status(), std::move(message));
    }
    else if (result.message().empty() && result.status() != CommandStatus::Success) {
        result = CliActionResult(result.status(), actionStatusFallback(result.status()));
    }

    cliPrintResult(result, action.outputs, detail::terminalColumns());

    const int signal_number = stop_signal.load(std::memory_order_acquire);
    if (signal_number == 15) {
        return static_cast<int>(CliExitCode::Terminated);
    }
    if (signal_number != 0) {
        return static_cast<int>(CliExitCode::Cancelled);
    }
    return static_cast<int>(detail::cliExitCodeFor(result.status()));
}

} // namespace

int runCliFrontEnd(const AppConfig&                     config,
                   std::span<const CliProductAction>   product_actions,
                   int                                  argc,
                   char**                               argv,
                   const CliProcessHooks&               hooks)
{
    const String program = detail::cliProgramName(argc, argv, config.info.name);

    // Process setup data is checked before any pre-boot answer: a malformed action table is a front-end defect, not a
    // user command-line usage error.
    if (const String problem = cliActionTableProblem(product_actions); !problem.empty()) {
        detail::cliWriteStderr(program + u8": invalid action table: " + problem);
        return static_cast<int>(CliExitCode::Failed);
    }

    const CliParseResult parsed = parseCliInvocation(argc, argv, product_actions);
    if (!parsed.ok) {
        if (!parsed.usage.empty()) {
            const CommandResult result(CommandStatus::InvalidArguments, parsed.error + u8"\n" + parsed.usage);
            cliPrintResult(result, {}, detail::terminalColumns());
        }
        else {
            detail::cliWriteUsageError(program, parsed.error);
        }
        return static_cast<int>(CliExitCode::Usage);
    }

    const CliInvocation& invocation = parsed.invocation;

    // Pre-boot answers: no hook, no logger, no Application/QCoreApplication, no configuration read or data directory.
    if (invocation.action == CliAction::Version) {
        detail::cliWriteStdout(invocation.json ? cliVersionJson(config.info) : cliVersionText(config.info));
        return static_cast<int>(CliExitCode::Success);
    }
    if (invocation.action == CliAction::Help) {
        detail::cliWriteStdout(cliHelpText(program, invocation.help_action, product_actions));
        return static_cast<int>(CliExitCode::Success);
    }

    const CliProductAction* product = nullptr;
    if (invocation.action == CliAction::ProductAction) {
        product = findProductAction(invocation.product_action, product_actions);
        if (product == nullptr || !product->run) {
            detail::cliWriteStderr(program + u8": invalid action table: product action '"
                                   + invocation.product_action + u8"' is not available");
            return static_cast<int>(CliExitCode::Failed);
        }
        if (invocation.action_help) {
            detail::cliWriteStdout(cliHelpText(program, product->name, product_actions));
            return static_cast<int>(CliExitCode::Success);
        }
    }

    try {
        if (hooks.prepare) {
            hooks.prepare(config, invocation);
        }
        installCliLogging(invocation);

        if (product != nullptr) {
            return runProductAction(program, *product, invocation);
        }

        auto app = createCliApplication(config, invocation, argc, argv);
        return app->run();
    }
    catch (const std::exception& error) {
        String message = String::fromUtf8(error.what());
        if (message.empty()) {
            message = String(u8"the process threw an exception");
        }
        detail::cliWriteStderr(program + u8": " + message);
        return static_cast<int>(CliExitCode::Failed);
    }
    catch (...) {
        detail::cliWriteStderr(program + u8": the process threw an unknown exception");
        return static_cast<int>(CliExitCode::Failed);
    }
}

VN_APPFW_NS_END
