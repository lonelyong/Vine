#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <vine/String.hpp>

#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandDeclaration.hpp>

VN_APPFW_NS_BEGIN

// The framework's operations on one declared parameter set: whether a declaration is well formed, which spelling a
// call names, the words an argument token list spells, whether typed values fit the declaration, and the generated
// usage and help.
//
// This is framework MECHANISM, not SDK surface. An author DECLARES (CommandDeclaration.hpp) and IMPLEMENTS
// (Command.hpp); a command body never parses a line, because dispatch already did, and a host reads
// CommandManager::commandUsage() / commandAvailability() instead of calling these. The header lives in src/ so the
// SDK carries only what an author states and implements
//
// The symbols still carry VN_APPFW_API, and that is a LINK fact, not an SDK promise: this module is a DLL, the module's
// own tests are executables that link it and include this header, and on Windows a declaration without the macro is an
// unresolved external at their link. On Linux VN_APPFW_API expands to nothing (the module hides no visibility), which is
// why an omission would go unnoticed here - `scripts/check_export_annotations.py` checks every such declaration.
//
// The `detail` namespace at the end holds what this file shares with the dispatcher and the registration checks - one
// declaration name, one kind label, one typed-value conversion, one case-insensitive compare - so no translation unit
// copies another.

/**
 * @brief One typed argument set checked against one declaration: the canonical values, or what refused them.
 *
 * @details
 * - A TYPED call carries values, not a command line: unknown and duplicate names are refused, every value is
 *   converted to its parameter's kind, defaults are filled, and a required parameter that is still missing is named
 *   (`G1`, `G4`).
 * - Command dispatch and document-type creation both ask checkArguments(): a document's creation values and a
 *   command's arguments are one grammar, so the two entry points cannot answer "what fits this declaration"
 *   differently (`G6`).
 * - The token grammar of a text entry stays in the dispatch path; this checks VALUES only.
 */
struct VN_APPFW_API CheckedArguments
{
    /// Whether the call fits the declaration.
    bool ok{ false };
    /// The values with defaults filled, in declaration order; valid when ok.
    CommandArguments canonical;
    /// What refused the call; empty when ok.
    String problem;
};

/**
 * @brief Checks one typed argument set against one declared parameter set.
 *
 * @details
 * - The declared parameter set is the contract: a name it does not declare cannot be supplied, a value that does
 *   not fit its kind is refused, and a required parameter without a value is the one failure a caller cannot avoid
 *   by convention.
 * - A default is filled here, so the consumer of the canonical values (a command body, a document factory) never
 *   repeats the "what to use when it is absent" rule.
 *
 * @param declaration The set the values must fit.
 * @param input       The typed values a caller states; tokens are ignored (a typed call has none).
 * @return The canonical values with defaults, or the sentence that refused the call.
 */
VN_APPFW_API CheckedArguments checkArguments(const CommandParameterSet& declaration, const CommandArguments& input);

/**
 * @brief Checks one declared parameter table: what would make every call against it ill defined.
 *
 * @details
 * - A declaration is registration data (design point 2.9), so it is checked where it ENTERS the process: a command's
 *   `parameterSets()` at registration and a document type's `creation` at registerType(). Both call this function, so
 *   a table one entry accepts cannot be refused by the other (`G1`, `G6`).
 * - The rules are the ones a call could otherwise only discover by failing: a name that is not one token, a second
 *   set, parameter, short name or position, a required parameter with a default, a default that does not fit its
 *   kind, a `Choice` with no (or duplicate) choices, choices on another kind.
 * - It checks the DECLARATION, never a value: checkArguments() is the value-side rule.
 *
 * @param sets Declared parameter sets; empty is valid, a command declaring none.
 * @return What is wrong, in one sentence; empty when the declaration is valid.
 */
VN_APPFW_API String declarationProblem(std::span<const CommandParameterSet> sets);

/**
 * @brief Generates the usage text of a command from its declaration.
 *
 * @details
 * - One line per parameter set: `usage: name [set] <parameter> ...`, where a parameter is rendered as the
 *   token the parser accepts - its kind, its choices, a `?` when optional and its default value - and the
 *   default set is marked `(default)`.
 * - The text is generated from the declaration and never hand-written, so help, the listing and the
 *   InvalidArguments message cannot drift from the grammar.
 * - An undeclared command renders `usage: name`: it declares no parameters, and the line names the one
 *   thing the framework knows about the call.
 *
 * @param command_name Name the usage starts with.
 * @param sets         Declared parameter sets; empty for a command that declares none.
 * @return The usage text, one line per set.
 */
VN_APPFW_API String commandUsageText(const String& command_name, std::span<const CommandParameterSet> sets);

/**
 * @brief Generates the full help of a command from its declaration.
 *
 * @details
 * - The usage line leads (the one line a caller copies back and a script greps for); the description follows, then
 *   one section per non-empty group: `arguments:` (positional parameters), `options:` (named ones) and `outputs:`.
 *   Every row is the same token `commandUsageText()` renders, so the help and the usage cannot spell one parameter
 *   two ways (G1).
 * - A parameter's declared description is the row's text; an absent description leaves the row bare rather than
 *   inventing one. A default stays the `=value` suffix the usage line already uses: one spelling, not two.
 * - With several parameter sets, each set's rows follow a `set <name>:` header; a set is a complete spelling, so
 *   the help shows them as the alternatives they are.
 * - Nothing is instantiated: the caller passes the declaration cached at registration.
 *
 * @param command_name Name the usage starts with.
 * @param description  What the command does; empty = no description line.
 * @param sets         Declared parameter sets; empty for a command that declares none.
 * @param outputs      Declared results; empty when the command declares none.
 * @return The multi-line help text.
 */
VN_APPFW_API String commandHelpText(const String&                     command_name,
                                    const String&                     description,
                                    std::span<const CommandParameterSet> sets,
                                    std::span<const CommandOutput>      outputs);

/**
 * @brief The parameter set a call names, and how many leading tokens its discriminant occupied.
 */
struct CommandSetSelection
{
    /// Index into the declaration the call was resolved against.
    std::size_t index{ 0 };

    /// Leading argument tokens the discriminant occupied: 1 when the call named a set, 0 when it named none.
    std::size_t consumed{ 0 };
};

/**
 * @brief Selects the parameter set a call uses: an explicit discriminant, then the default set, then the only set.
 *
 * @details
 * - This is the one implementation of the rule `CommandParameterSet` states: dispatch, the console completer and any
 *   host that reads a declaration ask this function, so "which spelling does this call name" cannot be answered two
 *   ways (`G1`).
 * - Only the first argument token can be a discriminant, and the match is case-insensitive; naming the default set is
 *   allowed and returns the same set with `consumed == 1`.
 * - A typed call carries values, not a command line, so it passes no tokens and gets the default (or only) set.
 *
 * @param sets            Declared parameter sets; must not be empty.
 * @param argument_tokens Tokens after the command name, as typed; empty for a typed call.
 * @return The selected set, or std::nullopt when several spellings are declared and the call names none of them.
 */
VN_APPFW_API std::optional<CommandSetSelection> selectParameterSet(std::span<const CommandParameterSet> sets,
                                                                   std::span<const String>             argument_tokens);

/**
 * @brief What one word of an argument token list is.
 */
enum class CommandArgumentWordKind : std::uint8_t
{
    /// `--`: option parsing ends here; the word names no parameter and takes no value.
    Terminator,

    /// An option spelling (`--name`, `--name=value`, `-s`); the parameter is null when no parameter declares it.
    Option,

    /// A positional value: it fills the lowest declared position no earlier word provides.
    Value,
};

/**
 * @brief One word of an argument token list, as the declared grammar reads it.
 *
 * @details
 * - A TOKEN is what tokenizeCommandLine() emits (CommandArguments::tokens()); a WORD is one declared argument one or
 *   two tokens spell - which is why `token` and `value_token` are token indices and the word is the pair.
 * - A word holds one or two tokens: the spelling at `token`, and the value at `value_token` - the same token for
 *   `--name=value`, the following one for `--name value`, none when the word takes no value.
 * - An option spelling always borrows the next token as its value, even when the name matches no parameter: the
 *   grammar gives it that token, and whether the word is legal is the validator's decision, not the reading's.
 * - A positional word that finds no free position keeps `parameter == nullptr` instead of disappearing, so a
 *   caller sees that it was there.
 */
struct VN_APPFW_API CommandArgumentWord
{
    /**
     * @brief Returns the text of the value the word holds.
     *
     * @param tokens The token span the reading was taken from.
     * @return The value text; empty when the word holds no value or when an attached value is empty. A caller that
     *         must tell those apart checks `value_token` first.
     */
    String value(std::span<const String> tokens) const;

    /// What the word is.
    CommandArgumentWordKind kind{ CommandArgumentWordKind::Value };

    /// Index (into the reading's token span) of the token that spells the word.
    std::size_t token{ 0 };

    /// Index of the token holding the word's value; std::nullopt when it holds none. It is `token` itself when the
    /// value is attached (`--name=value`) and the following token when it is separate (`--name value`, `-s value`).
    std::optional<std::size_t> value_token;

    /// Parameter the word names or fills; nullptr when it names none.
    const CommandParameter* parameter{ nullptr };

    /// Whether an earlier word already provides the same parameter.
    bool duplicate{ false };
};

/**
 * @brief One argument token list read against one declared parameter set: the words it spells and what it still owes.
 *
 * @details
 * - Constructing is reading: the tokens are walked once with the declared grammar - `--` ends option parsing,
 *   `--name value` / `--name=value` / `-s value` name a parameter and borrow the next token as its value, a token
 *   starting like a negative number is a positional value while the awaited position reads numbers, and every other
 *   token is a positional value.
 * - Dispatch converts the value tokens and turns the first illegal word into a refusal; console completion asks the
 *   same reading which parameters are provided, which position is next and which value is awaited. One walk answers
 *   "what does this line already say" for both (`G1`).
 * - The reading CLASSIFIES; it never converts a value, fills a default, builds a record or refuses a call. Its walk
 *   is forgiving on purpose - an unknown option, a word with a missing value and a positional word past the declared
 *   positions are reported in the word and the walk continues - because completion works on lines the validator
 *   rejects; dispatch stops at the first such word.
 *
 * @warning
 * - Every `parameter` names an element of the set the reading was built from: the reading borrows the declaration
 *   and must not outlive it.
 */
class VN_APPFW_API CommandArgumentReading
{
  public:
    /**
     * @brief Reads one argument token list against one declared parameter set.
     *
     * @param set    Parameter set the call's selected spelling declared.
     * @param tokens Argument tokens, command name and discriminant excluded.
     */
    CommandArgumentReading(const CommandParameterSet& set, std::span<const String> tokens);

    /**
     * @brief Returns the words in token order; a word's value token is consumed, so each token belongs to one word.
     *
     * @return The words, borrowed from the reading.
     */
    std::span<const CommandArgumentWord> words() const noexcept
    {
        return words_;
    }

    /**
     * @brief Whether a named or a positional word already fills the parameter.
     *
     * @param parameter Parameter to look for; must belong to the set the reading was built from.
     * @return true when the line provides it.
     */
    bool isProvided(const CommandParameter& parameter) const noexcept;

    /**
     * @brief Returns the parameter the next positional value fills.
     *
     * @return The lowest declared position no word provides yet, or nullptr when every position is filled.
     */
    const CommandParameter* nextPositional() const noexcept;

    /**
     * @brief Returns the parameter the line ends on still owed a value.
     *
     * @return The parameter whose value the next word is, or nullptr when the line ends on a complete word.
     */
    const CommandParameter* awaitedParameter() const noexcept;

    /**
     * @brief Whether an option spelling is still read as an option.
     *
     * @return false once a `--` word appeared: every later word is a value.
     */
    bool isOptionParsingOpen() const noexcept;

  private:
    const CommandParameterSet*       set_{ nullptr };
    std::vector<CommandArgumentWord> words_;
};

namespace detail
{

/**
 * @brief Whether a declaration name is one token without a leading dash, the rule every declaration name follows.
 *
 * One rule for a parameter set, a parameter and an output name (C11, C15), so a name a usage line shows is always a
 * name a command line could have carried.
 *
 * @param name Name to check.
 * @return true when a command line could carry the name as one token.
 */
VN_APPFW_API bool isDeclarationName(const String& name) noexcept;

/**
 * @brief Compares two strings ignoring ASCII case, the rule a set discriminant and a choice both follow.
 *
 * @param left  First string.
 * @param right Second string.
 * @return true when they differ only by case.
 */
VN_APPFW_API bool equalsIgnoreCase(const String& left, const String& right);

/**
 * @brief The text a usage line and an error message use for a kind.
 *
 * @param kind Kind to name.
 * @return A lowercase label.
 */
VN_APPFW_API String kindLabel(CommandParameterKind kind);

/**
 * @brief The text a usage line, the generated help and an error message use for one declared output shape.
 *
 * @details
 * - A leaf answers kindLabel(); a record is `a record of N fields`; a list is `a list of ` followed by its element's
 *   label. One spelling serves the help row and the refusal sentence, so a declaration and a produced value are
 *   compared in words the caller can match to the declaration (`G6`).
 *
 * @param shape Shape to name.
 * @return A lowercase label.
 */
VN_APPFW_API String shapeLabel(const CommandShape& shape);

/**
 * @brief The text a usage line and an error message use for a parameter: its kind, plus the direction of a path.
 *
 * @details
 * - This is the KIND half of parameterExpectation(): what the value IS, without what it must be. A caller that has a
 *   declaration to render asks for the whole expectation, so the admitted set is stated by one function (`G6`).
 * - A `Choice` is the one kind whose whole answer is its declared set, which `parameterExpectation()` states in place of
 *   the word `choice`; this function therefore returns the bare kind word.
 *
 * @param parameter Parameter to name.
 * @return A lowercase label; `output file` for a `File` the command writes.
 */
VN_APPFW_API String parameterTypeLabel(const CommandParameter& parameter);

/**
 * @brief What a value of this parameter may be, as one noun phrase a usage line and a refusal sentence both read.
 *
 * @details
 * - The phrase is the ADMITTED SET, which is everything the declaration states about a value: a choice's declared
 *   spellings (`one of mm, cm`, `the value mm`), or the kind (plus a path's direction) with the declared constraint
 *   (`number in (0, 1]`, `integer at least 1`, `text of 1..64 characters matching ^[A-Z_]+$`, `output file`).
 * - One reader per surface, one wording: a usage line writes it inside `<...>`, a console prompt beside the
 *   description, a refusal `expects <phrase>`, so help, the prompt and the refusal cannot name the same rule two ways
 *   (`G1`, `G12`).
 * - This is presentation, not part of the declaration's layout: a description keeps stating intent and must not repeat
 *   the numbers (`appfw-command-constraints.md` `N8`).
 *
 * @param parameter Parameter to describe.
 * @return The phrase; never empty.
 */
VN_APPFW_API String parameterExpectation(const CommandParameter& parameter);

/**
 * @brief Why a converted value does not fit its parameter's declared constraint, or empty when it fits.
 *
 * @details
 * - The answer is the sentence a call is refused with, so the funnel forwards it unchanged; registration asks the same
 *   function about a default value and only reads whether it is empty.
 * - A value of another kind than the constraint's is left to the kind's own conversion: this function never reports a
 *   kind mismatch (`appfw-command-constraints.md` `C1`).
 * - A parameter that declares no constraint admits everything, which is the answer an undeclared command already gets.
 *
 * @param parameter Declaration the value is read against.
 * @param value     The converted value.
 * @return The sentence naming the parameter and what it expects; empty when the value fits.
 */
VN_APPFW_API String constraintProblem(const CommandParameter& parameter, const CommandValue& value);

/**
 * @brief Converts a caller-supplied typed value into the declared kind (an integer widens to a number).
 *
 * @details
 * - A `Double` and every `Point3d` coordinate must be FINITE: the kind's declaration says "a finite number", and the
 *   text entry already enforces it (`parseDoubleToken`). Here is the typed entry's half of that one invariant, which is
 *   the converter's and never a constraint's - a finite number with no declared interval still has to be finite.
 * - A `File` and a `Directory` must name something: the empty text is not a path, the way a NaN is not a number. A
 *   `String`'s empty text IS a value, so a text that must not be empty declares `min_length = 1` instead (the same
 *   split `appfw-command-constraints.md` 6.3 draws between presence and content).
 *
 * @param input     Value the caller proposed.
 * @param parameter Declaration the value is read against.
 * @param value     Receives the converted value.
 * @return true when the value fits the kind and is finite where the kind demands it; false is a caller error.
 */
VN_APPFW_API bool convertTypedValue(const CommandValue& input, const CommandParameter& parameter, CommandValue& value);

/// One declared parameter together with the value a call supplies for it.
struct ProvidedArgument
{
    /// The declaration the value belongs to; points into the set the call was resolved against.
    const CommandParameter* parameter = nullptr;

    /// The value, already converted and checked against the parameter's kind.
    CommandValue value;
};

/// What one declaration and the values a call provides make of it.
struct AssembledCall
{
    /// The canonical record: the discriminant (unless the set is the default one), then `--name value` in
    /// declaration order, defaults included.
    CommandArguments canonical;

    /// Required parameters the call does not provide, in declaration order; empty when the call is complete.
    std::vector<String> missing_required;

    /// The sentence that refused the call: the first value outside its parameter's constraint, or the missing
    /// parameters; empty when the call is complete.
    String problem;
};

/**
 * @brief Fills defaults and assembles the canonical record of one call from the values it already provides.
 *
 * @details
 * - This is the STEP BOTH entries end in: a token line and a typed call differ only in how a value was obtained,
 *   never in which parameters count as provided, in what the record says, or in how a missing one is named. One
 *   implementation is what keeps the recorded invocation replayable whichever entry produced it (C10, G1).
 * - The caller converts its values first (a token through the declared kind's parser, a typed call through
 *   convertTypedValue), so this function never parses text.
 *
 * @param declaration Set the call was resolved against.
 * @param provided    The parameters the call supplies, in the order the caller found them.
 * @return The canonical record, or the missing-parameter sentence with `canonical` left empty.
 */
VN_APPFW_API AssembledCall assembleCall(const CommandParameterSet& declaration, std::span<const ProvidedArgument> provided);


/**
 * @brief What one invocation's token validation produced.
 *
 * @details
 * - `ok` is true when the tokens fit the declaration; `canonical` then carries the converted values and defaults in
 *   declaration order.
 * - When `ok` is false, `problem` is the bare refusal sentence; each surface appends the usage it renders for its
 *   subject (`CommandManager` for a command, the CLI runner for a declared action). `missing_required` and `set_index`
 *   let the interactive dispatch ask for what the text entry can still supply.
 */
struct VN_APPFW_API DeclarationValidation
{
    /// Whether the invocation fits the declaration.
    bool ok{ true };

    /// The canonical arguments (valid only when ok).
    CommandArguments canonical;

    /// Set the call selected, or -1 when none could be selected.
    int set_index{ -1 };

    /// Required parameters the call did not provide, in declaration order (the text entry asks for them).
    std::vector<String> missing_required;

    /// Candidate discriminants when `set_index` is -1.
    std::vector<String> set_names;

    /// Bare problem sentence (valid only when !ok); the caller appends its generated usage.
    String problem;
};

/**
 * @brief Validates one invocation against a declaration: the ONE function every token/typed carrier goes through.
 *
 * @details
 * - Selects the parameter set (an explicit discriminant, then the default set, then the only set).
 * - Reads the words the token list spells through CommandArgumentReading - named tokens (`--name value`,
 *   `--name=value`, `-s value`), positional tokens and `--` - converts each value, fills defaults and refuses whatever
 *   remains invalid.
 * - A typed call (`CommandArguments::fromValues()`) skips the token grammar; its values are checked through the same
 *   checkArguments() rule.
 *
 * @param command_name Name used in the set-selection wording when several sets need a discriminant.
 * @param sets         Declaration to validate against; must not be empty.
 * @param input        What the entry point carried.
 * @return The outcome; canonical arguments when ok, a bare problem otherwise.
 */
VN_APPFW_API DeclarationValidation validateInvocation(const String&                     command_name,
                                                      std::span<const CommandParameterSet> sets,
                                                      const CommandArguments&            input);

/**
 * @brief Checks a command/action output declaration: the static half of a result contract.
 *
 * @param outputs Declaration to check.
 * @return What is wrong, or an empty string when the declaration is valid.
 */
VN_APPFW_API String outputDeclarationProblem(std::span<const CommandOutput> outputs);

/**
 * @brief Checks one run's result against the declared outputs.
 *
 * @param declared Outputs the declaration states.
 * @param produced Values the result carries.
 * @return What is wrong, or an empty string when declaration and result agree.
 */
VN_APPFW_API String outputsProblem(std::span<const CommandOutput> declared,
                                   std::span<const std::pair<String, CommandValue>> produced);

} // namespace detail

VN_APPFW_NS_END
