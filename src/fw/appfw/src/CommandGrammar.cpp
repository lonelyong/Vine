#include "CommandGrammar.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <utility>

#include <vine/Format.hpp>
#include <vine/appfw/Document.hpp>

#include "CommandLineToken.hpp"
#include "TextConstraint.hpp"

VN_APPFW_NS_BEGIN

namespace
{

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
 * @brief Formats one declared parameter for the usage line.
 *
 * @param parameter Parameter to describe.
 * @return A token such as `--length <number>` or `<x,y,z>?`.
 */
String parameterUsage(const CommandParameter& parameter)
{
    String text;
    if (parameter.position >= 0) {
        text = String(u8"<") + parameter.name + u8":" + detail::parameterExpectation(parameter) + u8">";
    }
    else {
        text = String(u8"--") + parameter.name + u8" <" + detail::parameterExpectation(parameter) + u8">";
    }
    if (!parameter.required) {
        text += u8"?";
    }
    if (parameter.default_value.has_value()) {
        // The default is spelled as the TOKEN it is, so the line a user copies back reads as the same call.
        text += String(u8"=") + detail::quotedToken(parameter.default_value->toString());
    }
    return text;
}

} // namespace

namespace detail
{

bool isDeclarationName(const String& name) noexcept
{
    return !name.empty() && name[0] != u8'-' && name.find_first_of(u8" \t\r\n\"") == String::npos;
}

bool equalsIgnoreCase(const String& left, const String& right)
{
    return left.toLower() == right.toLower();
}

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
    case CommandParameterKind::Source: return String(u8"source (scheme:address)");
    }
    return String(u8"value");
}

String shapeLabel(const CommandShape& shape)
{
    switch (shape.kind) {
    case CommandShape::Kind::Record: return String(u8"a record of ") + vn::format(u8"{}", shape.children.size()) + u8" fields";
    case CommandShape::Kind::List:
        // A list always declares exactly one element shape (checked at registration); the empty case is unreachable
        // for a validated declaration and still has to answer something for a diagnostic.
        return shape.children.empty() ? String(u8"a list") : String(u8"a list of ") + shapeLabel(shape.children.front());
    case CommandShape::Kind::Leaf: return kindLabel(shape.leaf_kind);
    }
    return String(u8"a value");
}

String parameterTypeLabel(const CommandParameter& parameter)
{
    if (parameter.kind == CommandParameterKind::File && !parameter.require_existing) {
        return String(u8"output file");
    }
    return kindLabel(parameter.kind);
}

namespace
{

/**
 * @brief The admitted values of a numeric interval, as the complement of "the parameter expects ...".
 *
 * @details
 * - Two bounds are written as the interval they are; one bound is written as the comparison it means, because
 *   "number in at least 0" is not a sentence. The spelling of a bound is the value spelling, so usage, the refusal and
 *   the canonical record agree to the character.
 *
 * @param interval Declared interval.
 * @return The complement; empty when the interval admits every value, which is nothing to append.
 */
String intervalPhrase(const CommandNumberInterval& interval)
{
    const auto numberText = [](double value) { return vn::format(u8"{}", value); };
    if (interval.lower.has_value() && interval.upper.has_value()) {
        String text = interval.lower->excluded ? String(u8"in (") : String(u8"in [");
        text += numberText(interval.lower->value);
        text += u8", ";
        text += numberText(interval.upper->value);
        text += interval.upper->excluded ? u8")" : u8"]";
        return text;
    }
    if (interval.lower.has_value()) {
        return (interval.lower->excluded ? String(u8"greater than ") : String(u8"at least ")) + numberText(interval.lower->value);
    }
    if (interval.upper.has_value()) {
        return (interval.upper->excluded ? String(u8"less than ") : String(u8"at most ")) + numberText(interval.upper->value);
    }
    return {};
}

/**
 * @brief The admitted values of a text shape, as the complement of "the parameter expects ...".
 *
 * @param constraint Declared text shape.
 * @return The complement; empty when it admits every text, which is nothing to append.
 */
String lengthPhrase(const CommandTextConstraint& constraint)
{
    const auto countText = [](int value) { return String::fromUtf8(std::to_string(value)); };
    String     text;
    if (constraint.min_length.has_value() && constraint.max_length.has_value()) {
        text = String(u8"of ") + countText(*constraint.min_length) + u8".." + countText(*constraint.max_length) + u8" characters";
    }
    else if (constraint.min_length.has_value()) {
        text = String(u8"of at least ") + countText(*constraint.min_length) + (*constraint.min_length == 1 ? u8" character" : u8" characters");
    }
    else if (constraint.max_length.has_value()) {
        text = String(u8"of at most ") + countText(*constraint.max_length) + (*constraint.max_length == 1 ? u8" character" : u8" characters");
    }
    if (!constraint.pattern.empty()) {
        if (!text.empty()) {
            text += u8" ";
        }
        text += String(u8"matching ") + constraint.pattern;
    }
    return text;
}

/**
 * @brief The admitted spellings of a choice, as the noun phrase the expectation states.
 *
 * @details
 * - A choice's set IS its declaration (`choices`), so it belongs in the same phrase as a text's length or a number's
 *   interval: usage, the console prompt and every refusal then name it instead of pointing at the kind word "choice"
 *   (`G1`, `G6`; `N6` in `appfw-command-constraints.md`).
 * - One spelling reads as a value rather than as a set of one (`the value mm`), several read as `one of mm, cm`.
 *
 * @param choices Declared spellings; registration refuses an empty list, so empty here is the total function's fallback.
 * @return The phrase; empty when no spelling is declared.
 */
String choicePhrase(const std::vector<String>& choices)
{
    if (choices.empty()) {
        return {};
    }
    if (choices.size() == 1) {
        return String(u8"the value ") + choices.front();
    }
    String text(u8"one of ");
    for (std::size_t index = 0; index < choices.size(); ++index) {
        if (index != 0) {
            text += u8", ";
        }
        text += choices[index];
    }
    return text;
}

} // namespace

String parameterExpectation(const CommandParameter& parameter)
{
    // A Choice admits exactly its declared spellings and carries no constraint (C4), so its whole answer is the set;
    // the kind word stands in only for a declaration that names none.
    if (parameter.kind == CommandParameterKind::Choice) {
        if (const String set = choicePhrase(parameter.choices); !set.empty()) {
            return set;
        }
        return parameterTypeLabel(parameter);
    }

    String text = parameterTypeLabel(parameter);
    if (!parameter.constraint.has_value()) {
        return text;
    }
    if (const auto* text_constraint = std::get_if<CommandTextConstraint>(&*parameter.constraint)) {
        const String phrase = lengthPhrase(*text_constraint);
        if (!phrase.empty()) {
            text += String(u8" ") + phrase;
        }
        return text;
    }
    const String phrase = intervalPhrase(std::get<CommandNumberInterval>(*parameter.constraint));
    if (!phrase.empty()) {
        text += String(u8" ") + phrase;
    }
    return text;
}

String constraintProblem(const CommandParameter& parameter, const CommandValue& value)
{
    if (!parameter.constraint.has_value()) {
        return {};
    }

    bool fits = true;
    if (const auto* text_constraint = std::get_if<CommandTextConstraint>(&*parameter.constraint)) {
        if (const String* text = value.stringValue()) {
            if (text_constraint->min_length.has_value() || text_constraint->max_length.has_value()) {
                const int count = graphemeClusterCount(*text);
                fits            = !(text_constraint->min_length.has_value() && count < *text_constraint->min_length)
                       && !(text_constraint->max_length.has_value() && count > *text_constraint->max_length);
            }
            if (fits && !text_constraint->pattern.empty()) {
                const QRegularExpression pattern = compileWholeTextPattern(text_constraint->pattern);
                // A pattern that does not compile is a declaration defect registration refuses; it admits here.
                fits = !pattern.isValid() || matchesTextPattern(pattern, *text);
            }
        }
    }
    else {
        const CommandNumberInterval& interval = std::get<CommandNumberInterval>(*parameter.constraint);
        double                number   = 0.0;
        bool                  numeric  = false;
        if (const int* integer = value.integerValue()) {
            number  = static_cast<double>(*integer);
            numeric = true;
        }
        else if (const double* real = value.doubleValue()) {
            number  = *real;
            numeric = true;
        }
        if (numeric) {
            if (interval.lower.has_value()) {
                const CommandNumberBound& lower = *interval.lower;
                fits                     = lower.excluded ? number > lower.value : number >= lower.value;
            }
            if (fits && interval.upper.has_value()) {
                const CommandNumberBound& upper = *interval.upper;
                fits                     = upper.excluded ? number < upper.value : number <= upper.value;
            }
        }
    }
    if (fits) {
        return {};
    }
    return String(u8"parameter --") + parameter.name + u8" expects " + parameterExpectation(parameter);
}

bool convertTypedValue(const CommandValue& input, const CommandParameter& parameter, CommandValue& value)
{
    switch (parameter.kind) {
    case CommandParameterKind::String:
        if (const String* text = input.stringValue()) {
            value = CommandValue(*text);
            return true;
        }
        return false;
    case CommandParameterKind::File:
    case CommandParameterKind::Directory:
        // A path NAMES something, so the empty text is not a path - the way a NaN is not a number (C1). A String's empty
        // text is a value in its own right, which is why only the path kinds refuse it here; a text that must not be
        // empty says so in its constraint (`min_length = 1`).
        if (const String* text = input.stringValue(); text != nullptr && !text->empty()) {
            value = CommandValue(*text);
            return true;
        }
        return false;
    case CommandParameterKind::Source:
        // A source text has the canonical `scheme:address` form and nothing else (sourceFromText() is the one rule).
        if (const String* text = input.stringValue(); text != nullptr && sourceFromText(*text).has_value()) {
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
            if (!std::isfinite(*number)) {
                return false;
            }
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
            if (!std::isfinite(point->x) || !std::isfinite(point->y) || !std::isfinite(point->z)) {
                return false;
            }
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

AssembledCall assembleCall(const CommandParameterSet& declaration, std::span<const ProvidedArgument> provided)
{
    AssembledCall                 result;
    std::vector<ProvidedArgument> values(provided.begin(), provided.end());

    // One rule answers "what does the call supply for this parameter": the parameter the caller resolved in
    // `declaration`. The defaults loop and the canonical loop both ask it, so no parameter can count as provided in
    // one answer and as missing in the other (G1).
    const auto valueFor = [&values](const CommandParameter& parameter) -> const CommandValue* {
        for (const ProvidedArgument& entry : values) {
            if (entry.parameter == &parameter) {
                return &entry.value;
            }
        }
        return nullptr;
    };

    // A value the caller supplied must fit its parameter's declared constraint BEFORE defaults are filled: the
    // interactive entry prompts for whatever is still missing, so a present-but-wrong value has to be refused first
    // (C5 in appfw-command-arguments.md, and appfw-command-constraints.md 2.4).
    for (const CommandParameter& parameter : declaration.parameters) {
        const CommandValue* value = valueFor(parameter);
        if (value == nullptr) {
            continue;
        }
        if (String problem = constraintProblem(parameter, *value); !problem.empty()) {
            result.problem = std::move(problem);
            return result;
        }
    }

    // Fill defaults, then report whatever required parameter is still missing.
    for (const CommandParameter& parameter : declaration.parameters) {
        if (valueFor(parameter) != nullptr) {
            continue;
        }
        if (parameter.required) {
            result.missing_required.push_back(parameter.name);
            continue;
        }
        if (parameter.default_value.has_value()) {
            CommandValue converted;
            if (convertTypedValue(*parameter.default_value, parameter, converted)) {
                values.push_back({ &parameter, converted });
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
        if (const CommandValue* value = valueFor(parameter)) {
            canonical_tokens.push_back(String(u8"--") + parameter.name);
            canonical_tokens.push_back(value->toString());
            canonical_values.emplace_back(parameter.name, *value);
        }
    }
    result.canonical = CommandArguments(std::move(canonical_tokens), std::move(canonical_values), declaration.name);
    return result;
}

} // namespace detail

CheckedArguments checkArguments(const CommandParameterSet& declaration, const CommandArguments& input)
{
    CheckedArguments result;

    std::vector<detail::ProvidedArgument> provided;
    const auto                            isProvided = [&provided](const String& name) {
        return std::ranges::any_of(provided, [&name](const detail::ProvidedArgument& entry) { return entry.parameter->name == name; });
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
        if (!detail::convertTypedValue(value, *parameter, converted)) {
            // One phrase answers "what does this parameter expect" on every entry, so the typed entry names the whole
            // admitted set exactly as the funnel does (G6).
            result.problem = String(u8"parameter --") + name + u8" expects " + detail::parameterExpectation(*parameter);
            return result;
        }
        provided.push_back({ parameter, converted });
    }

    // Defaults, the missing report and the record the call leaves behind are the step BOTH entries end in: one
    // function owns what a call turns into, whichever entry produced the values (appfw-command-arguments.md 2.4).
    detail::AssembledCall assembled = detail::assembleCall(declaration, provided);
    if (!assembled.problem.empty()) {
        result.problem = std::move(assembled.problem);
        return result;
    }
    result.canonical = std::move(assembled.canonical);
    result.ok        = true;
    return result;
}

namespace
{

/**
 * @brief What is wrong with one parameter's declared constraint, in one sentence, or empty when nothing is.
 *
 * @details
 * - A declaration is checked where it enters the process, so every one of these is decided without a call: the arm
 *   must fit the kind, a bound must be finite (and integral for an Integer parameter), the two ends must not invert,
 *   an equal pair must not be excluded on both sides, a length range must be non-negative and ordered, and a pattern
 *   must compile.
 * - The value-side twin is constraintProblem(); this function never looks at a value.
 *
 * @param parameter Parameter whose declaration is checked.
 * @return The sentence naming the parameter and the defect; empty when the declaration is legal.
 */
String constraintDeclarationProblem(const CommandParameter& parameter)
{
    if (!parameter.constraint.has_value()) {
        return {};
    }
    if (const auto* text_constraint = std::get_if<CommandTextConstraint>(&*parameter.constraint)) {
        if (parameter.kind != CommandParameterKind::String) {
            return String(u8"parameter '") + parameter.name + u8"' declares a text constraint but is not a String";
        }
        if (text_constraint->min_length.has_value() && *text_constraint->min_length < 0) {
            return String(u8"parameter '") + parameter.name + u8"' declares a negative minimum length";
        }
        if (text_constraint->max_length.has_value() && *text_constraint->max_length < 0) {
            return String(u8"parameter '") + parameter.name + u8"' declares a negative maximum length";
        }
        if (text_constraint->min_length.has_value() && text_constraint->max_length.has_value()
            && *text_constraint->max_length < *text_constraint->min_length) {
            return String(u8"parameter '") + parameter.name + u8"' declares a length range whose maximum is below its minimum";
        }
        if (!text_constraint->pattern.empty() && !detail::compileWholeTextPattern(text_constraint->pattern).isValid()) {
            return String(u8"parameter '") + parameter.name + u8"' declares a pattern that does not compile";
        }
        return {};
    }

    const CommandNumberInterval& interval = std::get<CommandNumberInterval>(*parameter.constraint);
    if (parameter.kind != CommandParameterKind::Integer && parameter.kind != CommandParameterKind::Double) {
        return String(u8"parameter '") + parameter.name + u8"' declares a numeric interval but is not numeric";
    }
    const auto boundProblem = [&parameter](const CommandNumberBound& bound, const char* side) -> String {
        if (!std::isfinite(bound.value)) {
            return String(u8"parameter '") + parameter.name + u8"' declares a non-finite " + String::fromUtf8(side) + u8" bound";
        }
        if (parameter.kind == CommandParameterKind::Integer
            && (bound.value != std::trunc(bound.value)
                || bound.value < static_cast<double>(std::numeric_limits<int>::min())
                || bound.value > static_cast<double>(std::numeric_limits<int>::max()))) {
            return String(u8"parameter '") + parameter.name + u8"' declares a fractional " + String::fromUtf8(side)
                   + u8" bound but is an Integer";
        }
        return {};
    };
    if (interval.lower.has_value()) {
        if (String problem = boundProblem(*interval.lower, "lower"); !problem.empty()) {
            return problem;
        }
    }
    if (interval.upper.has_value()) {
        if (String problem = boundProblem(*interval.upper, "upper"); !problem.empty()) {
            return problem;
        }
    }
    if (interval.lower.has_value() && interval.upper.has_value()) {
        if (interval.lower->value > interval.upper->value) {
            return String(u8"parameter '") + parameter.name + u8"' declares a lower bound above its upper bound";
        }
        if (interval.lower->value == interval.upper->value && interval.lower->excluded && interval.upper->excluded) {
            return String(u8"parameter '") + parameter.name + u8"' declares an empty interval";
        }
    }
    return {};
}

} // namespace

String declarationProblem(std::span<const CommandParameterSet> sets)
{
    std::size_t         default_count = 0;
    std::vector<String> set_names;
    for (const CommandParameterSet& set : sets) {
        if (set.is_default) {
            ++default_count;
        }
        if (!set.name.empty()) {
            if (!detail::isDeclarationName(set.name)) {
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

        std::vector<String>  names;
        std::vector<char8_t> short_names;
        std::vector<int>     positions;
        for (const CommandParameter& parameter : set.parameters) {
            if (!detail::isDeclarationName(parameter.name)) {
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
            if (const String problem = constraintDeclarationProblem(parameter); !problem.empty()) {
                return problem;
            }
            if (parameter.default_value.has_value()) {
                CommandValue converted;
                if (!detail::convertTypedValue(*parameter.default_value, parameter, converted)) {
                    return String(u8"default of parameter '") + parameter.name + u8"' does not match its kind";
                }
                if (!detail::constraintProblem(parameter, converted).empty()) {
                    return String(u8"default of parameter '") + parameter.name + u8"' is outside its constraint";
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

String commandHelpText(const String& command_name, const String& description, std::span<const CommandParameterSet> sets,
                       std::span<const CommandOutput> outputs)
{
    // The usage line leads: it is the one line a caller copies back and the one an existing script greps for. The rest
    // of the help is the SAME declaration rendered for a reader - one grammar, two renderings (G1), so a parameter
    // added to a command appears here without a second vocabulary to keep in sync.
    String text = commandUsageText(command_name, sets);
    if (!description.empty()) {
        text += u8"\n\n";
        text += description;
    }

    const auto appendParameterSection = [&text](const char8_t* title, std::span<const CommandParameter> parameters,
                                                bool positional) {
        std::vector<const CommandParameter*> rows;
        std::size_t                          width = 0;
        for (const CommandParameter& parameter : parameters) {
            if ((parameter.position >= 0) == positional) {
                rows.push_back(&parameter);
                width = std::max(width, parameterUsage(parameter).size());
            }
        }
        if (rows.empty()) {
            return;
        }
        text += u8"\n\n";
        text += title;
        for (const CommandParameter* parameter : rows) {
            const String spelling = parameterUsage(*parameter);
            text += u8"\n  ";
            text += spelling;
            if (!parameter->description.empty()) {
                for (std::size_t index = spelling.size(); index < width + 2; ++index) {
                    text += u8" ";
                }
                text += parameter->description;
            }
        }
    };

    for (const CommandParameterSet& set : sets) {
        if (sets.size() > 1) {
            text += u8"\n\n";
            if (set.name.empty()) {
                text += u8"set:";
            }
            else {
                text += u8"set ";
                text += set.name;
                text += u8":";
            }
        }
        appendParameterSection(u8"arguments:", set.parameters, /*positional=*/true);
        appendParameterSection(u8"options:", set.parameters, /*positional=*/false);
    }

    if (!outputs.empty()) {
        text += u8"\n\noutputs:";
        for (const CommandOutput& output : outputs) {
            text += u8"\n  ";
            text += output.name;
            text += u8": ";
            text += detail::shapeLabel(output.shape);
        }
    }
    return text;
}

std::optional<CommandSetSelection> selectParameterSet(std::span<const CommandParameterSet> sets,
                                                      std::span<const String>             argument_tokens)
{
    // A discriminant is the first argument token, matched case-insensitively against every declared name - including
    // the default set's, because naming a default set is allowed and changes nothing else.
    if (!argument_tokens.empty()) {
        for (std::size_t index = 0; index < sets.size(); ++index) {
            if (!sets[index].name.empty() && detail::equalsIgnoreCase(argument_tokens.front(), sets[index].name)) {
                return CommandSetSelection{ index, 1 };
            }
        }
    }

    // The default set applies when the call names none; a single spelling needs no `is_default` flag.
    for (std::size_t index = 0; index < sets.size(); ++index) {
        if (sets[index].is_default) {
            return CommandSetSelection{ index, 0 };
        }
    }
    if (sets.size() == 1) {
        return CommandSetSelection{ 0, 0 };
    }
    return std::nullopt;
}

String CommandArgumentWord::value(std::span<const String> tokens) const
{
    if (!value_token.has_value()) {
        return {};
    }

    // The value is attached to the spelling (`--name=value`) when its token is the spelling token itself; otherwise
    // the following token IS the value, whatever it looks like.
    const String& text = tokens[*value_token];
    if (*value_token != token) {
        return text;
    }
    const std::size_t equals = text.find(u8'=');
    return equals == String::npos ? String{} : text.substr(equals + 1);
}

CommandArgumentReading::CommandArgumentReading(const CommandParameterSet& set, std::span<const String> tokens)
  : set_(&set)
{
    words_.reserve(tokens.size());

    // The parameters the words before the current one provide: duplicate detection and the awaited position ask it.
    std::vector<const CommandParameter*> provided;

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
    // The slot the next positional value lands in, and the kind that decides whether a leading-dash token is a value.
    const auto awaitedPositional = [&set, &provided]() -> const CommandParameter* {
        const CommandParameter* next = nullptr;
        for (const CommandParameter& parameter : set.parameters) {
            if (parameter.position < 0 || std::ranges::find(provided, &parameter) != provided.end()) {
                continue;
            }
            if (next == nullptr || parameter.position < next->position) {
                next = &parameter;
            }
        }
        return next;
    };
    // Records that a word provides the parameter; true when an earlier word already did.
    const auto provide = [&provided](const CommandParameter* parameter) {
        if (std::ranges::find(provided, parameter) != provided.end()) {
            return true;
        }
        provided.push_back(parameter);
        return false;
    };

    bool options_open = true;
    for (std::size_t index = 0; index < tokens.size(); ++index) {
        const String&       token = tokens[index];
        CommandArgumentWord word;
        word.token = index;

        if (options_open && token == u8"--") {
            options_open = false;
            word.kind    = CommandArgumentWordKind::Terminator;
            words_.push_back(word);
            continue;
        }

        const CommandParameter* awaited        = awaitedPositional();
        const bool              negative_value = options_open && looksLikeNumber(token) && awaited != nullptr &&
                                    isNumericKind(awaited->kind);

        if (options_open && token.size() > 2 && token[0] == u8'-' && token[1] == u8'-') {
            word.kind = CommandArgumentWordKind::Option;
            String            name   = token.substr(2);
            const std::size_t equals = name.find(u8'=');
            if (equals != String::npos) {
                word.value_token = index;
                name             = name.substr(0, equals);
            }
            word.parameter = findByName(name);
            if (!word.value_token.has_value() && index + 1 < tokens.size()) {
                word.value_token = ++index;
            }
            if (word.parameter != nullptr) {
                word.duplicate = provide(word.parameter);
            }
            words_.push_back(word);
            continue;
        }

        if (options_open && token.size() == 2 && token[0] == u8'-' && token[1] != u8'-' && !negative_value) {
            word.kind      = CommandArgumentWordKind::Option;
            word.parameter = findByShort(token[1]);
            if (index + 1 < tokens.size()) {
                word.value_token = ++index;
            }
            if (word.parameter != nullptr) {
                word.duplicate = provide(word.parameter);
            }
            words_.push_back(word);
            continue;
        }

        if (options_open && token.size() > 1 && token[0] == u8'-' && !negative_value) {
            // A leading-dash token that names no option and does not start a negative value: dispatch refuses it, so
            // the word takes no value and fills no position.
            word.kind = CommandArgumentWordKind::Option;
            words_.push_back(word);
            continue;
        }

        word.kind      = CommandArgumentWordKind::Value;
        word.parameter = awaited;
        if (awaited != nullptr) {
            provide(awaited);
        }
        words_.push_back(word);
    }
}

bool CommandArgumentReading::isProvided(const CommandParameter& parameter) const noexcept
{
    return std::ranges::any_of(words_, [&parameter](const CommandArgumentWord& word) { return word.parameter == &parameter; });
}

const CommandParameter* CommandArgumentReading::nextPositional() const noexcept
{
    const CommandParameter* next = nullptr;
    for (const CommandParameter& parameter : set_->parameters) {
        if (parameter.position < 0 || isProvided(parameter)) {
            continue;
        }
        if (next == nullptr || parameter.position < next->position) {
            next = &parameter;
        }
    }
    return next;
}

const CommandParameter* CommandArgumentReading::awaitedParameter() const noexcept
{
    if (words_.empty()) {
        return nullptr;
    }
    const CommandArgumentWord& last = words_.back();
    if (last.kind == CommandArgumentWordKind::Option && last.parameter != nullptr && !last.value_token.has_value()) {
        return last.parameter;
    }
    return nullptr;
}

bool CommandArgumentReading::isOptionParsingOpen() const noexcept
{
    return std::ranges::none_of(words_, [](const CommandArgumentWord& word) { return word.kind == CommandArgumentWordKind::Terminator; });
}

VN_APPFW_NS_END
