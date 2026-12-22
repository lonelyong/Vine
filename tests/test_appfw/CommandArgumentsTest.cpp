// CommandArgumentsTest.cpp
//
// One tokenizer, one carrier, one validator: the tokens reaching an undeclared command unchanged, and a
// declared command's invocation parsed, converted and validated by the framework before the command exists.

#include <gtest/gtest.h>

#include <cstddef>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <QStandardPaths>

#include <vine/Format.hpp>

#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/async/Task.hpp>

#include "CommandGrammar.hpp"
#include "ConsoleUserIO.hpp"
#include "CommandLineToken.hpp"

namespace
{

using vn::String;
using vn::appfw::CommandArguments;

/**
 * @brief Splits a line and returns the tokens, so each assertion reads as "this line means these tokens".
 *
 * @param line Text to split.
 * @return The tokens.
 */
std::vector<String> split(const char8_t* line)
{
    return vn::appfw::tokenizeCommandLine(String(line));
}

/**
 * @brief Builds a text of exactly @p size characters, so a length boundary can be hit exactly.
 *
 * @param size Number of 'x' characters.
 * @return The text.
 */
String longText(std::size_t size)
{
    return String(std::u8string(size, u8'x'));
}

/**
 * @brief Asserts that the canonical text of the tokens splits back into exactly those tokens.
 *
 * @param original Tokens to round-trip.
 */
void expectRoundTrip(const std::vector<String>& original)
{
    const CommandArguments    args(original);
    const String              text   = args.toString();
    const std::vector<String> replay = vn::appfw::tokenizeCommandLine(text);

    ASSERT_EQ(replay.size(), original.size()) << "canonical text was: " << text.as_std_str();
    for (std::size_t i = 0; i < original.size(); ++i) {
        EXPECT_EQ(replay[i], original[i]) << "token " << i << " of: " << text.as_std_str();
    }
}

/**
 * @brief Records what the execution carried, so the entry points can be compared.
 */
class ArgsProbeCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    vn::String name() const override
    {
        return u8"args_probe";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override
    {
        s_record = context->arguments().toString();
        s_count  = context->arguments().size();
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }

    /// Canonical text the last execution carried.
    inline static String s_record;

    /// Number of tokens the last execution carried.
    inline static std::size_t s_count = 0;
};

/**
 * @brief A command declaring one required Source parameter, recording the text it received.
 */
class SourceProbeCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    vn::String name() const override
    {
        return u8"source_probe";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override
    {
        vn::appfw::CommandParameter input;
        input.name     = u8"input";
        input.kind     = vn::appfw::CommandParameterKind::Source;
        input.position = 0;
        input.required = true;

        vn::appfw::CommandParameterSet set;
        set.is_default = true;
        set.parameters = { input };
        return { set };
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override
    {
        s_input = context->arguments().value<vn::String>(u8"input").value_or(vn::String{});
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }

    /// The `input` text the last execution carried.
    inline static vn::String s_input;
};

/**
 * @brief A command with a declaration: one default set with positional and named parameters, plus a second spelling that takes two points. It records what the
 *   carrier held when it ran.
 */
class DeclaredProbeCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    vn::String name() const override
    {
        return u8"declared_probe";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override
    {
        using vn::appfw::CommandParameter;
        using vn::appfw::CommandParameterKind;
        using vn::appfw::CommandParameterSet;
        using vn::appfw::CommandValue;

        return {
            CommandParameterSet{ .name        = u8"size",
                                 .is_default  = true,
                                 .parameters  = {
                                     CommandParameter{ .name = u8"length", .kind = CommandParameterKind::Double, .position = 0, .required = true },
                                     CommandParameter{ .name = u8"width", .kind = CommandParameterKind::Double, .position = 1, .required = true },
                                     CommandParameter{ .name = u8"height", .kind = CommandParameterKind::Double, .position = 2, .required = true },
                                     CommandParameter{ .name       = u8"unit",
                                                       .short_name = u8'u',
                                                       .kind       = CommandParameterKind::Choice,
                                                       .default_value = CommandValue(u8"mm"),
                                                       .choices       = { u8"mm", u8"cm" } },
                                     CommandParameter{ .name = u8"label", .kind = CommandParameterKind::String, .default_value = CommandValue(u8"box") },
                                     CommandParameter{ .name = u8"input", .kind = CommandParameterKind::File },
                                 } },
            CommandParameterSet{ .name       = u8"corners",
                                 .parameters = {
                                     CommandParameter{ .name = u8"first", .kind = CommandParameterKind::Point3d, .position = 0, .required = true },
                                     CommandParameter{ .name = u8"second", .kind = CommandParameterKind::Point3d, .position = 1, .required = true },
                                 } },
        };
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override
    {
        const vn::appfw::CommandArguments& args = context->arguments();
        s_record = args.toString();
        s_count  = args.size();
        s_set    = args.setName();
        s_length = args.value<double>(u8"length");
        s_unit   = args.value<vn::String>(u8"unit").value_or(vn::String{});
        s_first  = args.value<vn::math::Point3d>(u8"first");
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }

    /// Canonical text the last execution carried.
    inline static vn::String s_record;

    /// Number of canonical tokens the last execution carried.
    inline static std::size_t s_count = 0;

    /// Spelling the last execution selected, as the declaration named it.
    inline static vn::String s_set;

    /// Converted `length` value, when the invocation provided one.
    inline static std::optional<double> s_length;

    /// Converted `unit` value, or an empty string.
    inline static vn::String s_unit;

    /// Converted `first` corner, when the corners set was selected.
    inline static std::optional<vn::math::Point3d> s_first;
};

/**
 * @brief A command whose declaration breaks one rule of C11; `s_variant` selects which one.
 */
class InvalidDeclarationCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    vn::String name() const override
    {
        return u8"invalid_decl";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override
    {
        using vn::appfw::CommandParameter;
        using vn::appfw::CommandParameterKind;
        using vn::appfw::CommandParameterSet;
        using vn::appfw::CommandValue;

        switch (s_variant) {
        case 0: // Duplicate parameter names in one set.
            return { CommandParameterSet{ .parameters = { CommandParameter{ .name = u8"x" }, CommandParameter{ .name = u8"x" } } } };
        case 1: // A required parameter with a default.
            return { CommandParameterSet{ .parameters = { CommandParameter{ .name = u8"x", .required = true, .default_value = CommandValue(1.0) } } } };
        case 2: // `--help` is reserved.
            return { CommandParameterSet{ .parameters = { CommandParameter{ .name = u8"help" } } } };
        case 3: // Default of the wrong kind.
            return { CommandParameterSet{ .parameters = { CommandParameter{ .name = u8"x", .kind = CommandParameterKind::String, .default_value = CommandValue(1.0) } } } };
        case 4: // A choice parameter without choices.
            return { CommandParameterSet{ .parameters = { CommandParameter{ .name = u8"x", .kind = CommandParameterKind::Choice } } } };
        case 5: // Duplicate positions in one set.
            return { CommandParameterSet{ .parameters = { CommandParameter{ .name = u8"x", .kind = CommandParameterKind::Double, .position = 0 },
                                                            CommandParameter{ .name = u8"y", .kind = CommandParameterKind::Double, .position = 0 } } } };
        case 6: // A text constraint on a parameter that is not a String.
            return { CommandParameterSet{ .parameters = { CommandParameter{ .name       = u8"x",
                                                                           .kind       = CommandParameterKind::Integer,
                                                                           .constraint = vn::appfw::CommandTextConstraint{ .min_length = 1 } } } } };
        case 7: // A numeric interval on a String parameter.
            return { CommandParameterSet{ .parameters = { CommandParameter{ .name       = u8"x",
                                                                           .kind       = CommandParameterKind::String,
                                                                           .constraint = vn::appfw::CommandNumberInterval{ .lower = vn::appfw::CommandNumberBound{ 0.0 } } } } } };
        case 8: // A lower bound above its upper bound.
            return { CommandParameterSet{ .parameters = { CommandParameter{ .name       = u8"x",
                                                                           .kind       = CommandParameterKind::Double,
                                                                           .constraint = vn::appfw::CommandNumberInterval{ .lower = vn::appfw::CommandNumberBound{ 2.0 },
                                                                                                                     .upper = vn::appfw::CommandNumberBound{ 1.0 } } } } } };
        case 9: // Both bounds excluded at the same value: an empty interval.
            return { CommandParameterSet{ .parameters = { CommandParameter{ .name       = u8"x",
                                                                           .kind       = CommandParameterKind::Double,
                                                                           .constraint = vn::appfw::CommandNumberInterval{ .lower = vn::appfw::CommandNumberBound{ 1.0, true },
                                                                                                                     .upper = vn::appfw::CommandNumberBound{ 1.0, true } } } } } };
        case 10: // A pattern that does not compile.
            return { CommandParameterSet{ .parameters = { CommandParameter{ .name       = u8"x",
                                                                            .kind       = CommandParameterKind::String,
                                                                            .constraint = vn::appfw::CommandTextConstraint{ .pattern = u8"[" } } } } };
        case 11: // A length range whose maximum is below its minimum.
            return { CommandParameterSet{ .parameters = { CommandParameter{ .name       = u8"x",
                                                                            .kind       = CommandParameterKind::String,
                                                                            .constraint = vn::appfw::CommandTextConstraint{ .min_length = 5, .max_length = 2 } } } } };
        case 12: // A fractional bound on an Integer parameter.
            return { CommandParameterSet{ .parameters = { CommandParameter{ .name       = u8"x",
                                                                            .kind       = CommandParameterKind::Integer,
                                                                            .constraint = vn::appfw::CommandNumberInterval{ .lower = vn::appfw::CommandNumberBound{ 1.5 } } } } } };
        case 13: // A default outside the declared constraint.
            return { CommandParameterSet{ .parameters = { CommandParameter{ .name          = u8"x",
                                                                            .kind          = CommandParameterKind::Double,
                                                                            .default_value = CommandValue(0.0),
                                                                            .constraint    = vn::appfw::CommandNumberInterval{ .lower = vn::appfw::CommandNumberBound{ 0.0, true } } } } } };
        case 14: // A numeric interval on a Point3d parameter.
            return { CommandParameterSet{ .parameters = { CommandParameter{ .name       = u8"x",
                                                                            .kind       = CommandParameterKind::Point3d,
                                                                            .constraint = vn::appfw::CommandNumberInterval{ .lower = vn::appfw::CommandNumberBound{ 0.0 } } } } } };
        case 15: // A text constraint on a Source parameter.
            return { CommandParameterSet{ .parameters = { CommandParameter{ .name       = u8"x",
                                                                            .kind       = CommandParameterKind::Source,
                                                                            .constraint = vn::appfw::CommandTextConstraint{ .min_length = 1 } } } } };
        default: // Duplicate positions in one set.
            return { CommandParameterSet{ .parameters = { CommandParameter{ .name = u8"x", .kind = CommandParameterKind::Double, .position = 0 },
                                                            CommandParameter{ .name = u8"y", .kind = CommandParameterKind::Double, .position = 0 } } } };
        }
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext*) override
    {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }

    /// Which rule the declaration breaks; set before a registration attempt.
    inline static int s_variant = 0;
};

/**
 * @brief A command that declares what its values must be: one open lower bound, one length range, one integer interval,
 *   one whole-value pattern and one point. It records whether the body ran and what it read.
 */
class ConstrainedProbeCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    vn::String name() const override
    {
        return u8"constrained_probe";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override
    {
        using vn::appfw::CommandParameter;
        using vn::appfw::CommandParameterKind;
        using vn::appfw::CommandParameterSet;
        using vn::appfw::CommandNumberBound;
        using vn::appfw::CommandNumberInterval;
        using vn::appfw::CommandTextConstraint;

        return {
            CommandParameterSet{ .parameters = {
                                     CommandParameter{ .name       = u8"ratio",
                                                       .kind       = CommandParameterKind::Double,
                                                       .position   = 0,
                                                       .required   = true,
                                                       .constraint = CommandNumberInterval{ .lower = CommandNumberBound{ 0.0, true },
                                                                                            .upper = CommandNumberBound{ 1.0, false } } },
                                     CommandParameter{ .name       = u8"name",
                                                       .kind       = CommandParameterKind::String,
                                                       .constraint = CommandTextConstraint{ .min_length = 1, .max_length = 8 } },
                                     CommandParameter{ .name       = u8"count",
                                                       .kind       = CommandParameterKind::Integer,
                                                       .constraint = CommandNumberInterval{ .lower = CommandNumberBound{ 1.0, false },
                                                                                            .upper = CommandNumberBound{ 4.0, false } } },
                                     CommandParameter{ .name       = u8"code",
                                                       .kind       = CommandParameterKind::String,
                                                       .constraint = CommandTextConstraint{ .pattern = u8"^[A-Z][A-Z0-9_]*$" } },
                                     CommandParameter{ .name = u8"corner", .kind = CommandParameterKind::Point3d },
                                 } },
        };
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override
    {
        s_ran   = true;
        s_ratio = context->arguments().value<double>(u8"ratio");
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }

    /// Whether the body ran.
    inline static bool s_ran = false;

    /// The `ratio` the body read.
    inline static std::optional<double> s_ratio;
};

/**
 * @brief Counts its constructions, so a case can prove that a listing or help path never instantiates a command.
 */
class CountingProbeCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    CountingProbeCommand()
    {
        ++s_constructions;
    }

    vn::String name() const override
    {
        return u8"counted_probe";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override
    {
        using vn::appfw::CommandParameter;
        using vn::appfw::CommandParameterKind;
        using vn::appfw::CommandParameterSet;

        return { CommandParameterSet{ .parameters = { CommandParameter{ .name = u8"x", .kind = CommandParameterKind::Double } } } };
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext*) override
    {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }

    /// Number of instances constructed so far.
    inline static int s_constructions = 0;
};

/**
 * @brief Runs one registered child by name with the arguments a case sets, and returns the child's result untouched.
 */
class ChildParentCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    vn::String name() const override
    {
        return u8"child_parent";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override
    {
        // The value shape a parent uses: what it computed goes in as typed values, not re-rendered text.
        co_return co_await context->executeChild(s_child, s_args);
    }

    /// Child the next execution runs; set before the parent runs.
    inline static vn::String s_child = u8"declared_probe";

    /// Arguments handed to the child; set before the parent runs.
    inline static CommandArguments s_args{};
};

/**
 * @brief Re-enters itself through the typed child overload, so the chain's depth budget is the only limit.
 */
class TypedSelfNestingCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    vn::String name() const override
    {
        return u8"typed_self_nesting";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override
    {
        // A temporary is the shape a parent computes on the spot; the callee copies it before the call returns.
        co_return co_await context->executeChild(u8"typed_self_nesting", CommandArguments{});
    }
};

/**
 * @brief Produces the outputs it declares; `s_variant` selects a conforming or a broken result.
 */
class OutputProbeCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    vn::String name() const override
    {
        return u8"output_probe";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    std::vector<vn::appfw::CommandOutput> outputs() const override
    {
        using vn::appfw::CommandOutput;
        using vn::appfw::CommandParameterKind;
        using vn::appfw::CommandShape;

        return { CommandOutput{ .name = u8"count", .shape = CommandShape::leaf(CommandParameterKind::Integer) },
                 CommandOutput{ .name = u8"label", .shape = CommandShape::leaf(CommandParameterKind::String) },
                 CommandOutput{ .name  = u8"rows",
                                .shape = CommandShape::list(CommandShape::record({ { u8"name", CommandParameterKind::String },
                                                                                   { u8"state", CommandParameterKind::String } })) } };
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext*) override
    {
        using vn::appfw::CommandResult;
        using vn::appfw::CommandStatus;
        using vn::appfw::CommandValue;

        CommandResult result(CommandStatus::Success);
        switch (s_variant) {
        case 0: // Conforming: both declared outputs.
            result.setOutput(u8"count", CommandValue(7));
            result.setOutput(u8"label", CommandValue(u8"seven"));
            break;
        case 1: // A value the command did not declare.
            result.setOutput(u8"extra", CommandValue(1));
            break;
        case 2: // A value of another kind than the declaration.
            result.setOutput(u8"count", CommandValue(u8"seven"));
            break;
        case 3: // A declared name without a value.
            result.setOutput(u8"count", CommandValue());
            break;
        case 4: // One declared output absent: legal.
            result.setOutput(u8"label", CommandValue(u8"seven"));
            break;
        case 5: // The same name twice: the last value wins.
            result.setOutput(u8"count", CommandValue(1));
            result.setOutput(u8"count", CommandValue(2));
            break;
        case 6: // A cancelled run that got partway: what it produced is kept.
            result = CommandResult(CommandStatus::Cancelled);
            result.setOutput(u8"count", CommandValue(3));
            break;
        case 7: // Conforming rows: a list of records, each row in field order.
            result.setOutput(u8"rows", CommandValue(std::vector<CommandValue>{ row(u8"alpha", u8"loaded"),
                                                                                row(u8"beta", u8"disabled-by-user") }));
            break;
        case 8: // A row field of the wrong kind.
            result.setOutput(u8"rows", CommandValue(std::vector<CommandValue>{ row(u8"alpha", 1) }));
            break;
        case 9: // A row carrying one value where the record declares two fields.
            result.setOutput(u8"rows", CommandValue(std::vector<CommandValue>{ CommandValue(std::vector<CommandValue>{ CommandValue(u8"alpha") }) }));
            break;
        case 10: // A leaf where the declared shape is a list.
            result.setOutput(u8"rows", CommandValue(1));
            break;
        }
        co_return result;
    }

    /// One declared row: the two fields of the `rows` record, in order.
    static vn::appfw::CommandValue row(const vn::String& name, const vn::appfw::CommandValue& state)
    {
        return vn::appfw::CommandValue(std::vector<vn::appfw::CommandValue>{ vn::appfw::CommandValue(name), state });
    }

    /// Which result shape the next execution produces; set before the run.
    inline static int s_variant = 0;
};

/**
 * @brief A command whose output declaration breaks one rule; `s_variant` selects which one.
 */
class InvalidOutputDeclarationCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    vn::String name() const override
    {
        return u8"invalid_output";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    std::vector<vn::appfw::CommandOutput> outputs() const override
    {
        using vn::appfw::CommandOutput;
        using vn::appfw::CommandParameterKind;
        using vn::appfw::CommandShape;

        switch (s_variant) {
        case 0: // The same name twice.
            return { CommandOutput{ .name = u8"x" },
                     CommandOutput{ .name = u8"x", .shape = CommandShape::leaf(CommandParameterKind::Integer) } };
        case 1: // Not a single token.
            return { CommandOutput{ .name = u8"two words" } };
        case 2: // A choice has no list to choose from.
            return { CommandOutput{ .name = u8"x", .shape = CommandShape::leaf(CommandParameterKind::Choice) } };
        case 3: // A record that names one field twice.
            return { CommandOutput{ .name  = u8"x",
                                    .shape = CommandShape::record({ { u8"a", CommandParameterKind::String },
                                                                    { u8"a", CommandParameterKind::Integer } }) } };
        case 4: // A list that declares no element shape.
            return { CommandOutput{ .name = u8"x", .shape = CommandShape{ .kind = CommandShape::Kind::List } } };
        default: // A record with no field at all.
            return { CommandOutput{ .name = u8"x", .shape = CommandShape{ .kind = CommandShape::Kind::Record } } };
        }
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext*) override
    {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }

    /// Which rule the declaration breaks; set before a registration or a run.
    inline static int s_variant = 0;
};

/**
 * @brief Runs `output_probe` and turns its declared `count` into its own declared output.
 */
class OutputRelayCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    vn::String name() const override
    {
        return u8"output_relay";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    std::vector<vn::appfw::CommandOutput> outputs() const override
    {
        using vn::appfw::CommandOutput;
        using vn::appfw::CommandParameterKind;
        using vn::appfw::CommandShape;

        return { CommandOutput{ .name = u8"doubled", .shape = CommandShape::leaf(CommandParameterKind::Integer) } };
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override
    {
        const auto child = co_await context->executeChild(u8"output_probe");
        if (!child.succeeded()) {
            co_return child;
        }

        // The consumer of T8: a parent reads a child's declared value by name and kind, not with any_cast.
        vn::appfw::CommandResult result;
        if (const auto count = child.output<int>(u8"count")) {
            result.setOutput(u8"doubled", vn::appfw::CommandValue(*count * 2));
        }
        co_return result;
    }
};

} // namespace

VN_OBJECT_META_IMPL(ArgsProbeCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(SourceProbeCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(DeclaredProbeCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(ConstrainedProbeCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(InvalidDeclarationCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(CountingProbeCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(ChildParentCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(TypedSelfNestingCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(OutputProbeCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(InvalidOutputDeclarationCommand, vn::appfw::Command)
VN_OBJECT_META_IMPL(OutputRelayCommand, vn::appfw::Command)

TEST(CommandArgumentsTest, SplitsOnWhitespace)
{
    const std::vector<String> tokens = split(u8"  createbox\t10\r\n20  30 ");
    ASSERT_EQ(tokens.size(), 4u);
    EXPECT_EQ(tokens[0], String(u8"createbox"));
    EXPECT_EQ(tokens[1], String(u8"10"));
    EXPECT_EQ(tokens[2], String(u8"20"));
    EXPECT_EQ(tokens[3], String(u8"30"));
}

TEST(CommandArgumentsTest, EmptyLineHasNoTokens)
{
    EXPECT_TRUE(split(u8"").empty());
    EXPECT_TRUE(split(u8"   \t\r\n ").empty());
}

TEST(CommandArgumentsTest, QuotesGroupWhitespaceAndAnEmptyQuotedTokenIsAToken)
{
    const std::vector<String> tokens = split(u8"open \"a b.txt\" \"\" c");
    ASSERT_EQ(tokens.size(), 4u);
    EXPECT_EQ(tokens[0], String(u8"open"));
    EXPECT_EQ(tokens[1], String(u8"a b.txt"));
    EXPECT_EQ(tokens[2], String(u8""));
    EXPECT_EQ(tokens[3], String(u8"c"));
}

TEST(CommandArgumentsTest, BackslashesAreLiteralUnlessTheyEscapeAQuote)
{
    // A path is not an escape sequence: only a run directly before a quote means anything.
    const std::vector<String> tokens = split(u8"open C:\\dir\\file.txt \"C:\\Program Files\\x.stl\"");
    ASSERT_EQ(tokens.size(), 3u);
    EXPECT_EQ(tokens[1], String(u8"C:\\dir\\file.txt"));
    EXPECT_EQ(tokens[2], String(u8"C:\\Program Files\\x.stl"));
}

TEST(CommandArgumentsTest, EscapedQuoteStaysInsideTheToken)
{
    const std::vector<String> tokens = split(u8"say \"a\\\"b\"");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[1], String(u8"a\"b"));
}

TEST(CommandArgumentsTest, UnterminatedQuoteTakesTheRestOfTheLine)
{
    const std::vector<String> tokens = split(u8"open \"a b");
    ASSERT_EQ(tokens.size(), 2u);
    EXPECT_EQ(tokens[1], String(u8"a b"));
}

TEST(CommandArgumentsTest, ToStringRoundTripsEveryToken)
{
    expectRoundTrip({});
    expectRoundTrip({ String(u8"plain") });
    expectRoundTrip({ String(u8"a b") });
    expectRoundTrip({ String(u8"") });
    expectRoundTrip({ String(u8"a\"b") });
    expectRoundTrip({ String(u8"trailing\\") });
    expectRoundTrip({ String(u8"one"), String(u8"two words"), String(u8""), String(u8"--x=1") });
    expectRoundTrip({ String(u8"C:\\Program Files\\x.stl"), String(u8"a\\\"b") });
}

TEST(CommandArgumentsTest, ToStringQuotesOnlyWhatNeedsIt)
{
    EXPECT_EQ(CommandArguments({ String(u8"a"), String(u8"b") }).toString(), String(u8"a b"));
    EXPECT_EQ(CommandArguments({ String(u8"a b") }).toString(), String(u8"\"a b\""));
    EXPECT_EQ(CommandArguments({ String(u8"") }).toString(), String(u8"\"\""));
    EXPECT_TRUE(CommandArguments{}.toString().empty());
}

class CommandArgumentsManagerTest : public ::testing::Test {
  protected:
    void SetUp() override
    {
        // Redirect the user data/config directories into the Qt test locations: the case must not
        // read or write the developer's real configuration.
        QStandardPaths::setTestModeEnabled(true);

        static char  arg0[] = "test_appfw";
        static char* argv[] = { arg0, nullptr };

        vn::appfw::AppConfig config;
        config.name               = u8"test_appfw_command_arguments";
        config.config_persistence = vn::appfw::ConfigPersistence::None;
        config.plugins.load       = false;

        app     = std::make_unique<vn::appfw::Application>(config, 1, argv);
        manager = app->commandManager();
        ASSERT_NE(manager, nullptr);

        // The cases assert the NON-interactive answers (a missing required parameter is InvalidArguments with the
        // usage, never a prompt), so the host's interactivity is PINNED here instead of inherited from whoever runs
        // the suite: a developer's terminal is a console, and the text entry legitimately prompts there (2.5).
        auto* console = dynamic_cast<vn::appfw::ConsoleUserIO*>(app->userIO());
        ASSERT_NE(console, nullptr);
        console->setNonInteractive(true);

        ASSERT_TRUE(manager->registerCommand<ArgsProbeCommand>(u8"args_probe"));
        ASSERT_TRUE(manager->registerCommand<DeclaredProbeCommand>(u8"declared_probe"));
        ASSERT_TRUE(manager->registerCommand<ConstrainedProbeCommand>(u8"constrained_probe"));
        ASSERT_TRUE(manager->registerCommand<ChildParentCommand>(u8"child_parent"));
        ASSERT_TRUE(manager->registerCommand<TypedSelfNestingCommand>(u8"typed_self_nesting"));
        ASSERT_TRUE(manager->registerCommand<OutputProbeCommand>(u8"output_probe"));
        ASSERT_TRUE(manager->registerCommand<OutputRelayCommand>(u8"output_relay"));

        ChildParentCommand::s_child = u8"declared_probe";
        ChildParentCommand::s_args  = CommandArguments{};

        ArgsProbeCommand::s_record = String{};
        ArgsProbeCommand::s_count  = 0;
        DeclaredProbeCommand::s_record = String{};
        DeclaredProbeCommand::s_count  = 0;
        DeclaredProbeCommand::s_length.reset();
        DeclaredProbeCommand::s_unit = String{};
        DeclaredProbeCommand::s_first.reset();
        ConstrainedProbeCommand::s_ran = false;
        ConstrainedProbeCommand::s_ratio.reset();
        OutputProbeCommand::s_variant             = 0;
        InvalidOutputDeclarationCommand::s_variant = 0;
    }

    void TearDown() override
    {
        app.reset();
    }

    std::unique_ptr<vn::appfw::Application> app;
    vn::appfw::CommandManager*              manager = nullptr;
};

TEST_F(CommandArgumentsManagerTest, ArgumentsReachTheCommandThroughTheNameEntry)
{
    const auto result = manager->executeCommandAndWait(u8"args_probe", CommandArguments(vn::appfw::tokenizeCommandLine(u8"10 20 30")));

    ASSERT_EQ(result.status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(ArgsProbeCommand::s_count, 3u);
    EXPECT_EQ(ArgsProbeCommand::s_record, String(u8"10 20 30"));
}

TEST_F(CommandArgumentsManagerTest, TypedLineIsSplitOnceAndTheRestIsCarriedUninterpreted)
{
    const auto result = manager->executeCommandLineAsync(u8"args_probe 10 \"a b\" --x=1").result();

    ASSERT_EQ(result.status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(ArgsProbeCommand::s_count, 3u);
    EXPECT_EQ(ArgsProbeCommand::s_record, String(u8"10 \"a b\" --x=1")) << "the command name is not part of the arguments";
}

TEST_F(CommandArgumentsManagerTest, InstanceEntryCarriesNoArguments)
{
    ArgsProbeCommand instance;
    const auto       result = manager->executeCommandAndWait(&instance);

    ASSERT_EQ(result.status(), vn::appfw::CommandStatus::Success);
    EXPECT_TRUE(ArgsProbeCommand::s_record.empty());
    EXPECT_EQ(ArgsProbeCommand::s_count, 0u);
}

TEST_F(CommandArgumentsManagerTest, EmptyLineIsRefusedBeforeAnythingRuns)
{
    const auto result = manager->executeCommandLineAsync(u8"   ").result();

    EXPECT_EQ(result.status(), vn::appfw::CommandStatus::Failed);
    EXPECT_FALSE(result.message().empty());
    EXPECT_EQ(manager->historyCount(), 0) << "a line with no command must not be recorded as an execution";
}

TEST_F(CommandArgumentsManagerTest, HistoryRecordsTheReplayableInvocation)
{
    ASSERT_EQ(manager->executeCommandLineAsync(u8"args_probe 10 \"a b\" --x=1").result().status(), vn::appfw::CommandStatus::Success);

    ASSERT_EQ(manager->historyCount(), 1);
    const auto entry = manager->historyAt(0);
    ASSERT_TRUE(entry.has_value());
    EXPECT_EQ(entry->name, String(u8"args_probe"));
    EXPECT_EQ(entry->args_record, String(u8"10 \"a b\" --x=1"));

    // The record is the replayable form: splitting it reproduces the tokens the command saw.
    const std::vector<String> replay = vn::appfw::tokenizeCommandLine(entry->args_record);
    ASSERT_EQ(replay.size(), 3u);
    EXPECT_EQ(replay[0], String(u8"10"));
    EXPECT_EQ(replay[1], String(u8"a b"));
    EXPECT_EQ(replay[2], String(u8"--x=1"));
}

TEST_F(CommandArgumentsManagerTest, EventsCarryTheSameArgumentsAsTheExecution)
{
    String executing_record;
    String executed_record;

    auto executing = manager->executing.connect(
        [&executing_record](vn::appfw::CommandManager&, vn::appfw::CommandExecutingEventArgs& args) { executing_record = args.arguments().toString(); });
    auto executed = manager->executed.connect(
        [&executed_record](vn::appfw::CommandManager&, vn::appfw::CommandExecutedEventArgs& args) { executed_record = args.arguments().toString(); });

    ASSERT_EQ(manager->executeCommandLineAsync(u8"args_probe x \"y z\"").result().status(), vn::appfw::CommandStatus::Success);

    executing.disconnect();
    executed.disconnect();

    EXPECT_EQ(executing_record, String(u8"x \"y z\""));
    EXPECT_EQ(executed_record, String(u8"x \"y z\""));
}

TEST_F(CommandArgumentsManagerTest, DeclaredParametersFillDefaultsAndCanonicalize)
{
    const auto result = manager->executeCommandLineAsync(u8"declared_probe 10 20 30").result();

    ASSERT_EQ(result.status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(DeclaredProbeCommand::s_record, String(u8"--length 10 --width 20 --height 30 --unit mm --label box"));
    EXPECT_EQ(DeclaredProbeCommand::s_count, 10u);
    ASSERT_TRUE(DeclaredProbeCommand::s_length.has_value());
    EXPECT_DOUBLE_EQ(*DeclaredProbeCommand::s_length, 10.0);
    EXPECT_EQ(DeclaredProbeCommand::s_unit, String(u8"mm"));
}

TEST_F(CommandArgumentsManagerTest, NamedAndShortFormsAreEquivalentToPositional)
{
    const auto result = manager->executeCommandLineAsync(u8"declared_probe --length=10 --width 20 -u CM 30").result();

    ASSERT_EQ(result.status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(DeclaredProbeCommand::s_record, String(u8"--length 10 --width 20 --height 30 --unit cm --label box"))
        << "a choice is recorded in its declared spelling, and the short and named forms mean the same call";
}

TEST_F(CommandArgumentsManagerTest, NegativeNumbersAreValuesForNumericPositions)
{
    const auto result = manager->executeCommandLineAsync(u8"declared_probe -1.5 -2 -3").result();

    ASSERT_EQ(result.status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(DeclaredProbeCommand::s_record, String(u8"--length -1.5 --width -2 --height -3 --unit mm --label box"));
}

TEST_F(CommandArgumentsManagerTest, DoubleDashEndsOptionParsing)
{
    const auto result = manager->executeCommandLineAsync(u8"declared_probe -- 10 20 30").result();

    ASSERT_EQ(result.status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(DeclaredProbeCommand::s_record, String(u8"--length 10 --width 20 --height 30 --unit mm --label box"));
}

TEST_F(CommandArgumentsManagerTest, InvalidInvocationsNeverCreateACommand)
{
    int executing_count = 0;
    int executed_count  = 0;
    auto executing = manager->executing.connect([&executing_count](vn::appfw::CommandManager&, vn::appfw::CommandExecutingEventArgs&) { ++executing_count; });
    auto executed = manager->executed.connect([&executed_count](vn::appfw::CommandManager&, vn::appfw::CommandExecutedEventArgs&) { ++executed_count; });

    struct Case
    {
        const char8_t* line;
        const char8_t* fragment;
    };
    const Case cases[] = {
        { u8"declared_probe --bogus 1 2 3", u8"unknown parameter --bogus" },
        { u8"declared_probe 1 2", u8"missing required parameter --height" },
        { u8"declared_probe 1 abc 3", u8"parameter --width expects number" },
        { u8"declared_probe 1 2 3 --unit inch", u8"parameter --unit expects one of mm, cm" },
        { u8"declared_probe 1 2 3 4", u8"unexpected argument: 4" },
        { u8"declared_probe --length 1 --length 2 2 3", u8"duplicate parameter --length" },
        { u8"declared_probe corners 0,0,0", u8"missing required parameter --second" },
        { u8"declared_probe -z 1 2 3", u8"unknown parameter -z" },
        { u8"declared_probe --length", u8"missing value for --length" },
        { u8"declared_probe --bogus", u8"unknown parameter --bogus" },
        { u8"declared_probe -u", u8"missing value for -u" },
        { u8"declared_probe -z", u8"unknown parameter -z" },
    };
    for (const Case& test_case : cases) {
        const std::string line = String(test_case.line).as_std_str();
        const auto        result = manager->executeCommandLineAsync(test_case.line).result();
        EXPECT_EQ(result.status(), vn::appfw::CommandStatus::InvalidArguments) << line;
        EXPECT_NE(result.message().as_std_str().find(String(test_case.fragment).as_std_str()), std::string::npos) << line;
        EXPECT_NE(result.message().as_std_str().find("usage: declared_probe"), std::string::npos) << "the refusal carries the generated usage";
    }

    executing.disconnect();
    executed.disconnect();

    EXPECT_EQ(executing_count, 0) << "a malformed invocation must not fire executing";
    EXPECT_EQ(executed_count, 0) << "a malformed invocation must not fire executed";
    EXPECT_EQ(manager->historyCount(), 0) << "a malformed invocation must not enter history";
    EXPECT_TRUE(DeclaredProbeCommand::s_record.empty()) << "the command body never ran";
}

TEST_F(CommandArgumentsManagerTest, TypedValuesReachTheCommandThroughTheSameValidator)
{
    const vn::appfw::CommandArguments args = vn::appfw::CommandArguments::fromValues({
        { u8"length", 10.0 },
        { u8"width", 20.0 },
        { u8"height", 30.0 },
        { u8"unit", u8"CM" },
    });
    const auto result = manager->executeCommandAndWait(u8"declared_probe", args);

    ASSERT_EQ(result.status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(DeclaredProbeCommand::s_record, String(u8"--length 10 --width 20 --height 30 --unit cm --label box"))
        << "a typed call and an equivalent text call produce the same canonical record";
}

TEST_F(CommandArgumentsManagerTest, ARunTimeValueListIsTheSameTypedCall)
{
    // The dynamic shape of the fixed list: a caller decides at run time which parameters to state, and the record is
    // the one the fixed list produces.
    std::vector<std::pair<String, vn::appfw::CommandValue>> values;
    values.emplace_back(u8"length", 10.0);
    values.emplace_back(u8"width", 20.0);
    values.emplace_back(u8"height", 30.0);
    values.emplace_back(u8"unit", u8"CM");

    const auto result =
      manager->executeCommandAndWait(u8"declared_probe", vn::appfw::CommandArguments::fromValues(values));

    ASSERT_EQ(result.status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(DeclaredProbeCommand::s_record, String(u8"--length 10 --width 20 --height 30 --unit cm --label box"))
        << "the same declaration, the same validator and the same canonical record";
}

TEST_F(CommandArgumentsManagerTest, TypedValuesOfTheWrongKindOrNameAreInvalidArguments)
{
    const auto run = [this](std::initializer_list<std::pair<String, vn::appfw::CommandValue>> values) {
        return manager->executeCommandAndWait(u8"declared_probe", vn::appfw::CommandArguments::fromValues(values));
    };

    const auto wrong_kind = run({ { u8"length", u8"ten" }, { u8"width", 20.0 }, { u8"height", 30.0 } });
    EXPECT_EQ(wrong_kind.status(), vn::appfw::CommandStatus::InvalidArguments);
    EXPECT_NE(wrong_kind.message().as_std_str().find("parameter --length expects number"), std::string::npos);

    const auto unknown = run({ { u8"bogus", 1 } });
    EXPECT_EQ(unknown.status(), vn::appfw::CommandStatus::InvalidArguments);
    EXPECT_NE(unknown.message().as_std_str().find("unknown parameter --bogus"), std::string::npos);

    const auto duplicate = run({ { u8"length", 1 }, { u8"length", 2 } });
    EXPECT_EQ(duplicate.status(), vn::appfw::CommandStatus::InvalidArguments);
    EXPECT_NE(duplicate.message().as_std_str().find("duplicate parameter --length"), std::string::npos);

    // The typed entry names the whole admitted set too: a choice's spellings come from the one phrase, not a second
    // answer composed here (G6).
    const auto bad_choice = run({ { u8"unit", u8"inch" } });
    EXPECT_EQ(bad_choice.status(), vn::appfw::CommandStatus::InvalidArguments);
    EXPECT_NE(bad_choice.message().as_std_str().find("parameter --unit expects one of mm, cm"), std::string::npos)
      << bad_choice.message().as_std_str();
}

TEST_F(CommandArgumentsManagerTest, TypedValuesRequireADeclaration)
{
    const auto result = manager->executeCommandAndWait(u8"args_probe", vn::appfw::CommandArguments::fromValues({ { u8"x", 1 } }));

    EXPECT_EQ(result.status(), vn::appfw::CommandStatus::InvalidArguments);
    // The sentence is translated at run time, and the usage line the refusal appends is not part of any catalogue: that
    // is the fact a test can hold whatever language the host loaded.
    EXPECT_NE(result.message().as_std_str().find("usage: args_probe"), std::string::npos);
}

TEST_F(CommandArgumentsManagerTest, ParameterSetDiscriminantSelectsTheSpelling)
{
    const auto result = manager->executeCommandLineAsync(u8"declared_probe corners 0,0,0 10,20,30").result();

    ASSERT_EQ(result.status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(DeclaredProbeCommand::s_record, String(u8"corners --first 0,0,0 --second 10,20,30"))
        << "a non-default spelling keeps its discriminant in the record";
    ASSERT_TRUE(DeclaredProbeCommand::s_first.has_value());
    EXPECT_DOUBLE_EQ(DeclaredProbeCommand::s_first->z, 0.0);

    // The body reads WHICH spelling ran without re-parsing its own tokens.
    EXPECT_EQ(DeclaredProbeCommand::s_set, String(u8"corners"));
}

TEST_F(CommandArgumentsManagerTest, TheDefaultSetNameIsOptionalAndNotRecorded)
{
    ASSERT_EQ(manager->executeCommandLineAsync(u8"declared_probe 10 20 30").result().status(), vn::appfw::CommandStatus::Success);
    const String bare_record = DeclaredProbeCommand::s_record;
    EXPECT_EQ(DeclaredProbeCommand::s_set, String(u8"size")) << "a named default set still reports its spelling";

    ASSERT_EQ(manager->executeCommandLineAsync(u8"declared_probe size 10 20 30").result().status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(DeclaredProbeCommand::s_record, bare_record) << "naming the default set must not change the canonical record";
}

TEST_F(CommandArgumentsManagerTest, TheCanonicalRecordReplaysToTheSameValues)
{
    ASSERT_EQ(manager->executeCommandLineAsync(u8"declared_probe 10 20 30 -u cm").result().status(), vn::appfw::CommandStatus::Success);
    const auto first = manager->historyAt(0);
    ASSERT_TRUE(first.has_value());

    const std::vector<String> replay = vn::appfw::tokenizeCommandLine(first->args_record);
    ASSERT_EQ(manager->executeCommandAndWait(u8"declared_probe", vn::appfw::CommandArguments(replay)).status(), vn::appfw::CommandStatus::Success);

    const auto second = manager->historyAt(1);
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(second->args_record, first->args_record) << "replaying the record yields the same record (a fixed point)";
}

TEST_F(CommandArgumentsManagerTest, InstanceEntryBypassesValidationAndFillsNoDefaults)
{
    DeclaredProbeCommand instance;
    const auto         result = manager->executeCommandAndWait(&instance);

    ASSERT_EQ(result.status(), vn::appfw::CommandStatus::Success);
    EXPECT_TRUE(DeclaredProbeCommand::s_record.empty());
    EXPECT_FALSE(DeclaredProbeCommand::s_length.has_value()) << "the instance entry parses nothing and fills no defaults (C7)";

    const auto entry = manager->historyAt(0);
    ASSERT_TRUE(entry.has_value());
    EXPECT_TRUE(entry->args_record.empty());
}

TEST_F(CommandArgumentsManagerTest, AnInvalidDeclarationIsRefusedAtRegistration)
{
    for (int variant = 0; variant < 16; ++variant) {
        InvalidDeclarationCommand::s_variant = variant;
        EXPECT_FALSE(manager->registerCommand<InvalidDeclarationCommand>(vn::format(u8"invalid_decl_{}", variant))) << "variant " << variant;
    }
    InvalidDeclarationCommand::s_variant = 0;
}

TEST_F(CommandArgumentsManagerTest, AValueOutsideItsConstraintIsRefusedWithTheExpectation)
{
    ConstrainedProbeCommand::s_ran = false;

    const auto result = manager->executeCommandLineAsync(u8"constrained_probe 0").result();

    EXPECT_EQ(result.status(), vn::appfw::CommandStatus::InvalidArguments);
    EXPECT_NE(result.message().as_std_str().find("parameter --ratio expects number in (0, 1]"), std::string::npos)
      << result.message().as_std_str();
    EXPECT_NE(result.message().as_std_str().find("usage: constrained_probe"), std::string::npos);
    EXPECT_FALSE(ConstrainedProbeCommand::s_ran) << "a refused value never reaches the body";
    EXPECT_EQ(manager->historyCount(), 0) << "a refused value is not an execution";
    // A present-but-wrong value is an answer, not a hint: the refusal must not read as a missing parameter the entry
    // could ask for (C5 in appfw-command-arguments.md).
    EXPECT_EQ(result.message().as_std_str().find("missing required"), std::string::npos);
}

TEST_F(CommandArgumentsManagerTest, AValueInsideEveryConstraintRuns)
{
    const auto result = manager->executeCommandLineAsync(u8"constrained_probe 0.5 --name Box_1 --count 4 --code A1").result();

    ASSERT_EQ(result.status(), vn::appfw::CommandStatus::Success) << result.message().as_std_str();
    ASSERT_TRUE(ConstrainedProbeCommand::s_ratio.has_value());
    EXPECT_DOUBLE_EQ(*ConstrainedProbeCommand::s_ratio, 0.5);
}

TEST_F(CommandArgumentsManagerTest, TheTypedEntryObeysTheSameConstraint)
{
    const auto result = manager->executeCommandAndWait(u8"constrained_probe", CommandArguments::fromValues({ { u8"ratio", 1.5 } }));

    EXPECT_EQ(result.status(), vn::appfw::CommandStatus::InvalidArguments);
    EXPECT_NE(result.message().as_std_str().find("parameter --ratio expects number in (0, 1]"), std::string::npos);
}

TEST_F(CommandArgumentsManagerTest, AChildObeysItsOwnConstraint)
{
    ChildParentCommand::s_child = u8"constrained_probe";
    ChildParentCommand::s_args  = CommandArguments::fromValues({ { u8"ratio", 2.0 } });

    const auto result = manager->executeCommandAndWait(u8"child_parent");

    EXPECT_EQ(result.status(), vn::appfw::CommandStatus::InvalidArguments);
    EXPECT_NE(result.message().as_std_str().find("parameter --ratio expects number in (0, 1]"), std::string::npos);
}

TEST_F(CommandArgumentsManagerTest, AnOpenBoundExcludesItsValueAndAClosedOneAdmitsIt)
{
    const auto lower_excluded = manager->executeCommandAndWait(u8"constrained_probe", CommandArguments::fromValues({ { u8"ratio", 0.0 } }));
    EXPECT_EQ(lower_excluded.status(), vn::appfw::CommandStatus::InvalidArguments);

    const auto upper_closed = manager->executeCommandAndWait(u8"constrained_probe", CommandArguments::fromValues({ { u8"ratio", 1.0 } }));
    EXPECT_EQ(upper_closed.status(), vn::appfw::CommandStatus::Success);
}

TEST_F(CommandArgumentsManagerTest, AnIntegerIntervalAdmitsItsEndpointsOnly)
{
    const auto at_lower = manager->executeCommandAndWait(u8"constrained_probe", CommandArguments::fromValues({ { u8"ratio", 0.5 }, { u8"count", 1 } }));
    EXPECT_EQ(at_lower.status(), vn::appfw::CommandStatus::Success);

    const auto at_upper = manager->executeCommandAndWait(u8"constrained_probe", CommandArguments::fromValues({ { u8"ratio", 0.5 }, { u8"count", 4 } }));
    EXPECT_EQ(at_upper.status(), vn::appfw::CommandStatus::Success);

    const auto over = manager->executeCommandAndWait(u8"constrained_probe", CommandArguments::fromValues({ { u8"ratio", 0.5 }, { u8"count", 5 } }));
    EXPECT_EQ(over.status(), vn::appfw::CommandStatus::InvalidArguments);
    EXPECT_NE(over.message().as_std_str().find("parameter --count expects integer in [1, 4]"), std::string::npos);
}

TEST_F(CommandArgumentsManagerTest, ADeclaredLengthCountsUserPerceivedCharacters)
{
    vn::String eight;
    for (int index = 0; index < 8; ++index) {
        eight += u8"e\u0301"; // a base letter plus a combining accent: ONE user-perceived character, two code units
    }
    const auto fits =
      manager->executeCommandAndWait(u8"constrained_probe", CommandArguments::fromValues({ { u8"ratio", 0.5 }, { u8"name", eight } }));
    EXPECT_EQ(fits.status(), vn::appfw::CommandStatus::Success) << "eight characters are sixteen UTF-16 code units";

    const auto over =
      manager->executeCommandAndWait(u8"constrained_probe", CommandArguments::fromValues({ { u8"ratio", 0.5 }, { u8"name", eight + u8"e\u0301" } }));
    EXPECT_EQ(over.status(), vn::appfw::CommandStatus::InvalidArguments);
    EXPECT_NE(over.message().as_std_str().find("parameter --name expects text of 1..8 characters"), std::string::npos);
}

TEST_F(CommandArgumentsManagerTest, ANonFiniteNumberIsRefusedByTheTypedEntry)
{
    ConstrainedProbeCommand::s_ran = false;

    // Finiteness is the KIND's invariant, not a declared interval's (appfw-command-constraints.md C1): the typed entry
    // applies the same rule the text entry's `parseDoubleToken` already applies, and answers with the same whole
    // expectation the funnel states.
    const auto nan_ratio = manager->executeCommandAndWait(
      u8"constrained_probe", CommandArguments::fromValues({ { u8"ratio", std::numeric_limits<double>::quiet_NaN() } }));
    EXPECT_EQ(nan_ratio.status(), vn::appfw::CommandStatus::InvalidArguments);
    EXPECT_NE(nan_ratio.message().as_std_str().find("parameter --ratio expects number in (0, 1]"), std::string::npos)
      << nan_ratio.message().as_std_str();

    const vn::math::Point3d non_finite{ 0.0, std::numeric_limits<double>::infinity(), 0.0 };
    const auto              nan_corner = manager->executeCommandAndWait(
      u8"constrained_probe", CommandArguments::fromValues({ { u8"ratio", 0.5 }, { u8"corner", non_finite } }));
    EXPECT_EQ(nan_corner.status(), vn::appfw::CommandStatus::InvalidArguments);
    EXPECT_NE(nan_corner.message().as_std_str().find("parameter --corner expects x,y,z"), std::string::npos)
      << nan_corner.message().as_std_str();
    EXPECT_FALSE(ConstrainedProbeCommand::s_ran) << "a non-finite value is not a number the body ever sees";
}

TEST_F(CommandArgumentsManagerTest, ADeclaredPatternMatchesTheWholeValue)
{
    const auto lowercase = manager->executeCommandAndWait(u8"constrained_probe", CommandArguments::fromValues({ { u8"ratio", 0.5 }, { u8"code", u8"abc" } }));
    EXPECT_EQ(lowercase.status(), vn::appfw::CommandStatus::InvalidArguments);
    EXPECT_NE(lowercase.message().as_std_str().find("parameter --code expects text matching ^[A-Z][A-Z0-9_]*$"), std::string::npos);

    // The pattern is anchored: a text that merely CONTAINS a match is still refused.
    const auto trailing = manager->executeCommandAndWait(u8"constrained_probe", CommandArguments::fromValues({ { u8"ratio", 0.5 }, { u8"code", u8"A1 x" } }));
    EXPECT_EQ(trailing.status(), vn::appfw::CommandStatus::InvalidArguments);
}

TEST_F(CommandArgumentsManagerTest, TheUsageStatesTheDeclaredConstraint)
{
    const std::optional<String> usage = manager->commandUsage(u8"constrained_probe");
    ASSERT_TRUE(usage.has_value());

    const std::string text = usage->as_std_str();
    EXPECT_NE(text.find("<ratio:number in (0, 1]>"), std::string::npos) << text;
    EXPECT_NE(text.find("--name <text of 1..8 characters>"), std::string::npos) << text;
    EXPECT_NE(text.find("--count <integer in [1, 4]>"), std::string::npos) << text;
    EXPECT_NE(text.find("--code <text matching ^[A-Z][A-Z0-9_]*$>"), std::string::npos) << text;
}

// ONE phrase answers "what may this be" for every kind - including the one kind whose admitted set is neither a number
// nor a pattern: a choice. Usage, the console prompt and every refusal read it (`appfw-command-constraints.md` 2.5, N6).
TEST(CommandGrammarTest, TheExpectationPhraseIsTheWholeAdmittedSet)
{
    using namespace vn::appfw;

    const CommandParameter one{ .name = u8"unit", .kind = CommandParameterKind::Choice, .choices = { u8"mm" } };
    EXPECT_EQ(detail::parameterExpectation(one), String(u8"the value mm")) << "one spelling is a value, not a set of one";

    const CommandParameter many{ .name = u8"unit", .kind = CommandParameterKind::Choice, .choices = { u8"mm", u8"cm" } };
    EXPECT_EQ(detail::parameterExpectation(many), String(u8"one of mm, cm"));

    // A kind with nothing declared stays the bare kind - which is exactly what the console prompt compares against to
    // decide whether the description needs the admitted set beside it.
    const CommandParameter plain{ .name = u8"label", .kind = CommandParameterKind::String };
    EXPECT_EQ(detail::parameterExpectation(plain), detail::parameterTypeLabel(plain));

    // A Source names its form in the kind label, so usage and refusal teach `scheme:address` without another sentence.
    const CommandParameter source{ .name = u8"input", .kind = CommandParameterKind::Source };
    EXPECT_EQ(detail::parameterTypeLabel(source), String(u8"source (scheme:address)"));
    EXPECT_EQ(detail::parameterExpectation(source), String(u8"source (scheme:address)"));
}

// A usage line is the line a user copies back, so its default is spelled as the TOKEN it is: the same package the
// canonical record uses, not the bare value text (`appfw-command-constraints.md` 2.7, R2).
TEST(CommandGrammarTest, AUsageDefaultIsSpelledAsTheTokenItIs)
{
    using namespace vn::appfw;

    const CommandParameter                  label{ .name           = u8"label",
                                                   .kind           = CommandParameterKind::String,
                                                   .default_value = CommandValue(u8"a box") };
    const std::vector<CommandParameterSet> sets{ CommandParameterSet{ .parameters = { label } } };

    const String usage = commandUsageText(u8"probe", sets);
    EXPECT_NE(usage.as_std_str().find("--label <text>?=\"a box\""), std::string::npos) << usage.as_std_str();

    // The spelling survives the tokenizer unchanged, which is the whole point of quoting it.
    EXPECT_EQ(tokenizeCommandLine(detail::quotedToken(u8"a box")), std::vector<String>{ String(u8"a box") });
}

// A path NAMES something, so the empty text is not a path and the converter refuses it on both entries - before any
// body can ask (`appfw-command-constraints.md` C1, 6.3). A String's empty text stays legal, which is why a text says
// `min_length = 1` instead: presence is the declaration's, content is the constraint's, and a path has no content.
TEST_F(CommandArgumentsManagerTest, AnEmptyPathIsNotAValue)
{
    const auto from_tokens = manager->executeCommandLineAsync(u8"declared_probe 1 2 3 --input \"\"").result();
    EXPECT_EQ(from_tokens.status(), vn::appfw::CommandStatus::InvalidArguments);
    EXPECT_NE(from_tokens.message().as_std_str().find("parameter --input expects file"), std::string::npos)
      << from_tokens.message().as_std_str();

    const auto from_values =
      manager->executeCommandAndWait(u8"declared_probe", CommandArguments::fromValues({ { u8"input", u8"" } }));
    EXPECT_EQ(from_values.status(), vn::appfw::CommandStatus::InvalidArguments);
    EXPECT_NE(from_values.message().as_std_str().find("parameter --input expects file"), std::string::npos)
      << from_values.message().as_std_str();
    EXPECT_EQ(manager->historyCount(), 0) << "a refused value is not an execution";
}

TEST_F(CommandArgumentsManagerTest, ASourceParameterTakesOnlyCanonicalSourceText)
{
    ASSERT_TRUE(manager->registerCommand<SourceProbeCommand>(u8"source_probe"));

    const auto accepted = manager->executeCommandLineAsync(u8"source_probe file:C:\\dir\\a.stl").result();
    EXPECT_EQ(accepted.status(), vn::appfw::CommandStatus::Success) << accepted.message().as_std_str();
    EXPECT_EQ(SourceProbeCommand::s_input, vn::String(u8"file:C:\\dir\\a.stl"));

    // A text with no scheme is refused before the command is built.
    const auto no_scheme = manager->executeCommandLineAsync(u8"source_probe /tmp/a.stl").result();
    EXPECT_EQ(no_scheme.status(), vn::appfw::CommandStatus::InvalidArguments);
    EXPECT_NE(no_scheme.message().as_std_str().find("parameter --input expects source (scheme:address)"), std::string::npos)
      << no_scheme.message().as_std_str();

    // A Windows path parses as scheme `C` (the drive separator is the first colon); refusing an unsupported scheme
    // belongs to the command, not to the converter.
    const auto windows_path = manager->executeCommandLineAsync(u8"source_probe \"C:\\dir\\a.stl\"").result();
    EXPECT_EQ(windows_path.status(), vn::appfw::CommandStatus::Success) << windows_path.message().as_std_str();
    EXPECT_EQ(SourceProbeCommand::s_input, vn::String(u8"C:\\dir\\a.stl"));

    // The typed entry shares the one converter: an empty scheme, an empty address or no colon is refused.
    const auto typed_empty_scheme =
      manager->executeCommandAndWait(u8"source_probe", CommandArguments::fromValues({ { u8"input", u8":address" } }));
    EXPECT_EQ(typed_empty_scheme.status(), vn::appfw::CommandStatus::InvalidArguments);
    const auto typed_empty_address =
      manager->executeCommandAndWait(u8"source_probe", CommandArguments::fromValues({ { u8"input", u8"file:" } }));
    EXPECT_EQ(typed_empty_address.status(), vn::appfw::CommandStatus::InvalidArguments);
    const auto typed_no_colon =
      manager->executeCommandAndWait(u8"source_probe", CommandArguments::fromValues({ { u8"input", u8"/tmp/a.stl" } }));
    EXPECT_EQ(typed_no_colon.status(), vn::appfw::CommandStatus::InvalidArguments);
}

TEST_F(CommandArgumentsManagerTest, TheProgrammaticEntryRefusesMissingParametersInsteadOfAsking)
{
    const auto result = manager->executeCommandAndWait(u8"declared_probe");

    EXPECT_EQ(result.status(), vn::appfw::CommandStatus::InvalidArguments);
    EXPECT_NE(result.message().as_std_str().find("missing required parameters --length, --width, --height"), std::string::npos);
    EXPECT_EQ(manager->historyCount(), 0);
}

TEST_F(CommandArgumentsManagerTest, CommandUsageIsGeneratedFromTheCachedDeclaration)
{
    const std::optional<String> usage = manager->commandUsage(u8"declared_probe");
    ASSERT_TRUE(usage.has_value());

    const std::string text = usage->as_std_str();
    EXPECT_NE(text.find("usage: declared_probe size"), std::string::npos);
    EXPECT_NE(text.find("corners"), std::string::npos) << "每个参数集都占一行";
    EXPECT_NE(text.find("<length:number>"), std::string::npos);
    EXPECT_NE(text.find("--unit <one of mm, cm>?=mm"), std::string::npos)
      << "Choice 的拼写来自声明，而且整条 usage 行就是可以粘回去的那一行\n"
      << text;
    EXPECT_NE(text.find("(default)"), std::string::npos);

    // An alias answers with the canonical name: the usage is the line a user copies back.
    ASSERT_TRUE(manager->registerAlias(u8"dp", u8"declared_probe"));
    const std::optional<String> aliased = manager->commandUsage(u8"dp");
    ASSERT_TRUE(aliased.has_value());
    EXPECT_EQ(*aliased, *usage);

    const std::optional<String> undeclared = manager->commandUsage(u8"args_probe");
    ASSERT_TRUE(undeclared.has_value());
    EXPECT_EQ(*undeclared, String(u8"usage: args_probe")) << "未声明参数的命令只有名字一行";

    EXPECT_FALSE(manager->commandUsage(u8"no_such_command").has_value());
}

TEST_F(CommandArgumentsManagerTest, CommandParametersAnswerFromTheCache)
{
    const std::optional<std::vector<vn::appfw::CommandParameterSet>> sets = manager->commandParameters(u8"declared_probe");
    ASSERT_TRUE(sets.has_value());
    ASSERT_EQ(sets->size(), 2u);
    EXPECT_EQ((*sets)[0].name, String(u8"size"));
    EXPECT_TRUE((*sets)[0].is_default);
    EXPECT_EQ((*sets)[1].name, String(u8"corners"));

    const std::optional<std::vector<vn::appfw::CommandParameterSet>> undeclared = manager->commandParameters(u8"args_probe");
    ASSERT_TRUE(undeclared.has_value()) << "未声明参数也是一个答案，不是“没找到”";
    EXPECT_TRUE(undeclared->empty());

    EXPECT_FALSE(manager->commandParameters(u8"no_such_command").has_value());
}

TEST_F(CommandArgumentsManagerTest, HelpTokenAnswersTheUsageWithoutRunningTheCommand)
{
    DeclaredProbeCommand::s_count = 42; // sentinel: an execution would overwrite it
    const int history_before      = manager->historyCount();

    for (const String& token : { String(u8"--help"), String(u8"-h") }) {
        const auto result = manager->executeCommandAndWait(u8"declared_probe", CommandArguments(vn::appfw::tokenizeCommandLine(token)));
        ASSERT_EQ(result.status(), vn::appfw::CommandStatus::Success) << token.as_std_str();
        EXPECT_NE(result.message().as_std_str().find("usage: declared_probe"), std::string::npos);
    }

    EXPECT_EQ(DeclaredProbeCommand::s_count, 42u) << "help 不得执行命令";
    EXPECT_EQ(manager->historyCount(), history_before) << "help 不是一次执行，不进入历史";

    const auto plain = manager->executeCommandAndWait(u8"args_probe", CommandArguments(vn::appfw::tokenizeCommandLine(u8"--help")));
    ASSERT_EQ(plain.status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(plain.message(), String(u8"usage: args_probe"));
}

TEST_F(CommandArgumentsManagerTest, HelpLineAnswersTheUsageOrTheIndex)
{
    const auto usage = manager->executeCommandLineAsync(u8"help declared_probe").result();
    ASSERT_EQ(usage.status(), vn::appfw::CommandStatus::Success);
    EXPECT_NE(usage.message().as_std_str().find("usage: declared_probe"), std::string::npos);
    EXPECT_NE(usage.message().as_std_str().find("arguments:"), std::string::npos)
        << "help renders the declaration, not only its usage line";

    const auto index = manager->executeCommandLineAsync(u8"help").result();
    ASSERT_EQ(index.status(), vn::appfw::CommandStatus::Success);
    EXPECT_NE(index.message().as_std_str().find("args_probe"), std::string::npos);
    EXPECT_NE(index.message().as_std_str().find("declared_probe"), std::string::npos);

    // A name that does not resolve is a malformed query: the same InvalidArguments a call to that name answers.
    const auto unknown = manager->executeCommandLineAsync(u8"help no_such_command").result();
    EXPECT_EQ(unknown.status(), vn::appfw::CommandStatus::InvalidArguments);
    EXPECT_NE(unknown.message().as_std_str().find("no_such_command"), std::string::npos);

    EXPECT_EQ(manager->historyCount(), 0) << "help 从不执行命令";
}

TEST_F(CommandArgumentsManagerTest, HelpPathsNeverInstantiateACommand)
{
    CountingProbeCommand::s_constructions = 0;
    ASSERT_TRUE(manager->registerCommand<CountingProbeCommand>(u8"counted_probe"));
    ASSERT_EQ(CountingProbeCommand::s_constructions, 1) << "注册探针构造一次";

    static_cast<void>(manager->commandInfos());
    static_cast<void>(manager->commandParameters(u8"counted_probe"));
    static_cast<void>(manager->commandUsage(u8"counted_probe"));
    const auto help = manager->executeCommandAndWait(u8"counted_probe", CommandArguments(vn::appfw::tokenizeCommandLine(u8"--help")));
    ASSERT_EQ(help.status(), vn::appfw::CommandStatus::Success);

    EXPECT_EQ(CountingProbeCommand::s_constructions, 1) << "列表、帮助与 --help 都不得实例化命令";
}

TEST_F(CommandArgumentsManagerTest, ChildTypedValuesValidateAgainstTheChildDeclaration)
{
    ChildParentCommand::s_child = u8"declared_probe";
    ChildParentCommand::s_args  = CommandArguments::fromValues({
        { u8"length", 10.0 },
        { u8"width", 20.0 },
        { u8"height", 30.0 },
    });

    const auto result = manager->executeCommandAndWait(u8"child_parent");

    ASSERT_EQ(result.status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(DeclaredProbeCommand::s_record, String(u8"--length 10 --width 20 --height 30 --unit mm --label box"))
        << "the child received the canonical form of the values the parent passed, defaults included";
    ASSERT_TRUE(DeclaredProbeCommand::s_length.has_value());
    EXPECT_DOUBLE_EQ(*DeclaredProbeCommand::s_length, 10.0);
    EXPECT_EQ(DeclaredProbeCommand::s_unit, String(u8"mm"));
}

TEST_F(CommandArgumentsManagerTest, ChildTokenArgumentsAreParsedLikeTheTextEntry)
{
    ChildParentCommand::s_child = u8"declared_probe";
    ChildParentCommand::s_args  = CommandArguments(split(u8"corners 0,0,0 10,20,30"));

    const auto result = manager->executeCommandAndWait(u8"child_parent");

    ASSERT_EQ(result.status(), vn::appfw::CommandStatus::Success);
    ASSERT_TRUE(DeclaredProbeCommand::s_first.has_value());
    EXPECT_DOUBLE_EQ(DeclaredProbeCommand::s_first->x, 0.0);
    EXPECT_DOUBLE_EQ(DeclaredProbeCommand::s_first->y, 0.0);
    EXPECT_DOUBLE_EQ(DeclaredProbeCommand::s_first->z, 0.0);
    EXPECT_EQ(DeclaredProbeCommand::s_record, String(u8"corners --first 0,0,0 --second 10,20,30"))
        << "a discriminant and positional points are parsed by the same validator as a typed line";
}

TEST_F(CommandArgumentsManagerTest, ChildInvalidArgumentsReachesTheParentUnchanged)
{
    CountingProbeCommand::s_constructions = 0;
    ASSERT_TRUE(manager->registerCommand<CountingProbeCommand>(u8"counted_probe"));
    ASSERT_EQ(CountingProbeCommand::s_constructions, 1) << "the registration probe is constructed once";

    ChildParentCommand::s_child = u8"counted_probe";
    ChildParentCommand::s_args  = CommandArguments::fromValues({ { u8"x", u8"ten" } });

    const auto result = manager->executeCommandAndWait(u8"child_parent");

    EXPECT_EQ(result.status(), vn::appfw::CommandStatus::InvalidArguments) << "the child's refusal is not masked as Failed";
    EXPECT_NE(result.message().as_std_str().find("parameter --x expects number"), std::string::npos);
    EXPECT_NE(result.message().as_std_str().find("usage: counted_probe"), std::string::npos) << "the refusal carries the generated usage";
    EXPECT_EQ(CountingProbeCommand::s_constructions, 1) << "validation precedes the factory: no child instance was built";
}

TEST_F(CommandArgumentsManagerTest, ChildRunsUnderItsOwnNameInHistoryAndEvents)
{
    std::vector<std::pair<String, String>> executed_records;
    auto                                   executed = manager->executed.connect(
        [&executed_records](vn::appfw::CommandManager&, vn::appfw::CommandExecutedEventArgs& args) {
            executed_records.emplace_back(args.command()->name(), args.arguments().toString());
        });

    ChildParentCommand::s_child = u8"declared_probe";
    ChildParentCommand::s_args  = CommandArguments::fromValues({ { u8"length", 1.0 }, { u8"width", 2.0 }, { u8"height", 3.0 } });

    const auto result = manager->executeCommandAndWait(u8"child_parent");
    executed.disconnect();

    ASSERT_EQ(result.status(), vn::appfw::CommandStatus::Success);
    ASSERT_EQ(manager->historyCount(), 2) << "the child and its parent are two executions";
    const auto child_entry = manager->historyAt(0);
    ASSERT_TRUE(child_entry.has_value());
    EXPECT_EQ(child_entry->name, String(u8"declared_probe"));
    EXPECT_EQ(child_entry->args_record, String(u8"--length 1 --width 2 --height 3 --unit mm --label box"));
    const auto parent_entry = manager->historyAt(1);
    ASSERT_TRUE(parent_entry.has_value());
    EXPECT_EQ(parent_entry->name, String(u8"child_parent"));

    ASSERT_EQ(executed_records.size(), 2u);
    EXPECT_EQ(executed_records[0].first, String(u8"declared_probe")) << "the child finishes first and reports itself";
    EXPECT_EQ(executed_records[0].second, String(u8"--length 1 --width 2 --height 3 --unit mm --label box"));
    EXPECT_EQ(executed_records[1].first, String(u8"child_parent"));
}

TEST_F(CommandArgumentsManagerTest, TypedChildNestingIsBoundedByTheChainBudget)
{
    const auto result = manager->executeCommandAndWait(u8"typed_self_nesting");

    EXPECT_EQ(result.status(), vn::appfw::CommandStatus::Failed);
    EXPECT_NE(result.message().as_std_str().find("too deep"), std::string::npos) << "the typed overload enforces the same nesting budget";
}

TEST_F(CommandArgumentsManagerTest, TheCommandLineBoundIsExact)
{
    String line(u8"declared_probe 1 2 3 --label ");
    line += longText(8192 - line.size());
    ASSERT_EQ(line.size(), 8192u);
    EXPECT_EQ(manager->executeCommandLineAsync(line).result().status(), vn::appfw::CommandStatus::Success)
        << "a line of exactly 8192 characters runs";

    line += u8"x";
    ASSERT_EQ(line.size(), 8193u);
    const auto over = manager->executeCommandLineAsync(line).result();
    EXPECT_EQ(over.status(), vn::appfw::CommandStatus::InvalidArguments);
    // The sentence around the number is translated; the bound itself is the fact the refusal must name.
    EXPECT_NE(over.message().as_std_str().find("8192"), std::string::npos);
    EXPECT_EQ(manager->historyCount(), 1) << "only the accepted line entered the history";
}

TEST_F(CommandArgumentsManagerTest, ATypedCallObeysTheSameBound)
{
    const auto at_bound = manager->executeCommandAndWait(
        u8"declared_probe",
        vn::appfw::CommandArguments::fromValues({ { u8"length", 1.0 }, { u8"width", 2.0 }, { u8"height", 3.0 }, { u8"label", longText(8189) } }));
    EXPECT_EQ(at_bound.status(), vn::appfw::CommandStatus::Success) << "the value spellings sum to exactly 8192 characters";

    const auto over = manager->executeCommandAndWait(
        u8"declared_probe",
        vn::appfw::CommandArguments::fromValues({ { u8"length", 1.0 }, { u8"width", 2.0 }, { u8"height", 3.0 }, { u8"label", longText(8190) } }));
    EXPECT_EQ(over.status(), vn::appfw::CommandStatus::InvalidArguments) << "fromValues cannot smuggle a longer command line past the bound";
    EXPECT_NE(over.message().as_std_str().find("8192"), std::string::npos);
}

TEST_F(CommandArgumentsManagerTest, AnUndeclaredCommandAlsoObeysTheCommandLineBound)
{
    const auto at_bound = manager->executeCommandAndWait(u8"args_probe", CommandArguments(std::vector<String>{ longText(8192) }));
    ASSERT_EQ(at_bound.status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(ArgsProbeCommand::s_count, 1u) << "one 8192-character token is exactly the bound";

    ArgsProbeCommand::s_record.clear();
    ArgsProbeCommand::s_count     = 0;
    const auto over = manager->executeCommandAndWait(u8"args_probe", CommandArguments(std::vector<String>{ longText(8193) }));
    EXPECT_EQ(over.status(), vn::appfw::CommandStatus::InvalidArguments);
    EXPECT_NE(over.message().as_std_str().find("8192"), std::string::npos);
    EXPECT_NE(over.message().as_std_str().find("usage: args_probe"), std::string::npos);
    EXPECT_EQ(ArgsProbeCommand::s_count, 0u) << "the command never ran";
}

TEST_F(CommandArgumentsManagerTest, AnOverLongCommandLineIsRefusedBeforeTheCommandExists)
{
    CountingProbeCommand::s_constructions = 0;
    ASSERT_TRUE(manager->registerCommand<CountingProbeCommand>(u8"counted_probe"));
    ASSERT_EQ(CountingProbeCommand::s_constructions, 1) << "the registration probe is constructed once";

    int  executing_count = 0;
    int  executed_count  = 0;
    auto executing       = manager->executing.connect([&executing_count](vn::appfw::CommandManager&, vn::appfw::CommandExecutingEventArgs&) { ++executing_count; });
    auto executed        = manager->executed.connect([&executed_count](vn::appfw::CommandManager&, vn::appfw::CommandExecutedEventArgs&) { ++executed_count; });

    const auto result = manager->executeCommandAndWait(u8"counted_probe", CommandArguments(std::vector<String>{ longText(8193) }));

    executing.disconnect();
    executed.disconnect();

    EXPECT_EQ(result.status(), vn::appfw::CommandStatus::InvalidArguments);
    EXPECT_NE(result.message().as_std_str().find("8192"), std::string::npos);
    EXPECT_NE(result.message().as_std_str().find("usage: counted_probe"), std::string::npos);
    EXPECT_EQ(CountingProbeCommand::s_constructions, 1) << "no instance was built for the refused call";
    EXPECT_EQ(executing_count, 0);
    EXPECT_EQ(executed_count, 0);
    EXPECT_EQ(manager->historyCount(), 0) << "the refused call enters no history";
}

// 一个调用用哪一套参数：派发校验和补全都问这一个函数（设计要点 2.17），所以直接钉住规则本身。
TEST(CommandSetSelectionTest, DiscriminantDefaultAndOnlySet)
{
    vn::appfw::CommandParameterSet size;
    size.name       = String(u8"size");
    size.is_default = true;
    vn::appfw::CommandParameterSet corners;
    corners.name = String(u8"corners");
    const std::vector<vn::appfw::CommandParameterSet> sets{ size, corners };

    // 第一个参数词是指别词：大小写不敏感，并消耗掉。
    const std::vector<String> named_tokens{ String(u8"CORNERS") };
    const auto                named = vn::appfw::selectParameterSet(sets, named_tokens);
    ASSERT_TRUE(named.has_value());
    EXPECT_EQ(named->index, 1u);
    EXPECT_EQ(named->consumed, 1u);

    // 命名默认集也是一次正常选择：集不变，指别词照样被消耗（规范记录仍会省略它）。
    const std::vector<String> named_default_tokens{ String(u8"size") };
    const auto                named_default = vn::appfw::selectParameterSet(sets, named_default_tokens);
    ASSERT_TRUE(named_default.has_value());
    EXPECT_EQ(named_default->index, 0u);
    EXPECT_EQ(named_default->consumed, 1u);

    // 没写指别词：默认集，且不消耗。
    const auto by_default = vn::appfw::selectParameterSet(sets, std::span<const String>{});
    ASSERT_TRUE(by_default.has_value());
    EXPECT_EQ(by_default->index, 0u);
    EXPECT_EQ(by_default->consumed, 0u);

    // 只有一套时它自己就是默认，不需要 is_default。
    const std::vector<vn::appfw::CommandParameterSet> one{ corners };
    const auto                                       only = vn::appfw::selectParameterSet(one, std::span<const String>{});
    ASSERT_TRUE(only.has_value());
    EXPECT_EQ(only->index, 0u);
    EXPECT_EQ(only->consumed, 0u);

    // 多套、没有默认、也没写指别词：没有答案（补全据此建议指别词，派发据此报错）。
    const std::vector<vn::appfw::CommandParameterSet> ambiguous{ vn::appfw::CommandParameterSet{ .name = u8"a" },
                                                                  vn::appfw::CommandParameterSet{ .name = u8"b" } };
    EXPECT_FALSE(vn::appfw::selectParameterSet(ambiguous, std::span<const String>{}).has_value());

    // 只有第一个词能是指别词：后面再写也不看，它属于参数。
    const std::vector<String> positional_tokens{ String(u8"10"), String(u8"corners") };
    const auto                positional = vn::appfw::selectParameterSet(sets, positional_tokens);
    ASSERT_TRUE(positional.has_value());
    EXPECT_EQ(positional->index, 0u);
    EXPECT_EQ(positional->consumed, 0u);
}

TEST(CommandArgumentsTest, CommandResultCarriesNamedOutputs)
{
    vn::appfw::CommandResult result;
    result.setOutput(u8"count", vn::appfw::CommandValue(7));
    result.setOutput(u8"label", vn::appfw::CommandValue(u8"seven"));

    ASSERT_EQ(result.outputs().size(), 2u);
    ASSERT_TRUE(result.output<int>(u8"count").has_value());
    EXPECT_EQ(*result.output<int>(u8"count"), 7);
    ASSERT_TRUE(result.output<vn::String>(u8"label").has_value());
    EXPECT_EQ(*result.output<vn::String>(u8"label"), vn::String(u8"seven"));
    EXPECT_FALSE(result.output<double>(u8"count").has_value()) << "T must match the kind; a mismatch reads as absent";
    EXPECT_FALSE(result.output<int>(u8"absent").has_value());

    result.setOutput(u8"count", vn::appfw::CommandValue(8));
    ASSERT_EQ(result.outputs().size(), 2u) << "setting one name replaces the value instead of appending a second one";
    ASSERT_TRUE(result.output<int>(u8"count").has_value());
    EXPECT_EQ(*result.output<int>(u8"count"), 8);
}

TEST_F(CommandArgumentsManagerTest, DeclaredOutputsTravelWithTheResult)
{
    const auto result = manager->executeCommandAndWait(u8"output_probe");

    ASSERT_EQ(result.status(), vn::appfw::CommandStatus::Success);
    ASSERT_EQ(result.outputs().size(), 2u) << "the checked result keeps every declared value the command produced";
    ASSERT_TRUE(result.output<int>(u8"count").has_value());
    EXPECT_EQ(*result.output<int>(u8"count"), 7);
    ASSERT_TRUE(result.output<vn::String>(u8"label").has_value());
    EXPECT_EQ(*result.output<vn::String>(u8"label"), vn::String(u8"seven"));
}

TEST_F(CommandArgumentsManagerTest, TheLineFormAnswersTheDeclarationTheTextEntryWillUse)
{
    // A host holds the line, not a parsed name: the same tokeniser the text entry uses answers what the call declares,
    // BEFORE the run, so a result is rendered with the table it was produced under.
    const std::optional<std::vector<vn::appfw::CommandOutput>> by_name = manager->commandOutputs(u8"output_probe");
    const std::optional<std::vector<vn::appfw::CommandOutput>> by_line = manager->commandOutputsForLine(u8"output_probe 3 --label x");
    ASSERT_TRUE(by_name.has_value());
    ASSERT_TRUE(by_line.has_value());
    EXPECT_EQ(by_line->size(), by_name->size());
    EXPECT_EQ(by_line->front().name, by_name->front().name);

    EXPECT_FALSE(manager->commandOutputsForLine(u8"").has_value()) << "an empty line names no command";
    EXPECT_FALSE(manager->commandOutputsForLine(u8"definitely_not_a_command").has_value());
    EXPECT_FALSE(manager->commandOutputsForLine(u8"help").has_value()) << "a host query declares nothing";
    EXPECT_FALSE(manager->commandOutputsForLine(vn::String(9000, u8'x')).has_value())
        << "an over-long line is refused before it is split, like the text entry does";

    // The two readers share one split, and it says which of the three cases a line is: the entry refuses `Empty` and
    // `TooLong` with different sentences, the query answers nothing for either.
    EXPECT_EQ(vn::appfw::splitCommandLine(u8"output_probe 3").status, vn::appfw::CommandLineSplitStatus::Split);
    EXPECT_EQ(vn::appfw::splitCommandLine(u8"   ").status, vn::appfw::CommandLineSplitStatus::Empty);
    EXPECT_EQ(vn::appfw::splitCommandLine(vn::String(9000, u8'x')).status, vn::appfw::CommandLineSplitStatus::TooLong);
}

TEST_F(CommandArgumentsManagerTest, AParentReadsAChildsDeclaredOutput)
{
    const auto result = manager->executeCommandAndWait(u8"output_relay");

    ASSERT_EQ(result.status(), vn::appfw::CommandStatus::Success);
    ASSERT_TRUE(result.output<int>(u8"doubled").has_value()) << "the parent turned the child's declared count into its own output";
    EXPECT_EQ(*result.output<int>(u8"doubled"), 14);
}

TEST_F(CommandArgumentsManagerTest, AnUndeclaredOutputFailsTheExecution)
{
    OutputProbeCommand::s_variant = 1;

    int  executed_count = 0;
    auto executed       = manager->executed.connect([&executed_count](vn::appfw::CommandManager&, vn::appfw::CommandExecutedEventArgs& args) {
        ++executed_count;
        EXPECT_EQ(args.result().status(), vn::appfw::CommandStatus::Failed) << "the event carries the checked result";
    });

    const auto result = manager->executeCommandAndWait(u8"output_probe");
    executed.disconnect();

    EXPECT_EQ(result.status(), vn::appfw::CommandStatus::Failed) << "a value the command did not declare is a defect of the command";
    EXPECT_NE(result.message().as_std_str().find("output 'extra' is not declared"), std::string::npos);
    EXPECT_EQ(executed_count, 1);
    ASSERT_EQ(manager->historyCount(), 1) << "the run happened; only its result was replaced";
    const auto entry = manager->historyAt(0);
    ASSERT_TRUE(entry.has_value());
    EXPECT_EQ(entry->result.status(), vn::appfw::CommandStatus::Failed);
}

TEST_F(CommandArgumentsManagerTest, AnOutputOfTheWrongKindFailsTheExecution)
{
    OutputProbeCommand::s_variant = 2;
    const auto wrong_kind         = manager->executeCommandAndWait(u8"output_probe");
    EXPECT_EQ(wrong_kind.status(), vn::appfw::CommandStatus::Failed);
    EXPECT_NE(wrong_kind.message().as_std_str().find("output 'count' is declared integer but produced text"), std::string::npos);

    OutputProbeCommand::s_variant = 3;
    const auto no_value           = manager->executeCommandAndWait(u8"output_probe");
    EXPECT_EQ(no_value.status(), vn::appfw::CommandStatus::Failed);
    EXPECT_NE(no_value.message().as_std_str().find("output 'count' is declared integer but produced no value"), std::string::npos);
}

TEST_F(CommandArgumentsManagerTest, AnAbsentDeclaredOutputIsNotAFailure)
{
    OutputProbeCommand::s_variant = 4;

    const auto result = manager->executeCommandAndWait(u8"output_probe");

    EXPECT_EQ(result.status(), vn::appfw::CommandStatus::Success) << "an output may be omitted; only the produced values are checked";
    EXPECT_FALSE(result.output<int>(u8"count").has_value());
    ASSERT_TRUE(result.output<vn::String>(u8"label").has_value());
    EXPECT_EQ(*result.output<vn::String>(u8"label"), vn::String(u8"seven"));
}

TEST_F(CommandArgumentsManagerTest, TheLastValueOfARepeatedOutputWins)
{
    OutputProbeCommand::s_variant = 5;

    const auto result = manager->executeCommandAndWait(u8"output_probe");

    EXPECT_EQ(result.status(), vn::appfw::CommandStatus::Success) << "setOutput replaces, so the name still has one value";
    ASSERT_EQ(result.outputs().size(), 1u);
    ASSERT_TRUE(result.output<int>(u8"count").has_value());
    EXPECT_EQ(*result.output<int>(u8"count"), 2);
}

TEST_F(CommandArgumentsManagerTest, OutputsOfACancelledRunAreKept)
{
    // test_nested_child reports the steps it completed when it returns a cooperative cancellation; the
    // check is about the values, not the status, so a partial result keeps them.
    OutputProbeCommand::s_variant = 6;

    const auto result = manager->executeCommandAndWait(u8"output_probe");

    EXPECT_EQ(result.status(), vn::appfw::CommandStatus::Cancelled) << "the status stays the body's";
    ASSERT_TRUE(result.output<int>(u8"count").has_value()) << "a cancelled run keeps the values it did produce";
    EXPECT_EQ(*result.output<int>(u8"count"), 3);
}

TEST_F(CommandArgumentsManagerTest, ADeclaredRecordAndListTravelWithTheResult)
{
    OutputProbeCommand::s_variant = 7;

    const auto result = manager->executeCommandAndWait(u8"output_probe");

    ASSERT_EQ(result.status(), vn::appfw::CommandStatus::Success);
    ASSERT_EQ(result.outputs().size(), 1u) << "a list of records is one declared value";
    EXPECT_EQ(result.outputs().front().first, vn::String(u8"rows"));
    EXPECT_FALSE(result.output<int>(u8"rows").has_value()) << "the leaf read refuses a sequence";

    const std::vector<vn::appfw::CommandValue>* rows = result.outputItems(u8"rows");
    ASSERT_NE(rows, nullptr) << "the shaped read answers the record/list storage, and the declaration says which it is";
    ASSERT_EQ(rows->size(), 2u);

    const std::vector<vn::appfw::CommandValue>* first = (*rows)[0].listValue();
    ASSERT_NE(first, nullptr) << "one row is the record's field values, in declaration order";
    ASSERT_EQ(first->size(), 2u);
    ASSERT_NE((*first)[0].stringValue(), nullptr);
    EXPECT_EQ(*(*first)[0].stringValue(), vn::String(u8"alpha"));
    ASSERT_NE((*first)[1].stringValue(), nullptr);
    EXPECT_EQ(*(*first)[1].stringValue(), vn::String(u8"loaded"));
}

TEST_F(CommandArgumentsManagerTest, ARowOfTheWrongShapeFailsTheExecution)
{
    OutputProbeCommand::s_variant = 8;
    const auto wrong_field        = manager->executeCommandAndWait(u8"output_probe");
    EXPECT_EQ(wrong_field.status(), vn::appfw::CommandStatus::Failed);
    EXPECT_NE(wrong_field.message().as_std_str().find("output 'rows' item 1 field 'state' is declared text but produced an integer"),
              std::string::npos)
        << "the refusal names the row and the field, not only the output";

    OutputProbeCommand::s_variant = 9;
    const auto short_row          = manager->executeCommandAndWait(u8"output_probe");
    EXPECT_EQ(short_row.status(), vn::appfw::CommandStatus::Failed);
    EXPECT_NE(short_row.message().as_std_str().find("output 'rows' item 1 is declared a record of 2 fields but produced one value"),
              std::string::npos);

    OutputProbeCommand::s_variant = 10;
    const auto not_a_list         = manager->executeCommandAndWait(u8"output_probe");
    EXPECT_EQ(not_a_list.status(), vn::appfw::CommandStatus::Failed);
    EXPECT_NE(not_a_list.message().as_std_str().find("output 'rows' is declared a list of a record of 2 fields but produced an integer"),
              std::string::npos);
}

TEST_F(CommandArgumentsManagerTest, AnInvalidShapeNamesTheFieldItRejects)
{
    // The instance entry has no registration step, so the run-time declaration check is where a bad shape surfaces.
    InvalidOutputDeclarationCommand::s_variant = 3;
    InvalidOutputDeclarationCommand command;

    const auto result = manager->executeCommandAndWait(&command);

    EXPECT_EQ(result.status(), vn::appfw::CommandStatus::Failed);
    EXPECT_NE(result.message().as_std_str().find("output 'x' declares field 'a' twice"), std::string::npos);
}

TEST_F(CommandArgumentsManagerTest, AnInvalidOutputDeclarationIsRefusedAtRegistration)
{
    for (int variant = 0; variant < 6; ++variant) {
        InvalidOutputDeclarationCommand::s_variant = variant;
        EXPECT_FALSE(manager->registerCommand<InvalidOutputDeclarationCommand>(vn::format(u8"invalid_output_{}", variant))) << "variant " << variant;
    }
}

TEST_F(CommandArgumentsManagerTest, AnInstanceWithAnInvalidOutputDeclarationFailsItsFirstRun)
{
    // The instance entry has no registration step, so the run-time check is where its declaration is read.
    InvalidOutputDeclarationCommand::s_variant = 0;
    InvalidOutputDeclarationCommand command;

    const auto result = manager->executeCommandAndWait(&command);

    EXPECT_EQ(result.status(), vn::appfw::CommandStatus::Failed);
    EXPECT_NE(result.message().as_std_str().find("output 'x' is declared twice"), std::string::npos);
}

TEST_F(CommandArgumentsManagerTest, AForwardedChildOutputMustBeDeclaredByTheParent)
{
    // ChildParentCommand returns the child's result untouched but declares no outputs, so the child's values are
    // values the PARENT did not declare.
    ChildParentCommand::s_child = u8"output_probe";
    ChildParentCommand::s_args  = CommandArguments{};

    const auto result = manager->executeCommandAndWait(u8"child_parent");

    EXPECT_EQ(result.status(), vn::appfw::CommandStatus::Failed) << "the parent's own declaration is the contract";
    EXPECT_NE(result.message().as_std_str().find("output 'count' is not declared"), std::string::npos);
}
