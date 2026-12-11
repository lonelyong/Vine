#include <vine/appfw/cli/CliOptions.hpp>

#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/AppInfo.hpp>
#include <vine/appfw/Plugin.hpp>

VN_APPFW_NS_BEGIN

namespace
{

/**
 * @brief Converts an SDK string to a QString without copying through std::string.
 */
QString toQString(const String& text)
{
    return QString::fromUtf8(text.std_str_view().data(), static_cast<int>(text.size()));
}

/**
 * @brief Wraps a UTF-8 byte array from Qt back into an SDK string.
 */
String fromQByteArray(const QByteArray& bytes)
{
    return String::fromUtf8(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
}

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
};

/**
 * @brief Matches one value-taking option and consumes its value.
 *
 * @details
 * - Both spellings are accepted; the `=` form must not be empty, because an empty plugin list or path is a mistake
 *   rather than "use the default".
 * - A missing value leaves the index untouched and reports ok = false; the caller turns that into a usage error.
 *
 * @param token Current token.
 * @param tokens All tokens.
 * @param index Current token index; advanced past the value when the separate form is used.
 * @param name Option spelling, including the leading dashes.
 * @return The match and value.
 */
OptionValue takeOptionValue(const String& token, std::span<const String> tokens, std::size_t& index, const String& name)
{
    OptionValue result;
    if (token == name) {
        result.matched = true;
        if (index + 1 >= tokens.size()) {
            return result;
        }
        result.value = tokens[++index];
        result.ok    = !result.value.empty();
        return result;
    }

    const String prefix = name + String(u8"=");
    if (token.startsWith(prefix)) {
        result.matched = true;
        result.value   = token.substr(prefix.size());
        result.ok      = !result.value.empty();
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

} // namespace

CliParseResult parseCliInvocation(std::span<const String> tokens)
{
    CliInvocation invocation;

    bool          intent_set = false;
    bool          json_seen  = false; // `--json` was typed; an alias for `--format json`.
    String        intent_option;
    String        error;
    std::size_t   index = 0;

    const auto setIntent = [&](CliIntent intent, const String& option) {
        if (intent_set) {
            error = String(u8"'") + option + u8"' cannot be combined with '" + intent_option + u8"'";
            return false;
        }
        invocation.intent = intent;
        intent_option     = option;
        intent_set        = true;
        return true;
    };

    const auto failMissing = [&](const String& option) {
        error = String(u8"'") + option + u8"' needs a value";
        return false;
    };

    for (; index < tokens.size(); ++index) {
        const String& token = tokens[index];

        // A global option ends at `--`, at the first non-option token, or at a lone "-" (a command name, not an option).
        if (token == u8"--") {
            ++index;
            break;
        }
        if (token.empty() || token == u8"-" || !token.startsWith(u8"-")) {
            break;
        }

        if (token == u8"-h" || token == u8"--help") {
            if (!setIntent(CliIntent::Help, token)) {
                return usageError(std::move(error));
            }
            continue;
        }
        if (token == u8"-v" || token == u8"--version") {
            if (!setIntent(CliIntent::Version, token)) {
                return usageError(std::move(error));
            }
            continue;
        }
        if (token == u8"--list-commands") {
            if (!setIntent(CliIntent::ListCommands, token)) {
                return usageError(std::move(error));
            }
            continue;
        }
        if (token == u8"--list-plugins") {
            if (!setIntent(CliIntent::ListPlugins, token)) {
                return usageError(std::move(error));
            }
            continue;
        }
        if (token == u8"--json") {
            invocation.format = String(u8"json");
            json_seen         = true;
            continue;
        }
        if (token == u8"--quiet") {
            invocation.quiet = true;
            continue;
        }
        if (token == u8"--verbose") {
            invocation.verbose = true;
            continue;
        }
        if (token == u8"--debug") {
            invocation.debug = true;
            continue;
        }
        if (token == u8"--non-interactive") {
            invocation.non_interactive = true;
            continue;
        }
        if (token == u8"--on-quit=cancel") {
            invocation.quit_policy = QuitPolicy::CancelWork;
            continue;
        }
        if (token == u8"--on-quit=wait") {
            invocation.quit_policy = QuitPolicy::WaitForWork;
            continue;
        }
        if (token.startsWith(u8"--on-quit=")) {
            error = String(u8"--on-quit takes 'cancel' or 'wait'");
            return usageError(std::move(error));
        }
        if (token == u8"--no-plugins") {
            invocation.no_plugins = true;
            continue;
        }
        if (token == u8"--no-config") {
            invocation.no_config = true;
            continue;
        }
        if (token == u8"--save-config") {
            invocation.save_config = true;
            continue;
        }

        if (const OptionValue value = takeOptionValue(token, tokens, index, u8"--format"); value.matched) {
            if (!value.ok) {
                return usageError(String(u8"'--format' needs a format name"));
            }
            invocation.format = value.value;
            continue;
        }
        if (const OptionValue value = takeOptionValue(token, tokens, index, u8"--plugins"); value.matched) {
            if (!value.ok) {
                return usageError(String(u8"'--plugins' needs a value"));
            }
            if (!splitPluginNames(value.value, invocation.allow_plugins, error)) {
                return usageError(std::move(error));
            }
            continue;
        }
        if (const OptionValue value = takeOptionValue(token, tokens, index, u8"--skip-plugin"); value.matched) {
            if (!value.ok) {
                return usageError(String(u8"'--skip-plugin' needs a value"));
            }
            invocation.skip_plugins.push_back(value.value);
            continue;
        }
        if (const OptionValue value = takeOptionValue(token, tokens, index, u8"--plugin-dir"); value.matched) {
            if (!value.ok) {
                return usageError(String(u8"'--plugin-dir' needs a value"));
            }
            invocation.plugin_dir = std::filesystem::path(value.value.as_std_u8str());
            continue;
        }
        if (const OptionValue value = takeOptionValue(token, tokens, index, u8"--config"); value.matched) {
            if (!value.ok) {
                return usageError(String(u8"'--config' needs a value"));
            }
            invocation.config_file = std::filesystem::path(value.value.as_std_u8str());
            continue;
        }

        // A token that starts with '-' and names no known option is a mistake, not a command: only `--` makes the next
        // token a command.
        return usageError(String(u8"unknown option '") + token + u8"'");
    }

    if (!error.empty()) {
        return usageError(std::move(error));
    }

    if (index < tokens.size()) {
        if (intent_set) {
            return usageError(String(u8"a command cannot be combined with '") + intent_option + u8"'");
        }
        invocation.command = tokens[index++];
        std::vector<String> arguments;
        arguments.reserve(tokens.size() - index);
        for (; index < tokens.size(); ++index) {
            arguments.push_back(tokens[index]);
        }
        invocation.arguments = CommandArguments(std::move(arguments));
        invocation.intent    = CliIntent::RunCommand;
    }
    else if (!intent_set) {
        invocation.intent = CliIntent::Repl;
    }

    if (static_cast<int>(invocation.quiet) + static_cast<int>(invocation.verbose) + static_cast<int>(invocation.debug) > 1) {
        return usageError(String(u8"'--quiet', '--verbose' and '--debug' cannot be combined"));
    }
    if (json_seen && !invocation.wantsJson()) {
        return usageError(String(u8"'--json' and '--format ") + invocation.format + u8"' ask for two different documents");
    }
    if (!invocation.format.empty() && invocation.intent == CliIntent::Help) {
        return usageError(String(u8"'--format' is not valid with '--help'"));
    }
    if (!invocation.format.empty() && invocation.intent == CliIntent::Repl) {
        return usageError(String(u8"'--format' is not valid with the interactive shell"));
    }
    if (!invocation.format.empty() && invocation.intent != CliIntent::RunCommand && !invocation.wantsJson()) {
        return usageError(String(u8"'--format ") + invocation.format + u8"' does not apply to a query; '--json' is the "
                                u8"one document a query prints");
    }
    if (invocation.no_plugins && (!invocation.allow_plugins.empty() || !invocation.plugin_dir.empty())) {
        return usageError(String(u8"'--no-plugins' cannot be combined with '--plugins' or '--plugin-dir'"));
    }
    if (invocation.no_config && (invocation.save_config || !invocation.config_file.empty())) {
        return usageError(String(u8"'--no-config' cannot be combined with '--save-config' or '--config'"));
    }
    if (invocation.save_config
        && (invocation.intent == CliIntent::ListCommands || invocation.intent == CliIntent::ListPlugins)) {
        return usageError(String(u8"a list query never writes the configuration; drop '--save-config'"));
    }

    CliParseResult result;
    result.invocation = std::move(invocation);
    return result;
}

CliParseResult parseCliInvocation(int argc, char** argv)
{
    std::vector<String> tokens;
    if (argc > 1 && argv != nullptr) {
        tokens.reserve(static_cast<std::size_t>(argc - 1));
        for (int i = 1; i < argc; ++i) {
            tokens.push_back(String::fromUtf8(argv[i] != nullptr ? argv[i] : ""));
        }
    }
    return parseCliInvocation(std::span<const String>(tokens));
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

String cliHelpText(const String& program)
{
    const std::string name = program.as_std_str();
    std::string       text;
    text += "Usage: " + name + " [options] [command [arguments...]]\n";
    text += "\n";
    text += "Global options:\n";
    text += "  -h, --help                 Show this help and exit\n";
    text += "  -v, --version              Show the product and framework version and exit\n";
    text += "      --list-commands        List every registered command with its requirements and availability\n";
    text += "      --list-plugins         List every discovered plugin with its state, domain and scope\n";
    text += "      --json                 Print a framework query or a command result as one JSON document\n";
    text += "      --format <name>        Print a command result as the document that format defines (json, ...)\n";
    text += "      --no-plugins           Load no plugins in this run\n";
    text += "      --plugins <names>      Load only these plugin roots (comma separated; dependencies are pulled in)\n";
    text += "      --skip-plugin <name>   Skip one plugin in this run (repeatable)\n";
    text += "      --plugin-dir <dir>     Built-in plugin directory (overrides the default)\n";
    text += "      --config <file>        Configuration file to read\n";
    text += "      --no-config            Neither read nor write the configuration\n";
    text += "      --save-config          Write the configuration on exit (commands only)\n";
    text += "      --non-interactive      Refuse commands that need user input\n";
    text += "      --on-quit <when>       What a quit request does while work runs: cancel (130/143) or wait\n";
    text += "      --quiet                Log errors only\n";
    text += "      --verbose              Log informational messages (the default is warnings and errors only)\n";
    text += "      --debug                Log debug messages\n";
    text += "      --                     End global options; the next token is the command\n";
    text += "\n";
    text += "Global options come before the command; everything after the command name belongs to the command.\n";
    text += "\n";
    text += "Without a command, an interactive shell starts when stdin is a terminal.\n";
    text += "\n";
    text += "Exit codes: 0 success, 1 failed, 2 usage error, 3 not applicable, 130 cancelled.\n";
    return String::fromUtf8(text);
}

VN_APPFW_NS_END
