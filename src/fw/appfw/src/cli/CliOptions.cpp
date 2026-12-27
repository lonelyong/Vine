#include <vine/appfw/cli/CliOptions.hpp>

#include <algorithm>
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
#include "CliActionTable.hpp"
#include "CliProcessOptions.hpp"
#include "CliResult.hpp"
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
    ResultFormat,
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

/**
 * @brief Which runs a process option applies to.
 *
 * @details
 * - `AnyAction` describes the process itself (logging verbosity): it applies to a host action and to a pre-host
 *   standalone product action alike, because both execute inside this process and install the console logger.
 * - `ProductAction` configures a standalone product action's machine result document; a host action already selects
 *   its answer through its own `--json`, so accepting the option there would create a second spelling
 *   for one choice.
 * - `HostAction` configures the application host (plugin policy, configuration persistence/path, interaction and quit
 *   policy). A product action answers before that host exists, so accepting the option would silently ignore it; the
 *   parser refuses it and names the host as its subject.
 */
enum class ProcessOptionScope : std::uint8_t
{
    AnyAction,
    ProductAction,
    HostAction,
};

struct ProcessOptionSpec
{
    ProcessOptionId     id;
    const char*         name;
    bool                takes_value;
    bool                repeatable;
    ProcessOptionScope  scope;
    const char*         value_label;
    const char*         description;
};

constexpr ProcessOptionSpec kProcessOptions[] = {
    { ProcessOptionId::Quiet, "--quiet", false, true, ProcessOptionScope::AnyAction, nullptr, "Log errors only" },
    { ProcessOptionId::Verbose, "--verbose", false, true, ProcessOptionScope::AnyAction, nullptr,
      "Log informational messages (the default is warnings and errors only)" },
    { ProcessOptionId::Debug, "--debug", false, true, ProcessOptionScope::AnyAction, nullptr, "Log debug messages" },
    { ProcessOptionId::ResultFormat, "--result-format", true, false, ProcessOptionScope::ProductAction, "<name>",
      "Print a standalone action's result as the named document (json)" },
    { ProcessOptionId::NoPlugins, "--no-plugins", false, true, ProcessOptionScope::HostAction, nullptr,
      "Load no plugins in this run" },
    { ProcessOptionId::Plugins, "--plugins", true, false, ProcessOptionScope::HostAction, "<names>",
      "Load only these plugin roots (comma separated; dependencies are pulled in)" },
    { ProcessOptionId::SkipPlugin, "--skip-plugin", true, true, ProcessOptionScope::HostAction, "<name>",
      "Skip one plugin in this run (repeatable)" },
    { ProcessOptionId::PluginDir, "--plugin-dir", true, false, ProcessOptionScope::HostAction, "<dir>",
      "Built-in plugin directory (overrides the default)" },
    { ProcessOptionId::ConfigFile, "--config", true, false, ProcessOptionScope::HostAction, "<file>",
      "Configuration file to read" },
    { ProcessOptionId::NoConfig, "--no-config", false, true, ProcessOptionScope::HostAction, nullptr,
      "Neither read nor write the configuration" },
    { ProcessOptionId::SaveConfig, "--save-config", false, true, ProcessOptionScope::HostAction, nullptr,
      "Write the configuration on exit (a command run only)" },
    { ProcessOptionId::NonInteractive, "--non-interactive", false, true, ProcessOptionScope::HostAction, nullptr,
      "Refuse commands that need user input" },
    { ProcessOptionId::OnQuit, "--on-quit", true, false, ProcessOptionScope::HostAction, "<when>",
      "What a quit request does while work runs: cancel (130/143) or wait" },
};

constexpr std::size_t kProcessOptionCount = sizeof(kProcessOptions) / sizeof(kProcessOptions[0]);

/**
 * @brief Finds the process option a token names, in either `--name` or `--name=value` spelling.
 *
 * @param token Token to classify.
 * @return The matching row, or nullptr when the token names no process option.
 */
const ProcessOptionSpec* findProcessOption(const String& token)
{
    for (const ProcessOptionSpec& spec : kProcessOptions) {
        const String name = String::fromUtf8(spec.name);
        if (token == name) {
            return &spec;
        }
        if (spec.takes_value && token.startsWith(name + String(u8"="))) {
            return &spec;
        }
    }
    return nullptr;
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
        // Read the tokens against ONE empty set through the same word grammar as a declared parameter set; a manual
        // token scan would disagree with it about an unknown option borrowing the following token as its value.
        const CommandParameterSet empty;
        return readingRequestsHelp(empty, tokens);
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
 * @brief Returns the usage lines a product action shows in the action list, generated from its declaration.
 *
 * @details
 * - One line per declared parameter set; the first line drops the `usage: ` lead-in the generated grammar carries, and
 *   continuation lines drop their alignment indent so the caller can place every spelling at the same action column.
 * - A multi-set action must show all its spellings here: the action list is the only place a reader learns them before
 *   asking for `help <action>`.
 *
 * @param action Product action declaration.
 * @return The usage lines, in declaration order; never empty.
 */
std::vector<std::string> productActionUsageLines(const CliProductAction& action)
{
    const String     usage = commandUsageText(action.name, action.parameters);
    std::vector<std::string> lines;
    std::size_t      begin = 0;
    while (true) {
        std::size_t end = usage.find(u8'\n', begin);
        if (end == String::npos) {
            end = usage.size();
        }
        String line = usage.substr(begin, end - begin);
        if (lines.empty() && line.startsWith(u8"usage: ")) {
            line = line.substr(7);
        }
        lines.push_back(line.trimmed().as_std_str());
        if (end == usage.size()) {
            break;
        }
        begin = end + 1;
    }
    return lines;
}

/**
 * @brief Builds one product action's help block from its declaration, with the program name in the usage lines.
 */
String productActionHelpText(const String& program, const CliProductAction& action)
{
    const String description = action.description.empty() ? action.summary : action.description;
    // The shared help generator already renders multi-set usage lines and indents continuation lines under the command
    // name; passing `program action` as the command name puts the program in every usage line without a string rewrite.
    String text = commandHelpText(program + u8" " + action.name, description, action.parameters, action.outputs);
    if (text.startsWith(u8"usage: ")) {
        text = String(u8"Usage: ") + text.substr(7);
    }
    text += u8"\n\nThis is a standalone product action: it owns its declared arguments and output contract and runs "
            u8"before the application host.\n";
    text += String(u8"Log options (--quiet/--verbose/--debug) and '--result-format <name>' may appear after '")
            + action.name + u8"' (until '--'); host process options are refused.\n";
    return text;
}

/**
 * @brief Returns the combination rule no single option row can express, or empty when the parsed options fit.
 *
 * @details
 * - The rule is shared by host and product actions, so a product action cannot bypass `--quiet`/`--verbose`/`--debug`
 *   exclusivity or the host conflict checks just because it returns before the host is constructed.
 *
 * @param invocation Parsed options and action.
 * @return The refusal sentence, or empty when the options are compatible.
 */
String processOptionCombinationProblem(const CliInvocation& invocation)
{
    if (static_cast<int>(invocation.quiet) + static_cast<int>(invocation.verbose)
          + static_cast<int>(invocation.debug)
        > 1) {
        return String(u8"'--quiet', '--verbose' and '--debug' cannot be combined");
    }
    if (invocation.no_plugins && (!invocation.allow_plugins.empty() || !invocation.plugin_dir.empty())) {
        return String(u8"'--no-plugins' cannot be combined with '--plugins' or '--plugin-dir'");
    }
    if (invocation.no_config && (invocation.save_config || !invocation.config_file.empty())) {
        return String(u8"'--no-config' cannot be combined with '--save-config' or '--config'");
    }
    if (invocation.save_config
        && (invocation.action == CliAction::ListCommands || invocation.action == CliAction::ListPlugins)) {
        return String(u8"a list query never writes the configuration; drop '--save-config'");
    }
    return {};
}

} // namespace

namespace detail
{

bool isProcessOptionName(const String& name)
{
    for (const ProcessOptionSpec& spec : kProcessOptions) {
        const String option_name = String::fromUtf8(spec.name);
        if (option_name.size() > 2 && name == option_name.substr(2)) {
            return true;
        }
    }
    return false;
}

} // namespace detail

CliParseResult parseCliInvocation(std::span<const String> tokens, std::span<const CliProductAction> product_actions)
{
    if (const String problem = cliActionTableProblem(product_actions); !problem.empty()) {
        CliParseResult result;
        result.ok    = false;
        result.error = problem;
        return result;
    }

    CliInvocation invocation;

    // Every refusal keeps the invocation parsed so far: `CliParseResult::invocation` is the partial record, and a
    // selected `--result-format` stays visible to the runner so that the refusal answers one document too.
    const auto fail = [&invocation](String message) {
        CliParseResult result;
        result.ok         = false;
        result.error      = std::move(message);
        result.invocation = std::move(invocation);
        return result;
    };

    String      error;
    bool        any_process_option     = false;
    const char* host_option            = nullptr; // first host-scoped process option, for the product-action refusal
    const char* product_option         = nullptr; // first product-action-scoped option, for the host-action refusal
    std::array<bool, kProcessOptionCount> option_seen{};

    // Reads one recognised process option from `source[token_index]`, updates the invocation and advances past its
    // value. The same helper serves the options before the action and the ones interleaved with action arguments.
    const auto consumeProcessOption = [&](const ProcessOptionSpec& option,
                                          const String&           token,
                                          std::span<const String> source,
                                          std::size_t             token_index,
                                          std::size_t&            next_index) -> String {
        any_process_option = true;
        if (option.scope == ProcessOptionScope::HostAction && host_option == nullptr) {
            host_option = option.name;
        }
        if (option.scope == ProcessOptionScope::ProductAction && product_option == nullptr) {
            product_option = option.name;
        }

        const String      option_name = String::fromUtf8(option.name);
        const std::size_t slot        = static_cast<std::size_t>(&option - kProcessOptions);
        if (!option.repeatable && option_seen[slot]) {
            return String(u8"'") + option_name + u8"' was given twice";
        }
        option_seen[slot] = true;

        OptionValue value;
        if (option.takes_value) {
            value = takeOptionValue(token, source, token_index, option_name);
            if (!value.ok) {
                return String(u8"'") + option_name + u8"' needs a value";
            }
        }

        switch (option.id) {
        case ProcessOptionId::Quiet: invocation.quiet = true; break;
        case ProcessOptionId::Verbose: invocation.verbose = true; break;
        case ProcessOptionId::Debug: invocation.debug = true; break;
        case ProcessOptionId::ResultFormat:
            if (!cliResultFormatKnown(value.value)) {
                return String(u8"no result format is named '") + value.value + u8"'; installed: "
                       + cliResultFormatNames();
            }
            invocation.result_format = value.value;
            break;
        case ProcessOptionId::NoPlugins: invocation.no_plugins = true; break;
        case ProcessOptionId::NoConfig: invocation.no_config = true; break;
        case ProcessOptionId::SaveConfig: invocation.save_config = true; break;
        case ProcessOptionId::NonInteractive: invocation.non_interactive = true; break;
        case ProcessOptionId::Plugins:
            if (!splitPluginNames(value.value, invocation.allow_plugins, error)) {
                return error;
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
                return String(u8"--on-quit takes 'cancel' or 'wait'");
            }
            break;
        }

        next_index = token_index + (option.takes_value ? value.consumed : 1);
        return {};
    };

    // 1. The action comes first. `--help` alone, with no action, is the one top-level option that answers without an
    //    action; a process option before the action is refused rather than accepted in a second position. A leading
    //    `--` still separates the action token from an option-like spelling (the action names themselves are validated).
    if (tokens.size() == 1 && tokens.front() == u8"--help") {
        invocation.action = CliAction::Help;
        CliParseResult result;
        result.invocation = std::move(invocation);
        return result;
    }

    std::size_t index = 0;
    if (index < tokens.size() && tokens[index] == u8"--") {
        ++index;
    }
    else if (index < tokens.size()) {
        const String& token = tokens[index];
        if (!token.empty() && token != u8"-" && token.startsWith(u8"-")) {
            if (const ProcessOptionSpec* option = findProcessOption(token); option != nullptr) {
                return fail(String(u8"'") + String::fromUtf8(option->name)
                                  + u8"' is a process option; it comes after the action");
            }
            if (const char* replacement = replacementForRemovedSpelling(token); replacement != nullptr) {
                return fail(String(u8"unknown option '") + token + u8"'; the action is '"
                                  + String::fromUtf8(replacement) + u8"'");
            }
            return fail(String(u8"unknown option '") + token + u8"'; process options come after the action");
        }
    }

    // 2. The action is the next token: one of the built-in process actions or one of the product actions the front
    //    end declared explicitly. A command name is NOT an action - session commands run in the `repl` action.
    CliAction action         = CliAction::Repl;
    bool      product_action = false;
    if (index < tokens.size()) {
        const String& name = tokens[index];
        if (const detail::BuiltinActionSpec* found = detail::findBuiltinAction(name); found != nullptr) {
            action = found->action;
            ++index;
        }
        else if (detail::findProductAction(name, product_actions) != nullptr) {
            action                    = CliAction::ProductAction;
            product_action            = true;
            invocation.product_action = name;
            ++index;
        }
        else {
            return fail(String(u8"unknown action '") + name + u8"'; session commands run in the 'repl' action");
        }
    }
    invocation.action = action;

    const CliProductAction* declared_product =
      product_action ? detail::findProductAction(invocation.product_action, product_actions) : nullptr;

    struct ActionOptionSpelling
    {
        bool declared{ false };
        bool attached{ false };
    };

    // Recognises one declared option of a product action (long, short or `--name=value`) so its value token is never
    // mistaken for a process option.
    const auto matchActionOption = [&declared_product](const String& token) -> ActionOptionSpelling {
        if (declared_product == nullptr) {
            return {};
        }
        if (token.size() > 2 && token[0] == u8'-' && token[1] == u8'-') {
            String            name     = token.substr(2);
            const std::size_t equals   = name.find(u8'=');
            const bool        attached = equals != String::npos;
            if (attached) {
                name = name.substr(0, equals);
            }
            for (const CommandParameterSet& set : declared_product->parameters) {
                for (const CommandParameter& parameter : set.parameters) {
                    if (parameter.name == name) {
                        return { true, attached };
                    }
                }
            }
            return {};
        }
        if (token.size() == 2 && token[0] == u8'-' && token[1] != u8'-') {
            for (const CommandParameterSet& set : declared_product->parameters) {
                for (const CommandParameter& parameter : set.parameters) {
                    if (parameter.short_name != 0 && parameter.short_name == token[1]) {
                        return { true, false };
                    }
                }
            }
        }
        return {};
    };

    // 3. Remaining process options may appear anywhere in the action's option area, before `--`. Declared action
    //    options keep their value token intact; every other token is left for the action's own validation.
    std::vector<String> action_tokens;
    action_tokens.reserve(tokens.size() - index);
    bool        options_open = true;
    std::size_t scan         = index;
    while (scan < tokens.size()) {
        const String& token = tokens[scan];
        if (options_open && token == u8"--") {
            for (; scan < tokens.size(); ++scan) {
                action_tokens.push_back(tokens[scan]);
            }
            break;
        }
        if (options_open) {
            if (const ActionOptionSpelling spelling = matchActionOption(token); spelling.declared) {
                action_tokens.push_back(token);
                ++scan;
                if (!spelling.attached && scan < tokens.size()) {
                    action_tokens.push_back(tokens[scan]);
                    ++scan;
                }
                continue;
            }
            if (const ProcessOptionSpec* option = findProcessOption(token); option != nullptr) {
                std::size_t next = scan;
                if (String problem = consumeProcessOption(*option, token, tokens, scan, next); !problem.empty()) {
                    return fail(std::move(problem));
                }
                scan = next;
                continue;
            }
        }
        action_tokens.push_back(token);
        ++scan;
    }

    // 4. A product action is a complete standalone job: it answers before the application host exists, so a host-scoped
    //    process option has nothing to configure and is refused rather than silently ignored. Process-wide options (the
    //    log level) and `--result-format` still describe this run and are accepted. Its declared grammar reads its own
    //    tokens.
    if (product_action) {
        if (host_option != nullptr) {
            return fail(invocation.product_action + u8" takes no process option for the host ('"
                              + String::fromUtf8(host_option) + u8"'); it is a standalone action");
        }
        const std::span<const String> arguments(action_tokens.begin(), action_tokens.end());
        if (actionArgumentsRequestHelp(*declared_product, arguments)) {
            if (any_process_option) {
                return fail(declared_product->name + u8" --help takes no process option; it answers before the action runs");
            }
            invocation.action_help = true;
            CliParseResult result;
            result.invocation = std::move(invocation);
            return result;
        }
        if (declared_product->parameters.empty()) {
            if (!arguments.empty()) {
                return fail(declared_product->name + u8" takes no arguments (got '" + arguments.front() + u8"')");
            }
        }
        else {
            std::vector<String> argument_tokens(arguments.begin(), arguments.end());
            const detail::DeclarationValidation validation = detail::validateInvocation(
              declared_product->name, declared_product->parameters, CommandArguments(std::move(argument_tokens)));
            if (!validation.ok) {
                CliParseResult failed = fail(std::move(validation.problem));
                failed.usage          = commandUsageText(declared_product->name, declared_product->parameters);
                return failed;
            }
            invocation.product_arguments = validation.canonical;
        }
        if (String problem = processOptionCombinationProblem(invocation); !problem.empty()) {
            return fail(std::move(problem));
        }
        CliParseResult result;
        result.invocation = std::move(invocation);
        return result;
    }

    const detail::BuiltinActionSpec& spec = detail::builtinActions()[static_cast<std::size_t>(action)];

    // A pre-boot action answers before the process exists, so no process option could have been acted on: refusing it
    // is the honest answer, and it is a usage error rather than a silent no-op.
    if (spec.preboot && any_process_option) {
        return fail(detail::actionName(action) + u8" takes no process option; it answers before the process exists");
    }
    if (product_option != nullptr) {
        return fail(String(u8"'") + String::fromUtf8(product_option)
                          + u8"' applies only to a standalone product action");
    }

    // 5. Built-in action options belong to the action's own table; only `--json` is declared there.
    index          = 0;
    bool json_seen = false;
    while (index < action_tokens.size()) {
        const String& token = action_tokens[index];

        if (token == u8"--") {
            ++index;
            break;
        }
        if (token.empty() || token == u8"-" || !token.startsWith(u8"-")) {
            break;
        }

        if (token == u8"--json") {
            if (!spec.takes_json) {
                return fail(String(u8"'--json' is not an option of '") + detail::actionName(action) + u8"'");
            }
            if (json_seen) {
                return fail(String(u8"'--json' was given twice"));
            }
            json_seen       = true;
            invocation.json = true;
            ++index;
            continue;
        }
        return fail(String(u8"'") + token + u8"' is not an option of '" + detail::actionName(action) + u8"'");
    }

    // 6. The action's arguments, per its own rule.
    switch (spec.arguments) {
    case detail::ActionArguments::ActionName: {
        if (index < action_tokens.size()) {
            const String& action_name = action_tokens[index];
            if (detail::findBuiltinAction(action_name) == nullptr
                && detail::findProductAction(action_name, product_actions) == nullptr) {
                return fail(String(u8"'") + action_name
                                  + u8"' is not an action; session command help is available in the 'repl' action");
            }
            invocation.help_action = action_name;
            ++index;
        }
        break;
    }
    case detail::ActionArguments::None: break;
    }

    if (index < action_tokens.size()) {
        return fail(detail::actionName(action) + u8" takes no arguments (got '" + action_tokens[index] + u8"')");
    }

    // 7. The combinations no single option row can express.
    if (String problem = processOptionCombinationProblem(invocation); !problem.empty()) {
        return fail(std::move(problem));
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

    if (const detail::BuiltinActionSpec* spec =
          action.empty() ? nullptr : detail::findBuiltinAction(action);
        spec != nullptr) {
        text += "Usage: " + name + " ";
        text += spec->usage;
        text += "\n\n";
        text += spec->summary;
        text += "\n\nOptions:\n";
        if (spec->takes_json) {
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
            text += "Process options appear after the action; run '" + name + " help' for the grammar.\n";
        }
        return String::fromUtf8(text);
    }
    if (const CliProductAction* product =
          action.empty() ? nullptr : detail::findProductAction(action, product_actions);
        product != nullptr) {
        return productActionHelpText(program, *product);
    }

    text += "Usage: " + name + " <action> [options] [arguments]\n\n";
    text += "Actions:\n";
    struct ActionRow
    {
        std::string usage;
        std::string summary;
    };
    std::vector<ActionRow> rows;
    const std::span<const detail::BuiltinActionSpec> builtins = detail::builtinActions();
    rows.reserve(builtins.size() + product_actions.size());
    for (const detail::BuiltinActionSpec& row : builtins) {
        rows.push_back(ActionRow{ row.usage, row.summary });
    }
    for (const CliProductAction& product : product_actions) {
        const std::vector<std::string> lines = productActionUsageLines(product);
        rows.push_back(ActionRow{ lines.front(), product.summary.as_std_str() });
        for (std::size_t line = 1; line < lines.size(); ++line) {
            rows.push_back(ActionRow{ lines[line], {} });
        }
    }
    std::size_t width = 0;
    for (const ActionRow& row : rows) {
        width = std::max(width, row.usage.size());
    }
    for (const ActionRow& row : rows) {
        text += "  ";
        text += row.usage;
        if (!row.summary.empty()) {
            text += std::string(width - row.usage.size() + 3, ' ');
            text += row.summary;
        }
        text += "\n";
    }

    text += "\nProcess options (after the action, until '--'):\n";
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
    text += "\nSession commands are not top-level actions: run 'repl' to use them on an open document.\n";
    text += "A product action listed above is a standalone job with its own arguments and configuration.\n";
    text += "Log options (--quiet/--verbose/--debug) apply to every executing action.\n";
    text += "Queries and 'version' take '--json'; a product action selects its machine result document with\n";
    text += "'--result-format <name>'.\n";
    text += "The other process options configure the application host and are refused with a product action.\n";
    text += "\nWithout an action, '--help' prints this grammar and an interactive shell starts when stdin is a terminal.\n";
    text += "\nExit codes: 0 success, 1 failed, 2 usage error, 3 not applicable, 130 cancelled, 143 terminated.\n";
    text += "\nRun '" + name + " help <action>' for an action's options.\n";
    return String::fromUtf8(text);
}

VN_APPFW_NS_END
