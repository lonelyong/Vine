#pragma once

#include "appfw_global.hpp"

#include <cstdint>
#include <initializer_list>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

#include <vine/String.hpp>

#include <vine/appfw/CommandArguments.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief The kind of value a declared parameter or output carries.
 *
 * @details
 * - The kind is a fact of the DECLARATION, not of the token: dispatch converts and validates the
 *   text (or the caller's typed value) with it, and the command reads the converted value.
 * - `Choice` is text restricted to CommandParameter::choices, which is how a mode keyword becomes a
 *   declaration fact instead of a hand-written comparison in every command.
 * - `Source` is the canonical `scheme:address` text of a document source (see DocumentSource): it is the kind the
 *   shell's `open_document_source` input parameter declares, and it is prompted with UserIO::askSourceAsync().
 * - The kind also names the UserIO call a generated prompt uses, so adding one is both a grammar and a
 *   prompt decision (see appfw-command-arguments.md F10).
 * - A declared output (CommandOutput) uses the same kind set; `Choice` and `Source` are not valid output kinds
 *   (an output has no list to choose from, and a source is a parameter kind rather than a produced value), and a
 *   produced value must hold the declared kind exactly.
 * - The kind is the VALUE's type and nothing else: a path the command reads and a path it writes are both
 *   `File`, because both convert from the same text and validate the same way. Whether the file has to exist is
 *   CommandParameter::require_existing, which is picker policy (see that field).
 * - A kind's own invariant belongs to its converter and is stated here: a number and a point are FINITE, and a
 *   `File`/`Directory` names something - the empty text is not a path, the way a NaN is not a number. A `String`'s
 *   empty text IS a value, so a text that must not be empty states `min_length` in its constraint instead
 *   (appfw-command-constraints.md F7, C1).
 * - `std::uint8_t` under the hood: the value crosses the plugin boundary inside a parameter table.
 */
enum class CommandParameterKind : std::uint8_t
{
    /// Any text; prompted with UserIO::askStringAsync().
    String,

    /// A whole number; prompted with UserIO::askIntAsync().
    Integer,

    /// A finite number; prompted with UserIO::askDoubleAsync().
    Double,

    /// Three finite numbers written `x,y,z`; prompted with UserIO::askPoint3dAsync().
    Point3d,

    /// A file path that names something (the empty text is not a path); prompted with UserIO::askFileAsync().
    File,

    /// A directory path that names something (the empty text is not a path); prompted with UserIO::askDirectoryAsync().
    Directory,

    /// One of `choices`, matched case-insensitively; prompted as text.
    Choice,

    /// Canonical `scheme:address` source text (see DocumentSource); prompted with UserIO::askSourceAsync().
    Source,
};

/**
 * @brief One end of a numeric interval: the number and whether the number itself is admitted.
 *
 * @details
 * - A bound is DECLARATION data, not a value a call carries: it is fixed at registration and states the grammar, while
 *   CommandValue states what one invocation supplies. That is why it holds a plain number.
 * - `value` is exact for an Integer parameter: every int is representable in a double, and an Integer parameter's
 *   bounds are required to be integral at registration.
 */
struct CommandNumberBound
{
    /// The bound itself; rendered with the same spelling a value of that number has (`CommandValue::toString()`).
    double value{ 0.0 };

    /// Whether the bound itself is admitted: false is closed (`a >= value`), true is open (`a > value`).
    bool excluded{ false };
};

/**
 * @brief The interval a numeric parameter's value must lie in.
 *
 * @details
 * - An absent end is unbounded on that side; both absent is an interval every value of the kind satisfies.
 * - The interval describes a value of the parameter's own kind: a Double parameter may state an int-valued bound, and an
 *   Integer parameter may not state a fraction (registration refuses it).
 */
struct CommandNumberInterval
{
    /// Lower end, inclusive unless it is excluded; nullopt = unbounded below.
    std::optional<CommandNumberBound> lower;

    /// Upper end, inclusive unless it is excluded; nullopt = unbounded above.
    std::optional<CommandNumberBound> upper;
};

/**
 * @brief What a String parameter's value must look like.
 *
 * @details
 * - A length counts USER-PERCEIVED CHARACTERS (Unicode grapheme clusters): a combining sequence and a joined emoji count
 *   as one, the rule a String configuration description already states.
 * - `pattern` must match the WHOLE value and uses the dialect `ConfigItem::regularExpression()` states; the two share
 *   one compile step. An empty pattern is unconstrained.
 * - Every field absent is a constraint that admits every String, which is a different declaration from stating none
 *   (`CommandParameter::constraint`).
 */
struct CommandTextConstraint
{
    /// Inclusive minimum grapheme count; nullopt = no lower bound.
    std::optional<int> min_length;

    /// Inclusive maximum grapheme count; nullopt = no upper bound.
    std::optional<int> max_length;

    /// Whole-value pattern; empty = unconstrained.
    String pattern;
};

/**
 * @brief What values a declared parameter accepts beyond its kind.
 *
 * @details
 * - The kind is the PARSER (what a token converts to); a constraint is the ADMISSION rule a converted value must pass.
 *   The type is a closed variant, so a contradiction cannot be written: a number carries no pattern and a text carries
 *   no interval.
 * - A text applies to `String` only, an interval to `Integer` and `Double`; `Point3d`, `File`, `Directory`, `Choice` and
 *   `Source` declare none (a path's shape is `extensions`, a choice's set is `choices`). Registration refuses the rest.
 * - A constraint cannot read the open document, another parameter or the command. A rule that needs one of those is not
 *   a constraint and stays in the command body (see `.ai/design/appfw-command-constraints.md` `C3`).
 */
using CommandParameterConstraint = std::variant<CommandTextConstraint, CommandNumberInterval>;

/**
 * @brief One parameter a command declares.
 *
 * @details
 * - The declaration is the grammar: dispatch parses the tokens (or validates the caller's values) by
 *   it, refuses a call that does not fit with CommandStatus::InvalidArguments, and fills defaults; the
 *   command reads the converted value through CommandArguments::value<T>().
 * - A parameter with `position >= 0` may be given positionally; every parameter may be given by
 *   `--name value` (or `--name=value`), and by `-s value` when `short_name` is set.
 * - `required` means every call must provide it; a required parameter has no default, and registration
 *   refuses the pair.
 * - For `File` / `Directory`, `extensions` and `require_existing` describe the picker a host shows; on `Source`
 *   they are the file medium's picker hints only. They never change validation (the command still decides whether
 *   the answer is usable). `names_object` is that same kind of fact for a text value that names something the
 *   target document owns (2.14's sibling).
 * - A field is DISPLAY DATA unless it says otherwise: `label`, `description`, `choices`, `extensions`,
 *   `require_existing` and `names_object` are what a host draws and offers, and no two of them may disagree with the
 *   value's kind or with the command body's rule.
 * - `constraint` is the one field the FRAMEWORK enforces beyond the kind: dispatch refuses a converted value that does
 *   not satisfy it, usage and every refusal sentence describe it, and a host narrows a widget from it.
 */
struct CommandParameter
{
    /// Name typed after `--`; non-empty, without whitespace, and must not start with '-'.
    String name;

    /// One-character option name typed after a single '-'; 0 = none.
    char8_t short_name{ 0 };

    /// What a token is converted to and validated against.
    CommandParameterKind kind{ CommandParameterKind::String };

    /// Position of a positional token (0-based, unique within the set); -1 = named only.
    int position{ -1 };

    /// Whether every call must provide the parameter; implies no default.
    bool required{ false };

    /// Value used when an optional parameter is absent; empty = none.
    std::optional<CommandValue> default_value;

    /// Human-readable text: the prompt of a generated prompt and the usage line.
    String description;

    /// The short caption a form puts beside the field ("Name", "Parent"); empty = the description.
    ///
    /// A caption is a word and a description is a sentence, so one value cannot serve both: a form that showed the
    /// description as its caption would wrap a sentence into a label column. A host shows the caption as the row's
    /// label and, when both are stated, the description as the field's placeholder, which is where "what an empty
    /// value means" belongs.
    String label;

    /// Accepted spellings for CommandParameterKind::Choice, in canonical order; empty otherwise.
    std::vector<String> choices;

    /// Accepted extensions for a `File`/`Directory` picker; empty = no restriction. On a `Source` parameter this is a
    /// hint the file medium's picker honours; another medium ignores it.
    std::vector<String> extensions;

    /// Whether the file a `File` parameter names must already exist; false = the command creates it.
    ///
    /// The DIRECTION of the I/O, and only that: a host reads it to decide which picker to show (a save dialog does
    /// not demand the file be there, an open dialog does) and to name the value in the usage line. The framework
    /// never checks it, exactly like `extensions`; a path the command writes is a `File` like any other. On a
    /// `Source` parameter it is a hint for the file medium's picker; another medium decides its own.
    bool require_existing{ true };

    /// Whether the value is the NAME of one of the target document's own objects (a scene's objects, a definition's
    /// links), so a host may offer those names instead of asking for text.
    ///
    /// The value stays a `String` in the grammar and in the record: what this field adds is the set a form can
    /// enumerate, which the declaration cannot carry because it is a fact of the OPEN document (`D16`). A host that
    /// knows no names asks for text, which is what the console and a headless turn do. The framework never checks the
    /// name against the document; the command resolves it and refuses one the document does not carry.
    bool names_object{ false };

    /// What a value must satisfy beyond its kind; nullopt = the kind is the whole rule.
    ///
    /// Checked once, at dispatch, on the converted value: it never parses text and never rewrites a value. It is
    /// registration data, fixed for the process lifetime, so it cannot describe the open document — `extensions`,
    /// `require_existing` and `names_object` beside it stay picker facts the framework never checks.
    std::optional<CommandParameterConstraint> constraint;
};

/**
 * @brief The shape of one declared result value: a leaf, a record of named shapes, or a list of one shape.
 *
 * @details
 * - A LEAF is one of CommandParameterKind: the value holds that kind exactly.
 * - A RECORD is an ordered field table: the value holds one item per field, in declaration order, each fitting its
 *   field's shape. The field NAMES belong to the declaration, never to the value, so one storage serves a record and
 *   a list and only the declaration says which it is.
 * - A LIST repeats one element shape: the value holds any number of items, each fitting that shape.
 * - The variant is closed and recursive: a record field may itself be a list or a record (`list of record` is how a
 *   listing answers its rows), and a container is a shape the declaration carries rather than a kind of its own
 *   (`appfw-command-arguments.md` D21): `Point3d` stays a leaf because its token grammar and prompt are its own.
 * - Registration checks the shape once (a leaf is not `Choice`, a record has at least one uniquely named field, a
 *   list has exactly one element shape), and the result funnel checks a produced value against it, so a record and a
 *   list are promises the framework can keep (`G4`).
 * - A shape is declaration data, fixed for the process lifetime: keep it cheap and constant.
 */
struct CommandShape
{
    /// What this node is: one leaf kind, an ordered field table, or one shape repeated.
    enum class Kind : std::uint8_t
    {
        Leaf,   ///< The value holds CommandShape::leaf_kind exactly.
        Record, ///< The value holds one item per child, in order, each fitting that child.
        List,   ///< The value holds any number of items, each fitting children[0].
    };

    /// What this node is; the fields below are read according to it.
    Kind kind{ Kind::Leaf };

    /// The declared kind when `kind` is `Leaf`; `String` otherwise (unread).
    CommandParameterKind leaf_kind{ CommandParameterKind::String };

    /// This node's field name inside a record; empty for the outermost shape and for a list's element.
    String name;

    /// A record's fields, in declaration order, or a list's single element shape; empty for a leaf.
    std::vector<CommandShape> children;

    /**
     * @brief Builds a leaf shape of one kind.
     *
     * @param kind The kind the value holds exactly; `Choice` is refused by registration.
     * @return The leaf shape, unnamed.
     */
    static CommandShape leaf(CommandParameterKind kind);

    /**
     * @brief Builds a list shape that repeats one element shape.
     *
     * @param element The shape every item fits; taken over.
     * @return The list shape, unnamed.
     */
    static CommandShape list(CommandShape element);

    /**
     * @brief Builds a record shape of named leaf fields, in the order given.
     *
     * @param fields One `(name, kind)` pair per field; the order is the value's field order.
     * @return The record shape, unnamed.
     */
    static CommandShape record(std::initializer_list<std::pair<String, CommandParameterKind>> fields);
};

inline CommandShape CommandShape::leaf(CommandParameterKind kind)
{
    CommandShape shape;
    shape.leaf_kind = kind;
    return shape;
}

inline CommandShape CommandShape::list(CommandShape element)
{
    CommandShape shape;
    shape.kind = Kind::List;
    shape.children.push_back(std::move(element));
    return shape;
}

inline CommandShape CommandShape::record(std::initializer_list<std::pair<String, CommandParameterKind>> fields)
{
    CommandShape shape;
    shape.kind = Kind::Record;
    shape.children.reserve(fields.size());
    for (const std::pair<String, CommandParameterKind>& field : fields) {
        CommandShape child = leaf(field.second);
        child.name         = field.first;
        shape.children.push_back(std::move(child));
    }
    return shape;
}

/**
 * @brief One result value a command declares.
 *
 * @details
 * - The declaration is the contract a parent command or a host reads a result with: the body sets the
 *   value by this name (CommandResult::setOutput()) and the framework checks every produced value
 *   against this shape before the result reaches a caller, the executed event or the history.
 * - An output is never required: a result may omit a declared value, and a reader then gets
 *   std::nullopt (a "find" command that found nothing produces nothing).
 * - The name is one token (no whitespace, no leading '-'), like a parameter name, and is unique within
 *   the table; a leaf of `Choice` is refused because an output has no list to choose from. A registered
 *   command with an invalid table is refused at registration; an unregistered instance fails its
 *   first execution.
 */
struct CommandOutput
{
    /// Name a caller reads the value with (CommandResult::output<T>()); non-empty, one token.
    String name;

    /// The shape the produced value must fit exactly; a scalar output states one leaf kind.
    CommandShape shape;
};

/**
 * @brief One spelling of a command's parameters: a discriminant plus its parameter table.
 *
 * @details
 * - `name` is the discriminant token; dispatch matches it case-insensitively at the first token and
 *   consumes it. At most one set is `is_default`: its discriminant may be omitted, the canonical record
 *   omits it, and it is the set a call without a set token uses.
 * - A set that is not the default must name itself, or no call could ever select it.
 * - A command with one spelling returns one set and need not mark it default: a call with no
 *   discriminant selects it when it is the only set (registration treats a single unnamed set as the
 *   default one).
 * - A set is a COMPLETE spelling, not a delta on another one: what differs between two spellings is
 *   stated twice, once per set, so a parameter one spelling does not have is simply absent there. That is
 *   how a command expresses "these options exist only for this mode" - `meshstudio`'s `export` declares one
 *   set per writable format, and only the formats that have a binary/text variant declare `encoding`.
 * - The body reads the spelling the call selected with CommandArguments::setName(); the discriminant is
 *   also the first token of the canonical record, which is what a replay re-types.
 */
struct CommandParameterSet
{
    /// Discriminant spelling; may be empty when the set is the default and the only set.
    String name;

    /// Whether this set applies when the call names none; at most one set is default.
    bool is_default{ false };

    /// Short label a completer shows beside this spelling's discriminant; may be empty, and a set with no name is never offered.
    String description;

    /// Parameters of this set, in declaration (= canonical) order.
    std::vector<CommandParameter> parameters;
};

VN_APPFW_NS_END
