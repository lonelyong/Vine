#include <gtest/gtest.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <vine/String.hpp>

#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/cli/CliAppBuilder.hpp>
#include <vine/appfw/cli/CliApplication.hpp>
#include <vine/appfw/cli/CliOptions.hpp>

namespace
{

using vn::String;
namespace fw = vn::appfw;

/// One CLI run's process contract: exit code plus what each stream received.
struct RunOutcome
{
    int         code = 0;
    std::string out;
    std::string err;
};

/// Redirects std::cout/std::cerr for one run; the CLI's results and diagnostics use those streams.
class StreamCapture
{
  public:
    StreamCapture()
      : old_out_(std::cout.rdbuf(out_.rdbuf()))
      , old_err_(std::cerr.rdbuf(err_.rdbuf()))
    {}

    ~StreamCapture()
    {
        std::cout.rdbuf(old_out_);
        std::cerr.rdbuf(old_err_);
    }

    std::string out() const
    {
        return out_.str();
    }

    std::string err() const
    {
        return err_.str();
    }

  private:
    std::ostringstream out_;
    std::ostringstream err_;
    std::streambuf*    old_out_;
    std::streambuf*    old_err_;
};

/// The product configuration the console host is tested with: the real plugin tree, shared data identity.
fw::AppConfig testConfig()
{
    fw::AppConfig config;
    config.name                 = u8"test_cli";
    config.product_id           = String::fromUtf8(VN_TEST_PRODUCT_ID);
    config.built_in_plugin_dir  = std::filesystem::path(VN_CLI_PLUGIN_DIR);
    config.info.name            = u8"Vine Test CLI";
    config.info.version         = u8"1.0.0";
    return config;
}

/// Runs the console host in this process with the given tokens.
RunOutcome runCli(std::vector<String> tokens)
{
    const fw::CliParseResult parsed = fw::parseCliInvocation(std::span<const String>(tokens));

    RunOutcome outcome;
    if (!parsed.ok) {
        outcome.code = static_cast<int>(fw::CliExitCode::Usage);
        outcome.err  = parsed.error.as_std_str();
        return outcome;
    }

    static char arg0[]  = "vntest-cli";
    static char* argv[] = { arg0, nullptr };

    StreamCapture capture;
    {
        auto app = fw::createCliApplication(testConfig(), parsed.invocation, 1, argv);
        outcome.code = app->run();
    }
    outcome.out = capture.out();
    outcome.err = capture.err();
    return outcome;
}

/// Runs the console host with an initializer-list command line.
RunOutcome runCli(std::initializer_list<const char*> tokens)
{
    std::vector<String> values;
    values.reserve(tokens.size());
    for (const char* token : tokens) {
        values.push_back(String::fromUtf8(token));
    }
    return runCli(std::move(values));
}

/// Parses one framework-query document; fails the test when it is not one JSON object.
QJsonObject parseJson(const std::string& text)
{
    const QJsonDocument document = QJsonDocument::fromJson(QByteArray::fromStdString(text));
    EXPECT_TRUE(document.isObject()) << text;
    return document.object();
}

/// Finds one plugin row by name.
QJsonObject pluginRow(const QJsonObject& root, const QString& name)
{
    for (const QJsonValue& value : root.value("plugins").toArray()) {
        const QJsonObject row = value.toObject();
        if (row.value("name").toString() == name) {
            return row;
        }
    }
    ADD_FAILURE() << "plugin row not found: " << name.toStdString();
    return {};
}

/// Finds one command row by name.
QJsonObject commandRow(const QJsonObject& root, const QString& name)
{
    for (const QJsonValue& value : root.value("commands").toArray()) {
        const QJsonObject row = value.toObject();
        if (row.value("name").toString() == name) {
            return row;
        }
    }
    ADD_FAILURE() << "command row not found: " << name.toStdString();
    return {};
}

/// Writes a file with the given bytes.
void writeFile(const std::filesystem::path& file, const std::string& text)
{
    std::ofstream stream(file, std::ios::binary | std::ios::trunc);
    ASSERT_TRUE(stream.is_open());
    stream << text;
}

/// Reads a file's bytes.
std::string readFile(const std::filesystem::path& file)
{
    std::ifstream stream(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

} // namespace

TEST(CliApplicationTest, GuiOnlyCommandIsNotApplicable)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome outcome = runCli({ "--no-config", "show_commands" });
    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::NotApplicable));
    EXPECT_TRUE(outcome.out.empty());
    EXPECT_FALSE(outcome.err.empty());
}

TEST(CliApplicationTest, TextCommandRunsHeadless)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome outcome = runCli({ "--no-config", "list_commands" });
    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_NE(outcome.out.find("show_commands"), std::string::npos);
    EXPECT_NE(outcome.out.find("list_commands"), std::string::npos);
}

TEST(CliApplicationTest, UnknownCommandIsAUsageError)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome outcome = runCli({ "--no-config", "definitely_not_a_command" });
    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Usage));
    EXPECT_NE(outcome.err.find("unknown command"), std::string::npos);
}

TEST(CliApplicationTest, NonInteractiveRefusesAPromptingCommand)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome outcome = runCli({ "--no-config", "--non-interactive", "test_createbox" });
    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Cancelled));
    EXPECT_NE(outcome.err.find("cancelled"), std::string::npos);
}

TEST(CliApplicationTest, FailedCommandMapsToFailed)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome outcome = runCli({ "--no-config", "test_createbox", "--bogus" });
    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Failed));
    EXPECT_NE(outcome.err.find("--bogus"), std::string::npos);
}

TEST(CliApplicationTest, ListPluginsReportsLoadedSharedPlugins)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome  outcome = runCli({ "--no-config", "--list-plugins", "--json" });
    const QJsonObject root    = parseJson(outcome.out);

    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_EQ(root.value("product_id").toString(), QString::fromUtf8(VN_TEST_PRODUCT_ID));

    const QJsonObject shell = pluginRow(root, QStringLiteral("app_shell"));
    EXPECT_EQ(shell.value("state").toString(), QStringLiteral("loaded"));
    EXPECT_EQ(shell.value("domain").toString(), QStringLiteral("shared"));
    EXPECT_EQ(shell.value("scope").toString(), QStringLiteral("builtin"));
}

TEST(CliApplicationTest, NoPluginsDoesNotLoadButStillLists)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome  listed  = runCli({ "--no-config", "--no-plugins", "--list-plugins", "--json" });
    const QJsonObject root    = parseJson(listed.out);
    const QJsonObject shell   = pluginRow(root, QStringLiteral("app_shell"));
    EXPECT_EQ(shell.value("state").toString(), QStringLiteral("discovered"));

    const RunOutcome command = runCli({ "--no-config", "--no-plugins", "list_commands" });
    EXPECT_EQ(command.code, static_cast<int>(fw::CliExitCode::Usage));
}

TEST(CliApplicationTest, AllowListSelectsRoots)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome  outcome = runCli({ "--no-config", "--plugins", "app_shell", "--list-plugins", "--json" });
    const QJsonObject root    = parseJson(outcome.out);

    EXPECT_EQ(pluginRow(root, QStringLiteral("app_shell")).value("state").toString(), QStringLiteral("loaded"));
    EXPECT_EQ(pluginRow(root, QStringLiteral("test_plugin")).value("state").toString(), QStringLiteral("denied-by-policy"));
}

TEST(CliApplicationTest, SkipListWinsOverTheLoad)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome  outcome = runCli({ "--no-config", "--skip-plugin", "app_shell", "--list-plugins", "--json" });
    const QJsonObject root    = parseJson(outcome.out);

    EXPECT_EQ(pluginRow(root, QStringLiteral("app_shell")).value("state").toString(), QStringLiteral("skipped-by-host"));
}

TEST(CliApplicationTest, ListCommandsReportsRequirementsAndAvailability)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome  outcome = runCli({ "--no-config", "--list-commands", "--json" });
    const QJsonObject root    = parseJson(outcome.out);

    const QJsonObject show = commandRow(root, QStringLiteral("show_commands"));
    EXPECT_FALSE(show.value("availability").toObject().value("available").toBool());
    EXPECT_EQ(show.value("availability").toObject().value("reason").toString(), QStringLiteral("missing-host-capability"));
    EXPECT_EQ(show.value("requirements").toObject().value("host_capabilities").toArray().at(0).toString(),
              QStringLiteral("widgets"));

    const QJsonObject list = commandRow(root, QStringLiteral("list_commands"));
    EXPECT_TRUE(list.value("availability").toObject().value("available").toBool());

    const QJsonObject repl = commandRow(root, QStringLiteral("repl"));
    EXPECT_EQ(repl.value("owner").toString(), QString());
}

TEST(CliApplicationTest, ReadOnlyQueryLeavesTheFileUnchanged)
{
    QStandardPaths::setTestModeEnabled(true);

    QTemporaryDir temp;
    ASSERT_TRUE(temp.isValid());
    const std::filesystem::path file = std::filesystem::path(temp.path().toStdString()) / "config.json";
    const std::string original       = "{\n  \"general\": { \"language\": { \"type\": \"string\", \"value\": \"en\" } }\n}\n";
    writeFile(file, original);

    const RunOutcome outcome =
        runCli({ String(u8"--config"), String(file.u8string()), String(u8"--list-plugins"), String(u8"--json") });
    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_EQ(readFile(file), original);
}

TEST(CliApplicationTest, SaveConfigWritesOnExit)
{
    QStandardPaths::setTestModeEnabled(true);

    QTemporaryDir temp;
    ASSERT_TRUE(temp.isValid());
    const std::filesystem::path file = std::filesystem::path(temp.path().toStdString()) / "config.json";
    const std::string original       = "{\n  \"general\": { \"language\": { \"type\": \"string\", \"value\": \"en\" } }\n}\n";
    writeFile(file, original);

    const RunOutcome outcome =
        runCli({ String(u8"--config"), String(file.u8string()), String(u8"--save-config"), String(u8"list_commands") });
    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_NE(readFile(file), original);
}
