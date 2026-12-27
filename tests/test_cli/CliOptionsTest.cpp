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
 * @brief Parses tokens with the fake product action table supplied.
 */
CliParseResult parseWithProduct(std::initializer_list<const char*> tokens)
{
    std::vector<String> values;
    values.reserve(tokens.size());
    for (const char* token : tokens) {
        values.push_back(String::fromUtf8(token));
    }
    const std::array<CliProductAction, 1> actions = productActions();
    return vn::appfw::parseCliInvocation(std::span<const String>(values), std::span<const CliProductAction>(actions));
}

} // namespace

TEST(CliOptionsTest, NoArgumentsStartsTheRepl)
{
    const CliParseResult result = parse({});
    ASSERT_TRUE(result.ok) << text(result.error);
    EXPECT_EQ(result.invocation.action, CliAction::Repl);
    EXPECT_TRUE(result.invocation.command.empty());
    EXPECT_TRUE(result.invocation.arguments.empty());
}

TEST(CliOptionsTest, TheActionIsTheFirstPositionalToken)
{
    // The process-action vocabulary, one name each: the first token in the action slot picks a process door.
    EXPECT_EQ(parse({ "exec", "list_plugins" }).invocation.action, CliAction::Exec);
    EXPECT_EQ(parse({ "list-commands" }).invocation.action, CliAction::ListCommands);
    EXPECT_EQ(parse({ "list-plugins" }).invocation.action, CliAction::ListPlugins);
    EXPECT_EQ(parse({ "repl" }).invocation.action, CliAction::Repl);
    EXPECT_EQ(parse({ "version" }).invocation.action, CliAction::Version);
    EXPECT_EQ(parse({ "help" }).invocation.action, CliAction::Help);
    EXPECT_EQ(parse({ "help", "exec" }).invocation.action, CliAction::Help);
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
    EXPECT_TRUE(result.invocation.format.empty());
}

TEST(CliOptionsTest, ACommandNameIsNotAnAction)
{
    // A session command is a CommandManager entry reached through `exec`; it is not a top-level action.
    const CliParseResult command = parse({ "list_plugins" });
    EXPECT_FALSE(command.ok);
    EXPECT_NE(text(command.error).find("unknown action 'list_plugins'"), std::string::npos);
    EXPECT_NE(text(command.error).find("'exec list_plugins'"), std::string::npos);

    // A product action exists only when the front end declares it in its explicit action table.
    const CliParseResult undeclared = parse({ "convert", "in.step", "out.stl" });
    EXPECT_FALSE(undeclared.ok);
    EXPECT_NE(text(undeclared.error).find("unknown action 'convert'"), std::string::npos);
}

TEST(CliOptionsTest, AProductActionTakesNoHostProcessOption)
{
    const CliParseResult outcome = parseWithProduct({ "--no-config", "convert", "in.step", "out.stl" });
    EXPECT_FALSE(outcome.ok);
    EXPECT_NE(text(outcome.error).find("convert takes no process option for the host"), std::string::npos);
    EXPECT_NE(text(outcome.error).find("'--no-config'"), std::string::npos);
}

TEST(CliOptionsTest, AProductActionAcceptsProcessLogOptions)
{
    // Logging describes the process itself, so it precedes and applies to a pre-host product action too.
    const CliParseResult quiet = parseWithProduct({ "--quiet", "convert", "in.step", "out.stl" });
    ASSERT_TRUE(quiet.ok) << text(quiet.error);
    EXPECT_TRUE(quiet.invocation.quiet);

    const CliParseResult verbose = parseWithProduct({ "--verbose", "convert", "in.step", "out.stl" });
    ASSERT_TRUE(verbose.ok) << text(verbose.error);
    EXPECT_TRUE(verbose.invocation.verbose);

    const CliParseResult debug = parseWithProduct({ "--debug", "convert", "in.step", "out.stl" });
    ASSERT_TRUE(debug.ok) << text(debug.error);
    EXPECT_TRUE(debug.invocation.debug);

    // A log option after the action belongs to the product action's own declaration and is refused there.
    const CliParseResult late = parseWithProduct({ "convert", "in.step", "out.stl", "--verbose" });
    EXPECT_FALSE(late.ok);
}

TEST(CliOptionsTest, ResultFormatSelectsAStandaloneActionDocument)
{
    const CliParseResult spaced = parseWithProduct({ "--result-format", "json", "convert", "in.step", "out.stl" });
    ASSERT_TRUE(spaced.ok) << text(spaced.error);
    EXPECT_EQ(spaced.invocation.action, CliAction::ProductAction);
    EXPECT_EQ(spaced.invocation.result_format, String(u8"json"));

    const CliParseResult attached = parseWithProduct({ "--result-format=json", "convert", "in.step", "out.stl" });
    ASSERT_TRUE(attached.ok) << text(attached.error);
    EXPECT_EQ(attached.invocation.result_format, String(u8"json"));

    const CliParseResult unknown = parseWithProduct({ "--result-format", "yaml", "convert", "in.step", "out.stl" });
    EXPECT_FALSE(unknown.ok);
    EXPECT_NE(text(unknown.error).find("no result format is named 'yaml'"), std::string::npos);
    EXPECT_NE(text(unknown.error).find("installed: json"), std::string::npos);

    const CliParseResult duplicate =
      parseWithProduct({ "--result-format", "json", "--result-format=json", "convert", "in.step", "out.stl" });
    EXPECT_FALSE(duplicate.ok);
    EXPECT_NE(text(duplicate.error).find("'--result-format' was given twice"), std::string::npos);

    const CliParseResult host_action = parse({ "--result-format", "json", "list-plugins" });
    EXPECT_FALSE(host_action.ok);
    EXPECT_NE(text(host_action.error).find("'--result-format' applies only to a standalone product action"),
              std::string::npos);
    EXPECT_EQ(host_action.invocation.result_format, String(u8"json"))
        << "a refusal after the option keeps the parsed selection in the partial invocation";

    const CliParseResult preboot = parse({ "--result-format", "json", "version" });
    EXPECT_FALSE(preboot.ok);
    EXPECT_NE(text(preboot.error).find("version takes no process option"), std::string::npos);
    EXPECT_EQ(preboot.invocation.result_format, String(u8"json"));

    const CliParseResult unknown_option = parse({ "--result-format", "json", "--not-an-option" });
    EXPECT_FALSE(unknown_option.ok);
    EXPECT_NE(text(unknown_option.error).find("--not-an-option"), std::string::npos);
    EXPECT_EQ(unknown_option.invocation.result_format, String(u8"json"))
        << "a process refusal keeps every option parsed before it";

    const CliParseResult late = parseWithProduct({ "convert", "in.step", "out.stl", "--result-format", "json" });
    EXPECT_FALSE(late.ok);

    // Product-action help answers before the action runs, so it cannot act on a process option either.
    const CliParseResult help_with_format = parseWithProduct({ "--result-format", "json", "convert", "--help" });
    EXPECT_FALSE(help_with_format.ok);
    EXPECT_NE(text(help_with_format.error).find("convert --help takes no process option"), std::string::npos);
}

TEST(CliOptionsTest, AProcessSeparatorReachesAProductAction)
{
    const CliParseResult result = parseWithProduct({ "--", "convert", "--", "-input.step", "out.stl" });
    ASSERT_TRUE(result.ok) << text(result.error);
    EXPECT_EQ(result.invocation.action, CliAction::ProductAction);
    EXPECT_EQ(*result.invocation.product_arguments.value<String>(u8"input"), String(u8"-input.step"));
    EXPECT_EQ(*result.invocation.product_arguments.value<String>(u8"output"), String(u8"out.stl"));
}

TEST(CliOptionsTest, RemovedOptionSpellingsNameTheGrammarThatReplacesThem)
{
    // The option spellings this grammar replaced are refused by name, never rewritten.
    const char* const removed[] = { "--list-plugins", "--list-commands", "--version", "--help", "-v", "-h" };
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
    EXPECT_FALSE(parse({ "--no-plugins", "--plugins", "app_shell" }).ok);
    EXPECT_FALSE(parse({ "--no-plugins", "--plugin-dir", "/tmp/plugins" }).ok);
    EXPECT_TRUE(parse({ "--no-plugins", "list-plugins" }).ok);
}

TEST(CliOptionsTest, NoConfigConflictsWithWritingOrAPath)
{
    EXPECT_FALSE(parse({ "--no-config", "--save-config", "exec", "list_commands" }).ok);
    EXPECT_FALSE(parse({ "--no-config", "--config", "/tmp/vine.json", "exec", "list_commands" }).ok);
    EXPECT_TRUE(parse({ "--no-config", "exec", "list_commands" }).ok);
}

TEST(CliOptionsTest, SaveConfigConflictsWithListQueries)
{
    EXPECT_FALSE(parse({ "--save-config", "list-plugins" }).ok);
    EXPECT_FALSE(parse({ "--save-config", "list-commands" }).ok);
    EXPECT_TRUE(parse({ "--save-config", "exec", "list_commands" }).ok);
}

TEST(CliOptionsTest, LogLevelsAreExclusive)
{
    EXPECT_FALSE(parse({ "--quiet", "--verbose", "exec", "list_commands" }).ok);
    EXPECT_FALSE(parse({ "--quiet", "--debug", "exec", "list_commands" }).ok);
    EXPECT_FALSE(parse({ "--verbose", "--debug", "exec", "list_commands" }).ok);
    EXPECT_TRUE(parse({ "--debug", "exec", "list_commands" }).ok);
}

TEST(CliOptionsTest, ExecCarriesTheCommandAndEveryTokenVerbatim)
{
    const CliParseResult result =
        parse({ "--plugins", "app_shell", "exec", "test_createbox", "size", "a b", "\"quoted\"", "--not-an-option" });
    ASSERT_TRUE(result.ok) << text(result.error);
    EXPECT_EQ(result.invocation.action, CliAction::Exec);
    EXPECT_EQ(result.invocation.command, String(u8"test_createbox"));
    ASSERT_EQ(result.invocation.arguments.size(), 4u);
    EXPECT_EQ(result.invocation.arguments[0], String(u8"size"));
    EXPECT_EQ(result.invocation.arguments[1], String(u8"a b"));
    EXPECT_EQ(result.invocation.arguments[2], String(u8"\"quoted\""));
    EXPECT_EQ(result.invocation.arguments[3], String(u8"--not-an-option"));
}

TEST(CliOptionsTest, ExecAcceptsACommandNameThatStartsWithADash)
{
    const CliParseResult result = parse({ "exec", "--", "--weird-command", "--json" });
    ASSERT_TRUE(result.ok) << text(result.error);
    EXPECT_EQ(result.invocation.action, CliAction::Exec);
    EXPECT_EQ(result.invocation.command, String(u8"--weird-command"));
    ASSERT_EQ(result.invocation.arguments.size(), 1u);
    EXPECT_EQ(result.invocation.arguments[0], String(u8"--json"));
    EXPECT_TRUE(result.invocation.format.empty()) << "a token after the command is the command's own";
}

TEST(CliOptionsTest, PluginsListIsSplitAndTrimmed)
{
    const CliParseResult result = parse({ "--plugins", " app_shell, demo_plugin ", "exec", "list_commands" });
    ASSERT_TRUE(result.ok) << text(result.error);
    ASSERT_EQ(result.invocation.allow_plugins.size(), 2u);
    EXPECT_EQ(result.invocation.allow_plugins[0], String(u8"app_shell"));
    EXPECT_EQ(result.invocation.allow_plugins[1], String(u8"demo_plugin"));
}

TEST(CliOptionsTest, EmptyPluginNameIsAUsageError)
{
    EXPECT_FALSE(parse({ "--plugins", "app_shell,,demo_plugin", "exec", "list_commands" }).ok);
}

TEST(CliOptionsTest, AnOptionAtTheWrongLevelIsRefusedByItsLevel)
{
    // A process option after the action belongs to that action's own table, and the other way round.
    const CliParseResult late = parse({ "list-plugins", "--no-config" });
    EXPECT_FALSE(late.ok);
    EXPECT_NE(text(late.error).find("is not an option of 'list-plugins'"), std::string::npos);

    const CliParseResult early = parse({ "--format", "json", "exec", "list_plugins" });
    EXPECT_FALSE(early.ok);
    EXPECT_NE(text(early.error).find("process options come before the action"), std::string::npos);

    const CliParseResult unknown = parse({ "--not-an-option" });
    EXPECT_FALSE(unknown.ok);
    EXPECT_NE(text(unknown.error).find("--not-an-option"), std::string::npos);
}

TEST(CliOptionsTest, ValueOptionsRequireAValue)
{
    EXPECT_FALSE(parse({ "--plugins" }).ok);
    EXPECT_FALSE(parse({ "--config" }).ok);
    EXPECT_FALSE(parse({ "--plugin-dir=" }).ok);
    EXPECT_FALSE(parse({ "--skip-plugin", "" }).ok);
}

TEST(CliOptionsTest, ApplyToMapsTheRunOverrides)
{
    const CliParseResult parsed = parse({ "--skip-plugin", "app_shell", "--plugin-dir", "/tmp/plugins", "--config",
                                          "/tmp/vine.json", "--plugins", "demo_plugin", "exec", "list_commands" });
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
    const CliParseResult parsed = parse({ "--no-plugins", "--no-config", "exec", "list_commands" });
    ASSERT_TRUE(parsed.ok) << text(parsed.error);

    AppConfig config;
    parsed.invocation.applyTo(config);
    EXPECT_EQ(config.config_persistence, ConfigPersistence::None);
    EXPECT_FALSE(config.plugins.load);
}

TEST(CliOptionsTest, ApplyToSelectsReadWriteOnRequest)
{
    const CliParseResult parsed = parse({ "--save-config", "exec", "list_commands" });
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
    EXPECT_NE(help.find("Usage: vntest-cli [process options] <action> [action options] [arguments]"),
              std::string::npos);
    EXPECT_NE(help.find("exec <command> [tokens...]"), std::string::npos);
    EXPECT_NE(help.find("A command is a session operation, usually based on the open document."), std::string::npos);
    EXPECT_EQ(help.find("implicit 'exec'"), std::string::npos) << "a command name is never an implicit action";
    EXPECT_NE(help.find("list-commands"), std::string::npos);
    EXPECT_NE(help.find("list-plugins"), std::string::npos);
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
    const std::string exec = text(vn::appfw::cliHelpText(String(u8"vntest-cli"), String(u8"exec")));
    EXPECT_NE(exec.find("Usage: vntest-cli exec <command>"), std::string::npos);
    EXPECT_NE(exec.find("--format <name>"), std::string::npos);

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

    const std::string unknown = text(vn::appfw::cliHelpText(String(u8"vntest-cli"), String(u8"nope")));
    EXPECT_EQ(unknown, help) << "an unknown topic asks for the grammar";
}

TEST(CliOptionsTest, ExecNamesTheDocumentItsCommandResultAsksFor)
{
    const CliParseResult separate = parse({ "exec", "--format", "yaml", "list_plugins" });
    ASSERT_TRUE(separate.ok) << text(separate.error);
    EXPECT_EQ(separate.invocation.action, CliAction::Exec);
    EXPECT_EQ(separate.invocation.format, String(u8"yaml"));

    const CliParseResult attached = parse({ "exec", "--format=xml", "list_plugins" });
    ASSERT_TRUE(attached.ok) << text(attached.error);
    EXPECT_EQ(attached.invocation.format, String(u8"xml"));

    EXPECT_FALSE(parse({ "exec", "--format", "", "list_plugins" }).ok) << "an empty name is not a format";
}

TEST(CliOptionsTest, ExecRefusesASecondFormat)
{
    const CliParseResult duplicate = parse({ "exec", "--format", "json", "--format", "yaml", "list_plugins" });
    EXPECT_FALSE(duplicate.ok);
    EXPECT_NE(text(duplicate.error).find("'--format' was given twice"), std::string::npos);

    const CliParseResult same = parse({ "exec", "--format", "json", "--format=json", "list_plugins" });
    EXPECT_FALSE(same.ok) << "--format is a non-repeatable value option like the process options";
}

TEST(CliOptionsTest, ExecJsonIsTheAliasOfTheJsonFormat)
{
    const CliParseResult aliased = parse({ "exec", "--json", "list_plugins" });
    ASSERT_TRUE(aliased.ok) << text(aliased.error);
    EXPECT_EQ(aliased.invocation.format, String(u8"json"));
    EXPECT_FALSE(aliased.invocation.json) << "exec's document is a result format, not the action's own";

    const CliParseResult named = parse({ "exec", "--format", "json", "list_plugins" });
    ASSERT_TRUE(named.ok) << text(named.error);
    EXPECT_EQ(named.invocation.format, aliased.invocation.format);

    // The two spellings of one document are the same request; two different documents are a usage error.
    EXPECT_TRUE(parse({ "exec", "--json", "--format", "json", "list_plugins" }).ok);
    const CliParseResult conflict = parse({ "exec", "--json", "--format", "yaml", "list_plugins" });
    EXPECT_FALSE(conflict.ok);
    EXPECT_NE(text(conflict.error).find("two different documents"), std::string::npos);
}

TEST(CliOptionsTest, AQueryTakesJsonOnly)
{
    // A query prints exactly one document and `--json` asks for it; a format names a command result.
    EXPECT_TRUE(parse({ "list-plugins", "--json" }).ok);
    EXPECT_TRUE(parse({ "list-commands", "--json" }).ok);
    EXPECT_TRUE(parse({ "version", "--json" }).ok);

    const CliParseResult format = parse({ "list-plugins", "--format", "json" });
    EXPECT_FALSE(format.ok) << "'json' is not a second spelling here";
    EXPECT_NE(text(format.error).find("names a command result; a query prints '--json'"), std::string::npos);

    EXPECT_FALSE(parse({ "repl", "--json" }).ok) << "the interactive shell is text, not a document";
    EXPECT_FALSE(parse({ "repl", "x" }).ok) << "the shell takes no argument";
    EXPECT_FALSE(parse({ "help", "--json" }).ok);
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
    EXPECT_NE(text(before.error).find("version takes no process option"), std::string::npos);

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
    const CliParseResult help = parse({ "help", "exec" });
    ASSERT_TRUE(help.ok) << text(help.error);
    EXPECT_EQ(help.invocation.help_action, String(u8"exec"));

    const CliParseResult product = parseWithProduct({ "help", "convert" });
    ASSERT_TRUE(product.ok) << text(product.error);
    EXPECT_EQ(product.invocation.help_action, String(u8"convert"));

    const CliParseResult command = parse({ "help", "test_createbox" });
    EXPECT_FALSE(command.ok);
    EXPECT_NE(text(command.error).find("use 'exec help test_createbox'"), std::string::npos);

    EXPECT_FALSE(parse({ "help", "exec", "extra" }).ok);
}

TEST(CliOptionsTest, ExecNeedsACommandName)
{
    const CliParseResult outcome = parse({ "exec" });
    EXPECT_FALSE(outcome.ok);
    EXPECT_NE(text(outcome.error).find("exec needs a command name"), std::string::npos);
}

TEST(CliOptionsTest, OnQuitAcceptsBothValueSpellingsAndHelpMatches)
{
    const CliParseResult spaced = parse({ "--on-quit", "wait", "exec", "list_commands" });
    ASSERT_TRUE(spaced.ok) << text(spaced.error);
    EXPECT_EQ(spaced.invocation.quit_policy, vn::appfw::QuitPolicy::WaitForWork);

    const CliParseResult attached = parse({ "--on-quit=wait", "exec", "list_commands" });
    ASSERT_TRUE(attached.ok) << text(attached.error);
    EXPECT_EQ(attached.invocation.quit_policy, vn::appfw::QuitPolicy::WaitForWork);

    const CliParseResult cancel = parse({ "--on-quit", "cancel", "exec", "list_commands" });
    ASSERT_TRUE(cancel.ok) << text(cancel.error);
    EXPECT_EQ(cancel.invocation.quit_policy, vn::appfw::QuitPolicy::CancelWork);

    const CliParseResult invalid = parse({ "--on-quit=later", "exec", "list_commands" });
    EXPECT_FALSE(invalid.ok);
    EXPECT_NE(text(invalid.error).find("--on-quit takes 'cancel' or 'wait'"), std::string::npos);

    const CliParseResult duplicate = parse({ "--on-quit=wait", "--on-quit=cancel", "exec", "list_commands" });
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
    const CliParseResult duplicate = parse({ "--config", "a.json", "--config=b.json", "exec", "list_commands" });
    EXPECT_FALSE(duplicate.ok);
    EXPECT_NE(text(duplicate.error).find("'--config' was given twice"), std::string::npos);

    // --skip-plugin is documented repeatable.
    const CliParseResult repeated = parse({ "--skip-plugin", "a", "--skip-plugin", "b", "exec", "list_commands" });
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
