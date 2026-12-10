#include <gtest/gtest.h>

#include <initializer_list>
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
using vn::appfw::CliIntent;
using vn::appfw::CliInvocation;
using vn::appfw::CliParseResult;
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

} // namespace

TEST(CliOptionsTest, NoArgumentsStartsTheRepl)
{
    const CliParseResult result = parse({});
    ASSERT_TRUE(result.ok) << text(result.error);
    EXPECT_EQ(result.invocation.intent, CliIntent::Repl);
    EXPECT_TRUE(result.invocation.command.empty());
    EXPECT_TRUE(result.invocation.arguments.empty());
}

TEST(CliOptionsTest, QueryOptionsAreExclusive)
{
    EXPECT_FALSE(parse({ "--list-plugins", "--list-commands" }).ok);
    EXPECT_FALSE(parse({ "--version", "--help" }).ok);
}

TEST(CliOptionsTest, JsonIsForQueriesAndCommandRuns)
{
    EXPECT_TRUE(parse({ "--json", "--list-plugins" }).ok);
    EXPECT_TRUE(parse({ "--json", "--version" }).ok);
    EXPECT_TRUE(parse({ "--json", "list_commands" }).ok);
    EXPECT_FALSE(parse({ "--json", "--help" }).ok);
    EXPECT_FALSE(parse({ "--json" }).ok) << "the interactive shell is text, not a document";
}

TEST(CliOptionsTest, NoPluginsConflictsWithPluginSelection)
{
    EXPECT_FALSE(parse({ "--no-plugins", "--plugins", "app_shell" }).ok);
    EXPECT_FALSE(parse({ "--no-plugins", "--plugin-dir", "/tmp/plugins" }).ok);
    EXPECT_TRUE(parse({ "--no-plugins", "--list-plugins" }).ok);
}

TEST(CliOptionsTest, NoConfigConflictsWithWritingOrAPath)
{
    EXPECT_FALSE(parse({ "--no-config", "--save-config", "list_commands" }).ok);
    EXPECT_FALSE(parse({ "--no-config", "--config", "/tmp/vine.json", "list_commands" }).ok);
    EXPECT_TRUE(parse({ "--no-config", "list_commands" }).ok);
}

TEST(CliOptionsTest, SaveConfigConflictsWithListQueries)
{
    EXPECT_FALSE(parse({ "--list-plugins", "--save-config" }).ok);
    EXPECT_FALSE(parse({ "--list-commands", "--save-config" }).ok);
    EXPECT_TRUE(parse({ "--save-config", "list_commands" }).ok);
}

TEST(CliOptionsTest, LogLevelsAreExclusive)
{
    EXPECT_FALSE(parse({ "--quiet", "--verbose", "list_commands" }).ok);
    EXPECT_FALSE(parse({ "--quiet", "--debug", "list_commands" }).ok);
    EXPECT_FALSE(parse({ "--verbose", "--debug", "list_commands" }).ok);
    EXPECT_TRUE(parse({ "--debug", "list_commands" }).ok);
}

TEST(CliOptionsTest, FirstNonOptionIsTheCommandAndTheRestAreVerbatim)
{
    const CliParseResult result =
        parse({ "--plugins", "app_shell", "test_createbox", "size", "a b", "\"quoted\"", "--not-an-option" });
    ASSERT_TRUE(result.ok) << text(result.error);
    EXPECT_EQ(result.invocation.intent, CliIntent::RunCommand);
    EXPECT_EQ(result.invocation.command, String(u8"test_createbox"));
    ASSERT_EQ(result.invocation.arguments.size(), 4u);
    EXPECT_EQ(result.invocation.arguments[0], String(u8"size"));
    EXPECT_EQ(result.invocation.arguments[1], String(u8"a b"));
    EXPECT_EQ(result.invocation.arguments[2], String(u8"\"quoted\""));
    EXPECT_EQ(result.invocation.arguments[3], String(u8"--not-an-option"));
}

TEST(CliOptionsTest, DoubleDashEndsGlobalOptions)
{
    const CliParseResult result = parse({ "--", "--weird-command", "--json" });
    ASSERT_TRUE(result.ok) << text(result.error);
    EXPECT_EQ(result.invocation.command, String(u8"--weird-command"));
    ASSERT_EQ(result.invocation.arguments.size(), 1u);
    EXPECT_EQ(result.invocation.arguments[0], String(u8"--json"));
    EXPECT_FALSE(result.invocation.json);
}

TEST(CliOptionsTest, PluginsListIsSplitAndTrimmed)
{
    const CliParseResult result = parse({ "--plugins", " app_shell, demo_plugin ", "list_commands" });
    ASSERT_TRUE(result.ok) << text(result.error);
    ASSERT_EQ(result.invocation.allow_plugins.size(), 2u);
    EXPECT_EQ(result.invocation.allow_plugins[0], String(u8"app_shell"));
    EXPECT_EQ(result.invocation.allow_plugins[1], String(u8"demo_plugin"));
}

TEST(CliOptionsTest, EmptyPluginNameIsAUsageError)
{
    EXPECT_FALSE(parse({ "--plugins", "app_shell,,demo_plugin", "list_commands" }).ok);
}

TEST(CliOptionsTest, UnknownOptionIsAUsageError)
{
    const CliParseResult result = parse({ "--not-an-option" });
    EXPECT_FALSE(result.ok);
    EXPECT_NE(text(result.error).find("--not-an-option"), std::string::npos);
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
                                          "/tmp/vine.json", "--plugins", "demo_plugin", "list_commands" });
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
    const CliParseResult parsed = parse({ "--no-plugins", "--no-config", "list_commands" });
    ASSERT_TRUE(parsed.ok) << text(parsed.error);

    AppConfig config;
    parsed.invocation.applyTo(config);
    EXPECT_EQ(config.config_persistence, ConfigPersistence::None);
    EXPECT_FALSE(config.plugins.load);
}

TEST(CliOptionsTest, ApplyToSelectsReadWriteOnRequest)
{
    const CliParseResult parsed = parse({ "--save-config", "list_commands" });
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

TEST(CliOptionsTest, HelpTextNamesTheProgramAndTheOptions)
{
    const std::string help = text(vn::appfw::cliHelpText(String(u8"vntest-cli")));
    EXPECT_NE(help.find("Usage: vntest-cli"), std::string::npos);
    EXPECT_NE(help.find("--list-plugins"), std::string::npos);
    EXPECT_NE(help.find("--no-plugins"), std::string::npos);
    EXPECT_NE(help.find("--save-config"), std::string::npos);
}
