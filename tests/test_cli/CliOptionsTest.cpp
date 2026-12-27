#include <gtest/gtest.h>

#include <array>
#include <initializer_list>
#include <span>
#include <string>
#include <vector>

#include <QJsonDocument>
#include <QJsonObject>

#include <vine/String.hpp>

#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/AppInfo.hpp>
#include <vine/appfw/cli/CliOptions.hpp>

namespace
{

using vn::String;
using vn::appfw::AppConfig;
using vn::appfw::AppInfo;
using vn::appfw::CliAction;
using vn::appfw::CliInvocation;
using vn::appfw::CliParseResult;
using vn::appfw::CliActionContext;
using vn::appfw::CliActionResult;
using vn::appfw::CliProductAction;
using vn::appfw::CommandArguments;
using vn::appfw::CommandOutput;
using vn::appfw::CommandParameter;
using vn::appfw::CommandParameterKind;
using vn::appfw::CommandParameterSet;
using vn::appfw::CommandShape;
using vn::appfw::CommandValue;
using vn::appfw::ConfigPersistence;

/**
 * @brief Parses a token list written as UTF-8 literals.
 */
CliParseResult parse(std::initializer_list<const char*> tokens)
{
    std::vector<String> values;
    values.reserve(tokens.size());
    for (const char* token : tokens) {
        values.push_back(String::fromUtf8(token));
    }
    return vn::appfw::parseCliInvocation(std::span<const String>(values));
}

/**
 * @brief Returns a diagnostic an EXPECT can stream.
 */
std::string text(const String& value)
{
    return value.as_std_str();
}

/**
 * @brief One explicit product action a front end hands to the parser.
 */
CliProductAction convertAction()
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

    CommandParameterSet set;
    set.is_default = true;
    set.parameters = { input, output, format };

    CliProductAction action;
    action.name        = u8"convert";
    action.summary     = u8"Convert a file";
    action.description = u8"Convert an input file to an output format";
    action.parameters  = { set };
    action.outputs     = { CommandOutput{ String(u8"format"), CommandShape::leaf(CommandParameterKind::String) } };
    action.run         = [](const CliActionContext&, const CommandArguments&) { return CliActionResult{}; };
    return action;
}

/**
 * @brief Returns the product-action table a fake product front end declares.
 */
std::array<CliProductAction, 1> productActions()
{
    return { convertAction() };
}

/**
 * @brief Parses tokens against one product action declaration.
 */
CliParseResult parseWithAction(const CliProductAction& action, std::initializer_list<const char*> tokens)
{
    std::vector<String> values;
    values.reserve(tokens.size());
    for (const char* token : tokens) {
        values.push_back(String::fromUtf8(token));
    }
    const std::array<CliProductAction, 1> actions{ action };
    return vn::appfw::parseCliInvocation(std::span<const String>(values), std::span<const CliProductAction>(actions));
}

/**
 * @brief Parses tokens with the fake product action table supplied.
 */
CliParseResult parseWithProduct(std::initializer_list<const char*> tokens)
{
    const std::array<CliProductAction, 1> actions = productActions();
    return parseWithAction(actions.front(), tokens);
}

} // namespace

TEST(CliOptionsTest, NoArgumentsStartsTheRepl)
{
    const CliParseResult result = parse({});
    ASSERT_TRUE(result.ok) << text(result.error);
    EXPECT_EQ(result.invocation.action, CliAction::Repl);
}

TEST(CliOptionsTest, TheActionIsTheFirstPositionalToken)
{
    // The process-action vocabulary, one name each: the first token in the action slot picks a process door.
    EXPECT_EQ(parse({ "list-commands" }).invocation.action, CliAction::ListCommands);
    EXPECT_EQ(parse({ "list-plugins" }).invocation.action, CliAction::ListPlugins);
    EXPECT_EQ(parse({ "repl" }).invocation.action, CliAction::Repl);
    EXPECT_EQ(parse({ "version" }).invocation.action, CliAction::Version);
    EXPECT_EQ(parse({ "help" }).invocation.action, CliAction::Help);
    EXPECT_EQ(parse({ "help", "list-plugins" }).invocation.action, CliAction::Help);
}

TEST(CliOptionsTest, AProductActionIsExplicitAndCarriesItsOwnTokens)
{
    const CliParseResult result = parseWithProduct({ "convert", "in.step", "out.stl", "--format", "obj" });
    ASSERT_TRUE(result.ok) << text(result.error);
    EXPECT_EQ(result.invocation.action, CliAction::ProductAction);
    EXPECT_EQ(result.invocation.product_action, String(u8"convert"));
    ASSERT_TRUE(result.invocation.product_arguments.value<String>(u8"input").has_value());
    ASSERT_TRUE(result.invocation.product_arguments.value<String>(u8"output").has_value());
    EXPECT_EQ(*result.invocation.product_arguments.value<String>(u8"input"), String(u8"in.step"));
    EXPECT_EQ(*result.invocation.product_arguments.value<String>(u8"output"), String(u8"out.stl"));
    EXPECT_EQ(*result.invocation.product_arguments.value<String>(u8"format"), String(u8"obj"));
    EXPECT_NE(text(result.invocation.product_arguments.toString()).find("--input in.step"), std::string::npos)
        << "the canonical record is generated from the declaration, not the raw argv spelling";
}

TEST(CliOptionsTest, ACommandNameIsNotAnAction)
{
    // A session command is a CommandManager entry for the open document/view; it is not a top-level action and its
    // one-shot entry `exec` was removed in favour of the `repl` action.
    const CliParseResult command = parse({ "list_plugins" });
    EXPECT_FALSE(command.ok);
    EXPECT_NE(text(command.error).find("unknown action 'list_plugins'"), std::string::npos);
    EXPECT_NE(text(command.error).find("session commands run in the 'repl' action"), std::string::npos);

    const CliParseResult removed = parse({ "exec", "list_plugins" });
    EXPECT_FALSE(removed.ok);
    EXPECT_NE(text(removed.error).find("unknown action 'exec'"), std::string::npos);

    // A product action exists only when the front end declares it in its explicit action table.
    const CliParseResult undeclared = parse({ "convert", "in.step", "out.stl" });
    EXPECT_FALSE(undeclared.ok);
    EXPECT_NE(text(undeclared.error).find("unknown action 'convert'"), std::string::npos);
}

TEST(CliOptionsTest, AProductActionTakesNoHostProcessOption)
{
    const CliParseResult after = parseWithProduct({ "convert", "in.step", "out.stl", "--no-config" });
    EXPECT_FALSE(after.ok);
    EXPECT_NE(text(after.error).find("convert takes no process option for the host"), std::string::npos);
    EXPECT_NE(text(after.error).find("'--no-config'"), std::string::npos);

    const CliParseResult before = parseWithProduct({ "--no-config", "convert", "in.step", "out.stl" });
    EXPECT_FALSE(before.ok);
    EXPECT_NE(text(before.error).find("'--no-config' is a process option; it comes after the action"),
              std::string::npos);
}

TEST(CliOptionsTest, AProductActionAcceptsProcessLogOptions)
{
    // Logging describes the process itself, so it applies to a pre-host product action when it follows the action.
    const CliParseResult quiet = parseWithProduct({ "convert", "in.step", "out.stl", "--quiet" });
    ASSERT_TRUE(quiet.ok) << text(quiet.error);
    EXPECT_TRUE(quiet.invocation.quiet);

    const CliParseResult verbose = parseWithProduct({ "convert", "in.step", "--verbose", "out.stl" });
    ASSERT_TRUE(verbose.ok) << text(verbose.error);
    EXPECT_TRUE(verbose.invocation.verbose);

    const CliParseResult debug = parseWithProduct({ "convert", "in.step", "out.stl", "--debug" });
    ASSERT_TRUE(debug.ok) << text(debug.error);
    EXPECT_TRUE(debug.invocation.debug);

    const CliParseResult late = parseWithProduct({ "convert", "in.step", "out.stl", "--verbose" });
    ASSERT_TRUE(late.ok) << text(late.error);
    EXPECT_TRUE(late.invocation.verbose);
    EXPECT_EQ(*late.invocation.product_arguments.value<String>(u8"output"), String(u8"out.stl"));

    // Interleaving a process option with declared options keeps action option values intact.
    const CliParseResult interleaved =
      parseWithProduct({ "convert", "in.step", "--quiet", "--format", "obj", "out.stl" });
    ASSERT_TRUE(interleaved.ok) << text(interleaved.error);
    EXPECT_TRUE(interleaved.invocation.quiet);
    EXPECT_EQ(*interleaved.invocation.product_arguments.value<String>(u8"format"), String(u8"obj"));
    EXPECT_EQ(*interleaved.invocation.product_arguments.value<String>(u8"output"), String(u8"out.stl"));
}

TEST(CliOptionsTest, ResultFormatSelectsAStandaloneActionDocument)
{
    const CliParseResult spaced =
      parseWithProduct({ "convert", "--result-format", "json", "in.step", "out.stl" });
    ASSERT_TRUE(spaced.ok) << text(spaced.error);
    EXPECT_EQ(spaced.invocation.action, CliAction::ProductAction);
    EXPECT_EQ(spaced.invocation.result_format, String(u8"json"));

    const CliParseResult attached =
      parseWithProduct({ "convert", "in.step", "out.stl", "--result-format=json" });
    ASSERT_TRUE(attached.ok) << text(attached.error);
    EXPECT_EQ(attached.invocation.result_format, String(u8"json"));

    const CliParseResult unknown =
      parseWithProduct({ "convert", "in.step", "out.stl", "--result-format", "yaml" });
    EXPECT_FALSE(unknown.ok);
    EXPECT_NE(text(unknown.error).find("no result format is named 'yaml'"), std::string::npos);
    EXPECT_NE(text(unknown.error).find("installed: json"), std::string::npos);

    const CliParseResult duplicate = parseWithProduct(
      { "convert", "in.step", "out.stl", "--result-format", "json", "--result-format=json" });
    EXPECT_FALSE(duplicate.ok);
    EXPECT_NE(text(duplicate.error).find("'--result-format' was given twice"), std::string::npos);

    const CliParseResult host_action = parse({ "list-plugins", "--result-format", "json" });
    EXPECT_FALSE(host_action.ok);
    EXPECT_NE(text(host_action.error).find("'--result-format' applies only to a standalone product action"),
              std::string::npos);
    EXPECT_EQ(host_action.invocation.result_format, String(u8"json"))
        << "a refusal after the option keeps the parsed selection in the partial invocation";

    const CliParseResult preboot = parse({ "version", "--result-format", "json" });
    EXPECT_FALSE(preboot.ok);
    EXPECT_NE(text(preboot.error).find("version takes no process option"), std::string::npos);
    EXPECT_EQ(preboot.invocation.result_format, String(u8"json"));

    const CliParseResult unknown_option = parseWithProduct(
      { "convert", "in.step", "out.stl", "--result-format", "json", "--not-an-option" });
    EXPECT_FALSE(unknown_option.ok);
    EXPECT_NE(text(unknown_option.error).find("--not-an-option"), std::string::npos);
    EXPECT_EQ(unknown_option.invocation.result_format, String(u8"json"))
        << "a refusal after the option keeps the selection in the partial invocation";

    const CliParseResult late = parseWithProduct(
      { "convert", "in.step", "out.stl", "--format", "obj", "--result-format", "json" });
    ASSERT_TRUE(late.ok) << text(late.error);
    EXPECT_EQ(late.invocation.result_format, String(u8"json"));
    EXPECT_EQ(*late.invocation.product_arguments.value<String>(u8"format"), String(u8"obj"));

    const CliParseResult duplicate_across_action = parseWithProduct(
      { "convert", "in.step", "--result-format", "json", "out.stl", "--result-format=json" });
    EXPECT_FALSE(duplicate_across_action.ok);
    EXPECT_NE(text(duplicate_across_action.error).find("'--result-format' was given twice"), std::string::npos);

    // Product-action help answers before the action runs, so it cannot act on a process option either.
    const CliParseResult help_with_format =
      parseWithProduct({ "convert", "--help", "--result-format", "json" });
    EXPECT_FALSE(help_with_format.ok);
    EXPECT_NE(text(help_with_format.error).find("convert --help takes no process option"), std::string::npos);
}

TEST(CliOptionsTest, AProcessSeparatorReachesAProductAction)
{
    const CliParseResult result = parseWithProduct({ "convert", "--", "-input.step", "out.stl" });
    ASSERT_TRUE(result.ok) << text(result.error);
    EXPECT_EQ(result.invocation.action, CliAction::ProductAction);
    EXPECT_EQ(*result.invocation.product_arguments.value<String>(u8"input"), String(u8"-input.step"));
    EXPECT_EQ(*result.invocation.product_arguments.value<String>(u8"output"), String(u8"out.stl"));
}

TEST(CliOptionsTest, TopLevelHelpIsAcceptedWithoutAnAction)
{
    const CliParseResult help = parse({ "--help" });
    ASSERT_TRUE(help.ok) << text(help.error);
    EXPECT_EQ(help.invocation.action, CliAction::Help);
    EXPECT_TRUE(help.invocation.help_action.empty()) << "the top-level help asks for the whole grammar";

    const CliParseResult product_help = parseWithProduct({ "--help" });
    ASSERT_TRUE(product_help.ok) << text(product_help.error);
    EXPECT_EQ(product_help.invocation.action, CliAction::Help);

    const CliParseResult with_trailing = parse({ "--help", "list-plugins" });
    EXPECT_FALSE(with_trailing.ok) << "top-level --help is accepted only when no action token follows";
    EXPECT_NE(text(with_trailing.error).find("unknown option '--help'"), std::string::npos);
}

TEST(CliOptionsTest, ProcessOptionsComeAfterTheAction)
{
    const CliParseResult trailing = parse({ "list-plugins", "--quiet" });
    ASSERT_TRUE(trailing.ok) << text(trailing.error);
    EXPECT_TRUE(trailing.invocation.quiet);

    const CliParseResult flag_before = parse({ "--quiet", "list-plugins" });
    EXPECT_FALSE(flag_before.ok);
    EXPECT_NE(text(flag_before.error).find("'--quiet' is a process option; it comes after the action"),
              std::string::npos);
    EXPECT_FALSE(flag_before.invocation.quiet);

    const CliParseResult value_before = parse({ "--config", "/tmp/vine.json", "repl" });
    EXPECT_FALSE(value_before.ok);
    EXPECT_NE(text(value_before.error).find("'--config' is a process option; it comes after the action"),
              std::string::npos);
    EXPECT_TRUE(value_before.invocation.config_file.empty());

    const CliParseResult product_before =
      parseWithProduct({ "--result-format=json", "convert", "in.step", "out.stl" });
    EXPECT_FALSE(product_before.ok);
    EXPECT_NE(text(product_before.error).find("'--result-format' is a process option; it comes after the action"),
              std::string::npos);
    EXPECT_TRUE(product_before.invocation.result_format.empty());

    const CliParseResult unknown_before = parse({ "--format", "json", "list-plugins" });
    EXPECT_FALSE(unknown_before.ok);
    EXPECT_NE(text(unknown_before.error).find("unknown option '--format'"), std::string::npos);
    EXPECT_NE(text(unknown_before.error).find("options come after the action"), std::string::npos);

    const CliParseResult option_without_action = parse({ "--quiet" });
    EXPECT_FALSE(option_without_action.ok);
    EXPECT_NE(text(option_without_action.error).find("it comes after the action"), std::string::npos);

    const CliParseResult leading_separator = parseWithProduct({ "--", "convert", "in.step", "out.stl" });
    EXPECT_FALSE(leading_separator.ok);
    EXPECT_NE(text(leading_separator.error).find("unknown option '--'"), std::string::npos);
}

TEST(CliOptionsTest, RemovedOptionSpellingsNameTheGrammarThatReplacesThem)
{
    // The option spellings this grammar replaced are refused by name, never rewritten. `--help` alone is the
    // top-level grammar answer; `-h` still names the help action when no action is present.
    const char* const removed[] = { "--list-plugins", "--list-commands", "--version", "-v", "-h" };
    for (const char* spelling : removed) {
        const CliParseResult refused = parse({ spelling });
        EXPECT_FALSE(refused.ok) << spelling;
        EXPECT_NE(text(refused.error).find("unknown option"), std::string::npos) << spelling;
    }
    EXPECT_NE(text(parse({ "--list-plugins" }).error).find("the action is 'list-plugins'"), std::string::npos);
    EXPECT_NE(text(parse({ "-h" }).error).find("the action is 'help'"), std::string::npos);
}

TEST(CliOptionsTest, NoPluginsConflictsWithPluginSelection)
{
    EXPECT_FALSE(parse({ "list-plugins", "--no-plugins", "--plugins", "app_shell" }).ok);
    EXPECT_FALSE(parse({ "list-plugins", "--no-plugins", "--plugin-dir", "/tmp/plugins" }).ok);
    EXPECT_TRUE(parse({ "list-plugins", "--no-plugins" }).ok);
}

TEST(CliOptionsTest, NoConfigConflictsWithWritingOrAPath)
{
    EXPECT_FALSE(parse({ "repl", "--no-config", "--save-config" }).ok);
    EXPECT_FALSE(parse({ "repl", "--no-config", "--config", "/tmp/vine.json" }).ok);
    EXPECT_TRUE(parse({ "repl", "--no-config" }).ok);
}

TEST(CliOptionsTest, SaveConfigConflictsWithListQueries)
{
    EXPECT_FALSE(parse({ "list-plugins", "--save-config" }).ok);
    EXPECT_FALSE(parse({ "list-commands", "--save-config" }).ok);
    EXPECT_TRUE(parse({ "repl", "--save-config" }).ok);
}

TEST(CliOptionsTest, LogLevelsAreExclusive)
{
    EXPECT_FALSE(parse({ "repl", "--quiet", "--verbose" }).ok);
    EXPECT_FALSE(parse({ "repl", "--quiet", "--debug" }).ok);
    EXPECT_FALSE(parse({ "repl", "--verbose", "--debug" }).ok);
    EXPECT_TRUE(parse({ "repl", "--debug" }).ok);

    const CliParseResult product_before =
      parseWithProduct({ "--quiet", "--verbose", "convert", "in.step", "out.stl" });
    EXPECT_FALSE(product_before.ok);
    EXPECT_NE(text(product_before.error).find("comes after the action"), std::string::npos);

    // The same combination rules gate a standalone product action after its name.
    const CliParseResult product_after =
      parseWithProduct({ "convert", "in.step", "out.stl", "--quiet", "--debug" });
    EXPECT_FALSE(product_after.ok);
    EXPECT_NE(text(product_after.error).find("cannot be combined"), std::string::npos);
}

TEST(CliOptionsTest, PluginsListIsSplitAndTrimmed)
{
    const CliParseResult result = parse({ "list-plugins", "--plugins", " app_shell, demo_plugin " });
    ASSERT_TRUE(result.ok) << text(result.error);
    ASSERT_EQ(result.invocation.allow_plugins.size(), 2u);
    EXPECT_EQ(result.invocation.allow_plugins[0], String(u8"app_shell"));
    EXPECT_EQ(result.invocation.allow_plugins[1], String(u8"demo_plugin"));
}

TEST(CliOptionsTest, EmptyPluginNameIsAUsageError)
{
    EXPECT_FALSE(parse({ "list-plugins", "--plugins", "app_shell,,demo_plugin" }).ok);
}

TEST(CliOptionsTest, AnOptionAtTheWrongLevelIsRefusedByItsLevel)
{
    // Process options are common and accepted after the action; action options stay after the action, and a process
    // option before the action is refused as misplaced.
    const CliParseResult late_common = parse({ "list-plugins", "--no-config" });
    ASSERT_TRUE(late_common.ok) << text(late_common.error);
    EXPECT_TRUE(late_common.invocation.no_config);
    EXPECT_EQ(late_common.invocation.action, CliAction::ListPlugins);

    const CliParseResult early_action = parse({ "--format", "json", "list-plugins" });
    EXPECT_FALSE(early_action.ok);
    EXPECT_NE(text(early_action.error).find("unknown option '--format'"), std::string::npos);

    const CliParseResult query_action_option = parse({ "list-plugins", "--format", "json" });
    EXPECT_FALSE(query_action_option.ok);
    EXPECT_NE(text(query_action_option.error).find("'--format' is not an option of 'list-plugins'"), std::string::npos);

    const CliParseResult product_option_before = parse({ "--result-format", "json", "repl" });
    EXPECT_FALSE(product_option_before.ok);
    EXPECT_NE(text(product_option_before.error).find("'--result-format' is a process option; it comes after the action"),
              std::string::npos);
    EXPECT_TRUE(product_option_before.invocation.result_format.empty());

    const CliParseResult product_option_after = parse({ "repl", "--result-format", "json" });
    EXPECT_FALSE(product_option_after.ok);
    EXPECT_NE(text(product_option_after.error).find("'--result-format' applies only to a standalone product action"),
              std::string::npos);

    const CliParseResult unknown = parse({ "--not-an-option" });
    EXPECT_FALSE(unknown.ok);
    EXPECT_NE(text(unknown.error).find("--not-an-option"), std::string::npos);
}

TEST(CliOptionsTest, AnActionOptionValueIsNotANeededProcessOption)
{
    // `--quiet` is the value of the declared `--format` option, so it is validated as a choice, not consumed as a log
    // option; the action option's value binding wins over process-option scanning.
    const CliParseResult value = parseWithProduct({ "convert", "in.step", "out.stl", "--format", "--quiet" });
    EXPECT_FALSE(value.ok);
    EXPECT_NE(text(value.error).find("parameter --format expects one of obj, stl"), std::string::npos);
    EXPECT_FALSE(value.invocation.quiet);

    // After `--` everything is action data, including a token that spells a process option.
    const CliParseResult escaped = parse({ "list-plugins", "--", "--quiet" });
    EXPECT_FALSE(escaped.ok);
    EXPECT_FALSE(escaped.invocation.quiet);
    EXPECT_NE(text(escaped.error).find("list-plugins takes no arguments"), std::string::npos);

    // A declared short option protects its value the same way.
    CliProductAction short_format = convertAction();
    short_format.parameters[0].parameters[2].short_name = u8'f';
    const CliParseResult short_value =
      parseWithAction(short_format, { "convert", "in.step", "out.stl", "-f", "--quiet" });
    EXPECT_FALSE(short_value.ok);
    EXPECT_NE(text(short_value.error).find("parameter --format expects one of obj, stl"), std::string::npos);
    EXPECT_FALSE(short_value.invocation.quiet);

    // The terminator also stops process-option scanning for a product action.
    const CliParseResult product_escaped = parseWithProduct({ "convert", "in.step", "out.stl", "--", "--quiet" });
    EXPECT_FALSE(product_escaped.ok);
    EXPECT_FALSE(product_escaped.invocation.quiet);
    EXPECT_NE(text(product_escaped.error).find("--quiet"), std::string::npos);
}

TEST(CliOptionsTest, ProcessOptionsAfterTheActionKeepTheirRunScope)
{
    const CliParseResult quiet = parse({ "list-plugins", "--json", "--no-config", "--quiet" });
    ASSERT_TRUE(quiet.ok) << text(quiet.error);
    EXPECT_TRUE(quiet.invocation.json);
    EXPECT_TRUE(quiet.invocation.no_config);
    EXPECT_TRUE(quiet.invocation.quiet);

    const CliParseResult attach = parse({ "repl", "--config=/tmp/vine.json", "--on-quit=wait" });
    ASSERT_TRUE(attach.ok) << text(attach.error);
    EXPECT_EQ(attach.invocation.config_file, std::filesystem::path("/tmp/vine.json"));
    EXPECT_EQ(attach.invocation.quit_policy, vn::appfw::QuitPolicy::WaitForWork);
}

TEST(CliOptionsTest, ValueOptionsRequireAValue)
{
    EXPECT_FALSE(parse({ "list-plugins", "--plugins" }).ok);
    EXPECT_FALSE(parse({ "list-plugins", "--config" }).ok);
    EXPECT_FALSE(parse({ "list-plugins", "--plugin-dir=" }).ok);
    EXPECT_FALSE(parse({ "list-plugins", "--skip-plugin", "" }).ok);
}

TEST(CliOptionsTest, ApplyToMapsTheRunOverrides)
{
    const CliParseResult parsed = parse({ "repl", "--skip-plugin", "app_shell", "--plugin-dir", "/tmp/plugins",
                                          "--config", "/tmp/vine.json", "--plugins", "demo_plugin" });
    ASSERT_TRUE(parsed.ok) << text(parsed.error);

    AppConfig config;
    EXPECT_EQ(config.config_persistence, ConfigPersistence::ReadWrite);
    parsed.invocation.applyTo(config);

    EXPECT_EQ(config.config_persistence, ConfigPersistence::ReadOnly);
    EXPECT_EQ(config.built_in_plugin_dir, std::filesystem::path("/tmp/plugins"));
    EXPECT_EQ(config.config_file, std::filesystem::path("/tmp/vine.json"));
    ASSERT_EQ(config.plugins.allow.size(), 1u);
    EXPECT_EQ(config.plugins.allow.front(), String(u8"demo_plugin"));
    EXPECT_TRUE(config.plugins.load);
    ASSERT_EQ(parsed.invocation.skip_plugins.size(), 1u);
    EXPECT_EQ(parsed.invocation.skip_plugins.front(), String(u8"app_shell"));
}

TEST(CliOptionsTest, ApplyToSelectsNoPlugins)
{
    const CliParseResult parsed = parse({ "repl", "--no-plugins", "--no-config" });
    ASSERT_TRUE(parsed.ok) << text(parsed.error);

    AppConfig config;
    parsed.invocation.applyTo(config);
    EXPECT_EQ(config.config_persistence, ConfigPersistence::None);
    EXPECT_FALSE(config.plugins.load);
}

TEST(CliOptionsTest, ApplyToSelectsReadWriteOnRequest)
{
    const CliParseResult parsed = parse({ "repl", "--save-config" });
    ASSERT_TRUE(parsed.ok) << text(parsed.error);

    AppConfig config;
    parsed.invocation.applyTo(config);
    EXPECT_EQ(config.config_persistence, ConfigPersistence::ReadWrite);
}

TEST(CliOptionsTest, VersionTextCarriesProductFrameworkAndAbi)
{
    AppInfo info;
    info.name    = u8"Vine Test CLI";
    info.version = u8"2.3.4";

    const std::string version = text(vn::appfw::cliVersionText(info));
    EXPECT_NE(version.find("Vine Test CLI 2.3.4"), std::string::npos);
    EXPECT_NE(version.find("framework"), std::string::npos);
    EXPECT_NE(version.find("plugin ABI"), std::string::npos);
}

TEST(CliOptionsTest, VersionTextWithoutAProductNameStartsAtTheVersion)
{
    // The framework names no product: an unnamed host must not borrow one (G1 - the name has one owner, the host).
    AppInfo info;
    info.version = u8"2.3.4";

    const std::string version = text(vn::appfw::cliVersionText(info));
    EXPECT_EQ(version.rfind("2.3.4", 0), 0u) << version;
}

TEST(CliOptionsTest, VersionJsonIsOneObject)
{
    AppInfo info;
    info.name    = u8"Vine Test CLI";
    info.version = u8"2.3.4";

    const QJsonDocument document =
        QJsonDocument::fromJson(QByteArray::fromStdString(vn::appfw::cliVersionJson(info).as_std_str()));
    ASSERT_TRUE(document.isObject());
    const QJsonObject root = document.object();
    EXPECT_EQ(root.value("name").toString(), QStringLiteral("Vine Test CLI"));
    EXPECT_EQ(root.value("version").toString(), QStringLiteral("2.3.4"));
    EXPECT_FALSE(root.value("framework").toString().isEmpty());
    EXPECT_GT(root.value("plugin_abi").toInt(), 0);
}

TEST(CliOptionsTest, HelpTextIsGeneratedFromTheActionTable)
{
    const std::array<CliProductAction, 1> actions = productActions();
    const std::span<const CliProductAction> product_actions(actions);

    const std::string help = text(vn::appfw::cliHelpText(String(u8"vntest-cli")));
    EXPECT_NE(help.find("Usage: vntest-cli <action> [options] [arguments]"), std::string::npos);
    EXPECT_NE(help.find("Process options (after the action, until '--')"), std::string::npos);
    EXPECT_EQ(help.find("Process options (before or after the action"), std::string::npos);
    EXPECT_NE(help.find("Without an action, '--help' prints this grammar"), std::string::npos);
    EXPECT_EQ(help.find("exec <command>"), std::string::npos) << "the one-shot command action was removed";
    EXPECT_NE(help.find("Session commands are not top-level actions: run 'repl'"), std::string::npos);
    EXPECT_NE(help.find("list-commands"), std::string::npos);
    EXPECT_NE(help.find("list-plugins"), std::string::npos);
    EXPECT_NE(help.find("repl"), std::string::npos);
    EXPECT_NE(help.find("--quiet"), std::string::npos);
    EXPECT_NE(help.find("Log options (--quiet/--verbose/--debug) apply to every executing action"),
              std::string::npos)
        << "the option-scope rule is stated in the help, not only in a refusal";
    EXPECT_NE(help.find("143"), std::string::npos) << "a script reads every exit code here";

    const std::string product_help = text(vn::appfw::cliHelpText(String(u8"vntest-cli"), {}, product_actions));
    EXPECT_NE(product_help.find("convert <input:"), std::string::npos);
    EXPECT_NE(product_help.find("Convert a file"), std::string::npos);
    EXPECT_NE(product_help.find("standalone job"), std::string::npos);

    // One action's block comes from the same row the parser reads.
    const std::string repl = text(vn::appfw::cliHelpText(String(u8"vntest-cli"), String(u8"repl")));
    EXPECT_NE(repl.find("Usage: vntest-cli repl"), std::string::npos);

    const std::string version = text(vn::appfw::cliHelpText(String(u8"vntest-cli"), String(u8"version")));
    EXPECT_NE(version.find("takes no process option"), std::string::npos)
        << "the pre-boot rule is in the help, not only in a message";
    EXPECT_NE(version.find("--json"), std::string::npos)
        << "and the one option it does take is named beside the rule";

    const std::string product_block =
        text(vn::appfw::cliHelpText(String(u8"vntest-cli"), String(u8"convert"), product_actions));
    EXPECT_NE(product_block.find("Usage: vntest-cli convert <input:"), std::string::npos);
    EXPECT_NE(product_block.find("Convert an input file to an output format"), std::string::npos);
    EXPECT_NE(product_block.find("--format <one of obj, stl>"), std::string::npos);
    EXPECT_NE(product_block.find("standalone product action"), std::string::npos);
    EXPECT_NE(product_block.find("may appear after 'convert'"), std::string::npos);
    EXPECT_EQ(product_block.find("may appear before or after 'convert'"), std::string::npos);

    const std::string unknown = text(vn::appfw::cliHelpText(String(u8"vntest-cli"), String(u8"nope")));
    EXPECT_EQ(unknown, help) << "an unknown topic asks for the grammar";
}

TEST(CliOptionsTest, AQueryTakesJsonOnly)
{
    // A query prints exactly one document and `--json` asks for it; a command result format no longer exists.
    EXPECT_TRUE(parse({ "list-plugins", "--json" }).ok);
    EXPECT_TRUE(parse({ "list-commands", "--json" }).ok);
    EXPECT_TRUE(parse({ "version", "--json" }).ok);

    const CliParseResult format = parse({ "list-plugins", "--format", "json" });
    EXPECT_FALSE(format.ok) << "'json' is not a second spelling here";
    EXPECT_NE(text(format.error).find("'--format' is not an option of 'list-plugins'"), std::string::npos);

    EXPECT_FALSE(parse({ "repl", "--json" }).ok) << "the interactive shell is text, not a document";
    EXPECT_FALSE(parse({ "repl", "x" }).ok) << "the shell takes no argument";
    EXPECT_FALSE(parse({ "help", "--json" }).ok);

    const CliParseResult duplicate = parse({ "version", "--json", "--json" });
    EXPECT_FALSE(duplicate.ok);
    EXPECT_NE(text(duplicate.error).find("'--json' was given twice"), std::string::npos);
}

TEST(CliOptionsTest, AQueryTakesNoArguments)
{
    const CliParseResult extra = parse({ "list-plugins", "extra" });
    EXPECT_FALSE(extra.ok);
    EXPECT_NE(text(extra.error).find("list-plugins takes no arguments"), std::string::npos);

    // `--` ends the options, so what follows is a positional token, not an option the query accepts.
    const CliParseResult escaped = parse({ "list-plugins", "--", "--json" });
    EXPECT_FALSE(escaped.ok);
    EXPECT_NE(text(escaped.error).find("takes no arguments"), std::string::npos);
}

TEST(CliOptionsTest, APreBootActionTakesNoProcessOption)
{
    // A process option describes a run this action answers before, so it is refused rather than ignored; `version
    // --json` is legal, because an ACTION option only chooses which of that action's two documents to print.
    const CliParseResult before = parse({ "--no-config", "version" });
    EXPECT_FALSE(before.ok);
    EXPECT_NE(text(before.error).find("'--no-config' is a process option; it comes after the action"),
              std::string::npos);

    const CliParseResult after = parse({ "version", "--no-config" });
    EXPECT_FALSE(after.ok);
    EXPECT_NE(text(after.error).find("takes no process option"), std::string::npos);

    EXPECT_FALSE(parse({ "help", "--quiet" }).ok);

    const CliParseResult json = parse({ "version", "--json" });
    ASSERT_TRUE(json.ok) << text(json.error);
    EXPECT_TRUE(json.invocation.json);
}

TEST(CliOptionsTest, HelpTakesOneActionName)
{
    const CliParseResult help = parse({ "help", "list-plugins" });
    ASSERT_TRUE(help.ok) << text(help.error);
    EXPECT_EQ(help.invocation.help_action, String(u8"list-plugins"));

    const CliParseResult product = parseWithProduct({ "help", "convert" });
    ASSERT_TRUE(product.ok) << text(product.error);
    EXPECT_EQ(product.invocation.help_action, String(u8"convert"));

    const CliParseResult command = parse({ "help", "test_createbox" });
    EXPECT_FALSE(command.ok);
    EXPECT_NE(text(command.error).find("session command help is available in the 'repl' action"), std::string::npos);

    EXPECT_FALSE(parse({ "help", "list-plugins", "extra" }).ok);
}

TEST(CliOptionsTest, OnQuitAcceptsBothValueSpellingsAndHelpMatches)
{
    const CliParseResult spaced = parse({ "repl", "--on-quit", "wait" });
    ASSERT_TRUE(spaced.ok) << text(spaced.error);
    EXPECT_EQ(spaced.invocation.quit_policy, vn::appfw::QuitPolicy::WaitForWork);

    const CliParseResult attached = parse({ "repl", "--on-quit=wait" });
    ASSERT_TRUE(attached.ok) << text(attached.error);
    EXPECT_EQ(attached.invocation.quit_policy, vn::appfw::QuitPolicy::WaitForWork);

    const CliParseResult cancel = parse({ "repl", "--on-quit", "cancel" });
    ASSERT_TRUE(cancel.ok) << text(cancel.error);
    EXPECT_EQ(cancel.invocation.quit_policy, vn::appfw::QuitPolicy::CancelWork);

    const CliParseResult invalid = parse({ "repl", "--on-quit=later" });
    EXPECT_FALSE(invalid.ok);
    EXPECT_NE(text(invalid.error).find("--on-quit takes 'cancel' or 'wait'"), std::string::npos);

    const CliParseResult duplicate = parse({ "repl", "--on-quit=wait", "--on-quit=cancel" });
    EXPECT_FALSE(duplicate.ok);
    EXPECT_NE(text(duplicate.error).find("'--on-quit' was given twice"), std::string::npos);

    const std::string help = text(vn::appfw::cliHelpText(String(u8"vntest-cli")));
    EXPECT_NE(help.find("--on-quit <when>"), std::string::npos);
    EXPECT_NE(help.find("What a quit request does while work runs"), std::string::npos);
}

TEST(CliOptionsTest, ProcessOptionHelpComesFromTheOptionTable)
{
    const std::string help = text(vn::appfw::cliHelpText(String(u8"vntest-cli")));
    for (const char* option : { "--quiet", "--verbose", "--debug", "--result-format <name>", "--no-plugins",
                                "--plugins <names>", "--skip-plugin <name>", "--plugin-dir <dir>", "--config <file>",
                                "--no-config", "--save-config", "--non-interactive", "--on-quit <when>" }) {
        EXPECT_NE(help.find(option), std::string::npos) << option;
    }

    // A value option that is not repeatable refuses a second spelling instead of silently replacing the first.
    const CliParseResult duplicate = parse({ "repl", "--config", "a.json", "--config=b.json" });
    EXPECT_FALSE(duplicate.ok);
    EXPECT_NE(text(duplicate.error).find("'--config' was given twice"), std::string::npos);

    // --skip-plugin is documented repeatable.
    const CliParseResult repeated = parse({ "repl", "--skip-plugin", "a", "--skip-plugin", "b" });
    ASSERT_TRUE(repeated.ok) << text(repeated.error);
    EXPECT_EQ(repeated.invocation.skip_plugins.size(), 2u);

    // A pre-boot action rejects a process option by its pre-boot rule and an unknown option as its own defect.
    const CliParseResult preboot = parse({ "version", "--no-config" });
    EXPECT_FALSE(preboot.ok);
    EXPECT_NE(text(preboot.error).find("version takes no process option"), std::string::npos);
    const CliParseResult unknown = parse({ "version", "--bogus" });
    EXPECT_FALSE(unknown.ok);
    EXPECT_NE(text(unknown.error).find("'--bogus' is not an option of 'version'"), std::string::npos);
}
