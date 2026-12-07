#include <vine/appfw/CommandManager.hpp>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/ConfigManager.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/UserIO.hpp>

#include <vine/async/Cancellation.hpp>
#include <vine/async/DetachedTask.hpp>
#include <vine/async/Sleep.hpp>
#include <vine/async/Task.hpp>

#include <vine/logging/Log.hpp>

#include <vine/appfw/ProgressHost.hpp>
#include <vine/appfw/Translation.hpp>

#include "Format.hpp"

VN_APPFW_NS_BEGIN

VN_OBJECT_META_IMPL(CommandExecutingEventArgs, EventArgs)

CommandExecutingEventArgs::CommandExecutingEventArgs(Command* command, const CommandArguments& arguments)
  : command_(command)
  , arguments_(arguments)
{}

raw_ptr<Command> CommandExecutingEventArgs::command() const
{
    return command_;
}

const CommandArguments& CommandExecutingEventArgs::arguments() const
{
    return arguments_;
}

VN_OBJECT_META_IMPL(CommandExecutedEventArgs, EventArgs)

CommandExecutedEventArgs::CommandExecutedEventArgs(Command* command, const CommandResult& result, const CommandArguments& arguments)
  : command_(command)
  , result_(&result)
  , arguments_(arguments)
{}

raw_ptr<Command> CommandExecutedEventArgs::command() const
{
    return command_;
}

const CommandResult& CommandExecutedEventArgs::result() const
{
    return *result_;
}

const CommandArguments& CommandExecutedEventArgs::arguments() const
{
    return arguments_;
}

namespace
{

/**
 * @brief A registered command: its meta class, a no-arg factory, the plugin
 * that registered it (empty for host-app commands) and the listing metadata
 * cached at registration time.
 */
struct RegisteredCommand {
    TypeId                    class_type;
    std::function<Command*()> factory;
    String                    owner;
    String                    group;
    String                    description;

    /// Execution characteristics cached from the same probe as the listing metadata.
    CommandFlags flags{ CommandFlags::None };

    /// Effective availability requirements cached from the same probe (legacy flags merged).
    CommandRequirements requirements;

    /// Declared parameter sets cached from the same probe (empty when the command declares none).
    std::vector<CommandParameterSet> parameter_sets;

    /// false while the user disabled the command: registered and listed, but not
    /// executable until it is enabled again.
    bool enabled{ true };
};

/**
 * @brief What the listing reports about a command, probed once when it is registered.
 */
struct ListingMetadata {
    String                           group;
    String                           description;
    CommandFlags                     flags{ CommandFlags::None };
    CommandRequirements              requirements;
    std::vector<CommandParameterSet> parameter_sets;

    /// Why the declaration was refused, or empty when it is valid (or could not be read).
    String declaration_problem;
};

/**
 * @brief Views a String's UTF-8 bytes without allocating. Several log calls sit inside catch blocks and inside detached coroutines, where an allocation or a
 *   logger failure would turn a handled error into a std::terminate(). Logging guarantees the second half (see Logger: no level function, log() or
 *   defaultLogger() call throws); passing a view instead of a std::string keeps this side allocation-free as well.
 */
std::string_view toUtf8View(const String& s) noexcept
{
    return { reinterpret_cast<const char*>(s.data()), s.size() };
}

/**
 * @brief Compares two strings ignoring ASCII case.
 *
 * The rule for a parameter-set discriminant and for a choice: both are typed by a person in the
 * console and written by a script in a command line, and refusing `Size` in one place and
 * accepting it in the other would be a second, unwritten rule.
 *
 * @param left  First string.
 * @param right Second string.
 * @return true when they differ only by case.
 */
bool equalsIgnoreCase(const String& left, const String& right)
{
    return left.toLower() == right.toLower();
}

/**
 * @brief Whether a token starts like a negative number (or a negative point), which is a VALUE when the awaited positional parameter is numeric.
 *
 * @param token Token to inspect.
 * @return true for `-1`, `-.5`, `-1,-2,-3`.
 */
bool looksLikeNumber(const String& token)
{
    if (token.size() < 2 || token[0] != u8'-') {
        return false;
    }
    const char8_t next = token[1];
    return (next >= u8'0' && next <= u8'9') || next == u8'.';
}

/**
 * @brief Whether a kind reads numbers, which is what makes a leading-dash token a value instead of an unknown option.
 *
 * @param kind Kind to test.
 * @return true for Integer, Double and Point3d.
 */
bool isNumericKind(CommandParameterKind kind)
{
    return kind == CommandParameterKind::Integer || kind == CommandParameterKind::Double || kind == CommandParameterKind::Point3d;
}

/**
 * @brief Parses the WHOLE token as an integer.
 *
 * String::toInt() stops at the first non-digit, which would accept `10abc`; a caller-typed token
 * is either a value or an error, never a prefix of one.
 *
 * @param token Token to convert.
 * @param value Receives the number when the token is a whole number.
 * @return true when the whole token is an integer in range.
 */
bool parseIntegerToken(const String& token, int& value)
{
    const std::string text = token.as_std_str();
    if (text.empty()) {
        return false;
    }
    errno        = 0;
    char*    end   = nullptr;
    const long parsed = std::strtol(text.c_str(), &end, 10);
    if (end != text.c_str() + text.size() || errno == ERANGE || parsed < INT_MIN || parsed > INT_MAX) {
        return false;
    }
    value = static_cast<int>(parsed);
    return true;
}

/**
 * @brief Parses the WHOLE token as a finite number.
 *
 * @param token Token to convert.
 * @param value Receives the number when the token is a finite number.
 * @return true when the whole token parsed and is finite.
 */
bool parseDoubleToken(const String& token, double& value)
{
    const std::string text = token.trimmed().as_std_str();
    if (text.empty()) {
        return false;
    }
    char*        end    = nullptr;
    const double parsed = std::strtod(text.c_str(), &end);
    if (end != text.c_str() + text.size() || !std::isfinite(parsed)) {
        return false;
    }
    value = parsed;
    return true;
}

/**
 * @brief Parses `x,y,z`, the same syntax UserIO::getPoint3dAsync() collects.
 *
 * @param token Token to convert.
 * @param point Receives the point when the token holds exactly three finite numbers.
 * @return true when the token is a well-formed point.
 */
bool parsePointToken(const String& token, math::Point3d& point)
{
    const std::vector<String> parts = token.split(u8',');
    if (parts.size() != 3) {
        return false;
    }
    double coordinates[3]{};
    for (std::size_t i = 0; i < 3; ++i) {
        if (!parseDoubleToken(parts[i], coordinates[i])) {
            return false;
        }
    }
    point = math::Point3d(coordinates[0], coordinates[1], coordinates[2]);
    return true;
}

/**
 * @brief The text a usage line and an error message use for a kind.
 *
 * @param kind Kind to name.
 * @return A lowercase label.
 */
String kindLabel(CommandParameterKind kind)
{
    switch (kind) {
    case CommandParameterKind::String: return String(u8"text");
    case CommandParameterKind::Integer: return String(u8"integer");
    case CommandParameterKind::Double: return String(u8"number");
    case CommandParameterKind::Point3d: return String(u8"x,y,z");
    case CommandParameterKind::File: return String(u8"file");
    case CommandParameterKind::Directory: return String(u8"directory");
    case CommandParameterKind::Choice: return String(u8"choice");
    }
    return String(u8"value");
}

/**
 * @brief The text a usage line and an error message use for a parameter: its kind, plus the direction of a path.
 *
 * @param parameter Parameter to name.
 * @return A lowercase label; `output file` for a `File` the command writes.
 */
String parameterTypeLabel(const CommandParameter& parameter)
{
    if (parameter.kind == CommandParameterKind::File && !parameter.require_existing) {
        return String(u8"output file");
    }
    return kindLabel(parameter.kind);
}

/**
 * @brief Converts one text token into the value the declared kind names.
 *
 * @param token     Token as typed.
 * @param parameter Declaration the token is read against.
 * @param value     Receives the converted value.
 * @return true when the token fits the kind; false is a caller error.
 */
bool convertToken(const String& token, const CommandParameter& parameter, CommandValue& value)
{
    switch (parameter.kind) {
    case CommandParameterKind::String:
    case CommandParameterKind::File:
    case CommandParameterKind::Directory: value = CommandValue(token); return true;
    case CommandParameterKind::Integer: {
        int parsed = 0;
        if (!parseIntegerToken(token, parsed)) {
            return false;
        }
        value = CommandValue(parsed);
        return true;
    }
    case CommandParameterKind::Double: {
        double parsed = 0.0;
        if (!parseDoubleToken(token, parsed)) {
            return false;
        }
        value = CommandValue(parsed);
        return true;
    }
    case CommandParameterKind::Point3d: {
        math::Point3d parsed;
        if (!parsePointToken(token, parsed)) {
            return false;
        }
        value = CommandValue(parsed);
        return true;
    }
    case CommandParameterKind::Choice:
        for (const String& choice : parameter.choices) {
            if (equalsIgnoreCase(choice, token)) {
                value = CommandValue(choice); // the declared spelling wins, so a record replays deterministically
                return true;
            }
        }
        return false;
    }
    return false;
}

/**
 * @brief Converts a caller-supplied typed value into the declared kind.
 *
 * An integer is accepted for a number (widening loses nothing); every other kind has to match.
 *
 * @param input     Value the caller proposed.
 * @param parameter Declaration the value is read against.
 * @param value     Receives the converted value.
 * @return true when the value fits the kind; false is a caller error.
 */
bool convertTypedValue(const CommandValue& input, const CommandParameter& parameter, CommandValue& value)
{
    switch (parameter.kind) {
    case CommandParameterKind::String:
    case CommandParameterKind::File:
    case CommandParameterKind::Directory:
        if (const String* text = input.stringValue()) {
            value = CommandValue(*text);
            return true;
        }
        return false;
    case CommandParameterKind::Integer:
        if (const int* number = input.integerValue()) {
            value = CommandValue(*number);
            return true;
        }
        return false;
    case CommandParameterKind::Double:
        if (const double* number = input.doubleValue()) {
            value = CommandValue(*number);
            return true;
        }
        if (const int* number = input.integerValue()) {
            value = CommandValue(static_cast<double>(*number));
            return true;
        }
        return false;
    case CommandParameterKind::Point3d:
        if (const math::Point3d* point = input.pointValue()) {
            value = CommandValue(*point);
            return true;
        }
        return false;
    case CommandParameterKind::Choice:
        if (const String* text = input.stringValue()) {
            for (const String& choice : parameter.choices) {
                if (equalsIgnoreCase(choice, *text)) {
                    value = CommandValue(choice);
                    return true;
                }
            }
        }
        return false;
    }
    return false;
}

/**
 * @brief Whether a declaration name is spelled the way every declaration name must be: one token, no leading dash.
 *
 * One rule for a parameter set, a parameter and an output name (C11, C15), so a name a usage line shows is
 * always a name a command line could have carried.
 *
 * @param name Name to check.
 * @return true when the name can be typed as one token.
 */
bool isDeclarationName(const String& name) noexcept
{
    return !name.empty() && name[0] != u8'-' && name.find_first_of(u8" \t\r\n\"") == String::npos;
}

/**
 * @brief Checks a declaration the probe read: the rules of C11.
 *
 * @param sets Declaration to check.
 * @return What is wrong, or an empty string when the declaration is valid.
 */
String declarationProblem(const std::vector<CommandParameterSet>& sets)
{
    std::size_t default_count = 0;
    std::vector<String> set_names;
    for (const CommandParameterSet& set : sets) {
        if (set.is_default) {
            ++default_count;
        }
        if (!set.name.empty()) {
            if (!isDeclarationName(set.name)) {
                return String(u8"parameter set name '") + set.name + u8"' is not a single token";
            }
            const String lowered = set.name.toLower();
            if (std::ranges::find(set_names, lowered) != set_names.end()) {
                return String(u8"parameter set '") + set.name + u8"' is declared twice";
            }
            set_names.push_back(lowered);
        }
        else if (!set.is_default && sets.size() > 1) {
            return String(u8"a parameter set with several spellings must name itself");
        }

        std::vector<String> names;
        std::vector<char8_t> short_names;
        std::vector<int>    positions;
        for (const CommandParameter& parameter : set.parameters) {
            if (!isDeclarationName(parameter.name)) {
                return String(u8"parameter name '") + parameter.name + u8"' is not a single token";
            }
            if (parameter.name == u8"help" || parameter.short_name == u8'h') {
                return String(u8"'--help' and '-h' are reserved and cannot be declared") + u8" (parameter '" + parameter.name + u8"')";
            }
            if (std::ranges::find(names, parameter.name) != names.end()) {
                return String(u8"parameter '") + parameter.name + u8"' is declared twice in one set";
            }
            names.push_back(parameter.name);

            if (parameter.short_name != 0) {
                if (parameter.short_name == u8'-') {
                    return String(u8"parameter '") + parameter.name + u8"' uses '-' as its short name";
                }
                if (std::ranges::find(short_names, parameter.short_name) != short_names.end()) {
                    return String(u8"short name '-") + String(&parameter.short_name, 1) + u8"' is declared twice in one set";
                }
                short_names.push_back(parameter.short_name);
            }
            if (parameter.position >= 0) {
                if (std::ranges::find(positions, parameter.position) != positions.end()) {
                    return String(u8"position ") + String::fromUtf8(std::to_string(parameter.position)) + u8" is declared twice in one set";
                }
                positions.push_back(parameter.position);
            }
            else if (parameter.position < -1) {
                return String(u8"parameter '") + parameter.name + u8"' has an invalid position";
            }
            if (parameter.required && parameter.default_value.has_value()) {
                return String(u8"required parameter '") + parameter.name + u8"' cannot have a default";
            }
            if (parameter.default_value.has_value()) {
                CommandValue converted;
                if (!convertTypedValue(*parameter.default_value, parameter, converted)) {
                    return String(u8"default of parameter '") + parameter.name + u8"' does not match its kind";
                }
            }
            if (parameter.kind == CommandParameterKind::Choice) {
                if (parameter.choices.empty()) {
                    return String(u8"choice parameter '") + parameter.name + u8"' declares no choices";
                }
                std::vector<String> lowered_choices;
                for (const String& choice : parameter.choices) {
                    if (choice.empty()) {
                        return String(u8"parameter '") + parameter.name + u8"' declares an empty choice";
                    }
                    const String lowered = choice.toLower();
                    if (std::ranges::find(lowered_choices, lowered) != lowered_choices.end()) {
                        return String(u8"parameter '") + parameter.name + u8"' declares choice '" + choice + u8"' twice";
                    }
                    lowered_choices.push_back(lowered);
                }
            }
            else if (!parameter.choices.empty()) {
                return String(u8"parameter '") + parameter.name + u8"' declares choices but is not a choice parameter";
            }
        }
    }
    if (default_count > 1) {
        return String(u8"at most one parameter set may be the default one");
    }
    return {};
}

/**
 * @brief Checks a command's output declaration: the static half of C15.
 *
 * @param outputs Declaration to check.
 * @return What is wrong, or an empty string when the declaration is valid.
 */
String outputDeclarationProblem(std::span<const CommandOutput> outputs)
{
    std::vector<String> names;
    for (const CommandOutput& output : outputs) {
        if (!isDeclarationName(output.name)) {
            return String(u8"output name '") + output.name + u8"' is not a single token";
        }
        if (output.kind == CommandParameterKind::Choice) {
            return String(u8"output '") + output.name + u8"' cannot be a choice: an output has no list to choose from";
        }
        if (std::ranges::find(names, output.name) != names.end()) {
            return String(u8"output '") + output.name + u8"' is declared twice";
        }
        names.push_back(output.name);
    }
    return {};
}

/**
 * @brief Whether a produced value holds exactly the declared kind.
 *
 * Exact, not convertible: an output has one author - the command - writing both the declaration and the value,
 * so an integer produced for a declared number is the command contradicting itself, not a convenience for a
 * caller (a typed PARAMETER value widens an integer to a number because the caller and the declaration are
 * different authors).
 *
 * @param value Produced value.
 * @param kind  Declared kind.
 * @return true when the value holds the kind.
 */
bool valueFitsKind(const CommandValue& value, CommandParameterKind kind) noexcept
{
    switch (kind) {
    case CommandParameterKind::String:
    case CommandParameterKind::File:
    case CommandParameterKind::Directory:
    case CommandParameterKind::Choice: return value.stringValue() != nullptr;
    case CommandParameterKind::Integer: return value.integerValue() != nullptr;
    case CommandParameterKind::Double: return value.doubleValue() != nullptr;
    case CommandParameterKind::Point3d: return value.pointValue() != nullptr;
    }
    return false;
}

/**
 * @brief The text an output problem uses for the value the command actually produced.
 *
 * @param value Produced value.
 * @return A readable description, "no value" included.
 */
String producedValueLabel(const CommandValue& value)
{
    switch (value.kind()) {
    case CommandValue::Kind::None: return String(u8"no value");
    case CommandValue::Kind::String: return String(u8"text");
    case CommandValue::Kind::Integer: return String(u8"an integer");
    case CommandValue::Kind::Double: return String(u8"a number");
    case CommandValue::Kind::Point3d: return String(u8"a point");
    }
    return String(u8"a value");
}

/**
 * @brief Checks one run's result against the command's declared outputs.
 *
 * @param declared Outputs the command declares.
 * @param produced Values the result carries.
 * @return What is wrong, or an empty string when declaration and result agree.
 */
String outputsProblem(std::span<const CommandOutput> declared, std::span<const std::pair<String, CommandValue>> produced)
{
    if (const String problem = outputDeclarationProblem(declared); !problem.empty()) {
        return problem;
    }
    for (const std::pair<String, CommandValue>& entry : produced) {
        const CommandOutput* output = nullptr;
        for (const CommandOutput& candidate : declared) {
            if (candidate.name == entry.first) {
                output = &candidate;
                break;
            }
        }
        if (output == nullptr) {
            return String(u8"output '") + entry.first + u8"' is not declared";
        }
        if (!valueFitsKind(entry.second, output->kind)) {
            return String(u8"output '") + entry.first + u8"' is declared " + kindLabel(output->kind) + u8" but produced "
                 + producedValueLabel(entry.second);
        }
    }
    return {};
}

/**
 * @brief Formats one declared parameter for the usage line.
 *
 * @param parameter Parameter to describe.
 * @return A token such as `--length <number>` or `<x,y,z>?`.
 */
String parameterUsage(const CommandParameter& parameter)
{
    String text;
    if (parameter.position >= 0) {
        text = String(u8"<") + parameter.name + u8":" + parameterTypeLabel(parameter) + u8">";
    }
    else {
        text = String(u8"--") + parameter.name + u8" <" + parameterTypeLabel(parameter) + u8">";
    }
    if (parameter.kind == CommandParameterKind::Choice && !parameter.choices.empty()) {
        String choices;
        for (const String& choice : parameter.choices) {
            if (!choices.empty()) {
                choices += u8"|";
            }
            choices += choice;
        }
        text += String(u8"(") + choices + u8")";
    }
    if (!parameter.required) {
        text += u8"?";
    }
    if (parameter.default_value.has_value()) {
        text += String(u8"=") + parameter.default_value->toString();
    }
    return text;
}

/// Longest command line, in characters: the text typed into the text entry, or the argument text a
/// programmatic carrier holds (tokens / value spellings summed; the command name is not counted).
///
/// One bound for the whole line, not one per parameter: the history keeps at most maxHistoryEntries()
/// records, so a line bound also bounds the history's text, and it covers any single argument without a
/// second per-parameter rule (D12 of appfw-command-arguments.md).
constexpr std::size_t kMaxCommandLineLength = 8192;

/**
 * @brief Answers whether one invocation's argument text exceeds kMaxCommandLineLength.
 *
 * @param args What the entry carried.
 * @return true when the invocation must be refused before validation.
 */
bool exceedsCommandLineBound(const CommandArguments& args) noexcept
{
    std::size_t text_length = 0;
    for (const String& token : args.tokens()) {
        text_length += token.size();
        if (text_length > kMaxCommandLineLength) {
            return true;
        }
    }
    for (const std::pair<String, CommandValue>& entry : args.values()) {
        text_length += entry.second.toString().size();
        if (text_length > kMaxCommandLineLength) {
            return true;
        }
    }
    return false;
}

/**
 * @brief Appends the generated usage to a problem description.
 *
 * @param problem      What is wrong with the invocation.
 * @param command_name Command the usage belongs to.
 * @param sets         Declaration the usage is generated from.
 * @return The two parts, separated by a newline.
 */
String withUsage(const String& problem, const String& command_name, const std::vector<CommandParameterSet>& sets)
{
    return problem + u8"\n" + commandUsageText(command_name, sets);
}

/**
 * @brief The problem text for an invocation whose command line exceeds kMaxCommandLineLength.
 *
 * @return The translated problem, with the bound spelled out.
 */
String commandLineTooLongProblem()
{
    return formatQt(translate("appfw", "command line is longer than %1 characters"),
                    String::fromUtf8(std::to_string(kMaxCommandLineLength)));
}

/**
 * @brief Builds the refusal for an invocation whose command line exceeds kMaxCommandLineLength.
 *
 * @param command_name Command the usage belongs to.
 * @param sets         Declaration the usage is generated from.
 * @return `InvalidArguments` with the problem and the generated usage.
 */
CommandResult commandLineTooLongResult(const String& command_name, const std::vector<CommandParameterSet>& sets)
{
    return CommandResult(CommandStatus::InvalidArguments, withUsage(commandLineTooLongProblem(), command_name, sets));
}

/**
 * @brief What one invocation's validation produced.
 */
struct DeclarationValidation {
    /// Whether the invocation fits the declaration.
    bool ok = true;

    /// The canonical arguments (valid only when ok).
    CommandArguments canonical;

    /// Set the call selected, or -1 when none could be selected.
    int set_index = -1;

    /// Required parameters the call did not provide, in declaration order (the text entry asks for them).
    std::vector<String> missing_required;

    /// Candidate discriminants when `set_index` is -1.
    std::vector<String> set_names;

    /// Problem text followed by the generated usage (valid only when !ok).
    String message;
};

/**
 * @brief Validates one invocation against a declaration: the ONE function both carriers go through.
 *
 * @details
 * - Selects the parameter set (an explicit discriminant, then the default set, then the only set).
 * - Reads named tokens (`--name value`, `--name=value`, `-s value`), positional tokens and `--` the
 *   same way, then fills defaults and refuses whatever is left invalid.
 * - A typed call (`fromValues`) skips the token grammar; its values are checked against the same
 *   kinds and the same required/default rules.
 *
 * @param command_name Command the invocation names (used in the usage text only).
 * @param sets         Declaration to validate against; must not be empty.
 * @param input        What the entry point carried.
 * @return The outcome; a canonical carrier when ok, a problem plus usage otherwise.
 */
DeclarationValidation validateInvocation(const String& command_name, const std::vector<CommandParameterSet>& sets, const CommandArguments& input)
{
    DeclarationValidation result;
    const std::span<const String> tokens = input.tokens();
    const std::span<const std::pair<String, CommandValue>> values = input.values();
    const bool typed_input = !values.empty();

    const auto reject = [&](const String& problem) {
        result.ok      = false;
        result.message = withUsage(problem, command_name, sets);
        return result;
    };

    // 1. Select the parameter set. A typed call has no token grammar, so it uses the fallback.
    std::size_t consumed = 0;
    if (!typed_input) {
        for (std::size_t index = 0; index < sets.size(); ++index) {
            if (!sets[index].name.empty() && !tokens.empty() && equalsIgnoreCase(tokens[0], sets[index].name)) {
                result.set_index = static_cast<int>(index);
                consumed         = 1;
                break;
            }
        }
    }
    if (result.set_index < 0) {
        for (std::size_t index = 0; index < sets.size(); ++index) {
            if (sets[index].is_default) {
                result.set_index = static_cast<int>(index);
                break;
            }
        }
    }
    if (result.set_index < 0 && sets.size() == 1) {
        result.set_index = 0;
    }
    if (result.set_index < 0) {
        for (const CommandParameterSet& set : sets) {
            if (!set.name.empty()) {
                result.set_names.push_back(set.name);
            }
        }
        String problem{ u8"the command needs a parameter set" };
        if (!result.set_names.empty()) {
            problem += u8" (one of: ";
            for (std::size_t index = 0; index < result.set_names.size(); ++index) {
                if (index != 0) {
                    problem += u8", ";
                }
                problem += result.set_names[index];
            }
            problem += u8")";
        }
        return reject(problem);
    }

    const CommandParameterSet& set = sets[static_cast<std::size_t>(result.set_index)];

    const auto findByName = [&set](const String& name) -> const CommandParameter* {
        for (const CommandParameter& parameter : set.parameters) {
            if (parameter.name == name) {
                return &parameter;
            }
        }
        return nullptr;
    };
    const auto findByShort = [&set](char8_t short_name) -> const CommandParameter* {
        for (const CommandParameter& parameter : set.parameters) {
            if (parameter.short_name != 0 && parameter.short_name == short_name) {
                return &parameter;
            }
        }
        return nullptr;
    };

    struct Entry
    {
        const CommandParameter* parameter;
        CommandValue               value;
    };
    std::vector<Entry> provided;
    const auto         isProvided = [&provided](const String& name) {
        return std::ranges::any_of(provided, [&name](const Entry& entry) { return entry.parameter->name == name; });
    };

    // 2. Resolve what the invocation provides.
    if (typed_input) {
        // One conformance rule with document creation: a typed call is checked by the function both entry points share.
        const CheckedArguments checked = checkArguments(set, input);
        if (!checked.ok) {
            return reject(checked.problem);
        }
        result.canonical = checked.canonical;
        return result;
    }
    else {
        std::vector<const CommandParameter*> positional;
        for (const CommandParameter& parameter : set.parameters) {
            if (parameter.position >= 0) {
                positional.push_back(&parameter);
            }
        }
        std::ranges::sort(positional, [](const CommandParameter* left, const CommandParameter* right) { return left->position < right->position; });

        std::size_t next_positional = 0;
        bool        options_ended   = false;
        for (std::size_t index = consumed; index < tokens.size(); ++index) {
            const String& token = tokens[index];
            if (!options_ended && token == u8"--") {
                options_ended = true;
                continue;
            }

            // The awaited positional slot: named forms may already have filled earlier slots, so
            // advance past them before deciding whether a leading-dash token is a value.
            while (next_positional < positional.size() && isProvided(positional[next_positional]->name)) {
                ++next_positional;
            }
            const bool negative_value = !options_ended && looksLikeNumber(token) && next_positional < positional.size() && isNumericKind(positional[next_positional]->kind);

            if (!options_ended && token.size() > 2 && token[0] == u8'-' && token[1] == u8'-') {
                String            name   = token.substr(2);
                String            raw;
                const std::size_t equals = name.find(u8'=');
                if (equals != String::npos) {
                    raw  = name.substr(equals + 1);
                    name = name.substr(0, equals);
                }
                else {
                    if (index + 1 >= tokens.size()) {
                        return reject(String(u8"missing value for --") + name);
                    }
                    raw = tokens[++index];
                }
                const CommandParameter* parameter = findByName(name);
                if (parameter == nullptr) {
                    return reject(String(u8"unknown parameter --") + name);
                }
                if (isProvided(name)) {
                    return reject(String(u8"duplicate parameter --") + name);
                }
                CommandValue converted;
                if (!convertToken(raw, *parameter, converted)) {
                    return reject(String(u8"parameter --") + name + u8" expects " + parameterTypeLabel(*parameter));
                }
                provided.push_back({ parameter, converted });
                continue;
            }

            if (!options_ended && token.size() == 2 && token[0] == u8'-' && token[1] != u8'-' && !negative_value) {
                const CommandParameter* parameter = findByShort(token[1]);
                if (parameter == nullptr) {
                    return reject(String(u8"unknown parameter ") + token);
                }
                if (index + 1 >= tokens.size()) {
                    return reject(String(u8"missing value for ") + token);
                }
                if (isProvided(parameter->name)) {
                    return reject(String(u8"duplicate parameter --") + parameter->name);
                }
                const String& raw = tokens[++index];
                CommandValue  converted;
                if (!convertToken(raw, *parameter, converted)) {
                    return reject(String(u8"parameter --") + parameter->name + u8" expects " + parameterTypeLabel(*parameter));
                }
                provided.push_back({ parameter, converted });
                continue;
            }

            if (!options_ended && token.size() > 1 && token[0] == u8'-' && !negative_value) {
                // A leading-dash token is a VALUE only when it starts like a negative number and
                // the awaited positional parameter reads numbers; otherwise it is an unknown option.
                return reject(String(u8"unknown parameter ") + token);
            }

            if (next_positional >= positional.size()) {
                return reject(String(u8"unexpected argument: ") + token);
            }
            const CommandParameter* parameter = positional[next_positional++];
            CommandValue             converted;
            if (!convertToken(token, *parameter, converted)) {
                return reject(String(u8"parameter --") + parameter->name + u8" expects " + parameterTypeLabel(*parameter));
            }
            provided.push_back({ parameter, converted });
        }
    }

    // 3. Fill defaults, then report whatever required parameter is still missing.
    for (const CommandParameter& parameter : set.parameters) {
        if (isProvided(parameter.name)) {
            continue;
        }
        if (parameter.required) {
            result.missing_required.push_back(parameter.name);
            continue;
        }
        if (parameter.default_value.has_value()) {
            CommandValue converted;
            if (convertTypedValue(*parameter.default_value, parameter, converted)) {
                provided.push_back({ &parameter, converted });
            }
        }
    }
    if (!result.missing_required.empty()) {
        String problem = result.missing_required.size() == 1 ? String(u8"missing required parameter ") : String(u8"missing required parameters ");
        for (std::size_t index = 0; index < result.missing_required.size(); ++index) {
            if (index != 0) {
                problem += u8", ";
            }
            problem += String(u8"--") + result.missing_required[index];
        }
        return reject(problem);
    }

    // 4. Build the canonical form: the discriminant (unless the set is the default one), then
    //    `--name value` in declaration order, defaults included.
    std::vector<String>                          canonical_tokens;
    std::vector<std::pair<String, CommandValue>> canonical_values;
    if (!set.is_default && !set.name.empty()) {
        canonical_tokens.push_back(set.name);
    }
    for (const CommandParameter& parameter : set.parameters) {
        for (const Entry& entry : provided) {
            if (entry.parameter == &parameter) {
                canonical_tokens.push_back(String(u8"--") + parameter.name);
                canonical_tokens.push_back(entry.value.toString());
                canonical_values.emplace_back(parameter.name, entry.value);
                break;
            }
        }
    }
    result.canonical = CommandArguments(std::move(canonical_tokens), std::move(canonical_values), set.name);
    return result;
}

/**
 * @brief Instantiates a command once to read what the listing needs from it.
 *
 * The probe runs outside every lock, and a factory that returns nothing or throws still registers the command - just
 * without metadata - because its constructor may need services that are not up yet at load time. A declaration that IS
 * read but does not satisfy the rules is refused by the caller instead: a grammar that cannot be checked can only
 * produce wrong calls (C11).
 *
 * @param name    Registered name; used by the diagnostics only.
 * @param factory Factory to probe.
 * @return The metadata the listing caches; empty when the probe produced no instance.
 */
ListingMetadata listingMetadata(const String& name, const std::function<Command*()>& factory)
{
    ListingMetadata metadata;
    try {
        std::unique_ptr<Command> probe(factory());
        if (probe) {
            metadata.group            = probe->group();
            metadata.description      = probe->description();
            metadata.flags            = probe->flags();
            metadata.requirements     = probe->effectiveRequirements();
            metadata.parameter_sets   = probe->parameterSets();
            metadata.declaration_problem = declarationProblem(metadata.parameter_sets);

            // The output declaration is validated here as well, so a registered command cannot carry a table that
            // can only produce unchecked results (C15). It is not cached: nothing reads an output before the run,
            // and the run-time check reads the instance's own table (2.13).
            if (metadata.declaration_problem.empty()) {
                const std::vector<CommandOutput> outputs = probe->outputs();
                metadata.declaration_problem             = outputDeclarationProblem(outputs);
            }
        }
        else {
            VN_LOGW("Command factory returned no instance; listing metadata stays empty: {}", toUtf8View(name));
        }
    }
    catch (const std::exception& e) {
        VN_LOGW("Command factory threw during the metadata probe: {}: {}", toUtf8View(name), e.what());
    }
    catch (...) {
        VN_LOGW("Command factory threw during the metadata probe: {}", toUtf8View(name));
    }
    return metadata;
}

/**
 * @brief Builds the failure message of a command that cannot be started by name.
 *
 * The console prints this text verbatim, so it names the command and says what the
 * user can do about it instead of being a developer-facing code.
 *
 * @param name     Command (or alias) name that was refused.
 * @param disabled true when the command is registered but disabled, false when the
 *                 name is not registered at all.
 * @return The message to put in the Failed result.
 */
String refusalMessage(const String& name, bool disabled)
{
    if (disabled) {
        return formatQt(translate("appfw", "The command \"%1\" is disabled; enable it in the Command Manager."), name);
    }
    return formatQt(translate("appfw", "The command \"%1\" is not registered."), name);
}

/**
 * @brief The Cancelled result reported for a cancellation.
 */
CommandResult cancelledResult()
{
    return CommandResult(CommandStatus::Cancelled, translate("appfw", "Command cancelled"));
}

/**
 * @brief The Failed result carrying a message.
 */
CommandResult failedResult(String message)
{
    return CommandResult(CommandStatus::Failed, std::move(message));
}

/**
 * @brief Builds the Failed result reported when a command throws.
 *
 * The what() text is copied inside a try: building the result must not throw out of
 * a catch block, and an exception without a description still leaves a message the
 * UI can show.
 */
CommandResult failedResultFromException(const std::exception& e)
{
    try {
        String message = String::fromUtf8(e.what());
        if (!message.empty()) {
            return failedResult(std::move(message));
        }
    }
    catch (...) {
    }
    return failedResult(String(u8"command threw an exception"));
}

/**
 * @brief Runs a top-level execution path and turns everything it throws into a result.
 *
 * Callers are UI event handlers and detached tasks, where an escaping exception
 * would end the process instead of reaching anybody who could handle it, so this is
 * the single place where that policy lives. The body is awaited here, which means the
 * closure is copied into this coroutine's frame (the safe form of a coroutine
 * lambda: see the caveat in async_global.hpp).
 *
 * @param body Coroutine producing the outcome; called once, immediately.
 * @return The outcome, or the Failed/Cancelled result of whatever it threw.
 */
template <typename Body>
vn::async::Task<CommandResult> runGuarded(Body body)
{
    try {
        co_return co_await body();
    }
    catch (const vn::async::TaskCancelledException&) {
        co_return cancelledResult();
    }
    catch (const std::exception& e) {
        VN_LOGE("Command execution failed: {}", e.what());
        co_return failedResultFromException(e);
    }
    catch (...) {
        VN_LOGE("Command execution failed with a non-standard exception");
        co_return failedResult(String(u8"command execution failed"));
    }
}

/// Interval between two liveness checks while waiting for chains to unwind.
///
/// The wait polls instead of parking on an event: a bounded wait that abandons a
/// queued waiter would destroy a coroutine frame while the completing thread may
/// be resuming it, which the async module's lifetime contract forbids (see
/// async_global.hpp). Sleep slices keep the wait cooperative and cheap - only an
/// Exclusive takeover and shutdown ever run it.
constexpr auto kDrainPollInterval = std::chrono::milliseconds{ 5 };

/**
 * @brief Fires one CommandManager event, logging whatever a handler throws.
 *
 * Event handlers are user code, and nothing above a command (a UI handler, a
 * detached task) is required to catch: a throwing listener must not be able to
 * abort the command or tear down the process.
 *
 * @param event Event to fire (executing or executed).
 * @param owner Manager firing it.
 * @param args  Notification arguments.
 */
template <typename EventType, typename ArgsType>
void fireEvent(EventType& event, CommandManager& owner, ArgsType& args)
{
    try {
        event.trigger(owner, args);
    }
    catch (const std::exception& e) {
        VN_LOGE("Command event handler threw: {}", e.what());
    }
    catch (...) {
        VN_LOGE("Command event handler threw");
    }
}

/**
 * @brief Fires commandsChanged(), which every registry and alias mutation reports.
 *
 * Call it with no lock held: a handler is user code and may call back into the
 * manager (that is exactly what a completion refresh does).
 */
void fireCommandsChanged(CommandManager& manager)
{
    EventArgs args;
    fireEvent(manager.commandsChanged, manager, args);
}

/**
 * @brief Logs a finished execution at the level matching its outcome.
 *
 * "The request does not apply here" is a normal outcome - the user asked for something
 * the current context has nothing for - so it is logged as information, not as an error
 * (the command set a message saying what was missing).
 */
void logOutcome(const Command& command, const CommandResult& result)
{
    if (result.succeeded()) {
        VN_LOGI("Command succeeded: {}", toUtf8View(command.name()));
    }
    else if (result.status() == CommandStatus::Cancelled) {
        VN_LOGW("Command cancelled: {}", toUtf8View(command.name()));
    }
    else if (result.status() == CommandStatus::NotApplicable) {
        VN_LOGI("Command not applicable: {}: {}", toUtf8View(command.name()), toUtf8View(result.message()));
    }
    else if (result.status() == CommandStatus::InvalidArguments) {
        // A caller mistake, not a command fault: the body never ran.
        VN_LOGW("Command invocation refused: {}: {}", toUtf8View(command.name()), toUtf8View(result.message()));
    }
    else {
        VN_LOGE("Command failed: {}: {}", toUtf8View(command.name()), toUtf8View(result.message()));
    }
}

/**
 * @brief Adds or removes a name from a disabled list.
 *
 * @param list     Disabled names to update.
 * @param name     Name to add or remove.
 * @param disabled true to disable the name, false to enable it.
 * @return true when the list changed and therefore has to be persisted.
 */
bool updateDisabledList(std::vector<String>& list, const String& name, bool disabled)
{
    const auto it = std::ranges::find(list, name);
    if (disabled == (it != list.end())) {
        return false; // Already in the requested state.
    }

    if (disabled) {
        list.push_back(name);
    }
    else {
        list.erase(it);
    }
    return true;
}

/**
 * @brief Hands a user-visible message to the thread that owns the UI.
 *
 * A command that awaited a timer or an asynchronous read finishes on the thread
 * that completed it, so a report must never reach userIO() directly: the GUI
 * UserIO appends to a QWidget, which only the application thread may touch. This
 * mirrors what ConsoleLogRouter does with log records. The message is delivered
 * inline when the caller already runs on the application thread, or when there is
 * no event loop to marshal onto, so console ordering is unchanged on the common
 * path.
 *
 * @param app     Application owning the UserIO; must outlive the call.
 * @param message Message to show; an empty message is ignored.
 */
void reportToUser(Application& app, const String& message)
{
    if (message.empty()) {
        return;
    }

    UserIO* io = app.userIO();
    if (io == nullptr) {
        return;
    }

    if (MainThreadDispatcher::isMainThread() || !MainThreadDispatcher::hasEventLoop()) {
        io->putString(message);
        return;
    }

    // Dropped when the event loop stops before it gets to the task, which is the
    // right outcome during a shutdown: nobody is left to read the message.
    //
    // The call asks the live-application registry instead of carrying the pointer it captured here: the UserIO belongs
    // to the application, which may be destroyed before the queue drains, and `Application::current()` is cleared
    // before its data - the UserIO included - is released (see ~Application). A message that the queue delivers after
    // the application is gone therefore reaches nobody instead of a freed object.
    static_cast<void>(MainThreadDispatcher::postToMainThread([message = std::move(message)] {
        if (auto* app = Application::current()) {
            if (auto* io = app->userIO()) {
                io->putString(message);
            }
        }
    }));
}

} // namespace

CheckedArguments checkArguments(const CommandParameterSet& declaration, const CommandArguments& input)
{
    CheckedArguments result;

    struct Entry
    {
        const CommandParameter* parameter;
        CommandValue             value;
    };
    std::vector<Entry> provided;
    const auto         isProvided = [&provided](const String& name) {
        return std::ranges::any_of(provided, [&name](const Entry& entry) { return entry.parameter->name == name; });
    };

    // Every supplied value must name a declared parameter once and fit its kind.
    for (const auto& [name, value] : input.values()) {
        const CommandParameter* parameter = nullptr;
        for (const CommandParameter& candidate : declaration.parameters) {
            if (candidate.name == name) {
                parameter = &candidate;
                break;
            }
        }
        if (parameter == nullptr) {
            result.problem = String(u8"unknown parameter --") + name;
            return result;
        }
        if (isProvided(name)) {
            result.problem = String(u8"duplicate parameter --") + name;
            return result;
        }
        CommandValue converted;
        if (!convertTypedValue(value, *parameter, converted)) {
            result.problem = String(u8"parameter --") + name + u8" expects " + parameterTypeLabel(*parameter);
            return result;
        }
        provided.push_back({ parameter, converted });
    }

    // Fill defaults, then report whatever required parameter is still missing.
    std::vector<String> missing;
    for (const CommandParameter& parameter : declaration.parameters) {
        if (isProvided(parameter.name)) {
            continue;
        }
        if (parameter.required) {
            missing.push_back(parameter.name);
            continue;
        }
        if (parameter.default_value.has_value()) {
            CommandValue converted;
            if (convertTypedValue(*parameter.default_value, parameter, converted)) {
                provided.push_back({ &parameter, converted });
            }
        }
    }
    if (!missing.empty()) {
        String problem = missing.size() == 1 ? String(u8"missing required parameter ") : String(u8"missing required parameters ");
        for (std::size_t index = 0; index < missing.size(); ++index) {
            if (index != 0) {
                problem += u8", ";
            }
            problem += String(u8"--") + missing[index];
        }
        result.problem = std::move(problem);
        return result;
    }

    // The canonical form follows the declaration order and carries both spellings: the `--name value` tokens a text
    // entry would have written and the typed values, so a command body reading either one sees the same call.
    std::vector<String>                          canonical_tokens;
    std::vector<std::pair<String, CommandValue>> canonical_values;
    if (!declaration.is_default && !declaration.name.empty()) {
        canonical_tokens.push_back(declaration.name);
    }
    for (const CommandParameter& parameter : declaration.parameters) {
        for (const Entry& entry : provided) {
            if (entry.parameter == &parameter) {
                canonical_tokens.push_back(String(u8"--") + parameter.name);
                canonical_tokens.push_back(entry.value.toString());
                canonical_values.emplace_back(parameter.name, entry.value);
                break;
            }
        }
    }
    result.canonical = CommandArguments(std::move(canonical_tokens), std::move(canonical_values), declaration.name);
    result.ok        = true;
    return result;
}

String commandUsageText(const String& command_name, std::span<const CommandParameterSet> sets)
{
    if (sets.empty()) {
        return String(u8"usage: ") + command_name;
    }

    String usage;
    bool   first = true;
    for (const CommandParameterSet& set : sets) {
        if (first) {
            usage += String(u8"usage: ") + command_name;
            first = false;
        }
        else {
            usage += u8"\n       ";
            usage += command_name;
        }
        if (!set.name.empty()) {
            usage += u8" ";
            usage += set.name;
        }
        for (const CommandParameter& parameter : set.parameters) {
            usage += u8" ";
            usage += parameterUsage(parameter);
        }
        if (set.is_default) {
            usage += u8"  (default)";
        }
    }
    return usage;
}

/**
 * @brief One command chain: what runs together and what cancels it.
 *
 * A chain is created for each top-level execution and shared with every nested
 * child, so it carries its own call stack and its own cancellation source.
 * Chains that run at the same time (several top-level entries, e.g. a detached
 * command next to a foreground one) therefore cannot pop each other's stack
 * entries nor cancel each other's tokens: the source is only ever stopped,
 * never replaced, so a token handed out earlier always stays valid.
 */
struct CommandManager::Chain {
    /**
     * @brief Creates a chain that acts on the document its dispatch resolved.
     *
     * The target is fixed here and never changes: a child command joins the parent's chain and therefore inherits its
     * target, so one chain has one document. It is written before the chain is published (admit() inserts it under the
     * manager lock), which is why the accessor needs no lock.
     *
     * @param target_document Document the chain acts on, or nullptr for an execution with no document target.
     * @param background      true when the chain runs as a background task; fixed here with the target, because the
     *                        role belongs to the whole chain and every frame of it must agree.
     * @param declares_document true when the command declared a document target (`needs_document`); fixed here for
     *                        the same reason, and it is what `isTargetBusy()` asks. A command the GUI dispatched with
     *                        the current document but which declared no document need does not share that document,
     *                        and must not keep it from closing.
     */
    Chain(Document* target_document, bool background, bool declares_document)
      : target_document(target_document)
      , background(background)
      , declares_document(declares_document)
    {}

    /**
     * @brief Returns whether some command of this chain declared a document target.
     *
     * @return true when the chain acts on `target()` by declaration, not only by dispatch.
     */
    bool declaresDocumentTarget() const noexcept
    {
        return declares_document.load(std::memory_order_acquire);
    }

    /**
     * @brief Registers a command that starts running on this chain, and its document declaration.
     *
     * @details
     * - The flag is OR-ed, never replaced: a root that declared nothing can still run a CHILD that declares the
     *   document (a nested child is admitted without the gate), and from that moment the chain shares the document
     *   for the rest of its life. Keeping it until the chain ends is the conservative answer - the cost is a close
     *   refused a moment longer, the alternative is a document destroyed under a live frame.
     *
     * @param command           Command that starts running.
     * @param declares_document true when this frame's command declared a document target.
     */
    void enter(Command* command, bool declares_document);

    /**
     * @brief Unregisters a command that finished from the chain's stack.
     */
    void leaveStack(Command* command);

    /**
     * @brief Unregisters a finished run; the chain is thus done once none is left.
     */
    void leaveChain();

    /**
     * @brief Returns the number of commands of this chain that have not finished yet.
     */
    int liveRuns() const;

    /**
     * @brief Returns the name of the innermost running command, or an empty string when it is idle.
     *
     * The name is read under the chain's own lock: the command instance belongs to the frame that is running it and
     * disappears when that frame pops, so a caller that wants the name cannot hold the pointer instead.
     */
    String innermostName() const;

    /**
     * @brief Returns the number of commands currently on the chain's stack.
     */
    int stackSize() const;

    /**
     * @brief Returns the innermost running command, or nullptr when idle.
     */
    Command* innermost() const;

    /**
     * @brief Returns the document this chain acts on, or nullptr.
     *
     * Fixed at construction and read without a lock: the value is written before the chain is published, and a reader
     * reaches the chain only after that (see the constructor).
     *
     * @return The resolved target document, or nullptr.
     */
    Document* target() const noexcept
    {
        return target_document;
    }

    /// The document the dispatch resolved for this chain, or nullptr; fixed for the chain's lifetime.
    Document* const target_document;

    /// true when the chain's command declared a document target; fixed at construction like the target.
    ///
    /// The declaration is what makes "this chain acts on that document" true: the GUI resolves the current document
    /// into every dispatch target, so a command that declared nothing still carries one. Admission already decided
    /// from the declaration that such a command does NOT share the document; the close gate reads the same fact here
    /// so the two answers cannot disagree. OR-ed by enter(), so a nested child that declares the document is counted
    /// from the moment it starts.
    std::atomic<bool> declares_document;

    /// true when this chain runs as a background task; fixed at construction like the target.
    ///
    /// The role belongs to the CHAIN, not to a frame: a nested LongRunning child inherits it, so only a foreground
    /// chain's hosts join the foreground stack. Without that, a background task's child would drive the bar and
    /// effectively promote a task the gate decided to keep in the background (`G1`).
    bool const background;

    /// Commands of this chain that are running, innermost last (guarded by mutex).
    std::vector<Command*> commands;

    /// Commands of this chain that have not finished yet.
    ///
    /// Never smaller than commands.size(): the stack entry is popped and the run
    /// is accounted for only after the frame's progress host is gone, so zero here
    /// means the whole frame has been torn down and an Exclusive command waiting
    /// for the chain to unwind never observes a half-dead chain.
    ///
    /// Atomic because the admission gate asks "is any chain running" from inside its own critical section, at a
    /// moment when the chain it asks about may be ending on another thread: the answer is a liveness hint, and the
    /// two mutexes are never nested (see Impl::mutex).
    std::atomic<int> runs{ 0 };

    /// Cancellation source of the whole chain; stopped, never replaced.
    std::stop_source stop_source;

    /// Guards commands.
    mutable std::mutex mutex;
};

void CommandManager::Chain::enter(Command* command, bool declares_document)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (declares_document) {
        this->declares_document.store(true, std::memory_order_release);
    }
    commands.push_back(command);
    ++runs;
}

void CommandManager::Chain::leaveStack(Command* command)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (const auto it = std::ranges::find(commands, command); it != commands.end()) {
        commands.erase(it);
    }
}

void CommandManager::Chain::leaveChain()
{
    // No callback, no resume: whoever waits for this chain polls liveRuns(). The
    // caller guarantees this is the last step of the frame (stack entry and
    // progress host are already gone), so a reader that sees zero sees a settled
    // chain.
    std::lock_guard<std::mutex> lock(mutex);
    const int                   before = runs.fetch_sub(1, std::memory_order_acq_rel);
    assert(before > 0);
    static_cast<void>(before);
}

int CommandManager::Chain::liveRuns() const
{
    return runs.load(std::memory_order_acquire);
}

String CommandManager::Chain::innermostName() const
{
    std::lock_guard<std::mutex> lock(mutex);
    return commands.empty() ? String{} : commands.back()->name();
}

int CommandManager::Chain::stackSize() const
{
    std::lock_guard<std::mutex> lock(mutex);
    return static_cast<int>(commands.size());
}

Command* CommandManager::Chain::innermost() const
{
    std::lock_guard<std::mutex> lock(mutex);
    return commands.empty() ? nullptr : commands.back();
}

/**
 * @brief Private data of CommandManager.
 */
struct CommandManager::Impl {
    /**
     * @brief Creates the private data of a manager.
     *
     * @param owner Application that owns the manager (non-owning).
     */
    explicit Impl(Application* owner)
      : app(owner)
    {}

    /**
     * @brief Resolves a command name through the alias map.
     *
     * Alias targets may themselves be aliases; the walk stops at the first
     * registered command or when it revisits a name, so a cycle resolves to
     * nothing instead of looping.
     *
     * The caller must hold registry_mutex.
     *
     * @param name Command or alias name.
     * @return The canonical command name, or the unresolved name.
     */
    String resolveName(const String& name) const;

    /**
     * @brief Records that the product's exclusion matched this name.
     *
     * Takes registry_mutex itself. A repeated name is ignored, so the list stays a set in practice.
     *
     * @param name The excluded name the attempt carried.
     */
    void recordExcludedName(const String& name);

    /**
     * @brief Returns the host config manager, or nullptr when there is none.
     *
     * @return The config manager of the owning application, or nullptr.
     */
    ConfigManager* configManager() const;

    /**
     * @brief Returns the effective disabled-command preference.
     *
     * Prefers the host configuration and falls back to the process-local list when
     * the application has no config manager.
     *
     * @return Disabled command names.
     */
    std::vector<String> disabledList() const;

    /**
     * @brief Returns whether the preference marks a command name as disabled.
     *
     * @param name Command name.
     * @return true when the name is in the disabled list.
     */
    bool isDisabled(const String& name) const;

    /**
     * @brief Records the disabled-command preference.
     *
     * The caller must not hold registry_mutex: the process-local fallback takes it.
     *
     * @param name     Command name.
     * @param disabled true to add the name to the disabled list, false to remove it.
     */
    void setDisabledPreference(const String& name, bool disabled);

    /**
     * @brief Adds a chain to the live registry that cancelAll() walks.
     *
     * The caller must hold mutex. Entries whose chain already ended are dropped
     * first, so the registry stays bounded by the number of live chains.
     *
     * @param chain Chain to remember.
     */
    void rememberChain(const std::shared_ptr<Chain>& chain);

    /**
     * @brief Drops live-registry entries whose chain has ended.
     *
     * The caller must hold mutex.
     */
    void pruneChains();

    /**
     * @brief How a bounded drain wait ended.
     */
    enum class DrainOutcome
    {
        Drained,  // Every chain finished within the bound.
        TimedOut, // The bound elapsed with a chain still running.
        Cancelled // A "stop everything" request invalidated the wait.
    };

    /**
     * @brief How a takeover ended.
     */
    enum class TakeOverOutcome
    {
        TakenOver,     // Nothing is left running, the new command may start.
        StillStopping, // A predecessor outlived the bound; refuse the command.
        Cancelled      // cancelAll() arrived while waiting; refuse the command.
    };

    /// Awaits, bounded, until every given chain has no live run left.
    ///
    /// The wait is cooperative: the caller's coroutine suspends between polls
    /// instead of blocking its thread, so the chains keep the ability to unwind.
    /// It polls rather than waiting on a notification because the bound must not
    /// destroy a parked waiter (see kDrainPollInterval).
    ///
    /// @param chains   Chains to wait for; consumable, keeps them alive meanwhile.
    /// @param timeout  Upper bound for the wait.
    /// @param generation Cancellation generation the caller observed before
    ///                 starting to wait; passing it makes the wait stop early with
    ///                 DrainOutcome::Cancelled once cancelAll() bumps it. A caller
    ///                 that is itself cancelling (cancelAllAndWait) leaves it empty.
    /// @return Why the wait ended.
    vn::async::Task<DrainOutcome>
    waitChainsDrained(std::vector<std::shared_ptr<Chain>> chains, std::chrono::milliseconds timeout, std::optional<std::uint64_t> generation = std::nullopt);

    /**
     * @brief Returns a strong reference to every chain that has not ended yet.
     *
     * Must not be called with mutex held. Entries whose chain already ended are
     * dropped first, so the result is bounded by the number of live chains.
     *
     * @return Snapshot of the live chains.
     */
    std::vector<std::shared_ptr<Chain>> collectLiveChains();

    /**
     * @brief Requests cancellation of every live chain.
     *
     * This is the "stop everything" primitive: it bumps cancel_generation first (a
     * takeover waiting for chains to unwind belongs to the set of things that
     * stops) and then requests a stop on every live chain.
     *
     * @return The chains that were live when the request was made.
     */
    std::vector<std::shared_ptr<Chain>> cancelLiveChains();

    /**
     * @brief Asks every live chain to stop and waits for them to unwind.
     *
     * Taking over the foreground chain alone is not enough for the exclusivity an
     * Exclusive command asks for: a detached command keeps its own chain, so
     * cancelling only the foreground would let the new command run next to it.
     * Either every chain unwinds within the bound, or the takeover is refused
     * instead of silently overlapping.
     *
     * A takeover in progress is itself cancellable: cancelAll() bumps the
     * cancellation generation, which ends the wait right away. Without that, "stop
     * everything" (application shutdown) would still sit out the whole bound before
     * the waiting command gave up.
     *
     * @param command Command whose rights are being claimed; only used for logging.
     * @return How the takeover ended.
     */
    vn::async::Task<TakeOverOutcome> takeOverForeground(const Command& command);

    /**
     * @brief What the serialization gate decided for one command frame.
     */
    struct Admission {
        /// false when the gate refused the command; nothing was taken.
        bool admitted{ false };
        /// true when THIS frame claimed the one foreground slot (`foreground_busy`), so only this frame may release it.
        bool claimed_slot{ false };
        /// true when the frame's progress host must stay off the foreground stack: a background task, or a child of one.
        bool background{ false };
    };

    /**
     * @brief The two facts the serialization gate reads, sampled together.
     *
     * @note When boot_host is true, slot_held is false: the boot refusal answers first, so "the bar is held" is only
     *       asked - and only meaningful - once the boot half has let the command through.
     */
    struct GateState {
        /// true when a foreground host exists that no command chain explains: the startup host, or an embedder's.
        bool boot_host{ false };
        /// true when the bar is held: the foreground slot is claimed, or a running chain owns a foreground host.
        bool slot_held{ false };

        bool operator==(const GateState&) const = default;
    };

    /**
     * @brief Reads the gate facts; the caller holds the manager mutex.
     *
     * One definition of the two halves, so admission and commandAvailability() cannot disagree about which half
     * refuses (`G1`, `G5`).
     *
     * @param ambient_host_busy Whether a host is on the foreground stack.
     * @return The facts one decision is made from.
     */
    GateState gateStateLocked(bool ambient_host_busy) const;

    /**
     * @brief Reads the gate facts for a caller that does not hold the manager mutex.
     *
     * @param ambient_host_busy Whether a host is on the foreground stack.
     * @return The facts one decision is made from.
     */
    GateState gateState(bool ambient_host_busy) const;

    /**
     * @brief Subscribes the gate to the progress registry, so a host no command chain explains is announced.
     *
     * @details
     * - The gate reads a fact this manager does not create: a foreground host that no command chain explains (the
     *   startup sink, or an embedder's block of work). Its arrival and departure are therefore the one gate fact no
     *   manager event reports, and the shell's catalogue is built DURING the boot - without this announcement every
     *   item made then would stay greyed for the life of the process.
     * - The announcement is driven by the gate ANSWER, not by presence: a running command's own host push and pop are
     *   already bracketed by the claim and release announcements, so they record the same state again and stay silent.
     * - One subscription per manager, cancelled with it. The handler holds this block weakly and reads it only after
     *   the check, because the progress signal is process-wide and may be firing on another thread while the manager
     *   is torn down.
     *
     * @param owner Manager whose availabilityChanged() the handler fires.
     */
    void watchAmbientHosts(CommandManager& owner);

    /**
     * @brief Records the gate's facts and announces that availability may have moved.
     *
     * @details
     * - The gate's claim, its release and an ambient host all change the same answer, so they record and announce it
     *   through this one entry: a second spelling of "the facts moved" would let the recorded state drift from what a
     *   host watcher compares against.
     * - Called outside every lock, like every manager event; the availabilityChanged() listeners re-ask
     *   commandAvailability(), which samples the facts itself.
     *
     * @param owner Manager firing the event.
     */
    void announceGate(CommandManager& owner);

    /**
     * @brief Decides whether a command may run and gives it a chain.
     *
     * Evaluation of the serialization gate, becoming the current chain and
     * taking the gate flag happen in one critical section, so two top-level
     * commands racing on different threads cannot both pass a check whose effect
     * they only apply later. The bar fact is sampled before that section (the
     * progress registry has its own lock, which must not be nested with this
     * manager's mutex); the progress host itself is created by the caller after
     * this returns, and has to outlive the critical section anyway.
     *
     * The gate has two halves (2.3): while a startup host is current with no command holding the slot, every
     * top-level command is refused; while a command holds the slot, a new top-level command is refused iff it
     * declares a document target, and a `LongRunning` one that does not runs as a background task.
     *
     * @param flags             Flags of the command being admitted.
     * @param exclusive         Whether the command takes the foreground over the gate.
     * @param declares_document Whether the command declares a document target (`CommandRequirements`).
     * @param scope             Whether the command starts a chain or joins its parent's.
     * @param target_document   Document the chain acts on; recorded on a chain this call creates.
     * @param chain             Chain of a nested command, or an empty pointer for a
     *                          top-level one; replaced with the chain to run on.
     * @return What the gate decided; `admitted == false` means nothing was taken.
     */
    Admission admit(CommandFlags flags, bool exclusive, bool declares_document, ChainScope scope, Document* target_document, std::shared_ptr<Chain>& chain);

    /**
     * @brief Whether any command chain is running right now; the caller holds the manager mutex.
     *
     * The boot half needs it to tell a host the command layer created - a nested LongRunning child's, even when the
     * parent claimed no slot - from one nobody's chain explains (the startup host, or one an embedder created around a
     * block of work). It reads each chain's atomic run counter and never takes a chain mutex, because the two are never
     * nested.
     *
     * @return true when at least one chain has a run that has not finished.
     */
    bool anyRunningChainLocked() const;

    /**
     * @brief Reports a finished execution: outcome log, executed event, history.
     *
     * Every step is best effort. The event handlers are user code that may throw,
     * and the history record is bookkeeping, so none of it may turn a finished
     * command into a failed one.
     *
     * @param owner   Manager firing the event.
     * @param command Command that ran; must outlive the call.
     * @param args    Arguments the execution carried.
     * @param result  Outcome to report.
     */
    CommandResult report(CommandManager& owner, Command& command, const CommandArguments& args, CommandResult result);

    /**
     * @brief Appends the execution to the bounded history; best effort.
     */
    void recordHistory(const Command& command, const CommandArguments& args, const CommandResult& result);

    /// Application that owns this manager (non-owning).
    Application* app;

    /// Most recently started top-level chain: what currentCommand()/cancelCurrent() name.
    ///
    /// This is NOT necessarily the task that owns the bar: a background task admitted later replaces it here while
    /// the foreground slot stays with the older chain. A presenter that draws the bar asks ProgressHost, never this
    /// member; keeping the two facts apart is what stops "newest" from meaning "foreground" (`G1`, `G4`).
    std::shared_ptr<Chain> current_chain;

    /// Every chain that has not ended yet; cancelAll() stops them all.
    std::vector<std::weak_ptr<Chain>> live_chains;

    /// True while an admitted top-level LongRunning command holds the one foreground slot.
    ///
    /// A background task (a non-document LongRunning command admitted while the slot is held) never sets it; only the
    /// frame that claimed the slot clears it, which is what ChainGuard::holds_gate records.
    bool foreground_busy{ false };

    /// True while an admitted top-level Exclusive command has not drained.
    ///
    /// An Exclusive command is let past the busy gate on purpose - taking over the
    /// running work is what it is for - so this flag is what keeps the second one out
    /// when two of them are submitted at the same time and neither had anything to
    /// take over from. Two Exclusive commands running together is exactly the state
    /// "exclusive" forbids.
    bool exclusive_busy{ false };

    /// Bumped by every "stop everything" request (cancelAll() and cancelAllAndWait()),
    /// so a takeover that is waiting for chains to unwind can notice that the whole
    /// application changed its mind and stop waiting.
    ///
    /// Atomic because the waiters poll it without taking mutex, and it never has to
    /// be consistent with the chain snapshot: a generation change always means
    /// "abandon the wait", an extra or missing bump only costs one poll interval.
    std::atomic<std::uint64_t> cancel_generation{ 0 };

    /// Execution history: executions that ran (by value, oldest first).
    std::deque<CommandHistoryEntry> history;

    /// Registered commands by name (factory + meta class + cached metadata).
    std::map<String, RegisteredCommand> registry;

    /// Disabled commands; the fallback used when the host has no config manager.
    std::vector<String> disabled_fallback;

    /// Snapshot handler invoked before an Undoable command runs (document layer).
    std::function<void()> snapshot_handler;

    /// Command aliases (alias -> canonical command name, or another alias).
    std::map<String, String> aliases;

    /// Names the product's `excluded` list has refused (a command, an alias spelling or an alias target).
    ///
    /// Written under registry_mutex and read by unmatchedCommandPolicyNames(): it is how the boot tells an applied
    /// policy name from a typo. Duplicates are dropped, so it grows no further than the policy's own size.
    std::vector<String> excluded_attempts;

    /// Guards current_chain, live_chains, foreground_busy, history and snapshot_handler,
    /// i.e. everything a running command reads or writes through this manager.
    /// Critical sections here are short: no user code (factory, command, event
    /// handler) runs while it is held. It is also never held together with
    /// Chain::mutex, and never with the progress registry lock behind
    /// ProgressHost::foregroundHost() (admit samples it before entering, and the
    /// progress host is built after leaving): the few sites that need both take them
    /// one after the other, releasing the first before taking the second.
    mutable std::mutex mutex;

    /// Guards registry, aliases and excluded_attempts.
    /// Leaf lock: never taken while another lock of this manager is held, and no
    /// user code (factory, command, event handler) runs while it is held.
    mutable std::mutex registry_mutex;

    /// Guards handlers the process-wide progress signal may still be running while this block is destroyed.
    ///
    /// The signal outlives the manager and fires from any thread; the handler checks this token before touching
    /// anything, the same lifetime rule CommandBinding follows.
    std::shared_ptr<int> lifetime{ std::make_shared<int>(0) };

    /// Ambient foreground-host subscription; cancelled with this block (see watchAmbientHosts()).
    Connection ambient_host_changed;

    /// The gate's facts at the last announcement, so a host event only announces when the ANSWER moved; guarded by
    /// mutex. Written by announceGate() and watchAmbientHosts().
    GateState reported_gate;
};

void CommandManager::Impl::rememberChain(const std::shared_ptr<Chain>& chain)
{
    pruneChains();
    live_chains.push_back(chain);
}

void CommandManager::Impl::pruneChains()
{
    std::erase_if(live_chains, [](const std::weak_ptr<Chain>& chain) { return chain.expired(); });
}

std::vector<std::shared_ptr<CommandManager::Chain>> CommandManager::Impl::collectLiveChains()
{
    std::vector<std::shared_ptr<Chain>> chains;
    std::lock_guard<std::mutex>         lock(mutex);
    pruneChains();
    chains.reserve(live_chains.size());
    for (const auto& weak : live_chains) {
        if (auto chain = weak.lock()) {
            chains.push_back(std::move(chain));
        }
    }
    return chains;
}

std::vector<std::shared_ptr<CommandManager::Chain>> CommandManager::Impl::cancelLiveChains()
{
    // Bumped before the snapshot: a takeover that is waiting for chains to unwind
    // belongs to the set of things "stop everything" stops, and it notices through
    // the generation.
    cancel_generation.fetch_add(1, std::memory_order_relaxed);

    std::vector<std::shared_ptr<Chain>> chains = collectLiveChains();
    for (const auto& chain : chains) {
        chain->stop_source.request_stop();
    }
    return chains;
}

vn::async::Task<CommandManager::Impl::DrainOutcome>
CommandManager::Impl::waitChainsDrained(std::vector<std::shared_ptr<Chain>> chains, std::chrono::milliseconds timeout, std::optional<std::uint64_t> generation)
{
    if (chains.empty()) {
        co_return DrainOutcome::Drained;
    }

    const auto deadline = std::chrono::steady_clock::now() + timeout;
    for (;;) {
        const bool drained = std::ranges::none_of(chains, [](const std::shared_ptr<Chain>& chain) { return chain->liveRuns() > 0; });
        if (drained) {
            co_return DrainOutcome::Drained;
        }
        // Checked after the liveness check: a chain that finished while the
        // stop-everything request came in is a success, not an abort.
        if (generation.has_value() && cancel_generation.load(std::memory_order_relaxed) != *generation) {
            co_return DrainOutcome::Cancelled;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            co_return DrainOutcome::TimedOut;
        }
        co_await vn::async::sleepFor(kDrainPollInterval);
    }
}

vn::async::Task<CommandManager::Impl::TakeOverOutcome> CommandManager::Impl::takeOverForeground(const Command& command)
{
    std::vector<std::shared_ptr<Chain>> chains = collectLiveChains();

    // Every live chain is cancelled, not just the foreground one: a chain that a
    // detached command owns is invisible to the foreground but would still run
    // next to the new command, which is exactly what Exclusive forbids.
    bool any_live = false;
    for (const auto& chain : chains) {
        if (chain->liveRuns() > 0) {
            any_live = true;
        }
        chain->stop_source.request_stop();
    }

    if (!any_live) {
        co_return TakeOverOutcome::TakenOver;
    }

    // Sampled after the stop request, so a cancelAll() that arrives from here on is
    // observed as a new generation and aborts the wait.
    const std::uint64_t generation = cancel_generation.load(std::memory_order_relaxed);
    switch (co_await waitChainsDrained(std::move(chains), CommandManager::exclusiveDrainTimeout(), generation)) {
    case DrainOutcome::Drained: co_return TakeOverOutcome::TakenOver;
    case DrainOutcome::Cancelled:
        VN_LOGW("Exclusive command cancelled while waiting for the running chain: {}", toUtf8View(command.name()));
        co_return TakeOverOutcome::Cancelled;
    case DrainOutcome::TimedOut: break;
    }

    VN_LOGE("Exclusive command rejected: a running chain did not stop within the drain bound: {}", toUtf8View(command.name()));
    co_return TakeOverOutcome::StillStopping;
}

bool CommandManager::Impl::anyRunningChainLocked() const
{
    return std::ranges::any_of(live_chains, [](const std::weak_ptr<Chain>& weak) {
        const std::shared_ptr<Chain> chain = weak.lock();
        return chain != nullptr && chain->liveRuns() > 0;
    });
}

CommandManager::Impl::GateState CommandManager::Impl::gateStateLocked(bool ambient_host_busy) const
{
    GateState gate;
    gate.boot_host = ambient_host_busy && !anyRunningChainLocked();
    gate.slot_held = !gate.boot_host && (foreground_busy || ambient_host_busy);
    return gate;
}

CommandManager::Impl::GateState CommandManager::Impl::gateState(bool ambient_host_busy) const
{
    std::lock_guard<std::mutex> lock(mutex);
    return gateStateLocked(ambient_host_busy);
}

void CommandManager::Impl::watchAmbientHosts(CommandManager& owner)
{
    {
        // The state the manager is built in is the state the gate is in now; nothing is announced yet - a listener
        // that exists asks on its own first evaluation.
        const bool                  ambient = vn::appfw::ProgressHost::hasForegroundHost();
        std::lock_guard<std::mutex> lock(mutex);
        reported_gate = gateStateLocked(ambient);
    }

    CommandManager* const manager = &owner;
    std::weak_ptr<int>    alive   = lifetime;

    ambient_host_changed = vn::appfw::ProgressHost::changed().connect([this, manager, alive] {
        if (alive.expired()) {
            return; // The manager is gone; the signal outlived it by one firing.
        }

        // Sampled before the critical section, like admit() does: the progress registry has its own lock and is never
        // nested under this manager's mutex.
        const bool ambient = vn::appfw::ProgressHost::hasForegroundHost();
        bool       moved   = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            const GateState             state = gateStateLocked(ambient);
            moved                             = !(state == reported_gate);
            reported_gate                     = state;
        }

        if (moved) {
            // Outside the lock, like every manager event: a listener re-asks commandAvailability().
            manager->notifyAvailabilityChanged();
        }
    });
}

void CommandManager::Impl::announceGate(CommandManager& owner)
{
    {
        const bool                  ambient = vn::appfw::ProgressHost::hasForegroundHost();
        std::lock_guard<std::mutex> lock(mutex);
        reported_gate = gateStateLocked(ambient);
    }
    owner.notifyAvailabilityChanged();
}

CommandManager::Impl::Admission CommandManager::Impl::admit(CommandFlags flags, bool exclusive, bool declares_document, ChainScope scope,
                                                            Document* target_document, std::shared_ptr<Chain>& chain)
{
    if (scope == ChainScope::Nested) {
        if (!chain) {
            // A nested command always arrives with its parent's chain; keep a
            // private one instead of dereferencing nothing.
            chain = std::make_shared<Chain>(target_document, /*background=*/false, declares_document);
        }
        // A child's host belongs on its parent's chain, and so does its ROLE: the chain root claimed the slot (or did
        // not), and the child must not undo that. The slot itself is per chain root, not per frame.
        return Admission{ true, false, chain->background };
    }

    // Sampled before the critical section: the progress registry has its own lock, and taking it while this manager's
    // mutex is held would nest the two (the manager never calls out under its own lock). The ambient fact only
    // complements the gate flag; the decision itself is still one atomic step with the flag update below.
    const bool ambient_host_busy = vn::appfw::ProgressHost::hasForegroundHost();
    const bool long_running      = testFlag(flags, CommandFlags::LongRunning);

    bool claimed_slot = false;
    bool background   = false;
    {
        std::lock_guard<std::mutex> lock(mutex);

        // The gate's two facts, read in the same critical section that claims the slot. The boot half is a foreground
        // host no command chain explains: the startup host (or one an embedder created around a block of work), whose
        // serving beat owns the application - every top-level command waits, an Exclusive one included, because taking
        // over from a boot is not a thing a command can ask for. The chain check is what keeps a nested LongRunning
        // child's host - a command the manager DID create, even when its parent claimed no slot - from being mistaken
        // for a boot. The command half is any other foreground host or claimed slot: the bar is held.
        const GateState gate = gateStateLocked(ambient_host_busy);
        if (gate.boot_host) {
            return Admission{};
        }

        if (exclusive) {
            // One Exclusive command at a time; see exclusive_busy. A command that took
            // over another Exclusive one is fine: that one drained before this check. An
            // Exclusive command bypasses the command half below on purpose - taking the
            // slot over is what it is for - but not the boot half above.
            if (exclusive_busy) {
                return Admission{};
            }
            exclusive_busy = true;
        }
        else if (gate.slot_held) {
            // The command half: the slot is held, so a second command waits iff it declares a document target. The
            // criterion is "shares the document", not "modifies it" - a read of a model being mutated in place is a
            // data race too. Everything else is admitted, and a LongRunning one runs beside the slot holder.
            if (declares_document) {
                return Admission{};
            }
            background = long_running;
        }

        chain         = std::make_shared<Chain>(target_document, background, declares_document);
        current_chain = chain;
        rememberChain(chain);
        if (long_running && !background) {
            foreground_busy = true;
            claimed_slot    = true;
        }
    }

    return Admission{ true, claimed_slot, background };
}

CommandResult CommandManager::Impl::report(CommandManager& owner, Command& command, const CommandArguments& args, CommandResult result)
{
    // The one funnel every run's result passes through - the normal end and the nested-cancellation report alike -
    // so this is where the declared outputs are checked: the caller, the executed event and the history never see a
    // result the command's own declaration contradicts (C15, R13). The checked result is RETURNED for the same
    // reason: a caller and an event handler disagreeing about how a run ended would be two answers to one question.
    const std::vector<CommandOutput> declared = command.outputs();
    if (const String problem = outputsProblem(declared, result.outputs()); !problem.empty()) {
        VN_LOGE("Command '{}' produced outputs its declaration does not allow: {}", toUtf8View(command.name()), toUtf8View(problem));
        result = failedResult(String(u8"command '") + command.name() + u8"' produced an invalid result: " + problem);
    }

    logOutcome(command, result);

    CommandExecutedEventArgs event_args(&command, result, args);
    fireEvent(owner.executed, owner, event_args);

    recordHistory(command, args, result);
    return result;
}

void CommandManager::Impl::recordHistory(const Command& command, const CommandArguments& args, const CommandResult& result)
{
    // The execution is recorded by value: the command instance is owned by the caller
    // and is destroyed as soon as the execution finishes, so keeping a pointer to it
    // would leave the history dangling. The snapshot is built before the lock is
    // taken - name(), toString() and getType() are command/argument code, and no user callback runs while
    // this manager's lock is held - and a record that cannot be built or appended is
    // only logged, never reported.
    try {
        // The payload is deliberately not retained: the history answers "what ran and how did it
        // end", and keeping the std::any or the declared outputs would hold up to maxHistoryEntries()
        // command results - possibly large buffers - alive for the lifetime of the manager.
        const CommandHistoryEntry   entry{ command.name(), args.toString(), command.getType(), CommandResult(result.status(), result.message()) };
        std::lock_guard<std::mutex> lock(mutex);
        if (history.size() >= CommandManager::maxHistoryEntries()) {
            history.pop_front();
        }
        history.push_back(entry);
    }
    catch (const std::exception& e) {
        VN_LOGE("Failed to record the execution history: {}", e.what());
    }
    catch (...) {
        VN_LOGE("Failed to record the execution history");
    }
}

String CommandManager::Impl::resolveName(const String& name) const
{
    // A spelling has one meaning: registration refuses a command and an alias that share one, so the command-first
    // order here only keeps the answer total for a registry state the public API cannot produce.
    if (registry.find(name) != registry.end()) {
        return name;
    }

    // Aliases may point at other aliases, so keep walking until a registered
    // command shows up. visited bounds the walk: a cycle (a -> b -> a) stops at
    // the repeated name, which no longer resolves and is reported as such.
    std::vector<String> visited;
    String              current = name;
    while (true) {
        const auto it = aliases.find(current);
        if (it == aliases.end()) {
            return current;
        }
        if (std::ranges::find(visited, current) != visited.end()) {
            return current;
        }
        visited.push_back(current);
        current = it->second;
        if (registry.find(current) != registry.end()) {
            return current;
        }
    }
}

void CommandManager::Impl::recordExcludedName(const String& name)
{
    std::lock_guard<std::mutex> lock(registry_mutex);
    if (std::ranges::find(excluded_attempts, name) == excluded_attempts.end()) {
        excluded_attempts.push_back(name);
    }
}

ConfigManager* CommandManager::Impl::configManager() const
{
    return app != nullptr ? app->configManager() : nullptr;
}

std::vector<String> CommandManager::Impl::disabledList() const
{
    if (ConfigManager* cfg = configManager(); cfg != nullptr) {
        return cfg->getStringArray(CommandManager::disabledConfigKey());
    }

    std::lock_guard<std::mutex> lock(registry_mutex);
    return disabled_fallback;
}

bool CommandManager::Impl::isDisabled(const String& name) const
{
    const std::vector<String> list = disabledList();
    return std::ranges::find(list, name) != list.end();
}

void CommandManager::Impl::setDisabledPreference(const String& name, bool disabled)
{
    if (ConfigManager* cfg = configManager(); cfg != nullptr) {
        std::vector<String> list = cfg->getStringArray(CommandManager::disabledConfigKey());
        if (updateDisabledList(list, name, disabled)) {
            cfg->setStringArray(CommandManager::disabledConfigKey(), list);
        }
        return;
    }

    // No host configuration: keep the preference for this process only.
    std::lock_guard<std::mutex> lock(registry_mutex);
    updateDisabledList(disabled_fallback, name, disabled);
}

/**
 * @brief Private implementation of CommandExecutionContext.
 */
class CommandManager::Context : public CommandExecutionContext {
  public:
    /**
     * @brief Builds the context of one execution frame.
     *
     * @param manager        Owner of the registry and the gate.
     * @param chain          Chain this frame joined.
     * @param admission      Facts the gate evaluated.
     * @param args           Arguments of this execution.
     * @param progress_host  Host this execution reports into: its own for a task, the ancestor's for a stage.
     * @param portion        Portion of that host's scale a STAGE reports into; nullptr when this execution owns the
     *                       whole scale.
     * @param after_frame    Continuations to run once this frame is no longer live; owned by the frame.
     */
    Context(CommandManager* manager, std::shared_ptr<Chain> chain, const CommandAvailabilityContext& admission,
            const CommandArguments& args, ProgressHost* progress_host, progress::ProgressRange* portion,
            std::vector<std::function<void()>>* after_frame)
      : manager_(manager)
      , chain_(std::move(chain))
      , admission_(admission)
      , arguments_(args)
      , progress_host_(progress_host)
      , portion_(portion)
      , after_frame_(after_frame)
    {}

    Application* application() const override
    {
        return manager_->application();
    }

    std::stop_token stopToken() const override
    {
        return chain_->stop_source.get_token();
    }

    bool isCancelled() const override
    {
        return chain_->stop_source.stop_requested();
    }

    vn::async::Task<CommandResult> executeChild(const String& name) override
    {
        // One question before any child shape: may this frame start a child named @p name?
        if (const auto refusal = beginChild(name); refusal.has_value()) {
            co_return failedResult(*refusal);
        }
        ChildGuard child_guard{ &child_running_ };

        // A child by name is a NAME entry: it validates against the child's declaration exactly like
        // the top-level name and text entries, and never prompts (the parent is already running).
        // Its factory exception becomes a Failed outcome inside the funnel, not an exception in the
        // parent's frame.
        co_return co_await manager_->executeRegisteredCommand(String(name), CommandArguments{}, chain_, ChainScope::Nested, admission_.target, /*prompt_missing=*/false);
    }

    vn::async::Task<CommandResult> executeChild(const String& name, const CommandArguments& args) override
    {
        // Arguments do not buy a second child: the same one question as the no-argument overload.
        if (const auto refusal = beginChild(name); refusal.has_value()) {
            co_return failedResult(*refusal);
        }
        ChildGuard child_guard{ &child_running_ };

        // The same NAME entry as the overload above, carrying the parent's values: the child's
        // declaration validates them before the factory runs, a missing parameter answers
        // InvalidArguments instead of a prompt (C7), and the child reports itself under its own name.
        // `args` is copied into the child frame before this call returns, so a temporary is safe.
        co_return co_await manager_->executeRegisteredCommand(String(name), args, chain_, ChainScope::Nested, admission_.target, /*prompt_missing=*/false);
    }

    vn::async::Task<CommandResult> executeChild(const String& name, const CommandArguments& args, progress::ProgressRange portion) override
    {
        if (const auto refusal = beginChild(name); refusal.has_value()) {
            co_return failedResult(*refusal);
        }
        ChildGuard child_guard{ &child_running_ };

        // The stage shape: the same registration, validation and history as the task overload, and ONE difference -
        // the child reports inside `portion` of THIS execution's scale instead of owning a host. `progress_host_` is
        // the host the portion belongs to, which is this frame's own host for a task and the inherited one for a stage,
        // so a stage of a stage still names the line the presenter draws.
        co_return co_await manager_->executeRegisteredCommand(String(name), args, chain_, ChainScope::Nested, admission_.target,
                                                              /*prompt_missing=*/false, std::move(portion), progress_host_);
    }

    vn::async::Task<CommandResult> executeChild(std::unique_ptr<Command> command) override
    {
        if (command == nullptr) {
            co_return failedResult(String(u8"Command is null"));
        }

        // The null check comes first because it is the more specific fact and only a real instance has a name to
        // report; the child-start question is the same one every overload asks.
        if (const auto refusal = beginChild(command->name()); refusal.has_value()) {
            co_return failedResult(*refusal);
        }
        ChildGuard child_guard{ &child_running_ };

        // The same back door rule the top-level instance entry applies: only a name that is
        // registered and disabled is refused, so a command the user disabled cannot be run
        // under that name through a parent either. An instance carries its own fields and is
        // never parsed, so a declared command is worth a warning: its values are not filled.
        const std::optional<CommandManager::RegisteredCommandSnapshot> registered = manager_->lookupRegisteredCommand(command->name());
        if (registered.has_value() && !registered->enabled) {
            VN_LOGI("Command '{}' is disabled; refusing the nested caller-supplied instance", toUtf8View(command->name()));
            co_return failedResult(refusalMessage(command->name(), /*disabled=*/true));
        }
        if (registered.has_value() && !registered->parameter_sets.empty()) {
            VN_LOGW("Command '{}' declares parameters but was invoked by instance; its values are not parsed", toUtf8View(command->name()));
        }

        // The parameter lives in this frame, so the child stays alive for its whole execution and
        // is destroyed when this coroutine returns.
        co_return co_await manager_->executeCommandAsyncImpl(command.get(), chain_, ChainScope::Nested, admission_.target, CommandArguments{});
    }

    const CommandTarget& target() const override
    {
        // The target is the admission value's layer, not a second copy: the gate and the body read one object.
        return admission_.target;
    }

    CommandAvailabilityContext admission() const override
    {
        // The exact value the gate evaluated, so the body cannot see a recomputed interactive answer.
        return admission_;
    }

    const CommandArguments& arguments() const override
    {
        return arguments_;
    }

    OperationProgress progress() const override
    {
        // The host this execution reports into, plus the portion when it is a stage. A background task answers its own
        // registered host, never the one that drives the bar; a stage answers its ancestor's host and only the share it
        // was given. The narrow surface is what a command may use, so it cannot promote a host even by mistake.
        return OperationProgress(progress_host_, portion_);
    }

    void afterExecution(std::function<void()> continuation) override
    {
        if (continuation && after_frame_ != nullptr) {
            after_frame_->push_back(std::move(continuation));
        }
    }

  private:
    /**
     * @brief Claims the one live-child slot for a child named @p name, or answers why the child cannot start.
     *
     * @details
     * - Two rules, one call, one answer: a frame runs at most ONE child at a time (the chain is a stack and the bar is
     *   a breadcrumb, so two live children would be recorded as one nested inside the other, and two bands carved from
     *   one scale could interleave their reporting), and the chain's budget bounds the nesting, so a self-nesting
     *   command exhausts the chain and never the process's coroutine frames.
     * - The parent awaits a child anyway, so refusing costs nothing a correct command needs.
     * - A refusal leaves the slot free; a claim must be released by ChildGuard when the child returns, whatever the
     *   outcome.
     *
     * @param name Name of the child, for the refusal log line.
     * @return The refusal sentence, or nothing when the child may start (the mark is then set).
     */
    std::optional<String> beginChild(const String& name)
    {
        if (child_running_) {
            return String(u8"A child command is already running; await it before starting another");
        }
        if (chain_->stackSize() >= CommandManager::maxChainDepth()) {
            VN_LOGE("Command nesting is too deep; refusing child command: {}", toUtf8View(name));
            return String(u8"Command nesting is too deep");
        }
        child_running_ = true;
        return std::nullopt;
    }

    /**
     * @brief Clears the "a child is running" mark when the child returns, whatever the outcome.
     */
    struct ChildGuard
    {
        bool* running;
        ~ChildGuard()
        {
            *running = false;
        }
    };

    CommandManager*        manager_;
    std::shared_ptr<Chain> chain_;

    // The facts this execution was admitted against, as evaluated. One value owns the target (see CommandTarget),
    // so admission() and target() cannot describe two different dispatches.
    CommandAvailabilityContext admission_;

    // Tokens the dispatch carried. Aliases the execution frame's copy, which outlives this
    // context and the command's execute() call; the context never owns or modifies them.
    const CommandArguments& arguments_;

    // The progress host this execution reports into, destroyed after the Context (the frame declares it first). It is
    // this frame's own host for a task, and the inherited ancestor's host for a stage; null when the execution has no
    // scale to report into at all (a command that is not LongRunning and is not a stage). Borrowed for the context's
    // whole life.
    ProgressHost* progress_host_;

    // The share of progress_host_'s scale a STAGE reports into; null when this execution owns the whole scale. The
    // cell lives in the frame that carved it (this context's own frame for a nested stage, the ancestor's for a task),
    // so the surface's one-shot read cannot outlive it.
    progress::ProgressRange* portion_;

    // Continuations registered through afterExecution(), owned by this frame and run after its run is released. Pushed
    // from the command's own execution (one logical writer), read once at the end of the frame.
    std::vector<std::function<void()>>* after_frame_;

    // true while a child started by this execution has not returned; see startChild().
    bool child_running_ = false;
};

CommandManager::CommandManager(Application* app)
  : d(new Impl(app))
{
    d->watchAmbientHosts(*this);
}

CommandManager::~CommandManager()
{
    // Nothing is cancelled or awaited here on purpose: blocking a destructor on
    // coroutines unwinding would deadlock whenever a command needs the thread being
    // torn down to make progress. The host establishes that precondition with
    // cancelAllAndWait() (Application::shutdown() does); violating it is reported
    // rather than passed over silently, because the live frames still point at this
    // manager (ChainGuard::impl) and at the chains (Context::manager_) and would resume
    // into freed memory.
    std::vector<std::weak_ptr<Chain>> live;
    {
        std::lock_guard<std::mutex> lock(d->mutex);
        live = d->live_chains;
    }

    // Checked outside the manager mutex: liveRuns() is an atomic read, so this does not hold the chain's own mutex
    // while the manager's is held (the two are never nested).
    const bool still_running = std::ranges::any_of(live, [](const std::weak_ptr<Chain>& weak) {
        const std::shared_ptr<Chain> chain = weak.lock();
        return chain != nullptr && chain->liveRuns() > 0;
    });

    if (still_running) {
        VN_LOGW("CommandManager destroyed while command chains are still running");
    }
}

raw_ptr<Application> CommandManager::application() const noexcept
{
    return d->app;
}

CommandResult CommandManager::executeCommandAndWait(Command* command, const CommandTarget& target)
{
    return executeCommandAsync(command, target).result();
}

CommandResult CommandManager::executeCommandAndWait(const String& name, const CommandTarget& target)
{
    return executeCommandAsync(name, target).result();
}

CommandResult CommandManager::executeCommandAndWait(const String& name, const CommandArguments& args, const CommandTarget& target)
{
    return executeCommandAsync(name, args, target).result();
}

vn::async::Task<CommandResult> CommandManager::executeCommandAsync(Command* command, const CommandTarget& target)
{
    // The disabled-instance check is inside the funnel on purpose: it calls
    // command->name() (user code) and copies the name (allocates).
    return runGuarded([this, command, target]() -> vn::async::Task<CommandResult> {
        // A caller-supplied instance runs under its own name, so it must not become
        // a back door around a disabled registration. An instance whose name is not
        // registered (a private command built on the spot) is the caller's business
        // and runs as before.
        const String command_name = command != nullptr ? command->name() : String{};
        if (command != nullptr) {
            const std::optional<RegisteredCommandSnapshot> registered = lookupRegisteredCommand(command_name);
            if (registered.has_value() && !registered->enabled) {
                VN_LOGI("Command '{}' is disabled; refusing the caller-supplied instance", toUtf8View(command_name));
                co_return failedResult(refusalMessage(command_name, /*disabled=*/true));
            }
            // The instance entry bypasses parsing (C7): the fields the caller filled ARE the values,
            // so a declaration neither validates nor fills defaults here. The warning is the only
            // signal a declared command gets when it is run through this entry.
            if (registered.has_value() && !registered->parameter_sets.empty()) {
                VN_LOGW("Command '{}' declares parameters but was invoked by instance; its values are not parsed", toUtf8View(command_name));
            }
        }

        co_return co_await executeCommandAsyncImpl(command, /*chain=*/{}, ChainScope::TopLevel, target, CommandArguments{});
    });
}

vn::async::Task<CommandResult> CommandManager::executeCommandAsync(std::unique_ptr<Command> command, const CommandTarget& target)
{
    if (!command) {
        co_return failedResult(translate("appfw", "No command was given."));
    }

    // The instance lives in this coroutine's frame, which is still alive while the borrowed-pointer entry awaits the
    // execution: that is what turns "the pointer outlives the task" into a rule the caller does not have to follow.
    co_return co_await executeCommandAsync(command.get(), target);
}

vn::async::Task<CommandResult> CommandManager::executeCommandAsync(const String& name, const CommandTarget& target)
{
    // The copy happens here, while the caller's argument is still alive: the task is
    // lazy, so a coroutine that held a reference to name would read a destroyed
    // temporary when the caller awaits it later.
    return executeNamedCommand(String(name), CommandArguments{}, target, /*prompt_missing=*/false);
}

vn::async::Task<CommandResult> CommandManager::executeCommandAsync(const String& name, const CommandArguments& args, const CommandTarget& target)
{
    // Same reason as the overload above: both the name and the arguments are copied into
    // the task before this returns, so temporaries at the call site stay safe.
    return executeNamedCommand(String(name), args, target, /*prompt_missing=*/false);
}

vn::async::Task<CommandResult> CommandManager::executeCommandLineAsync(const String& line, const CommandTarget& target)
{
    // Splitting happens here, in the one text entry point; the command name is the first
    // token and everything after it is carried to the same validating dispatch the name
    // entries use. This function is not a coroutine on purpose: it hands the copies to
    // executeNamedCommand(), which owns them.
    //
    // This is also the ONE entry that may ask for what a declared command is missing: the
    // text entry is the interactive shape, and every programmatic entry answers
    // InvalidArguments instead of blocking on a terminal that may not be there.
    //
    // The line is bounded BEFORE it is split: an over-long line is a caller error, and refusing it here
    // also keeps the tokeniser from materialising millions of tokens for input that can never run (C14).
    if (line.size() > kMaxCommandLineLength) {
        return runGuarded([]() -> vn::async::Task<CommandResult> {
            co_return CommandResult(CommandStatus::InvalidArguments, commandLineTooLongProblem());
        });
    }

    std::vector<String> tokens = tokenizeCommandLine(line);
    if (tokens.empty()) {
        return runGuarded([]() -> vn::async::Task<CommandResult> { co_return failedResult(translate("appfw", "No command was given.")); });
    }

    // `help [command]` is a HOST query, not a registry entry: it is answered here, from the registration
    // cache, so it never instantiates a command (R9), never enters history and works before anything is
    // registered. A command actually registered under the name `help` keeps the name and wins.
    if (equalsIgnoreCase(tokens.front(), u8"help") && !lookupRegisteredCommand(tokens.front()).has_value()) {
        return runGuarded([this, tokens = std::move(tokens)]() -> vn::async::Task<CommandResult> {
            if (tokens.size() >= 2) {
                if (const std::optional<String> usage = commandUsage(tokens[1]); usage.has_value()) {
                    co_return CommandResult(CommandStatus::Success, *usage);
                }
                co_return failedResult(formatQt(translate("appfw", "The command \"%1\" is not registered."), tokens[1]));
            }

            String index{ u8"usage: help [command]\ncommands: " };
            bool   first_name = true;
            for (const String& registered_name : names()) {
                if (!first_name) {
                    index += u8", ";
                }
                index += registered_name;
                first_name = false;
            }
            co_return CommandResult(CommandStatus::Success, index);
        });
    }

    String name = std::move(tokens.front());
    tokens.erase(tokens.begin());
    return executeNamedCommand(std::move(name), CommandArguments(std::move(tokens)), target, /*prompt_missing=*/true);
}

vn::async::Task<CommandResult> CommandManager::executeNamedCommand(String name, CommandArguments args, const CommandTarget& target, bool prompt_missing)
{
    return runGuarded([this, name = std::move(name), args = std::move(args), target, prompt_missing]() mutable -> vn::async::Task<CommandResult> {
        co_return co_await executeRegisteredCommand(std::move(name), std::move(args), /*chain=*/{}, ChainScope::TopLevel, target, prompt_missing);
    });
}

std::optional<CommandManager::RegisteredCommandSnapshot> CommandManager::lookupRegisteredCommand(const String& name) const
{
    std::lock_guard<std::mutex> lock(d->registry_mutex);
    const auto                  it = d->registry.find(d->resolveName(name));
    if (it == d->registry.end() || !it->second.factory) {
        return std::nullopt;
    }

    RegisteredCommandSnapshot snapshot;
    snapshot.factory        = it->second.factory;
    snapshot.enabled        = it->second.enabled;
    snapshot.parameter_sets = it->second.parameter_sets;
    return snapshot;
}

vn::async::Task<CommandResult>
CommandManager::executeRegisteredCommand(String name, CommandArguments args, std::shared_ptr<Chain> chain, ChainScope scope, CommandTarget target, bool prompt_missing,
                                        std::optional<progress::ProgressRange> portion, ProgressHost* progress_owner)
{
    const std::optional<RegisteredCommandSnapshot> registered = lookupRegisteredCommand(name);
    if (!registered.has_value()) {
        co_return failedResult(refusalMessage(name, /*disabled=*/false));
    }
    // A command the user disabled is a different situation from a name that was never
    // registered: it can be re-enabled in the command manager.
    if (!registered->enabled) {
        co_return failedResult(refusalMessage(name, /*disabled=*/true));
    }

    // The command line is bounded before anything else reads it: an over-long line is a malformed
    // invocation, so it answers InvalidArguments with the usage and never reaches the command, the
    // history or the events (C14). Declared and undeclared commands are treated alike, because the
    // bound belongs to the framework, not to a declaration.
    if (exceedsCommandLineBound(args)) {
        co_return commandLineTooLongResult(name, registered->parameter_sets);
    }

    // `--help` / `-h` as the FIRST argument token answers the generated usage instead of running the
    // command (C11 reserves the spelling for exactly this). It is answered from the registration cache
    // before the factory runs (R9), and `--` suppresses it - the first token is then `--` and `-h` after
    // it is an ordinary positional value.
    if (!args.tokens().empty()) {
        const String& first = args.tokens().front();
        if (first == u8"--help" || first == u8"-h") {
            const std::optional<String> usage = commandUsage(name);
            co_return CommandResult(CommandStatus::Success, usage.value_or(refusalMessage(name, /*disabled=*/false)));
        }
    }

    CommandArguments canonical = std::move(args);
    if (!registered->parameter_sets.empty() || !canonical.values().empty()) {
        // The declaration is checked BEFORE the factory runs: a malformed invocation answers
        // InvalidArguments with no instance, no history entry and no executing/executed event (C8).
        DeclarationValidation validation;
        if (registered->parameter_sets.empty()) {
            // Typed values without a declaration: nothing can interpret them (C7).
            validation.ok      = false;
            validation.message = withUsage(translate("appfw", "this command takes no parameters"), name, {});
        }
        else {
            validation = validateInvocation(name, registered->parameter_sets, canonical);
        }
        if (!registered->parameter_sets.empty() && !validation.ok && prompt_missing) {
            UserIO* io = d->app != nullptr ? d->app->userIO() : nullptr;
            if (io != nullptr && makeCommandAvailabilityContext(d->app, target).interactive) {
                std::vector<String> tokens(canonical.tokens().begin(), canonical.tokens().end());

                // 1) No parameter set was named yet: ask which one. This stays a spelling question here because the set
                //    is not a parameter; it is the grammar the rest of the call is read with.
                if (validation.set_index < 0) {
                    String prompt = translate("appfw", "Parameter set");
                    if (!validation.set_names.empty()) {
                        prompt += u8" (";
                        for (std::size_t index = 0; index < validation.set_names.size(); ++index) {
                            if (index != 0) {
                                prompt += u8", ";
                            }
                            prompt += validation.set_names[index];
                        }
                        prompt += u8")";
                    }
                    prompt += u8": ";
                    const auto answer = co_await io->getStringAsync(prompt);
                    if (!answer) {
                        co_return cancelledResult();
                    }
                    tokens.insert(tokens.begin(), *answer);
                    CommandArguments proposed(std::move(tokens));
                    if (exceedsCommandLineBound(proposed)) {
                        co_return commandLineTooLongResult(name, registered->parameter_sets);
                    }
                    tokens.assign(proposed.tokens().begin(), proposed.tokens().end());
                    validation = validateInvocation(name, registered->parameter_sets, proposed);
                }

                // 2) Required parameters are missing: collect them in ONE host-abstracted interaction. A visual host
                //    shows a dialog for the whole reduced set, a console host prompts them in order - the UserIO
                //    implementation decides, and this loop never touches a widget. A present-but-wrong token is a
                //    caller error, so this runs only for the missing case (N6).
                if (!validation.ok && validation.set_index >= 0 && !validation.missing_required.empty()) {
                    const CommandParameterSet& set =
                        registered->parameter_sets[static_cast<std::size_t>(validation.set_index)];

                    CommandParameterSet pending;
                    pending.is_default = true; // The set is already chosen, so the reader must not add a discriminant.
                    for (const String& missing : validation.missing_required) {
                        for (const CommandParameter& candidate : set.parameters) {
                            if (candidate.name == missing) {
                                pending.parameters.push_back(candidate);
                                break;
                            }
                        }
                    }

                    const std::optional<CommandArguments> collected = co_await io->readInputAsync(
                        name, commandDescription(name).value_or(name), std::span<const CommandParameterSet>(&pending, 1));
                    if (!collected) {
                        co_return cancelledResult();
                    }
                    for (const String& token : collected->tokens()) {
                        tokens.push_back(token);
                    }
                    CommandArguments proposed(std::move(tokens));
                    // A prompt answer extends the command line before it becomes the record, so the bound is checked
                    // again rather than trusting the terminal or the file dialog to stay under it.
                    if (exceedsCommandLineBound(proposed)) {
                        co_return commandLineTooLongResult(name, registered->parameter_sets);
                    }
                    validation = validateInvocation(name, registered->parameter_sets, proposed);
                }
            }
        }
        if (!validation.ok) {
            co_return CommandResult(CommandStatus::InvalidArguments, validation.message);
        }
        canonical = std::move(validation.canonical);
    }

    // The factory is user code: a command that cannot even be built is a Failed outcome, not
    // an exception in the parent's frame.
    std::unique_ptr<Command> command;
    try {
        command.reset(registered->factory());
    }
    catch (const std::exception& e) {
        VN_LOGE("Command factory threw: {}: {}", toUtf8View(name), e.what());
        co_return failedResultFromException(e);
    }
    catch (...) {
        VN_LOGE("Command factory threw: {}", toUtf8View(name));
        co_return failedResult(String(u8"command factory threw"));
    }
    if (!command) {
        co_return failedResult(String(u8"the command factory produced no instance"));
    }

    co_return co_await executeCommandAsyncImpl(command.get(), std::move(chain), scope, target, std::move(canonical), std::move(portion), progress_owner);
}

vn::async::Task<CommandResult>
CommandManager::executeCommandAsyncImpl(Command* command, std::shared_ptr<Chain> chain, ChainScope scope, const CommandTarget& target, CommandArguments args,
                                        std::optional<progress::ProgressRange> portion, ProgressHost* progress_owner)
{
    if (!command) {
        co_return failedResult(String(u8"Command is null"));
    }

    const CommandFlags flags     = command->flags();
    const bool         exclusive = testFlag(flags, CommandFlags::Exclusive);
    const bool         top_level = scope == ChainScope::TopLevel;

    // Asked ONCE for the whole execution: the placement rule below and the declaration admission reads are one
    // question, and a command whose requirements() reads its own state must not be able to answer it twice.
    const CommandRequirements requirements = command->effectiveRequirements();

    // Checked before the availability evaluation: the place of the CALL is the more specific fact, and a command that
    // destroys what the chain borrows cannot be told "start it from the top level" by any context check. The answer is
    // NotApplicable - the command is fine, this call is not - and no executing/executed event exists for it.
    if (!top_level && requirements.top_level_only) {
        VN_LOGW("Command '{}' runs only at the top level; refusing a nested run", toUtf8View(command->name()));
        co_return CommandResult(CommandStatus::NotApplicable,
                                translate("appfw", "This command runs only at the top level; start it as a command of its own."));
    }

    // One evaluator, before anything is taken over or admitted: the declaration (with the legacy target flags merged
    // into it by effectiveRequirements()) is checked against the context the dispatch resolved. A refusal names the most
    // specific missing fact, and NotApplicable is an explanation, not a failure - a console or headless run is a legal
    // host, not a broken one. A command that overrides availability() adds its dynamic half in the same call.
    const CommandAvailabilityContext command_context = makeCommandAvailabilityContext(d->app, target);
    const CommandAvailability        availability    = command->availability(command_context);
    if (!availability.available) {
        VN_LOGI("Command '{}' is not applicable: {}", toUtf8View(command->name()), toUtf8View(availability.detail));
        co_return CommandResult(CommandStatus::NotApplicable, availability.detail);
    }

    if (exclusive && top_level) {
        switch (co_await d->takeOverForeground(*command)) {
        case Impl::TakeOverOutcome::TakenOver: break;
        case Impl::TakeOverOutcome::StillStopping: co_return failedResult(translate("appfw", "Another operation is still finishing; try again in a moment."));
        case Impl::TakeOverOutcome::Cancelled: co_return cancelledResult();
        }
    }

    const bool declares_document = requirements.declaresDocumentTarget();
    const Impl::Admission admission = d->admit(flags, exclusive, declares_document, scope, target.document, chain);
    if (!admission.admitted) {
        // "Nothing went wrong; this cannot run right now" is NotApplicable, not Failed: the bound item was greyed for the
        // same reason, and executeDetached() already reports NotApplicable as a hint instead of an error. The log line
        // stays for the callers that cannot read the result (a fire-and-forget trigger).
        VN_LOGW("Command refused by the serialization gate: {}", toUtf8View(command->name()));
        co_return CommandResult(CommandStatus::NotApplicable, translate("appfw", "Another operation is in progress; please wait."));
    }

    // Whether this run claimed the one foreground slot; the guard below releases exactly what admit() took. A
    // background task and a nested child never claim it, so their guards must not clear the flag the slot holder
    // still owns.
    const bool holds_gate      = admission.claimed_slot;
    const bool holds_exclusive = top_level && exclusive;

    if (holds_gate) {
        // The gate just closed: every bound item re-asks in this instant instead of keeping a stale enabled state.
        // Fired outside the manager lock, like every manager event (admit() has already released it).
        d->announceGate(*this);
    }

    // Joining the chain happens before the guard exists, so the guard's scope covers exactly what this
    // frame holds: the stack entry and the run taken here, plus the gate claims admit() made. A guard
    // declared earlier would release the run of an entry that may never have happened - a flag carried
    // for an allocation failure the manager does not model anywhere else.
    //
    // Continuations registered through CommandExecutionContext::afterExecution() run once this run is no longer live.
    // The vector is declared BEFORE the chain guard, so it is destroyed after it: at that point the stack entry and
    // the run are gone, which is exactly what a close of this execution's own target needs (the close gate asks
    // whether a live chain still targets the document). The call is posted to the application thread; without an
    // event loop it runs at the end of the frame instead.
    std::vector<std::function<void()>> after_frame;
    struct AfterFrameGuard {
        std::vector<std::function<void()>>* pending;

        ~AfterFrameGuard()
        {
            if (pending == nullptr || pending->empty()) {
                return;
            }
            // One step failing must not take the others - or the process - down: the callable runs from this
            // destructor (or later, inside the event loop), so an escaping exception has no caller left to reach and
            // would end in std::terminate. A step is user code, so it is contained the way a handler is.
            auto run = [callbacks = std::move(*pending)] {
                for (const std::function<void()>& callback : callbacks) {
                    if (!callback) {
                        continue;
                    }
                    try {
                        callback();
                    }
                    catch (const std::exception& e) {
                        VN_LOGE("A step deferred by afterExecution() threw: {}", e.what());
                    }
                    catch (...) {
                        VN_LOGE("A step deferred by afterExecution() threw");
                    }
                }
            };
            if (!MainThreadDispatcher::postToMainThread(run)) {
                run();
            }
        }
    } after_frame_guard{ &after_frame };

    chain->enter(command, declares_document);

    // Declared before the progress host below, so it is destroyed after it: the chain is reported
    // drained only once this frame's host and stack entry are gone, which keeps an Exclusive command
    // that waited for the drain from resuming into a half-torn-down state. The gate is released before
    // the drain signal, so a command woken by it also sees a cleared gate.
    struct ChainGuard {
        CommandManager* manager;
        Impl*           impl;
        Chain*          chain;
        Command*        command;
        bool            holds_gate;
        bool            holds_exclusive;

        ~ChainGuard()
        {
            bool slot_released = false;
            {
                std::lock_guard<std::mutex> lock(impl->mutex);
                if (holds_gate) {
                    impl->foreground_busy = false;
                    slot_released         = true;
                }
                if (holds_exclusive) {
                    impl->exclusive_busy = false;
                }
            }
            if (slot_released) {
                // The gate opened again: make every bound item re-ask in this instant. Outside the lock, like every
                // manager event; the destructor runs at the end of the frame, and a handler may call back into the
                // manager.
                impl->announceGate(*manager);
            }
            chain->leaveStack(command);
            chain->leaveChain();
        }
    } chain_guard{ this, d.get(), chain.get(), command, holds_gate, holds_exclusive };

    // What this frame reports into, decided once here:
    // - a STAGE (portion holds a value) owns no host at all: it borrows the ancestor's host for the message line and
    //   reports inside the portion, so the bar keeps one meaning and the registry never lists it as a task;
    // - a TASK owns its scale: a LongRunning command gets its own host, which carries the task's identity (the
    //   command's description, or its name when it has none) separately from the stage label it reports while it
    //   runs. A top-level host is pushed onto the foreground stack unless admit() made this run a background task, and
    //   a nested child inherits its chain's role: only a foreground chain's child pushes (taking over the bar until it
    //   ends), while a background task and its children stay off the stack.
    // The host is a coroutine-local: it lives for this command's execution and is destroyed (popping the stack) when
    // the command completes. All hosts in the chain bind to the same chain-wide cancellation source.
    std::optional<progress::ProgressRange>   stage_portion = std::move(portion);
    const bool                               is_stage      = stage_portion.has_value();
    const bool                               long_running  = testFlag(flags, CommandFlags::LongRunning);

    // What this execution calls itself: the command's description, else its name. Computed ONCE - a task's title (the
    // row's identity) and the label a stage borrows are the same words, and the bar must not name one execution two
    // ways (`G1`).
    String task_title;
    if (is_stage || long_running) {
        task_title = command->description();
        if (task_title.empty()) {
            task_title = command->name();
        }
    }

    std::unique_ptr<vn::appfw::ProgressHost> progress_host;
    ProgressHost*                            reporting_host = is_stage ? progress_owner : nullptr;
    if (long_running && !is_stage) {
        progress_host = std::make_unique<vn::appfw::ProgressHost>(chain->stop_source, std::move(task_title));
        if (!admission.background) {
            progress_host->setForeground(true);
        }
        reporting_host = progress_host.get();
    }

    // A stage BORROWS the message line the way it borrows the share: while it runs the bar names it (its description,
    // else its name), and the owner's own label comes back when this frame ends - on success, failure or cancellation,
    // which is why it is a guard and not a trailing statement. The owner belongs to an ancestor frame that is suspended
    // on this one, so it outlives the guard.
    struct StageLabelGuard {
        ProgressHost* const owner;
        String              saved;

        explicit StageLabelGuard(ProgressHost* host)
          : owner(host)
          , saved(host != nullptr ? host->label() : String{})
        {}

        ~StageLabelGuard()
        {
            if (owner != nullptr) {
                owner->setLabel(saved);
            }
        }
    } stage_label{ is_stage ? reporting_host : nullptr };

    if (stage_label.owner != nullptr) {
        stage_label.owner->setLabel(task_title);
    }

    VN_LOGI("Executing command: {}", toUtf8View(command->name()));

    // The chain exists from here on (admit() above created it), so the context can hold it. The context also carries
    // the admission value the gate just evaluated, so a command body reading admission() sees exactly those facts; the
    // progress host is the one this frame reports into, which keeps a background task off the bar's host and gives a
    // stage only the share it was handed.
    Context context(this, chain, command_context, args, reporting_host, is_stage ? &*stage_portion : nullptr, &after_frame);

    // Undoable commands notify the document to snapshot its state first. The
    // handler is taken under the lock and called outside it: it is user code from
    // the document layer, which may replace it at any time. A snapshot that fails
    // must stop the command: running it without a snapshot would make the later
    // undo restore a state the document never had.
    std::function<void()> snapshot_handler;
    if (testFlag(flags, CommandFlags::Undoable)) {
        std::lock_guard<std::mutex> lock(d->mutex);
        snapshot_handler = d->snapshot_handler;
    }

    if (snapshot_handler) {
        try {
            snapshot_handler();
        }
        catch (const std::exception& e) {
            VN_LOGE("Snapshot handler failed; command not executed: {}", e.what());
            co_return failedResultFromException(e);
        }
        catch (...) {
            VN_LOGE("Snapshot handler failed; command not executed");
            co_return failedResult(String(u8"snapshot handler failed"));
        }
    }

    CommandExecutingEventArgs event_args(command, args);
    fireEvent(executing, *this, event_args);

    CommandResult result;
    try {
        result = co_await command->execute(&context);
    }
    catch (const vn::async::TaskCancelledException&) {
        // Nested commands propagate the cancellation upward by default; only the
        // command that started the chain reports it as a Cancelled result. The
        // chain's own stack is the judge: it still holds this command, so a
        // depth above one means a parent is waiting for the result. A command
        // that wants to handle a cancelled child catches the exception in its
        // own execute().
        if (chain->stackSize() > 1) {
            // It ran (the executing event was fired), so it owes its own executed
            // event and history entry before the exception travels to the parent:
            // a consumer pairing the two events must see a pair for every run.
            d->report(*this, *command, args, cancelledResult());
            throw;
        }
        result = cancelledResult();
    }
    catch (const std::exception& e) {
        // Anything else is reported as a Failed outcome instead of propagating:
        // commands are started from UI event handlers and from detached tasks
        // where an escaping exception terminates the process.
        VN_LOGE("Command threw an exception: {}: {}", toUtf8View(command->name()), e.what());
        result = failedResultFromException(e);
    }
    catch (...) {
        VN_LOGE("Command threw a non-standard exception: {}", toUtf8View(command->name()));
        result = failedResult(String(u8"command threw an exception"));
    }

    // The checked result is what this entry returns: the caller, the executed event and the history must not
    // disagree about how the run ended (C15).
    co_return d->report(*this, *command, args, std::move(result));
}

void CommandManager::executeDetached(const String& name, const CommandTarget& target)
{
    executeDetached(name, CommandArguments{}, target);
}

void CommandManager::executeDetached(const String& name, const CommandArguments& args, const CommandTarget& target)
{
    // Backstop for the fire-and-forget path: DetachedTask terminates the process
    // on an uncaught exception, and this wrapper has no caller to report to.
    // Anything thrown before the execution path takes over (a throwing factory,
    // for instance) is swallowed here with a log.
    //
    // The trigger is a UI element (a ribbon button or action) and nobody waits for
    // the outcome, so a refusal or a failure has to be reported here or it would be
    // invisible. Commands entered in the console are started through
    // executeCommandAsync() and report themselves, so they are not reported twice.
    Application* owner = d->app;
    try {
        // Starting the task can fail too (copying the name, allocating the coroutine
        // frame), and that happens before the wrapper exists, so it needs this catch
        // as well: a fire-and-forget entry point must not throw at its caller.
        [](Application* app, vn::async::Task<CommandResult> task) -> vn::async::DetachedTask {
            CommandResult result{ CommandStatus::Failed };
            try {
                result = co_await std::move(task);
            }
            catch (const std::exception& e) {
                VN_LOGE("Detached command failed: {}", e.what());
                co_return;
            }
            catch (...) {
                VN_LOGE("Detached command failed with a non-standard exception");
                co_return;
            }

            if (result.succeeded() || app == nullptr) {
                co_return;
            }

            // "Does not apply here" is not a failure: the command explained what the
            // context was missing, so pass that on as it is - and say nothing at all when
            // it did not explain, because inventing "the command failed" would report a
            // fault that did not happen.
            if (result.status() == CommandStatus::NotApplicable) {
                reportToUser(*app, result.message());
                co_return;
            }

            // The command most likely ran to its end on another thread (a timer or an
            // asynchronous read completes it), so this must not touch userIO() directly:
            // the GUI one writes to a QWidget.
            reportToUser(*app, result.message().empty() ? translate("appfw", "The command failed") : result.message());
        }(owner, executeCommandAsync(name, args, target));
    }
    catch (const std::exception& e) {
        VN_LOGE("Detached command could not be started: {}", e.what());
    }
    catch (...) {
        VN_LOGE("Detached command could not be started");
    }
}

std::shared_ptr<CommandManager::Chain> CommandManager::currentChain() const
{
    std::lock_guard<std::mutex> lock(d->mutex);
    return d->current_chain;
}

raw_ptr<Command> CommandManager::currentCommand() const
{
    const std::shared_ptr<Chain> chain = currentChain();
    return chain ? chain->innermost() : nullptr;
}

int CommandManager::runningCount() const
{
    const std::shared_ptr<Chain> chain = currentChain();
    return chain ? chain->stackSize() : 0;
}

void CommandManager::cancelCurrent()
{
    if (const std::shared_ptr<Chain> chain = currentChain(); chain) {
        chain->stop_source.request_stop();
    }
}

void CommandManager::cancelAll()
{
    // The snapshot is only a by-product here: cancelLiveChains() already stopped
    // every chain it returns.
    static_cast<void>(d->cancelLiveChains());
}

bool CommandManager::cancelAllAndWait(std::chrono::milliseconds timeout)
{
    std::vector<std::shared_ptr<Chain>> chains = d->cancelLiveChains();
    if (chains.empty()) {
        return true;
    }

    // Bounded and cooperative, driven on the calling thread: this is the shutdown
    // path, where "everything stopped" is a precondition for destroying the manager
    // (a live frame still points at it) but a hostile command must not hang the
    // teardown forever. The wait watches no generation here - this call is the one
    // that bumps it.
    return d->waitChainsDrained(std::move(chains), timeout).result() == Impl::DrainOutcome::Drained;
}

bool CommandManager::isTargetBusy(const Document* document) const
{
    if (document == nullptr) {
        return false;
    }

    // The chain snapshot is taken without the chain locks and the question is then asked of each chain separately:
    // the manager mutex is never held together with a chain's own (see Impl::mutex). A chain that ends between the
    // snapshot and the check reports zero runs, so the only stale answer is a conservative "busy" for a chain that
    // finished a moment ago - a close refused in that instant, not an unsafe one.
    //
    // The DECLARATION decides, not the resolved target alone: the GUI fills the current document into every dispatch
    // target, so a command that declared no document need still carries one. Admission admitted such a command
    // precisely because it does not share the document; answering "busy" here would be a second answer to that
    // question.
    for (const std::shared_ptr<Chain>& chain : d->collectLiveChains()) {
        if (chain->target() == document && chain->declaresDocumentTarget() && chain->liveRuns() > 0) {
            return true;
        }
    }
    return false;
}

String CommandManager::busyCommandName(const Document* document) const
{
    if (document == nullptr) {
        return {};
    }

    // Same snapshot rule as isTargetBusy(): ask each chain separately, never under the manager mutex. The name is
    // copied under the chain's own lock, because the command instance belongs to the frame that is running it.
    for (const std::shared_ptr<Chain>& chain : d->collectLiveChains()) {
        if (chain->target() != document || !chain->declaresDocumentTarget() || chain->liveRuns() <= 0) {
            continue;
        }
        String name = chain->innermostName();
        if (!name.empty()) {
            return name;
        }
    }
    return {};
}

int CommandManager::historyCount() const
{
    std::lock_guard<std::mutex> lock(d->mutex);
    return static_cast<int>(d->history.size());
}

std::optional<CommandHistoryEntry> CommandManager::historyAt(int index) const
{
    std::lock_guard<std::mutex> lock(d->mutex);
    if (index < 0 || index >= static_cast<int>(d->history.size())) {
        return std::nullopt;
    }
    return d->history[static_cast<std::size_t>(index)];
}

void CommandManager::clearHistory()
{
    std::lock_guard<std::mutex> lock(d->mutex);
    d->history.clear();
}

bool CommandManager::registerCommand(TypeId command_class, String name, std::function<Command*()> factory)
{
    if (name.empty() || !factory) {
        VN_LOGW("Ignoring command registration with an empty name or an empty factory");
        return false;
    }

    // The product decides what it has (AppConfig::commands). The refusal sits at the ONE registration funnel, so the
    // module queue, a lifecycle hook and a direct call answer the same; it is a product decision rather than a defect,
    // which is why it is logged at info level and not as a failed registration.
    if (d->app != nullptr && d->app->commandPolicy().isExcluded(name)) {
        d->recordExcludedName(name);
        VN_LOGI("Command '{}' is not part of this product; its registration is refused", toUtf8View(name));
        return false;
    }

    // Cheap rejection first: registering an existing name must not pay for a
    // probe whose result would be thrown away. A spelling has one meaning, so a name that is already an alias cannot
    // become a command either (registerAlias() refuses the other direction): the alias would silently stop resolving.
    {
        std::lock_guard<std::mutex> lock(d->registry_mutex);
        if (d->registry.find(name) != d->registry.end()) {
            return false;
        }
        if (d->aliases.find(name) != d->aliases.end()) {
            VN_LOGW("Command name '{}' is already a registered alias; refusing it", toUtf8View(name));
            return false;
        }
    }

    // The listing metadata is cached once, here: commandInfos() must not instantiate commands (a factory can be
    // expensive, and the caller may not expect its side effects on every query).
    ListingMetadata metadata = listingMetadata(name, factory);

    // A declaration that was READ but does not satisfy the rules is refused loudly: a grammar that cannot be
    // checked can only produce wrong calls, and a silently unvalidated command is worse than one that never
    // registered (C11). A probe that produced no instance has no declaration to check and keeps the old rule.
    if (!metadata.declaration_problem.empty()) {
        VN_LOGE("Refusing registration of command '{}': {}", toUtf8View(name), toUtf8View(metadata.declaration_problem));
        return false;
    }

    // Both read outside the registry lock: the disabled preference comes from the config manager, and the owner tag
    // has one home on the application (see setRegistrationOwner) - taking its lock inside this one would stop the leaf
    // lock from being a leaf.
    const bool   enabled = !d->isDisabled(name);
    const String owner   = d->app != nullptr ? d->app->registrationOwner() : String{};

    {
        std::lock_guard<std::mutex> lock(d->registry_mutex);
        RegisteredCommand           entry{ command_class, std::move(factory), owner, std::move(metadata.group), std::move(metadata.description) };
        entry.flags          = metadata.flags;
        entry.requirements   = std::move(metadata.requirements);
        entry.parameter_sets = std::move(metadata.parameter_sets);
        entry.enabled        = enabled;
        if (!d->registry.emplace(std::move(name), std::move(entry)).second) {
            return false;
        }
    }
    fireCommandsChanged(*this);
    return true;
}

void CommandManager::setRegistrationOwner(String owner)
{
    // ONE TAG FOR EVERY REGISTRY (Application::registrationOwner()): the plugin loader sets it once, and every registry
    // - this one included - reads it from the application instead of keeping a copy that could drift from it.
    if (d->app == nullptr) {
        VN_LOGW("No application owns this manager; the registration owner tag has nowhere to go");
        return;
    }
    d->app->setRegistrationOwner(std::move(owner));
}

String CommandManager::registrationOwner() const
{
    return d->app != nullptr ? d->app->registrationOwner() : String{};
}

bool CommandManager::unregisterCommand(const String& name)
{
    {
        std::lock_guard<std::mutex> lock(d->registry_mutex);
        if (d->registry.erase(name) == 0) {
            return false;
        }
    }
    fireCommandsChanged(*this);
    return true;
}

bool CommandManager::unregisterCommand(TypeId command_class)
{
    bool removed = false;
    {
        std::lock_guard<std::mutex> lock(d->registry_mutex);
        for (auto it = d->registry.begin(); it != d->registry.end();) {
            if (it->second.class_type == command_class) {
                it      = d->registry.erase(it);
                removed = true;
            }
            else {
                ++it;
            }
        }
    }
    if (removed) {
        fireCommandsChanged(*this);
    }
    return removed;
}

const String& CommandManager::disabledConfigKey()
{
    static const String kKey{ u8"commands.disabled" };
    return kKey;
}

std::vector<String> CommandManager::disabledCommands() const
{
    return d->disabledList();
}

bool CommandManager::isCommandEnabled(const String& name) const
{
    std::lock_guard<std::mutex> lock(d->registry_mutex);
    const auto                  it = d->registry.find(d->resolveName(name));
    return it != d->registry.end() && it->second.enabled;
}

std::optional<CommandFlags> CommandManager::commandFlags(const String& name) const
{
    std::lock_guard<std::mutex> lock(d->registry_mutex);
    const auto                  it = d->registry.find(d->resolveName(name));
    if (it == d->registry.end()) {
        return std::nullopt;
    }
    return it->second.flags;
}

std::optional<CommandRequirements> CommandManager::commandRequirements(const String& name) const
{
    std::lock_guard<std::mutex> lock(d->registry_mutex);
    const auto                  it = d->registry.find(d->resolveName(name));
    if (it == d->registry.end()) {
        return std::nullopt;
    }
    return it->second.requirements;
}

CommandAvailability CommandManager::commandAvailability(const String& name, const CommandAvailabilityContext& context) const
{
    std::function<Command*()> factory;
    CommandRequirements       requirements;
    CommandFlags              flags = CommandFlags::None;
    {
        std::lock_guard<std::mutex> lock(d->registry_mutex);
        const auto                  it = d->registry.find(d->resolveName(name));
        if (it == d->registry.end()) {
            return { false, CommandAvailabilityReason::NotRegistered, translate("appfw", "No such command.") };
        }
        if (!it->second.enabled) {
            return { false, CommandAvailabilityReason::Disabled, translate("appfw", "This command is disabled.") };
        }
        factory      = it->second.factory;
        requirements = it->second.requirements;
        flags        = it->second.flags;
    }

    // The busy facts are the manager's, sampled outside the registry lock, and they are asked BEFORE the command's own
    // availability(): an item must be greyed for exactly the reason the gate would refuse it, and "no document open"
    // keeps its own reason rather than being masked by "an operation is running". An Exclusive command bypasses the
    // command half on purpose, so it is never greyed by it. The answer comes from the same GateState admit() reads, so
    // the item and the gate cannot disagree about which half refuses.
    const bool            ambient_host_busy = vn::appfw::ProgressHost::hasForegroundHost();
    const Impl::GateState gate              = d->gateState(ambient_host_busy);
    if (gate.boot_host) {
        // The boot half refuses every command; it is reported with the same text the command half uses, because to the
        // user both mean "wait until the operation in progress is done".
        return { false, CommandAvailabilityReason::NotApplicable, translate("appfw", "Another operation is in progress; please wait.") };
    }
    if (gate.slot_held && !testFlag(flags, CommandFlags::Exclusive) && requirements.declaresDocumentTarget()) {
        return { false, CommandAvailabilityReason::NotApplicable, translate("appfw", "Another operation is in progress; please wait.") };
    }

    // Outside the registry lock: the factory and availability() are user code, and a factory may register commands
    // itself. The instance lives for this call only - asking "would this run now" must leave no state behind.
    try {
        const std::unique_ptr<Command> command(factory());
        if (!command) {
            VN_LOGW("Command '{}' produced no instance for an availability query", toUtf8View(name));
            return { false, CommandAvailabilityReason::Unavailable, translate("appfw", "The command could not be created.") };
        }
        return command->availability(context);
    }
    catch (const std::exception& e) {
        // A refresh runs inside an event handler: a command that cannot answer loses its item, it does not take the
        // process down. Dispatch reports the same defect as a failed run.
        VN_LOGW("Command '{}' threw while answering its availability: {}", toUtf8View(name), e.what());
        return { false, CommandAvailabilityReason::Unavailable, translate("appfw", "The command could not answer.") };
    }
    catch (...) {
        VN_LOGW("Command '{}' threw while answering its availability", toUtf8View(name));
        return { false, CommandAvailabilityReason::Unavailable, translate("appfw", "The command could not answer.") };
    }
}

CommandAvailability CommandManager::declaredCommandAvailability(const String& name, const CommandAvailabilityContext& context) const
{
    std::lock_guard<std::mutex> lock(d->registry_mutex);
    const auto                  it = d->registry.find(d->resolveName(name));
    if (it == d->registry.end()) {
        return { false, CommandAvailabilityReason::NotRegistered, translate("appfw", "No such command.") };
    }
    if (!it->second.enabled) {
        return { false, CommandAvailabilityReason::Disabled, translate("appfw", "This command is disabled.") };
    }
    return it->second.requirements.evaluate(context);
}

void CommandManager::notifyAvailabilityChanged()
{
    // The announcement only: the fact moved elsewhere, and every listener re-asks the query. Fired with no lock held so
    // a handler may call back into the manager.
    EventArgs args;
    fireEvent(availabilityChanged, *this, args);
}

std::optional<String> CommandManager::commandDescription(const String& name) const
{
    std::lock_guard<std::mutex> lock(d->registry_mutex);
    const auto                  it = d->registry.find(d->resolveName(name));
    if (it == d->registry.end()) {
        return std::nullopt;
    }
    return it->second.description;
}

std::optional<std::vector<CommandParameterSet>> CommandManager::commandParameters(const String& name) const
{
    std::lock_guard<std::mutex> lock(d->registry_mutex);
    const auto                  it = d->registry.find(d->resolveName(name));
    if (it == d->registry.end()) {
        return std::nullopt;
    }
    return it->second.parameter_sets;
}

std::optional<String> CommandManager::commandUsage(const String& name) const
{
    std::lock_guard<std::mutex> lock(d->registry_mutex);
    const auto                  it = d->registry.find(d->resolveName(name));
    if (it == d->registry.end()) {
        return std::nullopt;
    }

    // The canonical name, not the alias the caller typed: the declaration belongs to the command, and
    // the usage is the one line a user copies back into the console.
    return commandUsageText(it->first, it->second.parameter_sets);
}

bool CommandManager::setCommandEnabled(const String& name, bool enabled)
{
    if (name.empty()) {
        VN_LOGW("Cannot enable or disable a command without a name");
        return false;
    }

    // The flag and the preference belong to the command the name runs, not to the
    // alias the caller typed: every execution path resolves aliases, so a
    // preference recorded under the alias would be silently ineffective.
    String canonical;
    {
        std::lock_guard<std::mutex> lock(d->registry_mutex);
        canonical = d->resolveName(name);
    }

    // Written first: the preference has to survive a command that is not registered
    // right now, which is the normal case for a plugin that is not loaded yet.
    d->setDisabledPreference(canonical, !enabled);

    bool applied = false;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(d->registry_mutex);
        const auto                  it = d->registry.find(canonical);
        if (it != d->registry.end()) {
            changed            = it->second.enabled != enabled;
            it->second.enabled = enabled;
            applied            = true;
        }
    }
    if (changed) {
        fireCommandsChanged(*this);
    }

    if (applied) {
        VN_LOGI("Command '{}' is now {}", toUtf8View(canonical), enabled ? "enabled" : "disabled");
    }
    else {
        VN_LOGI("Command '{}' is not registered; the preference applies when it registers again: {}", toUtf8View(canonical), enabled ? "enabled" : "disabled");
    }
    return true;
}

bool CommandManager::registerAlias(const String& alias, const String& target)
{
    if (alias.empty() || target.empty()) {
        VN_LOGW("Cannot register an alias without a name and a target");
        return false;
    }

    // The product's vocabulary gate covers every spelling, the aliases included: an excluded name must not become
    // reachable through an alias, and an alias must not name a command the product does not have (AppConfig::commands).
    // A chain cannot reach an excluded name either, because every link was checked when it was registered.
    if (d->app != nullptr) {
        const CommandPolicy& policy = d->app->commandPolicy();
        if (policy.isExcluded(alias)) {
            d->recordExcludedName(alias);
            VN_LOGI("Alias '{}' is not part of this product; its registration is refused", toUtf8View(alias));
            return false;
        }
        if (policy.isExcluded(target)) {
            d->recordExcludedName(target);
            VN_LOGI("Alias '{}' names '{}', which is not part of this product; its registration is refused",
                    toUtf8View(alias), toUtf8View(target));
            return false;
        }
    }

    {
        std::lock_guard<std::mutex> lock(d->registry_mutex);

        // A spelling has one meaning: a name that is also a registered command cannot be an alias. registerCommand()
        // refuses the other direction, so neither order can leave an alias shadowed by a command of the same name.
        if (d->registry.find(alias) != d->registry.end()) {
            VN_LOGW("Alias '{}' is a registered command name; refusing it", toUtf8View(alias));
            return false;
        }
        if (d->aliases.find(alias) != d->aliases.end()) {
            VN_LOGW("Alias already registered, ignoring target: {} -> {}", toUtf8View(alias), toUtf8View(target));
            return false;
        }

        // A cycle would make the alias resolve to itself, and resolveName() stops at the first repeat: refusing it here
        // is the only place that can still say why. A self-alias is the one-hop case of the same walk.
        String step = target;
        for (std::size_t hop = 0; hop <= d->aliases.size(); ++hop) {
            if (step == alias) {
                VN_LOGW("Refusing alias {} -> {}: it closes a cycle", toUtf8View(alias), toUtf8View(target));
                return false;
            }
            const auto next = d->aliases.find(step);
            if (next == d->aliases.end()) {
                break;
            }
            step = next->second;
        }

        d->aliases.emplace(alias, target);
    }
    fireCommandsChanged(*this);
    return true;
}

bool CommandManager::unregisterAlias(const String& alias)
{
    {
        std::lock_guard<std::mutex> lock(d->registry_mutex);
        if (d->aliases.erase(alias) == 0) {
            return false;
        }
    }
    fireCommandsChanged(*this);
    return true;
}

std::vector<String> CommandManager::unmatchedCommandPolicyNames() const
{
    std::vector<String> result;
    if (d->app == nullptr) {
        return result;
    }

    const CommandPolicy& policy = d->app->commandPolicy();

    std::lock_guard<std::mutex> lock(d->registry_mutex);
    for (const String& name : policy.excluded) {
        if (std::ranges::find(d->excluded_attempts, name) == d->excluded_attempts.end()) {
            result.push_back(name);
        }
    }
    for (const String& name : policy.hidden) {
        if (policy.isExcluded(name)) {
            continue; // exclusion answers first; the loop above already reported the name if it was never applied
        }
        if (d->registry.find(name) == d->registry.end()) {
            result.push_back(name);
        }
    }
    return result;
}

bool CommandManager::isRegistered(const String& name) const
{
    // Existence only: no alias resolution (an alias is a name that resolves to a
    // command, not a command) and no enabled check (a disabled command stays
    // registered). isCommandEnabled() is the 'can this be executed' predicate.
    std::lock_guard<std::mutex> lock(d->registry_mutex);
    return d->registry.find(name) != d->registry.end();
}

std::vector<String> CommandManager::names() const
{
    std::lock_guard<std::mutex> lock(d->registry_mutex);
    std::vector<String>         result;
    result.reserve(d->registry.size());
    for (const auto& entry : d->registry) {
        result.push_back(entry.first);
    }
    return result;
}

std::vector<std::pair<String, String>> CommandManager::aliases() const
{
    std::lock_guard<std::mutex>            lock(d->registry_mutex);
    std::vector<std::pair<String, String>> result;
    result.reserve(d->aliases.size());
    for (const auto& entry : d->aliases) {
        result.emplace_back(entry.first, entry.second);
    }
    return result;
}

std::vector<CommandInfo> CommandManager::commandInfos() const
{
    std::lock_guard<std::mutex> lock(d->registry_mutex);

    // std::map keeps registry keys sorted, so the result is ordered by name.
    std::vector<CommandInfo>      result;
    std::map<String, std::size_t> index_by_name;
    result.reserve(d->registry.size());

    for (const auto& entry : d->registry) {
        CommandInfo info;
        info.name           = entry.first;
        info.group          = entry.second.group;
        info.description    = entry.second.description;
        info.owner          = entry.second.owner;
        info.enabled        = entry.second.enabled;
        info.requirements   = entry.second.requirements;
        info.parameter_sets = entry.second.parameter_sets;
        index_by_name.emplace(info.name, result.size());
        result.push_back(std::move(info));
    }

    // Attach every alias to the entry of the command it finally resolves to, so
    // an alias of an alias is listed with its command as well.
    for (const auto& alias : d->aliases) {
        const auto it = index_by_name.find(d->resolveName(alias.second));
        if (it != index_by_name.end()) {
            result[it->second].aliases.push_back(alias.first);
        }
    }

    return result;
}

std::vector<CommandInfo> CommandManager::commandInfosForPlugin(const String& owner) const
{
    std::vector<CommandInfo> result;
    for (const auto& info : commandInfos()) {
        if (info.owner == owner) {
            result.push_back(info);
        }
    }
    return result;
}

void CommandManager::setSnapshotHandler(std::function<void()> handler)
{
    std::lock_guard<std::mutex> lock(d->mutex);
    d->snapshot_handler = std::move(handler);
}

VN_APPFW_NS_END
