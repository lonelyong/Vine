#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <vector>

#include <vine/String.hpp>

#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/HostProfile.hpp>

#include <vine/appfw/cli/CliAction.hpp>

VN_APPFW_NS_BEGIN

struct AppConfig;
struct AppInfo;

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
 * @brief The parsed command line: one action, its arguments and the run overrides.
 *
 * @details
 * - The grammar is `app <action> [options] [arguments]`. Process options describe the run and appear after the action,
 *   interleaved with the action's own options up to `--`; they are refused before the action. A token after the action
 *   is first matched against the action's declared option names (so it can be an action option's value) and otherwise
 *   its own table, so an option at the wrong level is a usage error instead of a silent no-op. Process-option long
 *   names are reserved from action parameters. With no action, `--help` alone prints the grammar.
 * - Session commands are not top-level actions: they need the open document/view of an application session and run in
 *   the `repl` host command. The command registry never contributes an action; a standalone file job is an explicitly
 *   declared `CliProductAction` instead.
 * - `ProductAction` names a declared `CliProductAction` in `product_action`; `product_arguments` holds the canonical
 *   `CommandArguments` its parameter declaration parsed (typed values, defaults filled). An option-word `--help`/`-h`
 *   before `--` sets `action_help` and the runner prints the generated action help without invoking the handler.
 *   `--result-format <name>` (after the action) selects the built-in machine document the runner prints on stdout for
 *   every status; empty keeps the human text/stream rendering. Once parsed, the selection survives a later parse
 *   refusal through `CliParseResult::invocation` and that refusal answers the same document.
 * - A query prints exactly one document and its own `--json` asks for it; a product action selects its machine document
 *   with the process-level `--result-format`. The two fields stay apart because the options name different documents
 *   and live at different levels.
 * - The run overrides (plugin policy, persistence, paths) are applied by applyTo(), so no other layer re-reads the
 *   flags.
 */
struct VN_APPFW_API CliInvocation
{
    /// Which action this invocation runs.
    CliAction action = CliAction::Repl;

    /// Product action name; `ProductAction` only.
    String product_action;

    /// Canonical typed arguments of the product action; `ProductAction` only.
    CommandArguments product_arguments;

    /// Whether the product action was asked for its generated help (`--help`/`-h` before `--`); `ProductAction` only.
    bool action_help = false;

    /// Machine result document for a standalone product action (`--result-format`); empty = the human text rendering.
    ///
    /// A machine document answers the whole result: the runner prints it on stdout for every status and starts no
    /// progress reporter, so stdout is one parseable document and the exit code carries the outcome.
    String result_format;

    /// Print the action's own one document (`Version`, `ListCommands`, `ListPlugins`).
    bool json = false;

    /// The action `help` describes; empty asks for the grammar.
    ///
    /// It is an ACTION name and nothing else: `help` refuses a command name and points at the `repl` action, so the
    /// field carries the grammar's own noun instead of a second word for the same thing.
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
 * - An invalid line carries the diagnostic; a declared-action argument error also carries its generated `usage`, while
 *   other errors get the process-usage hint from the runner. The caller prints the diagnostic and exits 2; when the
 *   line selected `--result-format <name>` anywhere before the refusal, the runner writes that one document on stdout
 *   instead.
 * - `invocation` is PARTIAL when ok is false: every field parsed before the refusal is kept (notably `result_format`),
 *   while fields not yet reached keep their defaults. Only `result_format` is meaningful to a failed parse's renderer;
 *   do not read `product_arguments` or another semantic payload field from a failed parse.
 */
struct CliParseResult
{
    /// The parsed invocation; partial when ok is false (fields before the refusal, defaults after it).
    CliInvocation invocation;

    /// false when the line is a usage error.
    bool ok = true;

    /// Human-readable diagnostic; empty when ok is true.
    String error;

    /// Generated usage for a declared action's argument error; empty for other parse errors.
    ///
    /// The runner renders this with the error through the same result channel a handler's
    /// `InvalidArguments` uses; a generic process usage error gets the process help hint instead.
    String usage;
};

/**
 * @brief Parses already-split tokens, excluding the program name.
 *
 * @details
 * - This is the pure entry point; the argv overload converts and delegates, so the grammar has one implementation.
 * - Product actions are supplied explicitly by the front end and validated first: a first token matching one selects
 *   `ProductAction`, and the tokens after its name are read through the action's declared `CommandParameterSet` grammar
 *   into canonical `product_arguments` (or action help when an option-word `--help`/`-h` appears before `--`). No
 *   `CommandManager` name is consulted here, so a session command cannot become an action implicitly.
 * - Tokens are not re-tokenised: process options may be interleaved in the action's option area until `--`; a declared
 *   product action receives its remaining tokens through its declaration, and session commands are entered in the
 *   `repl` action. With no action, no process option is accepted: only `--help` is answered, as the grammar request.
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
 * - The product actions passed by the front end join the action list and answer their own `help <name>` block; their
 *   usage, argument/option rows and output rows are generated from their declarations, and the shared help states
 *   that they are standalone jobs while session commands run in `repl`.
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
