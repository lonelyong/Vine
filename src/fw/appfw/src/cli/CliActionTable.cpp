#include "CliActionTable.hpp"

#include <cstddef>

#include "../CommandGrammar.hpp"
#include "CliProcessOptions.hpp"

VN_APPFW_NS_BEGIN

namespace detail
{

namespace
{

constexpr BuiltinActionSpec kBuiltinActions[] = {
    { CliAction::ListCommands, "list-commands", "list-commands",
      "List every registered command and its declaration", true, false, ActionArguments::None },
    { CliAction::ListPlugins, "list-plugins", "list-plugins",
      "List every discovered plugin with its state and origin", true, false, ActionArguments::None },
    { CliAction::Repl, "repl", "repl", "Read command lines from the terminal",
      false, false, ActionArguments::None },
    { CliAction::Version, "version", "version", "Print the product and framework version",
      true, true, ActionArguments::None },
    { CliAction::Help, "help", "help [action]", "Show this help, or one action's usage",
      false, true, ActionArguments::ActionName },
};

constexpr std::size_t kBuiltinActionCount = sizeof(kBuiltinActions) / sizeof(kBuiltinActions[0]);

/**
 * @brief Answers whether every built-in enumerator has its row at its own index.
 */
constexpr bool builtinActionsAreIndexed()
{
    for (std::size_t index = 0; index < kBuiltinActionCount; ++index) {
        if (static_cast<std::size_t>(kBuiltinActions[index].action) != index) {
            return false;
        }
    }
    return kBuiltinActionCount == static_cast<std::size_t>(CliAction::Help) + 1;
}

static_assert(builtinActionsAreIndexed(), "kBuiltinActions holds one row per built-in CliAction, in enumerator order");

} // namespace

std::span<const BuiltinActionSpec> builtinActions() noexcept
{
    return kBuiltinActions;
}

const BuiltinActionSpec* findBuiltinAction(const String& name)
{
    for (const BuiltinActionSpec& spec : kBuiltinActions) {
        if (name == String::fromUtf8(spec.name)) {
            return &spec;
        }
    }
    return nullptr;
}

const CliProductAction* findProductAction(const String& name, std::span<const CliProductAction> actions)
{
    for (const CliProductAction& action : actions) {
        if (action.name == name) {
            return &action;
        }
    }
    return nullptr;
}

String actionName(CliAction action)
{
    return String::fromUtf8(kBuiltinActions[static_cast<std::size_t>(action)].name);
}

} // namespace detail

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
        for (const detail::BuiltinActionSpec& builtin : detail::builtinActions()) {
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
        for (const CommandParameterSet& set : action.parameters) {
            for (const CommandParameter& parameter : set.parameters) {
                if (detail::isProcessOptionName(parameter.name)) {
                    return String(u8"product action '") + action.name + u8"': parameter '" + parameter.name
                           + u8"' uses a reserved process option name";
                }
            }
        }
        if (const String problem = detail::outputDeclarationProblem(action.outputs); !problem.empty()) {
            return String(u8"product action '") + action.name + u8"': " + problem;
        }
    }
    return {};
}

VN_APPFW_NS_END
