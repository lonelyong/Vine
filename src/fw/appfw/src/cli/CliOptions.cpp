#include <vine/appfw/cli/CliOptions.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/AppInfo.hpp>
#include <vine/appfw/Plugin.hpp>

#include "../CommandGrammar.hpp"
#include "CommandJsonValue.hpp"
#include "TextConversion.hpp"

VN_APPFW_NS_BEGIN

namespace
{

// The string conversions live in CommandJsonValue (the private Qt mechanism); the tokens a command document spells
// live in the SDK header CommandDocumentVocabulary. This file owns the version document, which carries neither.
using detail::fromQByteArray;
using detail::toQString;

/**
 * @brief One option that takes a value: `--name value` or `--name=value`.
 */
struct OptionValue
{
    /// Whether the token names this option at all.
    bool matched = false;
    /// Whether the option carried a non-empty value.
    bool ok = false;
    /// The value when ok is true.
    String value;
    /// Tokens this option used: 1 for the `=` form, 2 for the separate form, 0 when unmatched.
    std::size_t consumed = 0;
};

/**
 * @brief Matches one value-taking option and reports how many tokens it used.
 *
 * @details
 * - Both spellings are accepted; the `=` form must not be empty, because an empty plugin list or path is a mistake
 *   rather than "use the default".
 * - The caller advances its own index by `consumed`, so a refusal leaves the position where it was.
 *
 * @param token Current token.
 * @param tokens All tokens.
 * @param index Index of `token` in `tokens`.
 * @param name Option spelling, including the leading dashes.
 * @return The match, the value and the number of tokens used.
 */
OptionValue takeOptionValue(const String& token, std::span<const String> tokens, std::size_t index, const String& name)
{
    OptionValue result;
    if (token == name) {
        result.matched  = true;
        result.consumed = 1;
        if (index + 1 >= tokens.size()) {
            return result;
        }
        result.value    = tokens[index + 1];
        result.consumed = 2;
        result.ok       = !result.value.empty();
        return result;
    }

    const String prefix = name + String(u8"=");
    if (token.startsWith(prefix)) {
        result.matched  = true;
        result.consumed = 1;
        result.value    = token.substr(prefix.size());
        result.ok       = !result.value.empty();
    }
    return result;
}

/**
 * @brief Splits a comma-separated plugin name list, trimming every entry.
 *
 * @param value Text after --plugins.
 * @param names Receives the names.
 * @param error Receives the diagnostic when an entry is empty.
 * @return true when every entry holds a name.
 */
bool splitPluginNames(const String& value, std::vector<String>& names, String& error)
{
    for (String part : value.split(u8',')) {
        part = part.trimmed();
        if (part.empty()) {
            error = String(u8"'--plugins' holds an empty plugin name");
            return false;
        }
        names.push_back(std::move(part));
    }
    return true;
}

/**
 * @brief Builds the usage error result.
 *
 * @param message Diagnostic to print.
 * @return A failed parse result.
 */
CliParseResult usageError(String message)
{
    CliParseResult result;
    result.ok    = false;
    result.error = std::move(message);
    return result;
}

/// How an action reads the tokens that follow its options.
enum class ActionArguments : std::uint8_t
{
    Command,    ///< One command name, then every token verbatim.
    None,       ///< No positional token.
    ActionName, ///< Zero or one action name.
};

/**
 * @brief One row of the action vocabulary: everything the parser, `help` and the refusals read.
 *
 * @details
 * - The array is indexed by `CliAction` (checked at compile time), so the row of an action is an index rather than a
 *   search and a forgotten row cannot compile.
 * - `preboot` marks the actions answered before an `Application` exists: they take no PROCESS option, because an
 *   option describes the run that this answer arrives before. `--json`, which chooses which of the action's own
 *   documents to print, is not one of those and stays legal.
 */
struct ActionSpec
{
    CliAction       action;
    const char*     name;    ///< The word that selects it.
    const char*     usage;   ///< The line `help` prints for it, after the program name.
    const char*     summary; ///< One sentence for the action table.
    bool            takes_json;
    bool            takes_format;
    bool            preboot;
    ActionArguments arguments;
};

constexpr ActionSpec kActions[] = {
    { CliAction::Exec, "exec", "exec <command> [tokens...]", "Run one registered command",
      true, true, false, ActionArguments::Command },
    { CliAction::ListCommands, "list-commands", "list-commands",
      "List every registered command and its declaration", true, false, false, ActionArguments::None },
    { CliAction::ListPlugins, "list-plugins", "list-plugins",
      "List every discovered plugin with its state and origin", true, false, false, ActionArguments::None },
    { CliAction::Repl, "repl", "repl", "Read command lines from the terminal",
      false, false, false, ActionArguments::None },
    { CliAction::Version, "version", "version", "Print the product and framework version",
      true, false, true, ActionArguments::None },
    { CliAction::Help, "help", "help [action]", "Show this help, or one action's usage",
      false, false, true, ActionArguments::ActionName },
};

constexpr std::size_t kActionCount = sizeof(kActions) / sizeof(kActions[0]);

/**
 * @brief Answers whether every enumerator has its row at its own index.
 */
constexpr bool actionsAreIndexed()
{
    for (std::size_t index = 0; index < kActionCount; ++index) {
        if (static_cast<std::size_t>(kActions[index].action) != index) {
            return false;
        }
    }
    return kActionCount == static_cast<std::size_t>(CliAction::Help) + 1;
}

static_assert(actionsAreIndexed(), "kActions holds one row per CliAction, in enumerator order");

/**
 * @brief Returns the action whose name is exactly `name`, or nullptr.
 */
const ActionSpec* findAction(const String& name)
{
    for (const ActionSpec& spec : kActions) {
        if (name == String::fromUtf8(spec.name)) {
            return &spec;
        }
    }
    return nullptr;
}

/**
 * @brief Returns the product action whose name is exactly `name`, or nullptr.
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
 * @brief Returns the row of an action; total because kActions is indexed by the enumerator.
 */
const ActionSpec& specFor(CliAction action)
{
    return kActions[static_cast<std::size_t>(action)];
}

/**
 * @brief Returns an action's name as an SDK string, for a diagnostic.
 */
String actionName(CliAction action)
{
    return String::fromUtf8(specFor(action).name);
}

/**
 * @brief Returns the action name a removed option spelling now wants, or nullptr.
 *
 * @details
 * - These spellings are refused, not bridged: the message names the action so the caller can retype the line. A
 *   silent rewrite would keep the old grammar alive and postpone the error to the release that removes it.
 *
 * @param token Option-like token the process level did not recognise.
 * @return The action's name, or nullptr when the token is simply unknown.
 */
const char* replacementForRemovedSpelling(const String& token)
{
    if (token == u8"-h" || token == u8"--help") {
        return "help";
    }
    if (token == u8"-v" || token == u8"--version") {
        return "version";
    }
    if (token == u8"--list-commands") {
        return "list-commands";
    }
    if (token == u8"--list-plugins") {
        return "list-plugins";
    }
    return nullptr;
}


/// One process-level option row: the parser, conflict checks and help all read this table.
enum class ProcessOptionId : std::uint8_t
{
    Quiet,
    Verbose,
    Debug,
    NoPlugins,
    Plugins,
    SkipPlugin,
    PluginDir,
    ConfigFile,
    NoConfig,
    SaveConfig,
    NonInteractive,
    OnQuit,
};

struct ProcessOptionSpec
{
    ProcessOptionId id;
    const char*     name;
    bool            takes_value;
    bool            repeatable;
    const char*     value_label;
    const char*     description;
};

constexpr ProcessOptionSpec kProcessOptions[] = {
    { ProcessOptionId::Quiet, "--quiet", false, true, nullptr, "Log errors only" },
    { ProcessOptionId::Verbose, "--verbose", false, true, nullptr,
      "Log informational messages (the default is warnings and errors only)" },
    { ProcessOptionId::Debug, "--debug", false, true, nullptr, "Log debug messages" },
    { ProcessOptionId::NoPlugins, "--no-plugins", false, true, nullptr, "Load no plugins in this run" },
    { ProcessOptionId::Plugins, "--plugins", true, false, "<names>",
      "Load only these plugin roots (comma separated; dependencies are pulled in)" },
    { ProcessOptionId::SkipPlugin, "--skip-plugin", true, true, "<name>", "Skip one plugin in this run (repeatable)" },
    { ProcessOptionId::PluginDir, "--plugin-dir", true, false, "<dir>", "Built-in plugin directory (overrides the default)" },
    { ProcessOptionId::ConfigFile, "--config", true, false, "<file>", "Configuration file to read" },
    { ProcessOptionId::NoConfig, "--no-config", false, true, nullptr, "Neither read nor write the configuration" },
    { ProcessOptionId::SaveConfig, "--save-config", false, true, nullptr,
      "Write the configuration on exit (a command run only)" },
    { ProcessOptionId::NonInteractive, "--non-interactive", false, true, nullptr,
      "Refuse commands that need user input" },
    { ProcessOptionId::OnQuit, "--on-quit", true, false, "<when>",
      "What a quit request does while work runs: cancel (130/143) or wait" },
};

constexpr std::size_t kProcessOptionCount = sizeof(kProcessOptions) / sizeof(kProcessOptions[0]);

/**
 * @brief Finds the process option a token names, in either `--name` or `--name=value` spelling.
 *
 * @param token         Token to classify.
 * @param attached      Receives the text after `=` for the attached spelling.
 * @param has_attached  Receives whether the token used the attached spelling.
 * @return The matching row, or nullptr when the token names no process option.
 */
const ProcessOptionSpec* findProcessOption(const String& token, String& attached, bool& has_attached)
{
    attached     = {};
    has_attached = false;
    for (const ProcessOptionSpec& spec : kProcessOptions) {
        const String name = String::fromUtf8(spec.name);
        if (token == name) {
            return &spec;
        }
        if (spec.takes_value) {
            const String prefix = name + String(u8"=");
            if (token.startsWith(prefix)) {
                attached     = token.substr(prefix.size());
                has_attached = true;
                return &spec;
            }
        }
    }
    return nullptr;
}

/**
 * @brief Reports whether a token belongs to the process-level option vocabulary.
 */
bool isProcessOptionToken(const String& token)
{
    String attached;
    bool   has_attached = false;
    return findProcessOption(token, attached, has_attached) != nullptr;
}

/**
 * @brief Reports whether one declared set's option words request `--help`/`-h`.
 */
bool readingRequestsHelp(const CommandParameterSet& set, std::span<const String> tokens)
{
    const CommandArgumentReading reading(set, tokens);
    for (const CommandArgumentWord& word : reading.words()) {
        if (word.kind != CommandArgumentWordKind::Option) {
            continue;
        }
        const String& token = tokens[word.token];
        if (token == u8"--help" || token == u8"-h") {
            return true;
        }
    }
    return false;
}

/**
 * @brief Reports whether an action argument list asks for generated action help.
 *
 * @details
 * - An option-word `--help`/`-h` before the `--` terminator requests help; a token consumed as an option value or a
 *   positional after `--` is data. The reading classifies words with the same declared grammar the validator uses.
 */
bool actionArgumentsRequestHelp(const CliProductAction& action, std::span<const String> tokens)
{
    if (action.parameters.empty()) {
        bool options_open = true;
        for (const String& token : tokens) {
            if (options_open && token == u8"--") {
                options_open = false;
                continue;
            }
            if (options_open && (token == u8"--help" || token == u8"-h")) {
                return true;
            }
        }
        return false;
    }
    if (const std::optional<CommandSetSelection> selection = selectParameterSet(action.parameters, tokens)) {
        return readingRequestsHelp(action.parameters[selection->index], tokens.subspan(selection->consumed));
    }
    for (const CommandParameterSet& set : action.parameters) {
        if (readingRequestsHelp(set, tokens)) {
            return true;
        }
    }
    return false;
}

/**
 * @brief Returns the usage line a product action shows in the action list, generated from its declaration.
 */
String productActionUsageLine(const CliProductAction& action)
{
    const String usage = commandUsageText(action.name, action.parameters);
    std::size_t  end   = usage.find(u8'\n');
    String       line  = end == String::npos ? usage : usage.substr(0, end);
    if (line.startsWith(u8"usage: ")) {
        line = line.substr(7);
    }
    return line;
}

/**
 * @brief Builds one product action's help block from its declaration, with the program name in the usage lines.
 */
String productActionHelpText(const String& program, const CliProductAction& action)
{
    const String description = action.description.empty() ? action.summary : action.description;
    const String generated   = commandHelpText(action.name, description, action.parameters, action.outputs);
    const std::size_t blank  = generated.find(u8"\n\n");
    const String usage_block = blank == String::npos ? generated : generated.substr(0, blank);
    const String rest        = blank == String::npos ? String{} : generated.substr(blank);

    String              usage;
    std::size_t         begin = 0;
    bool                first = true;
    while (true) {
        std::size_t end = usage_block.find(u8'\n', begin);
        if (end == String::npos) {
            end = usage_block.size();
        }
        String line = usage_block.substr(begin, end - begin);
        if (first) {
            if (line.startsWith(u8"usage: ")) {
                usage += String(u8"Usage: ") + program + u8" " + line.substr(7);
            }
            else {
                usage += line;
            }
            first = false;
        }
        else {
            const std::size_t name_at = line.find(action.name);
            if (name_at == String::npos) {
                usage += line;
            }
            else {
                usage += line.substr(0, name_at) + program + u8" " + line.substr(name_at);
            }
        }
        if (end == usage_block.size()) {
            break;
        }
        usage += u8"\n";
        begin = end + 1;
    }

    String text = usage + rest;
    text += u8"\n\nThis is a standalone product action: it owns its declared arguments and output contract and runs "
            u8"before the application host.\n";
    return text;
}

} // namespace

/**
 * @brief Checks the declared product action table at the process boundary.
 *
 * @param actions Product action table supplied by the front end.
 * @return What is wrong, or an empty string when every row is a valid action declaration.
 */
String cliActionTableProblem(std::span<const CliProductAction> actions)
{
    for (std::size_t index = 0; index < actions.size(); ++index) {
        const CliProductAction& action = actions[index];
        if (!detail::isDeclarationName(action.name)) {
            return String(u8"product action name '") + action.name + u8"' is not a single token";
        }
        for (const ActionSpec& builtin : kActions) {
            if (detail::equalsIgnoreCase(action.name, String::fromUtf8(builtin.name))) {
                return String(u8"product action '") + action.name + u8"' uses the built-in action name '"
                       + String::fromUtf8(builtin.name) + u8"'";
            }
        }
        for (std::size_t previous = 0; previous < index; ++previous) {
            if (detail::equalsIgnoreCase(action.name, actions[previous].name)) {
                return String(u8"product action '") + action.name + u8"' is declared twice";
            }
        }
        if (action.summary.empty()) {
            return String(u8"product action '") + action.name + u8"' needs a summary";
        }
        if (!action.run) {
            return String(u8"product action '") + action.name + u8"' needs a run function";
        }
        if (const String problem = declarationProblem(action.parameters); !problem.empty()) {
            return String(u8"product action '") + action.name + u8"': " + problem;
        }
        if (const String problem = detail::outputDeclarationProblem(action.outputs); !problem.empty()) {
            return String(u8"product action '") + action.name + u8"': " + problem;
        }
    }
    return {};
}

CliParseResult parseCliInvocation(std::span<const String> tokens, std::span<const CliProductAction> product_actions)
{
    if (const String problem = cliActionTableProblem(product_actions); !problem.empty()) {
        return usageError(problem);
    }

    CliInvocation invocation;

    String      error;
    std::size_t index               = 0;
    bool        process_option_seen = false;
    bool        format_alias_seen   = false; // `--json` was typed on `exec`, where it spells `--format json`.
    std::array<bool, kProcessOptionCount> option_seen{};

    // 1. Process options describe the run. They end at `--`, at the action token, or at the first token that is not an
    //    option. An option this level does not know is a mistake, not an action: the action never starts with '-'.
    while (index < tokens.size()) {
        const String& token = tokens[index];

        if (token == u8"--") {
            ++index;
            break;
        }
        if (token.empty() || token == u8"-" || !token.startsWith(u8"-")) {
            break;
        }

        // Reaching the checks below means the token is an option of this level: every branch below consumes it, and the
        // two refusals return. So this flag is "a process option was given", read only once the line parsed.
        process_option_seen = true;

        String                  attached;
        bool                    has_attached = false;
        const ProcessOptionSpec* option       = findProcessOption(token, attached, has_attached);
        if (option == nullptr) {
            // A spelling this grammar replaced is named with its replacement; anything else is simply not a process
            // option.
            if (const char* replacement = replacementForRemovedSpelling(token); replacement != nullptr) {
                return usageError(String(u8"unknown option '") + token + u8"'; the action is '"
                                  + String::fromUtf8(replacement) + u8"'");
            }
            return usageError(String(u8"unknown option '") + token + u8"'; process options come before the action");
        }

        const std::size_t slot = static_cast<std::size_t>(option->id);
        if (!option->repeatable && option_seen[slot]) {
            return usageError(String(u8"'") + String::fromUtf8(option->name) + u8"' was given twice");
        }
        option_seen[slot] = true;

        OptionValue value;
        if (option->takes_value) {
            if (has_attached) {
                value.matched  = true;
                value.consumed = 1;
                value.value    = std::move(attached);
                value.ok       = !value.value.empty();
            }
            else {
                value = takeOptionValue(token, tokens, index, String::fromUtf8(option->name));
            }
            if (!value.ok) {
                return usageError(String(u8"'") + String::fromUtf8(option->name) + u8"' needs a value");
            }
        }

        switch (option->id) {
        case ProcessOptionId::Quiet: invocation.quiet = true; break;
        case ProcessOptionId::Verbose: invocation.verbose = true; break;
        case ProcessOptionId::Debug: invocation.debug = true; break;
        case ProcessOptionId::NoPlugins: invocation.no_plugins = true; break;
        case ProcessOptionId::NoConfig: invocation.no_config = true; break;
        case ProcessOptionId::SaveConfig: invocation.save_config = true; break;
        case ProcessOptionId::NonInteractive: invocation.non_interactive = true; break;
        case ProcessOptionId::Plugins:
            if (!splitPluginNames(value.value, invocation.allow_plugins, error)) {
                return usageError(std::move(error));
            }
            break;
        case ProcessOptionId::SkipPlugin: invocation.skip_plugins.push_back(value.value); break;
        case ProcessOptionId::PluginDir:
            invocation.plugin_dir = std::filesystem::path(value.value.as_std_u8str());
            break;
        case ProcessOptionId::ConfigFile:
            invocation.config_file = std::filesystem::path(value.value.as_std_u8str());
            break;
        case ProcessOptionId::OnQuit:
            if (value.value == u8"cancel") {
                invocation.quit_policy = QuitPolicy::CancelWork;
            }
            else if (value.value == u8"wait") {
                invocation.quit_policy = QuitPolicy::WaitForWork;
            }
            else {
                return usageError(String(u8"--on-quit takes 'cancel' or 'wait'"));
            }
            break;
        }

        index += option->takes_value ? value.consumed : 1;
    }

    // 2. The action is the next token: one of the built-in process actions or one of the product actions the front
    //    end declared explicitly. A command name is NOT an action - session commands run through `exec` or the REPL.
    CliAction action         = CliAction::Repl;
    bool      product_action = false;
    if (index < tokens.size()) {
        const String& name = tokens[index];
        if (const ActionSpec* found = findAction(name); found != nullptr) {
            action = found->action;
            ++index;
        }
        else if (findProductAction(name, product_actions) != nullptr) {
            action                    = CliAction::ProductAction;
            product_action            = true;
            invocation.product_action = name;
            ++index;
        }
        else {
            return usageError(String(u8"unknown action '") + name + u8"'; to run a command, use 'exec " + name + u8"'");
        }
    }
    invocation.action = action;

    // A product action is a complete standalone job: it answers before the process host exists, so a process option has
    // nothing to configure and is refused rather than silently ignored. Its declared grammar reads its own tokens.
    if (product_action) {
        if (process_option_seen) {
            return usageError(invocation.product_action + u8" takes no process option; it is a standalone action");
        }
        const CliProductAction* declared = findProductAction(invocation.product_action, product_actions);
        const std::span<const String> arguments = tokens.subspan(index);
        if (actionArgumentsRequestHelp(*declared, arguments)) {
            invocation.action_help = true;
            CliParseResult result;
            result.invocation = std::move(invocation);
            return result;
        }
        if (declared->parameters.empty()) {
            if (!arguments.empty()) {
                return usageError(declared->name + u8" takes no arguments (got '" + arguments.front() + u8"')");
            }
        }
        else {
            std::vector<String> argument_tokens(arguments.begin(), arguments.end());
            const detail::DeclarationValidation validation =
              detail::validateInvocation(declared->name, declared->parameters, CommandArguments(std::move(argument_tokens)));
            if (!validation.ok) {
                CliParseResult failed = usageError(validation.problem);
                failed.usage = commandUsageText(declared->name, declared->parameters);
                return failed;
            }
            invocation.product_arguments = validation.canonical;
        }
        CliParseResult result;
        result.invocation = std::move(invocation);
        return result;
    }

    const ActionSpec& spec = specFor(action);

    // A pre-boot action answers before the process exists, so no process option could have been acted on: refusing it
    // is the honest answer, and it is a usage error rather than a silent no-op.
    if (spec.preboot && process_option_seen) {
        return usageError(actionName(action) + u8" takes no process option; it answers before the process exists");
    }

    // 3. Action options belong to the action's own table; the same token is a mistake at the other level.
    while (index < tokens.size()) {
        const String& token = tokens[index];

        if (token == u8"--") {
            ++index;
            break;
        }
        if (token.empty() || token == u8"-" || !token.startsWith(u8"-")) {
            break;
        }

        if (token == u8"--json") {
            if (spec.takes_json && spec.takes_format) {
                // `exec`: the documented alias of the one result format the manager registers by name.
                invocation.format = String(u8"json");
                format_alias_seen = true;
                ++index;
                continue;
            }
            if (spec.takes_json) {
                invocation.json = true;
                ++index;
                continue;
            }
            return usageError(String(u8"'--json' is not an option of '") + actionName(action) + u8"'");
        }
        if (spec.takes_format) {
            if (const OptionValue value = takeOptionValue(token, tokens, index, u8"--format"); value.matched) {
                if (!value.ok) {
                    return usageError(String(u8"'--format' needs a format name"));
                }
                invocation.format = value.value;
                index += value.consumed;
                continue;
            }
        }
        // A query prints exactly one document, so a format name there is not a typo but the wrong vocabulary: say
        // which one it is instead of only rejecting the token.
        if (spec.takes_json) {
            if (const OptionValue value = takeOptionValue(token, tokens, index, u8"--format"); value.matched) {
                return usageError(String(u8"'--format' names a command result; a query prints '--json'"));
            }
        }
        if (spec.preboot) {
            if (isProcessOptionToken(token)) {
                return usageError(actionName(action) + u8" takes no process option; it answers before the process exists");
            }
            return usageError(String(u8"'") + token + u8"' is not an option of '" + actionName(action) + u8"'");
        }
        return usageError(String(u8"'") + token + u8"' is not an option of '" + actionName(action) + u8"'");
    }

    // 4. The action's arguments, per its own rule.
    switch (spec.arguments) {
    case ActionArguments::Command: {
        if (index >= tokens.size()) {
            return usageError(String(u8"exec needs a command name"));
        }
        invocation.command = tokens[index];
        ++index;
        std::vector<String> arguments;
        arguments.reserve(tokens.size() - index);
        for (; index < tokens.size(); ++index) {
            arguments.push_back(tokens[index]);
        }
        invocation.arguments = CommandArguments(std::move(arguments));
        break;
    }
    case ActionArguments::ActionName: {
        if (index < tokens.size()) {
            const String& action_name = tokens[index];
            if (findAction(action_name) == nullptr && findProductAction(action_name, product_actions) == nullptr) {
                return usageError(String(u8"'") + action_name
                                  + u8"' is not an action; for a command's help, use 'exec help " + action_name + u8"'");
            }
            invocation.help_action = action_name;
            ++index;
        }
        break;
    }
    case ActionArguments::None: break;
    }

    if (index < tokens.size()) {
        return usageError(actionName(action) + u8" takes no arguments (got '" + tokens[index] + u8"')");
    }

    // 5. The combinations no single option row can express.
    if (static_cast<int>(invocation.quiet) + static_cast<int>(invocation.verbose) + static_cast<int>(invocation.debug) > 1) {
        return usageError(String(u8"'--quiet', '--verbose' and '--debug' cannot be combined"));
    }
    if (invocation.no_plugins && (!invocation.allow_plugins.empty() || !invocation.plugin_dir.empty())) {
        return usageError(String(u8"'--no-plugins' cannot be combined with '--plugins' or '--plugin-dir'"));
    }
    if (invocation.no_config && (invocation.save_config || !invocation.config_file.empty())) {
        return usageError(String(u8"'--no-config' cannot be combined with '--save-config' or '--config'"));
    }
    if (invocation.save_config && (action == CliAction::ListCommands || action == CliAction::ListPlugins)) {
        return usageError(String(u8"a list query never writes the configuration; drop '--save-config'"));
    }
    if (format_alias_seen && invocation.format != String(u8"json")) {
        return usageError(String(u8"'--json' and '--format ") + invocation.format + u8"' ask for two different documents");
    }

    CliParseResult result;
    result.invocation = std::move(invocation);
    return result;
}

CliParseResult parseCliInvocation(int argc, char** argv, std::span<const CliProductAction> product_actions)
{
    std::vector<String> tokens;
    if (argc > 1 && argv != nullptr) {
        tokens.reserve(static_cast<std::size_t>(argc - 1));
        for (int i = 1; i < argc; ++i) {
            tokens.push_back(String::fromUtf8(argv[i] != nullptr ? argv[i] : ""));
        }
    }
    return parseCliInvocation(std::span<const String>(tokens), product_actions);
}

void CliInvocation::applyTo(AppConfig& config) const
{
    // The CLI's default is ReadOnly: a query sees the user's preferences and never rewrites the GUI's file. The two
    // explicit switches are the only way to change that, and the parser rejected combining them.
    if (no_config) {
        config.config_persistence = ConfigPersistence::None;
    }
    else if (save_config) {
        config.config_persistence = ConfigPersistence::ReadWrite;
    }
    else {
        config.config_persistence = ConfigPersistence::ReadOnly;
    }

    if (!config_file.empty()) {
        config.config_file = config_file;
    }
    if (!plugin_dir.empty()) {
        config.built_in_plugin_dir = plugin_dir;
    }

    if (no_plugins) {
        config.plugins.load = false;
    }
    else if (!allow_plugins.empty()) {
        config.plugins.load  = true;
        config.plugins.allow = allow_plugins;
    }

    if (quit_policy.has_value()) {
        config.quit_policy = *quit_policy;
    }
}

String cliVersionText(const AppInfo& info)
{
    // The product name is the host's to declare; the framework names no product, so an unnamed host starts the line at
    // the version rather than borrowing a name that is not its own (G1 / G13).
    String text = info.name;
    if (!info.version.empty()) {
        if (!text.empty()) {
            text += String(u8" ");
        }
        text += info.version;
    }
    text += String(u8" (framework ");
    text += String::fromUtf8(VN_APPFW_VERSION);
    text += String(u8", plugin ABI ");
    text += String::fromUtf8(std::to_string(VN_APPFW_PLUGIN_ABI_VERSION));
    text += String(u8")");
    return text;
}

String cliVersionJson(const AppInfo& info)
{
    QJsonObject object;
    object.insert(QStringLiteral("name"), toQString(info.name));
    object.insert(QStringLiteral("version"), toQString(info.version));
    object.insert(QStringLiteral("framework"), QString::fromUtf8(VN_APPFW_VERSION));
    object.insert(QStringLiteral("plugin_abi"), static_cast<int>(VN_APPFW_PLUGIN_ABI_VERSION));
    return fromQByteArray(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

String cliHelpText(const String& program, const String& action, std::span<const CliProductAction> product_actions)
{
    const std::string name = program.as_std_str();
    std::string       text;

    if (const ActionSpec* spec = action.empty() ? nullptr : findAction(action); spec != nullptr) {
        text += "Usage: " + name + " ";
        text += spec->usage;
        text += "\n\n";
        text += spec->summary;
        text += "\n\nOptions:\n";
        if (spec->takes_format) {
            text += "      --format <name>  Print the command result as the document that format defines\n";
            text += "      --json           The same as '--format json'\n";
            text += "      --               Let the command name itself start with '-'\n";
        }
        else if (spec->takes_json) {
            text += "      --json           Print this action's one document\n";
        }
        else {
            text += "      (none)\n";
        }
        text += "\n";
        if (spec->preboot) {
            text += "This action answers before the process exists: it takes no process option and loads no plugin.\n";
        }
        else {
            text += "Process options come before the action; run '" + name + " help' for the grammar.\n";
        }
        return String::fromUtf8(text);
    }
    if (const CliProductAction* product = action.empty() ? nullptr : findProductAction(action, product_actions);
        product != nullptr) {
        return productActionHelpText(program, *product);
    }

    text += "Usage: " + name + " [process options] <action> [action options] [arguments]\n\n";
    text += "Actions:\n";
    std::vector<std::string> product_usage;
    product_usage.reserve(product_actions.size());
    for (const CliProductAction& row : product_actions) {
        product_usage.push_back(productActionUsageLine(row).as_std_str());
    }
    std::size_t width = 0;
    for (const ActionSpec& row : kActions) {
        const std::size_t length = std::strlen(row.usage);
        if (length > width) {
            width = length;
        }
    }
    for (const std::string& usage : product_usage) {
        const std::size_t length = usage.size();
        if (length > width) {
            width = length;
        }
    }
    for (const ActionSpec& row : kActions) {
        text += "  ";
        text += row.usage;
        text += std::string(width - std::strlen(row.usage) + 3, ' ');
        text += row.summary;
        text += "\n";
    }
    for (std::size_t row_index = 0; row_index < product_actions.size(); ++row_index) {
        const CliProductAction& row = product_actions[row_index];
        const std::string&      usage = product_usage[row_index];
        text += "  ";
        text += usage;
        text += std::string(width - usage.size() + 3, ' ');
        text += row.summary.as_std_str();
        text += "\n";
    }

    text += "\nProcess options (before the action):\n";
    std::size_t option_width = 0;
    for (const ProcessOptionSpec& option : kProcessOptions) {
        std::size_t length = std::strlen(option.name);
        if (option.takes_value) {
            length += 1 + std::strlen(option.value_label);
        }
        if (length > option_width) {
            option_width = length;
        }
    }
    for (const ProcessOptionSpec& option : kProcessOptions) {
        std::string spelling = "      ";
        spelling += option.name;
        if (option.takes_value) {
            spelling += " ";
            spelling += option.value_label;
        }
        text += spelling;
        text += std::string(option_width - (spelling.size() - 6) + 1, ' ');
        text += option.description;
        text += "\n";
    }
    text += "\n'exec' takes --format <name> ('--json' is '--format json'); every token after the command\n";
    text += "is the command's own. A command is a session operation, usually based on the open document.\n";
    text += "A product action listed above is a standalone job with its own arguments and configuration.\n";
    text += "A query takes '--json' only. '--' right after exec lets a command name itself start with '-'.\n";
    text += "\nWithout an action, an interactive shell starts when stdin is a terminal.\n";
    text += "\nExit codes: 0 success, 1 failed, 2 usage error, 3 not applicable, 130 cancelled, 143 terminated.\n";
    text += "\nRun '" + name + " help <action>' for an action's options.\n";
    return String::fromUtf8(text);
}

VN_APPFW_NS_END
