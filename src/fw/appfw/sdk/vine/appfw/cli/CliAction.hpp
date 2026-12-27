#pragma once

#include <cstdint>
#include <functional>
#include <span>
#include <stop_token>
#include <vector>

#include <vine/appfw/appfw_global.hpp>

#include <vine/String.hpp>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/appfw/OperationProgress.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief What one command line asks the process to do: the action.
 *
 * @details
 * - The built-in process actions are a closed framework vocabulary: `list-commands`, `list-plugins`, `repl`, `version`,
 *   `help`. A process runs exactly one action, so the value is a discriminant rather than a flag, and every
 *   "which door" rule reads one field.
 * - A console front end may explicitly contribute `CliProductAction`s. A product action is a complete standalone job
 *   (`convert <input> <output> [options]`): it owns its inputs, outputs and configuration and runs without a document
 *   or a GUI host. It is not a `CommandManager` command: commands are session operations, generally based on the open
 *   document, and are reached through the REPL or a GUI host.
 * - A multi-word hyphenated action names a PROCESS operation (`list-commands`, `generate-normals`). An underscored
 *   name (`list_commands`) is a session command owned by the command registry: it runs in `repl` on the open
 *   document/view, and the command registry never contributes an action.
 * - `Version` and `Help` answer before an `Application` exists, which is why the action vocabulary cannot be the
 *   command registry: the registry is filled by plugins that have not loaded yet.
 */
enum class CliAction : std::uint8_t
{
    ListCommands,  ///< `list-commands`: every registered command with its requirements and declared availability.
    ListPlugins,   ///< `list-plugins`: every discovered plugin with its resolved state, domain and scope.
    Repl,          ///< `repl`: read command lines until `quit`, `exit` or end of input.
    Version,       ///< `version`: the product/framework/ABI line; no application is constructed.
    Help,          ///< `help [action]`: the grammar or one action's usage; no application is constructed.
    ProductAction, ///< A product-supplied `CliProductAction`: a complete standalone job, not a session command.
};

/**
 * @brief The result one standalone CLI action returns.
 *
 * @details
 * - A standalone action uses the framework's one execution-result vocabulary: a status, a human message and values
 *   for its declared outputs. It has no command history, event or opaque `data()` contract.
 * - The framework validates produced outputs against the action's declaration, renders the result through the shared
 *   command/action renderer and maps the status to the process exit code; an action never writes result text directly.
 */
using CliActionResult = CommandResult;

/**
 * @brief Execution facts borrowed by one standalone CLI action run.
 *
 * @details
 * - The runner owns the lifetime of every value the context refers to; the action reads them for the call only.
 * - `stop_token` observes a process stop request (SIGINT/SIGTERM) through the pre-host stop watcher; cancellation is
 *   cooperative, so a long action passes its progress range into the kit operation or polls the token.
 * - `progress` is a copyable reporting surface backed by the runner's foreground `ProgressHost`; it is observed by
 *   the framework's console reporter on stderr. It carries no `Application`, document or view.
 */
struct VN_APPFW_API CliActionContext
{
    /// Program name as the process spelled it (`argv[0]` file name, or the product display-name fallback).
    String program;

    /// Token that observes a process stop request for this action run.
    std::stop_token stop_token;

    /// Progress-reporting surface for the action's work.
    OperationProgress progress;

    /**
     * @brief Reports whether a stop was requested for this action run.
     *
     * @return true once the context's stop token has been stopped.
     */
    bool isCancelled() const noexcept
    {
        return stop_token.stop_requested();
    }
};

/**
 * @brief Runs one declared standalone action from canonical typed arguments.
 *
 * @param context   Execution facts for this run; borrowed for the call.
 * @param arguments The action's canonical arguments, with defaults filled; borrowed for the call.
 * @return The action's result; the runner validates outputs, renders it and returns the process status.
 */
using CliProductActionRunner = std::function<CliActionResult(const CliActionContext& context,
                                                              const CommandArguments& arguments)>;

/**
 * @brief One explicit standalone action a console front end declares as a top-level process job.
 *
 * @details
 * - An ACTION is a complete standalone job with its own declared inputs, outputs and configuration; the product front
 *   end declares it explicitly, and it orchestrates the product library directly. It is NOT a `Command` registered in
 *   `CommandManager`: commands are session operations, generally based on the open document, and run in `repl` or a
 *   GUI host.
 * - The parameter declaration is the same `CommandParameterSet` grammar commands use: the framework parses and
 *   validates the tokens before @ref run is called, fills defaults and passes canonical `CommandArguments`. The
 *   handler reads typed values with `arguments.value<T>()`; it never sees raw argv tokens.
 * - The action table is validated by `cliActionTableProblem()` before an invocation is parsed: names are declaration
 *   tokens matched exactly at lookup, and validation refuses case-insensitive collisions with the built-in action names
 *   and with each other; parameter names cannot reuse a process-option long name, and the parameter/output declarations
 *   must be valid. The runner reports a malformed table as a failed process setup before any pre-boot answer;
 *   `parseCliInvocation()` also refuses it for direct callers.
 * - `summary` is required (the one-line action listing); `description` is the help paragraph and falls back to
 *   `summary` when empty.
 */
struct VN_APPFW_API CliProductAction
{
    /// First token selecting this action; a single declaration token distinct from built-in action names.
    String name;

    /// One sentence for the action list; required.
    String summary;

    /// Longer help paragraph; empty uses @ref summary.
    String description;

    /// Declared arguments and options; empty means the action takes no arguments.
    std::vector<CommandParameterSet> parameters;

    /// Declared result values; empty means the action produces no named outputs.
    std::vector<CommandOutput> outputs;

    /// Executes the action from canonical typed arguments; must be set.
    CliProductActionRunner run;
};

/**
 * @brief Checks a product action table before a command line is parsed or dispatched.
 *
 * @details
 * - A table is process setup data, not user input: every name must be one declaration token, distinct case-insensitively
 *   from the built-in action names and from the other product actions; `summary` and `run` must be present; parameter
 *   declarations must satisfy the shared declaration rules and output declarations the shared output rules.
 * - The runner checks the table before any pre-boot answer and reports a refusal as a failed process setup rather than
 *   a usage error; `parseCliInvocation()` uses the same check so a direct caller gets the same answer.
 *
 * @param actions Product action table supplied by the front end.
 * @return What is wrong, in one sentence; empty when the table is valid.
 */
VN_APPFW_API String cliActionTableProblem(std::span<const CliProductAction> actions);


VN_APPFW_NS_END
