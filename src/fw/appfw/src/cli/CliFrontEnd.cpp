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
#include "CliActionTable.hpp"
#include "CliProcess.hpp"
#include "CliResult.hpp"
#include "TerminalColumns.hpp"

VN_APPFW_NS_BEGIN

namespace
{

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
 * @brief Writes one pre-host result through the selected answer channel.
 *
 * @details
 * - Empty @p result_format selects the human text rendering (`cliPrintResult`: success stdout, non-success stderr);
 *   a selected built-in format writes its one document to stdout for every status, leaving the exit code to carry the
 *   outcome. The parser validates the format before it reaches the runner, so an empty serialization cannot happen here.
 *
 * @param result        Result to render.
 * @param declared      Outputs the action declares; empty for parse-time refusals.
 * @param result_format Selected machine format; empty for human text.
 */
void emitResult(const CommandResult& result, std::span<const CommandOutput> declared, const String& result_format)
{
    if (!result_format.empty()) {
        detail::cliWriteStdout(cliSerializeResult(result_format, result, declared));
    }
    else {
        cliPrintResult(result, declared, detail::terminalColumns());
    }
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

    // `--quiet` and a machine result document mute the console progress surface the same way they do in the host's
    // ConsoleUserIO: the host still observes progress and cancellation, the process just prints no progress lines.
    const bool machine_result = !invocation.result_format.empty();
    ConsoleProgressReporter reporter([](const String& line) { detail::cliWriteStderr(line); });
    if (!invocation.quiet && !machine_result) {
        reporter.start();
    }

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

    emitResult(result, action.outputs, invocation.result_format);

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
        // Once `--result-format` was parsed, the refusal is the run's answer too: a declared-action error carries its
        // usage in the document message, and every other refusal still answers the selected one-document contract.
        if (!parsed.invocation.result_format.empty()) {
            String message = parsed.error;
            if (!parsed.usage.empty()) {
                message += String(u8"\n") + parsed.usage;
            }
            emitResult(CommandResult(CommandStatus::InvalidArguments, std::move(message)), {},
                       parsed.invocation.result_format);
        }
        else if (!parsed.usage.empty()) {
            emitResult(CommandResult(CommandStatus::InvalidArguments, parsed.error + u8"\n" + parsed.usage), {}, {});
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
        product = detail::findProductAction(invocation.product_action, product_actions);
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

    const auto reportFailure = [&](String message) -> int {
        if (product != nullptr && !invocation.result_format.empty()) {
            emitResult(CommandResult(CommandStatus::Failed, std::move(message)), product->outputs,
                       invocation.result_format);
        }
        else {
            detail::cliWriteStderr(program + u8": " + message);
        }
        return static_cast<int>(CliExitCode::Failed);
    };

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
        return reportFailure(std::move(message));
    }
    catch (...) {
        return reportFailure(String(u8"the process threw an unknown exception"));
    }
}

VN_APPFW_NS_END
