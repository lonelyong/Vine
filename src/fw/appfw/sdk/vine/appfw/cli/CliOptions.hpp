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

VN_APPFW_NS_BEGIN

struct AppConfig;
struct AppInfo;

/**
 * @brief What one command line asks the process to do.
 *
 * @details
 * - One value answers "which door": run a command once, enter the REPL, print a query, or return before an application
 *   exists. The doors are exclusive by construction, so a caller never has to combine flags into a fourth meaning.
 */
enum class CliIntent : std::uint8_t
{
    RunCommand,   ///< Execute the named command with the remaining tokens.
    Repl,         ///< Read command lines from the terminal until `quit`, `exit` or end of input.
    Help,         ///< Print the usage text; no application is constructed.
    Version,      ///< Print the product/framework/ABI line; no application is constructed.
    ListCommands, ///< Boot, then list every registered command with its requirements and declared availability.
    ListPlugins,  ///< Boot, then list every discovered plugin with its resolved state.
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
 * @brief The parsed command line: one intent, the command tokens, and the run overrides.
 *
 * @details
 * - Global options stop at the first non-option token or at `--`; the first non-option token is the command and every
 *   token after it is the command's argument, verbatim (R9). The REPL line is the only text that is tokenised.
 * - The query flags (`--list-*`, `--version`, `--help`) are exclusive; combining one with a command or with another
 *   query is a usage error.
 * - The run overrides (plugin policy, persistence, paths) are applied by applyTo(), so no other layer re-reads the
 *   flags.
 */
struct VN_APPFW_API CliInvocation
{
    /// Which door this invocation uses.
    CliIntent intent = CliIntent::Repl;

    /// Command to run; used when intent == RunCommand.
    String command;

    /// Tokens after the command name, verbatim; empty when none.
    CommandArguments arguments;

    /// Document format this run asks for (`--format`); empty means the host's own human rendering.
    ///
    /// `--json` is the same request spelled as the alias for `--format json`. A format answers the WHOLE result, so
    /// the host adds no chrome of its own and the human result channel is off for the run.
    String format;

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

    /**
     * @brief Answers whether the run asked for the JSON document.
     *
     * @details
     * - The query doors (`--list-commands`, `--list-plugins`, `--version`) have one machine document each, and `--json`
     *   selects it; `format` is what a command RESULT asks for, and `json` is its only name for those doors.
     *
     * @return true when `format` names `json`.
     */
    [[nodiscard]] bool wantsJson() const
    {
        return format == String(u8"json");
    }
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
 * - Tokens are not re-tokenised: `--` only ends the global options, and everything after the command name is carried
 *   into CommandArguments as-is.
 *
 * @param tokens Command line tokens after argv[0].
 * @return The invocation, or a usage diagnostic.
 */
VN_APPFW_API CliParseResult parseCliInvocation(std::span<const String> tokens);

/**
 * @brief Parses a process command line.
 *
 * @param argc Argument count, as main() received it.
 * @param argv Argument vector, as main() received it; argv[0] is the program name and is not parsed.
 * @return The invocation, or a usage diagnostic.
 */
VN_APPFW_API CliParseResult parseCliInvocation(int argc, char** argv);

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
 *
 * @param info Product identity declared by the caller.
 * @return One compact JSON document.
 */
VN_APPFW_API String cliVersionJson(const AppInfo& info);

/**
 * @brief Formats the global usage text.
 *
 * @param program Program name to show in the usage line and the hint.
 * @return The multi-line help text.
 */
VN_APPFW_API String cliHelpText(const String& program);

VN_APPFW_NS_END
