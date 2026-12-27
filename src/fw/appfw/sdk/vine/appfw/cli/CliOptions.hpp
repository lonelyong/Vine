#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <vector>

#include <vine/String.hpp>

#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/HostProfile.hpp>

VN_APPFW_NS_BEGIN

struct AppConfig;
struct AppInfo;

/**
 * @brief What one command line asks the process to do: the action.
 *
 * @details
 * - The built-in process actions are a closed framework vocabulary: `exec`, `list-commands`, `list-plugins`, `repl`,
 *   `version`, `help`. A process runs exactly one action, so the value is a discriminant rather than a flag, and every
 *   "which door" rule reads one field.
 * - A console front end may explicitly contribute `CliProductAction`s. A product action is a complete standalone job
 *   (`convert <input> <output> [options]`): it owns its inputs, outputs and configuration and runs without a document
 *   or a GUI host. It is not a `CommandManager` command: commands are session operations, generally based on the open
 *   document, and are reached through `exec` or the REPL.
 * - A hyphenated action names a PROCESS operation. An underscored command name (`list_commands`) is a session
 *   operation: it runs through `Exec` and is owned by the command registry, which never contributes an action.
 * - `Version` and `Help` answer before an `Application` exists, which is why the action vocabulary cannot be the
 *   command registry: the registry is filled by plugins that have not loaded yet.
 */
enum class CliAction : std::uint8_t
{
    Exec,          ///< `exec <command> [tokens...]`: run one registered session command.
    ListCommands,  ///< `list-commands`: every registered command with its requirements and declared availability.
    ListPlugins,   ///< `list-plugins`: every discovered plugin with its resolved state, domain and scope.
    Repl,          ///< `repl`: read command lines until `quit`, `exit` or end of input.
    Version,       ///< `version`: the product/framework/ABI line; no application is constructed.
    Help,          ///< `help [action]`: the grammar or one action's usage; no application is constructed.
    ProductAction, ///< A product-supplied `CliProductAction`: a complete standalone job, not a session command.
};

/**
 * @brief The process exit-code contract of the CLI.
 *
 * @details
 * - The numbers are a process ABI that scripts read; a `CommandStatus` value is not one. The mapping is explicit so
 *   `NotApplicable` (understood, just not here) never looks like success or like a failure.
 * - `Cancelled` is 130 because a shell reports an interrupted process that way.
 */
enum class CliExitCode : int
{
    Success       = 0,
    Failed        = 1,
    Usage         = 2,
    NotApplicable = 3,
    Cancelled     = 130,
    Terminated    = 143,
};

/**
 * @brief What one standalone product action produced for the process contract.
 *
 * @details
 * - A product action answers in process terms - an exit code and text for each stream - rather than in
 *   `CommandResult` terms: it is a complete job of the front end, not a session command with declared outputs and a
 *   target. The host adds no prefix or wrapping, so an action owns its exact text.
 */
struct VN_APPFW_API CliProductActionOutcome
{
    /// Process exit code the action produced.
    CliExitCode code = CliExitCode::Success;

    /// Text written to stdout; empty writes nothing.
    String output;

    /// Text written to stderr; empty writes nothing.
    String diagnostic;
};

/**
 * @brief One explicit product action a console front end contributes as a top-level action.
 *
 * @details
 * - An ACTION is a complete standalone job with its own input, output and configuration; the product front end
 *   declares it explicitly, and it orchestrates the product library directly. It is NOT a `Command` registered in `CommandManager`:
 *   commands are session operations, generally based on the open document, and run through `exec` or the REPL.
 * - The product owns the action's arguments and validation; the shared parser carries every token after the action
 *   name to @ref run verbatim and never consults the command registry for it.
 * - Names must not collide with the built-in process-action names, which are matched first; a product action table is
 *   fixed for the process lifetime.
 */
struct VN_APPFW_API CliProductAction
{
    /// First token selecting this action; distinct from the built-in action names.
    String name;

    /// Usage line shown after the program name, e.g. `convert <input> <output> [options]`.
    String usage;

    /// One sentence for the action list.
    String summary;

    /// Executes the action from the tokens after its name, verbatim; must be set.
    std::function<CliProductActionOutcome(std::span<const String> arguments)> run;
};

/**
 * @brief The parsed command line: one action, its tokens and the run overrides.
 *
 * @details
 * - The grammar is `app [process options] <action> [action options] [arguments]`. Process options describe the run
 *   and end at the action; every token after a built-in action is read under that action's own table, so an option at
 *   the wrong level is a usage error instead of a silent no-op.
 * - `Exec` carries its command name and every token after it verbatim into `arguments` (R9); no other layer
 *   re-tokenises them, and dispatch is the only validator of what they mean. A command is a session operation, not a
 *   top-level product action.
 * - `ProductAction` carries its name in `product_action` and every token after the name verbatim in
 *   `product_arguments`; the action owns their grammar and configuration, and no framework action option is parsed
 *   between the name and those tokens.
 * - `--format` names a COMMAND RESULT's document, so it belongs to `Exec` alone; a query prints exactly one document
 *   and `json` asks for it. Keeping the two fields apart is what stops one flag meaning two documents depending on an
 *   earlier token.
 * - The run overrides (plugin policy, persistence, paths) are applied by applyTo(), so no other layer re-reads the
 *   flags.
 */
struct VN_APPFW_API CliInvocation
{
    /// Which action this invocation runs.
    CliAction action = CliAction::Repl;

    /// Command to run; `Exec` only.
    String command;

    /// Tokens after the command name, verbatim; `Exec` only.
    CommandArguments arguments;

    /// Product action name; `ProductAction` only.
    String product_action;

    /// Tokens after the product action name, verbatim; `ProductAction` only.
    std::vector<String> product_arguments;

    /// Document format an `Exec` run asks for (`--format`, or `--json` as its alias); empty = the host's human text.
    ///
    /// A format answers the WHOLE result, so the host adds no chrome of its own and the human result channel is off.
    String format;

    /// Print the action's own one document (`Version`, `ListCommands`, `ListPlugins`); never a command result.
    bool json = false;

    /// The action `help` describes; empty asks for the grammar.
    ///
    /// It is an ACTION name and nothing else: `help` refuses a command name and points at `exec help <command>`, so
    /// the field carries the grammar's own noun instead of a second word for the same thing.
    String help_action;

    /// Log errors only; suppress progress lines.
    bool quiet = false;

    /// Log informational messages (the default is warnings and errors only).
    bool verbose = false;

    /// Log debug messages.
    bool debug = false;

    /// Refuse commands that need user input instead of waiting for it.
    bool non_interactive = false;

    /// What a quit request nobody can answer does; empty keeps the product's `AppConfig::quit_policy`.
    std::optional<QuitPolicy> quit_policy;

    /// Load no plugins in this run (AppConfig::plugins.load = false).
    bool no_plugins = false;

    /// Product plugin roots to select (AppConfig::plugins.allow); empty selects every discovered plugin.
    std::vector<String> allow_plugins;

    /// Plugin names this run must not load (PluginManager::setSkipList()).
    std::vector<String> skip_plugins;

    /// Built-in plugin directory override (AppConfig::built_in_plugin_dir).
    std::filesystem::path plugin_dir;

    /// Configuration file override (AppConfig::config_file).
    std::filesystem::path config_file;

    /// Write the configuration on exit; the only opt-in to writing.
    bool save_config = false;

    /// Neither read nor write the configuration.
    bool no_config = false;

    /**
     * @brief Applies the run overrides to a product configuration.
     *
     * @details
     * - The persistence mode is ReadOnly unless --save-config (ReadWrite) or --no-config (None) says otherwise, so a
     *   query sees the user's preferences and never rewrites them.
     * - `--plugins` replaces the allow list; `--no-plugins` selects none. Both were validated against each other by the
     *   parser, so this function does not have to report a conflict.
     * - The skip list and the plugin directory are process-wide, not AppConfig fields: the builder applies them from
     *   the same invocation before construction.
     *
     * @param config Configuration to update; the caller's value is modified.
     */
    void applyTo(AppConfig& config) const;
};

/**
 * @brief The outcome of parsing one command line.
 *
 * @details
 * - An invalid line carries the diagnostic to print on stderr; the caller prints it with the usage hint and exits 2.
 * - The invocation is only meaningful when ok is true.
 */
struct CliParseResult
{
    /// The parsed invocation; partial when ok is false.
    CliInvocation invocation;

    /// false when the line is a usage error.
    bool ok = true;

    /// Human-readable diagnostic; empty when ok is true.
    String error;
};

/**
 * @brief Parses already-split tokens, excluding the program name.
 *
 * @details
 * - This is the pure entry point; the argv overload converts and delegates, so the grammar has one implementation.
 * - Product actions are supplied explicitly by the front end: a first token matching one selects `ProductAction` and
 *   every token after its name is carried verbatim into `product_arguments`. No `CommandManager` name is consulted
 *   here, so a session command cannot become an action implicitly.
 * - Tokens are not re-tokenised: `--` ends process options, inside `exec` it also ends action options, and
 *   everything after a command name is carried into CommandArguments as-is.
 *
 * @param tokens          Command line tokens after argv[0].
 * @param product_actions Product actions this front end exposes; empty for a host with none.
 * @return The invocation, or a usage diagnostic.
 */
VN_APPFW_API CliParseResult parseCliInvocation(std::span<const String> tokens,
                                               std::span<const CliProductAction> product_actions = {});

/**
 * @brief Parses a process command line.
 *
 * @param argc            Argument count, as main() received it.
 * @param argv            Argument vector, as main() received it; argv[0] is the program name and is not parsed.
 * @param product_actions Product actions this front end exposes; empty for a host with none.
 * @return The invocation, or a usage diagnostic.
 */
VN_APPFW_API CliParseResult parseCliInvocation(int argc, char** argv,
                                               std::span<const CliProductAction> product_actions = {});

/**
 * @brief Formats the one-line version answer.
 *
 * @details
 * - `"<product> <version> (framework <version>, plugin ABI <n>)"`, with the product version and name taken from the
 *   product's AppInfo. An empty product version omits that part.
 * - The framework version and the ABI revision are the values this build was compiled with.
 *
 * @param info Product identity declared by the caller; no Application is needed.
 * @return The line to print on stdout.
 */
VN_APPFW_API String cliVersionText(const AppInfo& info);

/**
 * @brief Formats the version answer as one JSON object.
 *
 * @details
 * - Keys: `name`, `version`, `framework`, `plugin_abi`. The object is independent of the UI language: it is a
 *   framework query, not human text.
 * - It carries no `schema`: the command documents' number (`kCommandDocumentSchema`) versions the command vocabulary,
 *   and this object states four identity facts of the build instead (`name` / `framework` / `plugin_abi` are already
 *   its coordinates). A consumer reads it as one fixed record, not as a vocabulary it can meet more tokens in.
 *
 * @param info Product identity declared by the caller.
 * @return One compact JSON document.
 */
VN_APPFW_API String cliVersionJson(const AppInfo& info);

/**
 * @brief Formats the usage text: the grammar, or one action's block.
 *
 * @details
 * - Both forms are generated from the same action table the parser reads, so an action's name, usage line, accepted
 *   options and summary cannot drift from the text a user is shown.
 * - The product actions passed by the front end join the action list and answer their own `help <name>` block; the
 *   shared help states that they are standalone jobs while commands run through `exec`.
 * - The text is a process contract read by scripts as much as by people: it names every action, every process option,
 *   where `--` is legal, and every exit code.
 *
 * @param program         Program name to show in the usage line.
 * @param action          An action name for its own block; empty prints the whole grammar. A name that is not an
 *                        action prints the grammar, which is the answer a missing topic asks for.
 * @param product_actions Product actions this front end exposes; empty for a host with none.
 * @return The multi-line help text.
 */
VN_APPFW_API String cliHelpText(const String& program, const String& action = {},
                                std::span<const CliProductAction> product_actions = {});

VN_APPFW_NS_END
