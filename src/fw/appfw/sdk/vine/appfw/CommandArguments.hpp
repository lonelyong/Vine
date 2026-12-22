#pragma once

#include "appfw_global.hpp"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include <vine/String.hpp>
#include <vine/math/Point3.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief Splits one command line into the tokens a CommandArguments carries.
 *
 * @details
 * - Whitespace separates tokens; double quotes group; backslashes follow the Windows C runtime
 *   rules, so a line and the process argv split identically.
 * - It is LEXICAL only: `--`, `-l10` and `--name=value` carry no meaning here.
 *   The token reaches the command unchanged and the command decides what it means.
 * - An empty quoted token (`""`) is a token; an unterminated quote takes the rest of the line,
 *   which is what the C runtime does too.
 * - Every text source (console, startup arguments, macro replay, tests) calls this one
 *   implementation, so there is exactly one dialect.
 * - This is the DIALECT only, and it never refuses: a whole line as an ENTRY receives it is read with
 *   splitCommandLine() below, which applies the line's bound before this split and names why a line yields no token.
 *
 * @param line Text to split.
 * @return The tokens, in input order; empty when the line holds no token.
 */
VN_APPFW_API std::vector<String> tokenizeCommandLine(const String& line);

/**
 * @brief Longest command line, in characters: the text typed into the text entry, or the argument text a
 * programmatic carrier holds (tokens / value spellings summed; the command name is not counted).
 *
 * @details
 * - One bound for the whole line, not one per parameter: it also keeps the text the history records bounded, and it
 *   covers any single argument without a second per-parameter rule (D12 of appfw-command-arguments.md, C14).
 * - It is applied BEFORE a line is split (splitCommandLine()), so an over-long text is never materialised as tokens:
 *   input that can never run must not cost the dispatcher, or a host asking what the line declares, the split.
 */
inline constexpr std::size_t kMaxCommandLineLength = 8192;

/**
 * @brief What splitCommandLine() made of a line.
 *
 * @details
 * - Three states, because the readers report them differently: the text entry refuses `Empty` and `TooLong` with
 *   different sentences, while a host asking what the line declares renders nothing for either. Collapsing them into
 *   an empty token list would make one reader re-derive the reason from the text.
 */
enum class CommandLineSplitStatus : std::uint8_t
{
    /// The line holds at least a command name; `tokens` carries the name and the arguments, in order.
    Split,

    /// The line holds no token: it is blank or only whitespace.
    Empty,

    /// The line is longer than kMaxCommandLineLength and was NOT split.
    TooLong,
};

/**
 * @brief What splitCommandLine() produced: the tokens of one command line, or the reason there are none.
 */
struct CommandLineSplitResult
{
    /// What the line turned out to be.
    CommandLineSplitStatus status = CommandLineSplitStatus::Empty;

    /// The command name followed by its arguments; empty unless the status is Split.
    std::vector<String> tokens;
};

/**
 * @brief Splits one command line the way a text ENTRY does: the bound first, then the tokens.
 *
 * @details
 * - This is the ONE place the ordering rule is expressed (C14): an over-long line is refused BEFORE it is split, so
 *   neither the dispatch entry nor a host asking what the line declares can materialise tokens for input that can
 *   never run. A reader that checked the bound itself would be a second answer to the same question (G1).
 * - The dialect is tokenizeCommandLine() above (whitespace separated, double quotes group, backslashes follow the
 *   Windows C runtime rules); the difference is the bound and the named reason a line yields no token.
 *
 * @param line Text to split; borrowed for the call.
 * @return The status and, for `Split`, the command name and the arguments.
 */
VN_APPFW_API CommandLineSplitResult splitCommandLine(const String& line);

/**
 * @brief One typed parameter value: the closed vocabulary a declared command uses.
 *
 * @details
 * - The value is what a declared parameter holds after dispatch converted the token (or the
 *   caller's typed value) with the parameter's kind; the command reads it through
 *   CommandArguments::value<T>(), never by re-parsing text.
 * - The vocabulary is closed on purpose: text, whole numbers, finite numbers and points cover
 *   every declared kind today, and a new kind adds a variant alternative here rather than a
 *   second convention beside it.
 * - File and directory paths travel as text; the kind that declares them belongs to
 *   CommandParameter, not to the stored value.
 * - A declared OUTPUT may additionally carry records and lists (CommandShape): that is ONE storage
 *   alternative - an ordered sequence of values - and whether a sequence is a record or a list is the
 *   declaration's word, never the value's. A parameter still converts to a leaf, so a sequence appears
 *   only in a command result.
 * - The type has value semantics and its canonical spelling is CommandValue::toString(), which
 *   is what the recorded invocation carries; a sequence has no such spelling (see toString()).
 */
class VN_APPFW_API CommandValue {
  public:
    /**
     * @brief The storage kinds a value can hold.
     *
     * @details
     * - String covers CommandParameterKind::String, `File`, `Directory`, `Choice` and `Source`: the
     *   declaration says what the text means, the value only carries it.
     * - List covers a declared output's record and list shapes alike: both are an ordered sequence of
     *   values, and only the declaration's shape says whether the positions are named fields or a
     *   repeated element.
     */
    enum class Kind : std::uint8_t
    {
        None,    ///< No value (a default-constructed or moved-from instance).
        String,  ///< Text.
        Integer, ///< A whole number.
        Double,  ///< A finite number.
        Point3d, ///< Three finite numbers.
        List,    ///< An ordered sequence of values (a declared record or list).
    };

  public:
    /**
     * @brief Constructs an empty value.
     */
    CommandValue() = default;

    /**
     * @brief Constructs a text value.
     *
     * @param value The text; copied.
     */
    CommandValue(String value);

    /**
     * @brief Constructs a text value from a literal.
     *
     * @param value The text; copied.
     */
    CommandValue(const char8_t* value);

    /**
     * @brief Constructs a whole-number value.
     *
     * @param value The number.
     */
    CommandValue(int value);

    /**
     * @brief Constructs a number value.
     *
     * @param value The number.
     */
    CommandValue(double value);

    /**
     * @brief Constructs a point value.
     *
     * @param value The point.
     */
    CommandValue(math::Point3d value);

    /**
     * @brief Constructs a sequence value: a declared record's fields or a declared list's items.
     *
     * @details
     * - The items are the raw storage of either shape; the declaration decides how they are read, so an
     *   empty sequence is an empty record or an empty list depending on the shape it is checked against.
     *
     * @param items The values in order; taken over.
     */
    CommandValue(std::vector<CommandValue> items);

  public:
    /**
     * @brief Returns the storage kind of the value.
     *
     * @return The kind; `None` when the value is empty.
     */
    Kind kind() const noexcept;

    /**
     * @brief Returns whether the value holds nothing.
     *
     * @return true when the value is empty.
     */
    bool isNull() const noexcept;

    /**
     * @brief Returns the text when the value holds one.
     *
     * @return The text, or nullptr for another kind.
     */
    const String* stringValue() const noexcept;

    /**
     * @brief Returns the whole number when the value holds one.
     *
     * @return The number, or nullptr for another kind.
     */
    const int* integerValue() const noexcept;

    /**
     * @brief Returns the number when the value holds one.
     *
     * @return The number, or nullptr for another kind.
     */
    const double* doubleValue() const noexcept;

    /**
     * @brief Returns the point when the value holds one.
     *
     * @return The point, or nullptr for another kind.
     */
    const math::Point3d* pointValue() const noexcept;

    /**
     * @brief Returns the items when the value holds a sequence.
     *
     * @return The items, or nullptr for another kind.
     */
    const std::vector<CommandValue>* listValue() const noexcept;

    /**
     * @brief Returns the canonical text of the value.
     *
     * @details
     * - A number is written in its shortest round-trip spelling, a point as `x,y,z`; the text
     *   is what a recorded invocation carries, so tokenizeCommandLine() plus the declaration
     *   reproduces this value.
     * - A sequence has no token spelling, because no declared parameter converts to one and no
     *   canonical record carries one; it answers empty, the same as an empty value.
     *
     * @return The canonical text; empty for an empty value and for a sequence.
     */
    String toString() const;

  private:
    std::variant<std::monostate, String, int, double, math::Point3d, std::vector<CommandValue>> value_;
};

/**
 * @brief Reads one typed value out of a CommandValue.
 *
 * @details
 * - One definition for every typed read: CommandArguments::value<T>() (a declared parameter) and
 *   CommandResult::output<T>() (a declared output) both read through it, so the T a caller asks for and the
 *   kind the value holds are compared the same way in both places.
 * - `T` must be `String`, `int`, `double` or `math::Point3d`; a mismatch is a bug in the caller, not a user
 *   error, and answers `std::nullopt` (it never throws).
 *
 * @param value Value to read.
 * @return The value as `T`, or `std::nullopt` when it holds another kind.
 */
template <typename T>
std::optional<T> commandValueAs(const CommandValue& value)
{
    if constexpr (std::is_same_v<T, String>) {
        if (const String* found = value.stringValue()) {
            return *found;
        }
    }
    else if constexpr (std::is_same_v<T, int>) {
        if (const int* found = value.integerValue()) {
            return *found;
        }
    }
    else if constexpr (std::is_same_v<T, double>) {
        if (const double* found = value.doubleValue()) {
            return *found;
        }
    }
    else if constexpr (std::is_same_v<T, math::Point3d>) {
        if (const math::Point3d* found = value.pointValue()) {
            return *found;
        }
    }
    else {
        static_assert(sizeof(T) == 0, "a CommandValue reads as String, int, double or math::Point3d");
    }
    return std::nullopt;
}

/**
 * @brief The arguments of one execution: the tokens typed after the command name, plus the typed values a declaration produced.
 *
 * @details
 * - An undeclared command receives exactly the tokens typed after its name, and interpreting
 *   them (positions, `--name`, a private grammar) is its own business; splitting the line into
 *   tokens is the one piece the framework always owns, because quoting must not be
 *   re-implemented by every command.
 * - The manager copies the arguments into the execution frame when it dispatches, so they are
 *   immutable afterwards and may be read from whatever thread the command resumes on.
 * - An execution without arguments holds an empty instance, never a null one: commands read
 *   tokens() without guarding for absence.
 * - toString() is the canonical record used by events, the history and macro replay; it is the
 *   exact inverse of tokenizeCommandLine(), so a recorded invocation can be replayed verbatim.
 * - A declared command receives the canonical form: the parameter-set discriminant first (unless
 *   the set is the default one), then `--name value` in declaration order, defaults included.
 *   The typed values beside it are the same facts in their converted form, and setName() is the
 *   typed read of the discriminant.
 */
class VN_APPFW_API CommandArguments {
  public:
    CommandArguments() = default;

    /**
     * @brief Builds the arguments from already-split tokens.
     *
     * @param tokens Tokens in input order; taken over by the instance.
     */
    explicit CommandArguments(std::vector<String> tokens);

    /**
     * @brief Builds the validated form dispatch produced: canonical tokens, typed values and the set selected.
     *
     * @details
     * - Called by the dispatcher after it validated an invocation against the command's
     *   declaration; a command never builds one itself.
     * - `tokens` is the canonical record and `values` the converted values, both in declaration
     *   order.
     *
     * @param tokens   Canonical tokens (C10 of appfw-command-arguments.md).
     * @param values   Converted values, in declaration order.
     * @param set_name Declared name of the selected parameter set; empty when it declares none.
     */
    CommandArguments(std::vector<String> tokens, std::vector<std::pair<String, CommandValue>> values, String set_name);

    /**
     * @brief Builds proposed typed values for a declared command.
     *
     * @details
     * - The C++ shape of the name entry: dispatch validates these against the declaration with
     *   the same function that validates tokens, so a typed call and an equivalent text call
     *   produce the same canonical record.
     * - Only a declared command accepts them: a command with no declaration answers
     *   `CommandStatus::InvalidArguments`.
     *
     * @param values Named values in caller order; a repeated name is refused at dispatch.
     * @return The proposed arguments, before validation.
     */
    static CommandArguments fromValues(std::initializer_list<std::pair<String, CommandValue>> values);

    /**
     * @brief Builds proposed typed values from a list the caller composes at run time.
     *
     * @details
     * - THE DYNAMIC SHAPE OF THE SAME CALL: a caller whose entries depend on a value it just read - a surface that
     *   states the one field the chosen row reads - pushes them into a vector instead of writing one call per
     *   combination of entries (`G1`, `G7`).
     * - The values go through the same validation, so a typed call and an equivalent text call still produce one
     *   canonical record (`G6`).
     *
     * @param values Named values in caller order; a repeated name is refused at dispatch.
     * @return The proposed arguments, before validation.
     */
    static CommandArguments fromValues(std::vector<std::pair<String, CommandValue>> values);

  public:
    /**
     * @brief Returns the tokens this execution carries.
     *
     * @details
     * - The input tokens in input order for an undeclared command; the canonical record for a
     *   declared one (see toString()).
     *
     * @return A view over the tokens; empty when the execution has no arguments.
     */
    std::span<const String> tokens() const noexcept;

    /**
     * @brief Returns the typed values the validator produced, in declaration order.
     *
     * @return A view over the values; empty for an undeclared command or one with no values.
     */
    std::span<const std::pair<String, CommandValue>> values() const noexcept;

    /**
     * @brief Returns the spelling the call selected, as the declaration named it.
     *
     * @details
     * - This is the typed read of the parameter-set discriminant: a command whose sets are separate
     *   spellings (`export stl ...` / `export ply ...`) reads WHICH spelling ran here, instead of
     *   re-reading `tokens()` and assuming the first token is a set name.
     * - Empty for an undeclared command, and for a set that declares no name (the default spelling).
     * - Dispatch fills it; a record a command builds itself (`CommandArguments(tokens)`) carries none.
     *
     * @return The selected set's declared name; empty when the call named no spelling.
     */
    const String& setName() const noexcept;

    /**
     * @brief Returns a declared parameter's typed value.
     *
     * @details
     * - The name is the declared spelling, without the leading dashes.
     * - `T` must match the declared kind: `String` for text, choice, file and directory
     *   parameters; `int` for an integer; `double` for a number; `math::Point3d` for a point.
     *   A mismatch is a bug in the command, not a user error, and answers `std::nullopt`.
     * - A parameter that is absent and has no default also answers `std::nullopt`.
     *
     * @param name Declared parameter name.
     * @return The value, or `std::nullopt` when it is absent or has another kind.
     */
    template <typename T>
    std::optional<T> value(const String& name) const
    {
        for (const auto& entry : values_) {
            if (entry.first == name) {
                return commandValueAs<T>(entry.second);
            }
        }
        return std::nullopt;
    }

    /**
     * @brief Returns the number of tokens.
     *
     * @return Token count.
     */
    std::size_t size() const noexcept;

    /**
     * @brief Returns whether this carrier holds no token.
     *
     * @return true when tokens() is empty. A declared command receives its canonical record even when the caller typed
     *         nothing - defaults included - so this is not "the user supplied no argument".
     */
    bool empty() const noexcept;

    /**
     * @brief Returns the token at an index.
     *
     * @param index Token index; must be smaller than size().
     * @return The token.
     */
    const String& operator[](std::size_t index) const;

    /**
     * @brief Returns the canonical text of these arguments.
     *
     * @details
     * - Tokens are separated by single spaces; a token that is empty or holds whitespace or a
     *   double quote is quoted with backslash escapes.
     * - tokenizeCommandLine(toString()) reproduces tokens() exactly, which is what makes the
     *   history and the events replayable.
     *
     * @return The text to record and to hand back to tokenizeCommandLine().
     */
    String toString() const;

  private:
    std::vector<String>                              tokens_;
    std::vector<std::pair<String, CommandValue>>     values_;
    String                                           set_name_;
};

VN_APPFW_NS_END
