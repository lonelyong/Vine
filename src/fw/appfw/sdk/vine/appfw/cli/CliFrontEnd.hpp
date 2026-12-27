#pragma once

#include <functional>
#include <span>

#include <vine/appfw/appfw_global.hpp>

#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/cli/CliAction.hpp>
#include <vine/appfw/cli/CliOptions.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief Product-owned process services the framework CLI runner installs at the right point.
 *
 * @details
 * - The framework owns the CLI sequence, console logging, streams, parse results, action execution and exit codes.
 *   What remains product-specific is process identity: the crash report name/context and any product hook state.
 * - `prepare` is called after parsing has classified a product action or host action, before the product action or
 *   the Application is run. Pre-boot answers (`version`, `help`, top-level `--help`, product-action help and parse
 *   errors) never call it, so they create no application, log or data directory.
 * - The hook receives the process configuration as passed to the runner and the parsed invocation. It must not create
 *   an Application/QCoreApplication, read configuration or create a data directory; the framework installs the console
 *   log policy itself before calling the action or constructing the host.
 */
struct VN_APPFW_API CliProcessHooks
{
    /// Installs the product's process services for a run that is about to execute; may be empty.
    std::function<void(const AppConfig& config, const CliInvocation& invocation)> prepare;
};

/**
 * @brief Runs one console process: parse, answer pre-boot actions, run a product action or the console host.
 *
 * @details
 * - The sequence is framework-owned: compute the program name, parse and validate the invocation against the built-in
 *   and product action tables, answer `version`/`help` and product-action help without an application, call
 *   `hooks.prepare`, execute a standalone product action with its own context and lifecycle, or construct and run the
 *   `CliApplication` for host actions. Usage errors print the diagnostic and return `CliExitCode::Usage`; once
 *   `--result-format <name>` was parsed, a later refusal (including a parse-time action argument error) answers that
 *   one machine document on stdout instead, with the exit code carrying the usage outcome. Uncaught exceptions print
 *   one diagnostic and return `CliExitCode::Failed`, or answer one Failed document when a standalone action had a
 *   selected result format. A malformed product action table is a process setup failure (`Failed`, one diagnostic)
 *   and is checked before any pre-boot answer or parse.
 * - A standalone product action receives canonical typed arguments, a stop token and `OperationProgress`; its result
 *   is validated against the action's declared outputs, rendered through the shared result renderer and mapped to an
 *   exit code. Product-action help never calls the handler.
 * - Pre-boot answers (`version`, `help`, top-level `--help`, product-action help) construct no `Application`,
 *   `QCoreApplication`, logger file or data directory and call no hook.
 *
 * @param config         Product manifest; its `AppInfo` supplies the display name and version.
 * @param product_actions Explicit standalone actions this front end declares; validated before use.
 * @param argc           Argument count, as main() received it.
 * @param argv           Argument vector, as main() received it.
 * @param hooks          Product process-service hook; empty is valid (for tests and minimal hosts).
 * @return The process exit code from the framework's `CliExitCode` contract.
 */
VN_APPFW_API int runCliFrontEnd(const AppConfig& config,
                                std::span<const CliProductAction> product_actions,
                                int argc,
                                char** argv,
                                const CliProcessHooks& hooks = {});

VN_APPFW_NS_END
