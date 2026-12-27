#include <gtest/gtest.h>

#include <initializer_list>
#include <span>
#include <string>
#include <vector>

#include <vine/String.hpp>

#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/appfw/cli/CliOptions.hpp>

namespace
{

using vn::String;
using vn::appfw::CliAction;
using vn::appfw::CliActionContext;
using vn::appfw::CliActionResult;
using vn::appfw::CliParseResult;
using vn::appfw::CliProductAction;
using vn::appfw::CommandArguments;
using vn::appfw::CommandNumberBound;
using vn::appfw::CommandNumberInterval;
using vn::appfw::CommandOutput;
using vn::appfw::CommandParameter;
using vn::appfw::CommandParameterKind;
using vn::appfw::CommandParameterSet;
using vn::appfw::CommandShape;
using vn::appfw::CommandValue;

std::string text(const String& value)
{
    return value.as_std_str();
}

CliProductAction changeAction()
{
    CommandParameter input;
    input.name             = u8"input";
    input.kind             = CommandParameterKind::File;
    input.position         = 0;
    input.required         = true;
    input.require_existing = true;
    input.description      = u8"Input file";

    CommandParameter output;
    output.name             = u8"output";
    output.kind             = CommandParameterKind::File;
    output.position         = 1;
    output.required         = true;
    output.require_existing = false;
    output.description      = u8"Output file";

    CommandParameter format;
    format.name        = u8"format";
    format.kind        = CommandParameterKind::Choice;
    format.choices     = { String(u8"obj"), String(u8"stl") };
    format.description = u8"Output format";

    CommandParameter encoding;
    encoding.name          = u8"encoding";
    encoding.kind          = CommandParameterKind::Choice;
    encoding.choices       = { String(u8"binary"), String(u8"text") };
    encoding.default_value = CommandValue(String(u8"binary"));

    CommandParameter simplify;
    simplify.name       = u8"simplify";
    simplify.kind       = CommandParameterKind::Double;
    simplify.constraint = CommandNumberInterval{ CommandNumberBound{ 0.0, true }, CommandNumberBound{ 1.0, false } };

    CommandParameter normals;
    normals.name    = u8"normals";
    normals.kind    = CommandParameterKind::Choice;
    normals.choices = { String(u8"none"), String(u8"smooth"), String(u8"flat") };

    CommandParameterSet set;
    set.is_default = true;
    set.parameters = { input, output, format, encoding, simplify, normals };

    CliProductAction action;
    action.name        = u8"change";
    action.summary     = u8"Change a file";
    action.description = u8"Change an input file into an output format";
    action.parameters  = { set };
    action.outputs     = { CommandOutput{ String(u8"format"), CommandShape::leaf(CommandParameterKind::String) } };
    action.run         = [](const CliActionContext&, const CommandArguments&) { return CliActionResult{}; };
    return action;
}

std::span<const CliProductAction> actionsOf(const CliProductAction& action, std::vector<CliProductAction>& storage)
{
    storage.clear();
    storage.push_back(action);
    return storage;
}

CliParseResult parseWith(std::span<const CliProductAction> actions, std::initializer_list<const char*> tokens)
{
    std::vector<String> values;
    for (const char* token : tokens) {
        values.push_back(String::fromUtf8(token));
    }
    return vn::appfw::parseCliInvocation(std::span<const String>(values), actions);
}

} // namespace

TEST(CliActionTest, ValidateRejectsMissingAndDuplicateFields)
{
    EXPECT_TRUE(vn::appfw::cliActionTableProblem({}).empty());

    CliProductAction missing_summary;
    missing_summary.name = u8"only";
    missing_summary.run  = [](const CliActionContext&, const CommandArguments&) { return CliActionResult{}; };
    EXPECT_NE(text(vn::appfw::cliActionTableProblem(std::span<const CliProductAction>(&missing_summary, 1)))
                .find("needs a summary"),
              std::string::npos);

    CliProductAction missing_run = changeAction();
    missing_run.run              = {};
    EXPECT_NE(text(vn::appfw::cliActionTableProblem(std::span<const CliProductAction>(&missing_run, 1)))
                .find("needs a run function"),
              std::string::npos);

    CliProductAction builtin = changeAction();
    builtin.name             = u8"help";
    EXPECT_NE(text(vn::appfw::cliActionTableProblem(std::span<const CliProductAction>(&builtin, 1)))
                .find("uses the built-in action name"),
              std::string::npos);

    const CliProductAction first  = changeAction();
    CliProductAction       second = changeAction();
    second.name                   = u8"Change";
    const CliProductAction duplicates[]{ first, second };
    EXPECT_NE(text(vn::appfw::cliActionTableProblem(duplicates)).find("declared twice"), std::string::npos);

    CliProductAction bad_parameter = changeAction();
    bad_parameter.parameters[0].parameters[0].name = u8"-bad";
    EXPECT_NE(text(vn::appfw::cliActionTableProblem(std::span<const CliProductAction>(&bad_parameter, 1)))
                .find("not a single token"),
              std::string::npos);

    CliProductAction reserved_parameter = changeAction();
    reserved_parameter.parameters[0].parameters[2].name = u8"quiet";
    EXPECT_NE(text(vn::appfw::cliActionTableProblem(std::span<const CliProductAction>(&reserved_parameter, 1)))
                .find("uses a reserved process option name"),
              std::string::npos);

    CliProductAction bad_output = changeAction();
    bad_output.outputs          = { CommandOutput{ String(u8"bad"),
                                                    CommandShape::leaf(CommandParameterKind::Choice) } };
    EXPECT_NE(text(vn::appfw::cliActionTableProblem(std::span<const CliProductAction>(&bad_output, 1)))
                .find("cannot be a choice"),
              std::string::npos);
}

TEST(CliActionTest, ParsesDeclaredArgumentsIntoCanonicalValues)
{
    std::vector<CliProductAction> storage;
    const CliProductAction        action = changeAction();
    const CliParseResult          parsed =
      parseWith(actionsOf(action, storage), { "change", "in.step", "out.stl", "--format", "obj", "--simplify", "0.5",
                                             "--normals", "flat" });
    ASSERT_TRUE(parsed.ok) << text(parsed.error);
    EXPECT_EQ(parsed.invocation.action, CliAction::ProductAction);
    EXPECT_EQ(*parsed.invocation.product_arguments.value<String>(u8"input"), String(u8"in.step"));
    EXPECT_EQ(*parsed.invocation.product_arguments.value<String>(u8"output"), String(u8"out.stl"));
    EXPECT_EQ(*parsed.invocation.product_arguments.value<String>(u8"format"), String(u8"obj"));
    EXPECT_EQ(*parsed.invocation.product_arguments.value<String>(u8"encoding"), String(u8"binary"))
        << "the declared default is filled";
    EXPECT_DOUBLE_EQ(*parsed.invocation.product_arguments.value<double>(u8"simplify"), 0.5);
    EXPECT_EQ(*parsed.invocation.product_arguments.value<String>(u8"normals"), String(u8"flat"));
    EXPECT_NE(text(parsed.invocation.product_arguments.toString()).find("--input in.step"), std::string::npos)
        << "the canonical record is generated from the declaration, not the raw argv spelling";

    const CliParseResult bad_choice =
      parseWith(actionsOf(action, storage), { "change", "in.step", "out.stl", "--format", "step" });
    EXPECT_FALSE(bad_choice.ok);
    EXPECT_NE(text(bad_choice.error).find("--format expects"), std::string::npos);

    const CliParseResult bad_ratio =
      parseWith(actionsOf(action, storage), { "change", "in.step", "out.stl", "--simplify", "0" });
    EXPECT_FALSE(bad_ratio.ok);
    EXPECT_NE(text(bad_ratio.error).find("--simplify expects"), std::string::npos);

    const CliParseResult duplicate =
      parseWith(actionsOf(action, storage), { "change", "in.step", "out.stl", "--format", "obj", "--format", "stl" });
    EXPECT_FALSE(duplicate.ok);
    EXPECT_NE(text(duplicate.error).find("duplicate parameter --format"), std::string::npos);

    const CliParseResult unknown = parseWith(actionsOf(action, storage), { "change", "in.step", "out.stl", "--nope" });
    EXPECT_FALSE(unknown.ok);
    EXPECT_NE(text(unknown.error).find("unknown parameter --nope"), std::string::npos);
}

TEST(CliActionTest, ParsesShortOptionsAndTerminator)
{
    std::vector<CliProductAction> storage;
    CliProductAction              action = changeAction();
    action.parameters[0].parameters[2].short_name = u8'f';
    const CliParseResult parsed =
      parseWith(actionsOf(action, storage), { "change", "in.step", "out.stl", "-f", "stl" });
    ASSERT_TRUE(parsed.ok) << text(parsed.error);
    EXPECT_EQ(*parsed.invocation.product_arguments.value<String>(u8"format"), String(u8"stl"));

    const CliParseResult terminated =
      parseWith(actionsOf(action, storage), { "change", "--", "--input.step", "out.stl" });
    ASSERT_TRUE(terminated.ok) << text(terminated.error);
    EXPECT_EQ(*terminated.invocation.product_arguments.value<String>(u8"input"), String(u8"--input.step"));
    EXPECT_EQ(*terminated.invocation.product_arguments.value<String>(u8"output"), String(u8"out.stl"));
}

TEST(CliActionTest, ActionHelpIsAnOptionAnywhereBeforeTheTerminator)
{
    std::vector<CliProductAction> storage;
    const CliProductAction        action = changeAction();

    const CliParseResult trailing =
      parseWith(actionsOf(action, storage), { "change", "in.step", "out.stl", "--help" });
    ASSERT_TRUE(trailing.ok) << text(trailing.error);
    EXPECT_EQ(trailing.invocation.action, CliAction::ProductAction);
    EXPECT_TRUE(trailing.invocation.action_help);
    EXPECT_TRUE(trailing.invocation.product_arguments.empty());

    const CliParseResult only = parseWith(actionsOf(action, storage), { "change", "--help" });
    ASSERT_TRUE(only.ok) << text(only.error);
    EXPECT_TRUE(only.invocation.action_help);

    const CliParseResult value_dash_h =
      parseWith(actionsOf(action, storage), { "change", "in.step", "out.stl", "--format", "-h" });
    EXPECT_FALSE(value_dash_h.ok) << "-h consumed as an option value is data, not help";
    EXPECT_FALSE(value_dash_h.invocation.action_help);

    const CliParseResult terminated = parseWith(actionsOf(action, storage), { "change", "--", "--help", "out.stl" });
    ASSERT_TRUE(terminated.ok) << text(terminated.error);
    EXPECT_FALSE(terminated.invocation.action_help);
    EXPECT_EQ(*terminated.invocation.product_arguments.value<String>(u8"input"), String(u8"--help"));

    const CliParseResult short_help = parseWith(actionsOf(action, storage), { "change", "-h" });
    ASSERT_TRUE(short_help.ok) << text(short_help.error);
    EXPECT_TRUE(short_help.invocation.action_help);

    const std::vector<CliProductAction> table{ action };
    const std::string help = text(vn::appfw::cliHelpText(String(u8"prog"), String(u8"change"), table));
    EXPECT_NE(help.find("Usage: prog change <input:"), std::string::npos);
    EXPECT_NE(help.find("arguments:"), std::string::npos);
    EXPECT_NE(help.find("options:"), std::string::npos);
    EXPECT_NE(help.find("outputs:"), std::string::npos);
    EXPECT_NE(help.find("standalone product action"), std::string::npos);
    EXPECT_NE(help.find("--result-format <name>"), std::string::npos)
        << "the action help names the machine document option";
}

TEST(CliActionTest, InvalidActionArgumentsCarryGeneratedUsage)
{
    std::vector<CliProductAction> storage;
    const CliProductAction        action = changeAction();

    const CliParseResult missing = parseWith(actionsOf(action, storage), { "change", "in.step" });
    EXPECT_FALSE(missing.ok);
    EXPECT_FALSE(missing.error.empty());
    EXPECT_NE(text(missing.usage).find("usage: change"), std::string::npos);
    EXPECT_NE(text(missing.usage).find("<input:file>"), std::string::npos);

    const CliParseResult no_arguments_action = parseWith(actionsOf(action, storage), { "change", "in.step", "out.stl",
                                                                                         "--", "extra" });
    EXPECT_FALSE(no_arguments_action.ok);
}

TEST(CliActionTest, DeclaredActionHelpNamesItsArgumentsAndOutputs)
{
    const CliProductAction action = changeAction();
    const std::vector<CliProductAction> table{ action };
    const std::string list = text(vn::appfw::cliHelpText(String(u8"prog"), {}, table));
    EXPECT_NE(list.find("change <input:"), std::string::npos);
    EXPECT_NE(list.find("Change a file"), std::string::npos);

    const std::string block = text(vn::appfw::cliHelpText(String(u8"prog"), String(u8"change"), table));
    EXPECT_NE(block.find("--simplify <number in (0, 1]>"), std::string::npos);
    EXPECT_NE(block.find("--normals <one of none, smooth, flat>"), std::string::npos);
    EXPECT_NE(block.find("format: text"), std::string::npos);
}

TEST(CliActionTest, ActionListShowsEveryParameterSet)
{
    CliProductAction action = changeAction();
    CommandParameterSet alternate;
    alternate.name        = u8"brief";
    alternate.description = u8"Brief spelling";
    alternate.parameters  = action.parameters[0].parameters;
    action.parameters.push_back(alternate);

    const std::vector<CliProductAction> table{ action };
    const std::string list = text(vn::appfw::cliHelpText(String(u8"prog"), {}, table));
    EXPECT_NE(list.find("change <input:"), std::string::npos);
    EXPECT_NE(list.find("change brief <input:"), std::string::npos)
        << "the action list must show every declared spelling, not only the first usage line";
}

TEST(CliActionTest, EmptyParameterActionTakesNoArgumentsButStillHelps)
{
    CliProductAction action;
    action.name    = u8"noop";
    action.summary = u8"No arguments";
    action.run     = [](const CliActionContext&, const CommandArguments&) { return CliActionResult{}; };
    const std::vector<CliProductAction> table{ action };

    const CliParseResult empty = parseWith(table, { "noop" });
    ASSERT_TRUE(empty.ok) << text(empty.error);

    const CliParseResult terminator = parseWith(table, { "noop", "--" });
    ASSERT_TRUE(terminator.ok) << text(terminator.error);

    const CliParseResult extra = parseWith(table, { "noop", "extra" });
    EXPECT_FALSE(extra.ok);
    EXPECT_NE(text(extra.error).find("noop takes no arguments"), std::string::npos);

    const CliParseResult help = parseWith(table, { "noop", "--help" });
    ASSERT_TRUE(help.ok) << text(help.error);
    EXPECT_TRUE(help.invocation.action_help);

    // `--help` after an unknown option's consumed value is data, matching the declared-parameter grammar rather than
    // a separate empty-set token scan.
    const CliParseResult hidden_help = parseWith(table, { "noop", "--bogus", "--help" });
    EXPECT_FALSE(hidden_help.ok);
    EXPECT_FALSE(hidden_help.invocation.action_help);
    EXPECT_NE(text(hidden_help.error).find("noop takes no arguments"), std::string::npos);
}
