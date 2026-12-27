#include "CliProcessOptions.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <span>
#include <utility>
#include <vector>

#include <vine/String.hpp>

#include "CliResult.hpp"

VN_APPFW_NS_BEGIN

namespace
{

using detail::kProcessOptionCount;
using detail::ProcessOptionId;
using detail::ProcessOptionScope;
using detail::ProcessOptionSpec;

/**
 * @brief One option that takes a value: `--name value` or `--name=value`.
 */
struct OptionValue
{
    /// Whether the option carried a non-empty value.
    bool ok{ false };
    /// The value when ok is true.
    String value;
    /// Tokens this option used: 1 for the `=` form, 2 for the separate form.
    std::size_t consumed{ 0 };
};

/**
 * @brief Reads the value of one value-taking option and reports how many tokens it used.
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
 * @return The value and the number of tokens used.
 */
OptionValue takeOptionValue(const String& token, std::span<const String> tokens, std::size_t index, const String& name)
{
    OptionValue result;
    if (token == name) {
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
        result.value    = token.substr(prefix.size());
        result.consumed = 1;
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

constexpr bool processOptionsAreIndexed()
{
    if (std::size(kProcessOptions) != kProcessOptionCount) {
        return false;
    }
    for (std::size_t index = 0; index < kProcessOptionCount; ++index) {
        if (static_cast<std::size_t>(kProcessOptions[index].id) != index) {
            return false;
        }
    }
    return true;
}

static_assert(processOptionsAreIndexed(),
              "kProcessOptions holds one row per ProcessOptionId, in enumerator order");

} // namespace

namespace detail
{

std::span<const ProcessOptionSpec> processOptions() noexcept
{
    return kProcessOptions;
}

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

ProcessOptionState::ProcessOptionState(CliInvocation& invocation) noexcept
  : invocation_(invocation)
{}

String ProcessOptionState::consume(const ProcessOptionSpec& option,
                                   const String&           token,
                                   std::span<const String> tokens,
                                   std::size_t             index,
                                   std::size_t&            next_index)
{
    any_ = true;
    if (option.scope == ProcessOptionScope::HostAction && host_option_ == nullptr) {
        host_option_ = option.name;
    }
    if (option.scope == ProcessOptionScope::ProductAction && product_option_ == nullptr) {
        product_option_ = option.name;
    }

    const String      option_name = String::fromUtf8(option.name);
    const std::size_t slot        = static_cast<std::size_t>(option.id);
    if (!option.repeatable && seen_[slot]) {
        return String(u8"'") + option_name + u8"' was given twice";
    }
    seen_[slot] = true;

    OptionValue value;
    if (option.takes_value) {
        value = takeOptionValue(token, tokens, index, option_name);
        if (!value.ok) {
            return String(u8"'") + option_name + u8"' needs a value";
        }
    }

    switch (option.id) {
    case ProcessOptionId::Quiet: invocation_.quiet = true; break;
    case ProcessOptionId::Verbose: invocation_.verbose = true; break;
    case ProcessOptionId::Debug: invocation_.debug = true; break;
    case ProcessOptionId::ResultFormat:
        if (!cliResultFormatKnown(value.value)) {
            return String(u8"no result format is named '") + value.value + u8"'; installed: "
                   + cliResultFormatNames();
        }
        invocation_.result_format = value.value;
        break;
    case ProcessOptionId::NoPlugins: invocation_.no_plugins = true; break;
    case ProcessOptionId::NoConfig: invocation_.no_config = true; break;
    case ProcessOptionId::SaveConfig: invocation_.save_config = true; break;
    case ProcessOptionId::NonInteractive: invocation_.non_interactive = true; break;
    case ProcessOptionId::Plugins: {
        String error;
        if (!splitPluginNames(value.value, invocation_.allow_plugins, error)) {
            return error;
        }
        break;
    }
    case ProcessOptionId::SkipPlugin: invocation_.skip_plugins.push_back(value.value); break;
    case ProcessOptionId::PluginDir:
        invocation_.plugin_dir = std::filesystem::path(value.value.as_std_u8str());
        break;
    case ProcessOptionId::ConfigFile:
        invocation_.config_file = std::filesystem::path(value.value.as_std_u8str());
        break;
    case ProcessOptionId::OnQuit:
        if (value.value == u8"cancel") {
            invocation_.quit_policy = QuitPolicy::CancelWork;
        }
        else if (value.value == u8"wait") {
            invocation_.quit_policy = QuitPolicy::WaitForWork;
        }
        else {
            return String(u8"--on-quit takes 'cancel' or 'wait'");
        }
        break;
    case ProcessOptionId::Count: break;
    }

    next_index = index + (option.takes_value ? value.consumed : 1);
    return {};
}

String ProcessOptionState::combinationProblem() const
{
    if (static_cast<int>(invocation_.quiet) + static_cast<int>(invocation_.verbose)
          + static_cast<int>(invocation_.debug)
        > 1) {
        return String(u8"'--quiet', '--verbose' and '--debug' cannot be combined");
    }
    if (invocation_.no_plugins && (!invocation_.allow_plugins.empty() || !invocation_.plugin_dir.empty())) {
        return String(u8"'--no-plugins' cannot be combined with '--plugins' or '--plugin-dir'");
    }
    if (invocation_.no_config && (invocation_.save_config || !invocation_.config_file.empty())) {
        return String(u8"'--no-config' cannot be combined with '--save-config' or '--config'");
    }
    if (invocation_.save_config
        && (invocation_.action == CliAction::ListCommands || invocation_.action == CliAction::ListPlugins)) {
        return String(u8"a list query never writes the configuration; drop '--save-config'");
    }
    return {};
}

} // namespace detail

VN_APPFW_NS_END
