#include <vine/appfw/cli/CliOptions.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <vine/String.hpp>

#include <vine/appfw/AppConfig.hpp>

#include "../CommandGrammar.hpp"
#include "CliActionTable.hpp"
#include "CliProcessOptions.hpp"

VN_APPFW_NS_BEGIN

namespace
{

/**
 * @brief Returns the action name a removed option spelling now wants, or nullptr.
 *
 * @details
 * - These spellings are refused, not bridged: the message names the action so the caller can retype the line. A
 *   silent rewrite would keep the old grammar alive and postpone the error to the release that removes it.
 *
 * @param token Option-like token that named no process option.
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
 *
 * @param action Product action declaration.
 * @param tokens The action's tokens after process options were removed.
 * @return true when generated help was requested.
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
 * @brief Reports whether a token cannot be the action name because it is option-like.
 *
 * @param token First command-line token.
 * @return true when the token starts with '-' and is neither empty nor the single-dash token.
 */
bool looksLikeOption(const String& token)
{
    return !token.empty() && token != u8"-" && token.startsWith(u8"-");
}

/**
 * @brief Returns the refusal for an option-like token in the action slot.
 *
 * @param token First command-line token.
 * @return What refused the token; the grammar puts every option after the action.
 */
String leadingOptionProblem(const String& token)
{
    if (const detail::ProcessOptionSpec* option = detail::findProcessOption(token); option != nullptr) {
        return String(u8"'") + String::fromUtf8(option->name) + u8"' is a process option; it comes after the action";
    }
    if (const char* replacement = replacementForRemovedSpelling(token); replacement != nullptr) {
        return String(u8"unknown option '") + token + u8"'; the action is '" + String::fromUtf8(replacement) + u8"'";
    }
    return String(u8"unknown option '") + token + u8"'; options come after the action";
}

/**
 * @brief The declared option spellings of one product action, indexed once for scanning its option area.
 *
 * @details
 * - The scanner needs the declared option names so a following token (the option's value) is never mistaken for a
 *   process option. It spans every declared parameter set because the set selection belongs to the action validator,
 *   after process options are removed; every parameter set follows the same long/short/attached spelling grammar.
 */
class DeclaredActionOptionIndex
{
  public:
    enum class Match : std::uint8_t
    {
        None,
        SeparateValue,
        AttachedValue,
    };

    explicit DeclaredActionOptionIndex(const CliProductAction* action)
    {
        if (action == nullptr) {
            return;
        }
        for (const CommandParameterSet& set : action->parameters) {
            for (const CommandParameter& parameter : set.parameters) {
                long_names_.push_back(parameter.name);
                if (parameter.short_name != 0) {
                    short_names_.push_back(parameter.short_name);
                }
            }
        }
    }

    /**
     * @brief Classifies one token against the declared option spellings.
     *
     * @param token Candidate action token.
     * @return Whether the token is a declared option and whether its value is attached with '='.
     */
    Match match(const String& token) const
    {
        if (token.size() > 2 && token[0] == u8'-' && token[1] == u8'-') {
            String            name     = token.substr(2);
            const std::size_t equals   = name.find(u8'=');
            const bool        attached = equals != String::npos;
            if (attached) {
                name = name.substr(0, equals);
            }
            for (const String& declared : long_names_) {
                if (name == declared) {
                    return attached ? Match::AttachedValue : Match::SeparateValue;
                }
            }
            return Match::None;
        }
        if (token.size() == 2 && token[0] == u8'-' && token[1] != u8'-') {
            for (const char8_t short_name : short_names_) {
                if (short_name == token[1]) {
                    return Match::SeparateValue;
                }
            }
        }
        return Match::None;
    }

  private:
    std::vector<String>  long_names_;
    std::vector<char8_t> short_names_;
};

/**
 * @brief Parses one token list into an invocation while owning the partial result on refusals.
 */
class InvocationParser
{
  public:
    InvocationParser(std::span<const String> tokens, std::span<const CliProductAction> product_actions)
      : tokens_(tokens)
      , product_actions_(product_actions)
      , process_options_(invocation_)
    {}

    /**
     * @brief Runs the grammar's stages over the token list.
     *
     * @return The complete invocation, or the first refusal with the partial invocation kept.
     */
    CliParseResult parse()
    {
        if (const String problem = cliActionTableProblem(product_actions_); !problem.empty()) {
            CliParseResult result;
            result.ok    = false;
            result.error = problem;
            return result;
        }

        if (tokens_.size() == 1 && tokens_.front() == u8"--help") {
            invocation_.action = CliAction::Help;
            return succeed();
        }
        if (tokens_.empty()) {
            invocation_.action = CliAction::Repl;
            return succeed();
        }

        const String& first = tokens_.front();
        if (looksLikeOption(first)) {
            return fail(leadingOptionProblem(first));
        }

        const CliProductAction* declared = detail::findProductAction(first, product_actions_);
        CliAction               action   = CliAction::Repl;
        if (const detail::BuiltinActionSpec* builtin = detail::findBuiltinAction(first); builtin != nullptr) {
            action = builtin->action;
        }
        else if (declared != nullptr) {
            action                     = CliAction::ProductAction;
            invocation_.product_action = first;
        }
        else {
            return fail(String(u8"unknown action '") + first + u8"'; session commands run in the 'repl' action");
        }
        invocation_.action = action;

        std::vector<String> action_tokens;
        if (String problem = scanActionOptionArea(declared, action_tokens); !problem.empty()) {
            return fail(std::move(problem));
        }
        if (declared != nullptr) {
            return parseProductAction(*declared, action_tokens);
        }
        return parseBuiltinAction(action, action_tokens);
    }

  private:
    CliParseResult fail(String message)
    {
        CliParseResult result;
        result.ok         = false;
        result.error      = std::move(message);
        result.invocation = std::move(invocation_);
        return result;
    }

    CliParseResult succeed()
    {
        CliParseResult result;
        result.invocation = std::move(invocation_);
        return result;
    }

    /**
     * @brief Removes process options from the action's option area while keeping declared action option pairs intact.
     *
     * @details
     * - Before `--`, a declared action option keeps its spelling and its following value token, a recognised process
     *   option is consumed into the invocation, and every other token stays for the action grammar. `--` and everything
     *   after it stay action data.
     *
     * @param action        Declared product action, or nullptr for a built-in action.
     * @param action_tokens Receives the remaining action tokens in order.
     * @return What refused a process option, or empty on success.
     */
    String scanActionOptionArea(const CliProductAction* action, std::vector<String>& action_tokens)
    {
        const DeclaredActionOptionIndex declared_options(action);
        action_tokens.reserve(tokens_.size() - 1);

        std::size_t scan = 1;
        while (scan < tokens_.size()) {
            const String& token = tokens_[scan];
            if (token == u8"--") {
                for (; scan < tokens_.size(); ++scan) {
                    action_tokens.push_back(tokens_[scan]);
                }
                break;
            }

            const DeclaredActionOptionIndex::Match spelling = declared_options.match(token);
            if (spelling != DeclaredActionOptionIndex::Match::None) {
                action_tokens.push_back(token);
                ++scan;
                if (spelling == DeclaredActionOptionIndex::Match::SeparateValue && scan < tokens_.size()) {
                    action_tokens.push_back(tokens_[scan]);
                    ++scan;
                }
                continue;
            }

            if (const detail::ProcessOptionSpec* option = detail::findProcessOption(token); option != nullptr) {
                std::size_t next = scan;
                if (String problem = process_options_.consume(*option, token, tokens_, scan, next); !problem.empty()) {
                    return problem;
                }
                scan = next;
                continue;
            }

            action_tokens.push_back(token);
            ++scan;
        }
        return {};
    }

    /**
     * @brief Validates a product action's tokens through the declared parameter grammar and result contract.
     *
     * @param action    Product action declaration.
     * @param arguments Remaining action tokens after process options were removed.
     * @return The completed invocation or a refusal with generated usage on an argument error.
     */
    CliParseResult parseProductAction(const CliProductAction& action, std::span<const String> arguments)
    {
        if (process_options_.hostOption() != nullptr) {
            return fail(action.name + u8" takes no process option for the host ('"
                        + String::fromUtf8(process_options_.hostOption()) + u8"'); it is a standalone action");
        }
        if (actionArgumentsRequestHelp(action, arguments)) {
            if (process_options_.any()) {
                return fail(action.name + u8" --help takes no process option; it answers before the action runs");
            }
            invocation_.action_help = true;
            return succeed();
        }
        if (action.parameters.empty()) {
            std::size_t index = 0;
            if (index < arguments.size() && arguments[index] == u8"--") {
                ++index;
            }
            if (index < arguments.size()) {
                return fail(action.name + u8" takes no arguments (got '" + arguments[index] + u8"')");
            }
        }
        else {
            std::vector<String> argument_tokens(arguments.begin(), arguments.end());
            const detail::DeclarationValidation validation = detail::validateInvocation(
              action.name, action.parameters, CommandArguments(std::move(argument_tokens)));
            if (!validation.ok) {
                CliParseResult failed = fail(std::move(validation.problem));
                failed.usage          = commandUsageText(action.name, action.parameters);
                return failed;
            }
            invocation_.product_arguments = validation.canonical;
        }
        if (String problem = process_options_.combinationProblem(); !problem.empty()) {
            return fail(std::move(problem));
        }
        return succeed();
    }

    /**
     * @brief Parses a built-in action's own options and arguments, then checks the process option combinations.
     *
     * @param action        Built-in action.
     * @param action_tokens Remaining action tokens after process options were removed.
     * @return The completed invocation or a refusal.
     */
    CliParseResult parseBuiltinAction(CliAction action, std::span<const String> action_tokens)
    {
        const detail::BuiltinActionSpec& spec = detail::builtinActions()[static_cast<std::size_t>(action)];

        // A pre-boot action answers before the process exists, so no process option could have been acted on: refusing it
        // is the honest answer, and it is a usage error rather than a silent no-op.
        if (spec.preboot && process_options_.any()) {
            return fail(detail::actionName(action)
                        + u8" takes no process option; it answers before the process exists");
        }
        if (process_options_.productOption() != nullptr) {
            return fail(String(u8"'") + String::fromUtf8(process_options_.productOption())
                        + u8"' applies only to a standalone product action");
        }

        std::size_t index     = 0;
        bool        json_seen = false;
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
                json_seen        = true;
                invocation_.json = true;
                ++index;
                continue;
            }
            return fail(String(u8"'") + token + u8"' is not an option of '" + detail::actionName(action) + u8"'");
        }

        switch (spec.arguments) {
        case detail::ActionArguments::ActionName: {
            if (index < action_tokens.size()) {
                const String& action_name = action_tokens[index];
                if (detail::findBuiltinAction(action_name) == nullptr
                    && detail::findProductAction(action_name, product_actions_) == nullptr) {
                    return fail(String(u8"'") + action_name
                                + u8"' is not an action; session command help is available in the 'repl' action");
                }
                invocation_.help_action = action_name;
                ++index;
            }
            break;
        }
        case detail::ActionArguments::None: break;
        }

        if (index < action_tokens.size()) {
            return fail(detail::actionName(action) + u8" takes no arguments (got '" + action_tokens[index] + u8"')");
        }
        if (String problem = process_options_.combinationProblem(); !problem.empty()) {
            return fail(std::move(problem));
        }
        return succeed();
    }

    std::span<const String>           tokens_;
    std::span<const CliProductAction> product_actions_;
    CliInvocation                     invocation_;
    detail::ProcessOptionState        process_options_;
};

} // namespace

CliParseResult parseCliInvocation(std::span<const String> tokens, std::span<const CliProductAction> product_actions)
{
    InvocationParser parser(tokens, product_actions);
    return parser.parse();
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

VN_APPFW_NS_END
