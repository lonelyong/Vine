#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <functional>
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
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/cli/CliAppBuilder.hpp>
#include <vine/appfw/cli/CliApplication.hpp>
#include <vine/appfw/cli/CliOptions.hpp>

#include "cli/CliReplCommand.hpp"

namespace
{

using vn::String;
namespace fw = vn::appfw;

/**
 * @brief One CLI run's process contract: exit code plus what each stream received.
 */
struct RunOutcome
{
    int         code = 0;
    std::string out;
    std::string err;
};

/**
 * @brief Redirects std::cout/std::cerr for one run; the CLI's results and diagnostics use those streams.
 */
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

/**
 * @brief The product configuration the console host is tested with: the real plugin tree, shared data identity.
 */
fw::AppConfig testConfig()
{
    fw::AppConfig config;
    config.name                = u8"test_cli";
    config.product_id          = String::fromUtf8(VN_TEST_PRODUCT_ID);
    config.built_in_plugin_dir = std::filesystem::path(VN_CLI_PLUGIN_DIR);
    config.info.name           = u8"Vine Test CLI";
    config.info.version        = u8"1.0.0";
    return config;
}

/// What a test may install on the constructed host before run() starts it.
using CliSetup = std::function<void(fw::Application&)>;

/**
 * @brief Runs the console host in this process with the given tokens.
 *
 * @param tokens Command line to parse and run.
 * @param setup  Optional hook run after the host exists and before its boot.
 * @return Exit code and captured streams.
 */
RunOutcome runCli(std::vector<String> tokens, const CliSetup& setup = {})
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
        if (setup) {
            setup(*app);
        }
        outcome.code = app->run();
    }
    outcome.out = capture.out();
    outcome.err = capture.err();
    return outcome;
}

/**
 * @brief Runs the console host with an initializer-list command line.
 */
RunOutcome runCli(std::initializer_list<const char*> tokens, const CliSetup& setup = {})
{
    std::vector<String> values;
    values.reserve(tokens.size());
    for (const char* token : tokens) {
        values.push_back(String::fromUtf8(token));
    }
    return runCli(std::move(values), setup);
}

/**
 * @brief Parses one framework-query document; fails the test when it is not one JSON object.
 */
QJsonObject parseJson(const std::string& text)
{
    const QJsonDocument document = QJsonDocument::fromJson(QByteArray::fromStdString(text));
    EXPECT_TRUE(document.isObject()) << text;
    return document.object();
}

/**
 * @brief Finds one plugin row by name.
 */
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

/**
 * @brief Finds one command row by name.
 */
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

/**
 * @brief Writes a file with the given bytes.
 */
void writeFile(const std::filesystem::path& file, const std::string& text)
{
    std::ofstream stream(file, std::ios::binary | std::ios::trunc);
    ASSERT_TRUE(stream.is_open());
    stream << text;
}

/**
 * @brief Reads a file's bytes.
 */
std::string readFile(const std::filesystem::path& file)
{
    std::ifstream stream(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

/**
 * @brief A dirty document for the REPL quit-refusal query.
 */
class TestDocument final : public fw::Document
{
  public:
    String typeId() const override
    {
        return u8"test_document";
    }

    String title() const override
    {
        return u8"Test document";
    }

    bool isDirty() const override
    {
        return true;
    }
};

} // namespace

TEST(CliApplicationTest, ACommandNameIsNotATopLevelAction)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome run = runCli({ "--no-config", "list_commands" });
    EXPECT_EQ(run.code, static_cast<int>(fw::CliExitCode::Usage));
    EXPECT_NE(run.err.find("unknown action 'list_commands'"), std::string::npos);
    EXPECT_NE(run.err.find("session commands run in the 'repl' action"), std::string::npos);
}

TEST(CliApplicationTest, ExecIsNoLongerATopLevelAction)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome run = runCli({ "--no-config", "exec", "list_commands" });
    EXPECT_EQ(run.code, static_cast<int>(fw::CliExitCode::Usage));
    EXPECT_NE(run.err.find("unknown action 'exec'"), std::string::npos);
    EXPECT_NE(run.err.find("session commands run in the 'repl' action"), std::string::npos);
}

TEST(CliApplicationTest, ReplWithoutATerminalIsAUsageError)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome outcome = runCli({ "--no-config", "repl" });
    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Usage));
    EXPECT_NE(outcome.err.find("stdin is not a terminal"), std::string::npos);
}

TEST(CliApplicationTest, ListPluginsReportsLoadedSharedPlugins)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome  outcome = runCli({ "--no-config", "list-plugins", "--json" });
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

    const RunOutcome  listed  = runCli({ "--no-config", "--no-plugins", "list-plugins", "--json" });
    const QJsonObject root    = parseJson(listed.out);
    const QJsonObject shell   = pluginRow(root, QStringLiteral("app_shell"));
    EXPECT_EQ(shell.value("state").toString(), QStringLiteral("discovered"));

    const RunOutcome commands = runCli({ "--no-config", "--no-plugins", "list-commands", "--json" });
    EXPECT_EQ(commands.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_TRUE(parseJson(commands.out).contains("commands"));
}

TEST(CliApplicationTest, AllowListSelectsRoots)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome  outcome = runCli({ "--no-config", "--plugins", "app_shell", "list-plugins", "--json" });
    const QJsonObject root    = parseJson(outcome.out);

    EXPECT_EQ(pluginRow(root, QStringLiteral("app_shell")).value("state").toString(), QStringLiteral("loaded"));
    EXPECT_EQ(pluginRow(root, QStringLiteral("test_plugin")).value("state").toString(), QStringLiteral("denied-by-policy"));
}

TEST(CliApplicationTest, SkipListWinsOverTheLoad)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome  outcome = runCli({ "--no-config", "--skip-plugin", "app_shell", "list-plugins", "--json" });
    const QJsonObject root    = parseJson(outcome.out);

    EXPECT_EQ(pluginRow(root, QStringLiteral("app_shell")).value("state").toString(), QStringLiteral("skipped-by-host"));
}

TEST(CliApplicationTest, ListCommandsReportsRequirementsAndAvailability)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome  outcome = runCli({ "--no-config", "list-commands", "--json" });
    const QJsonObject root    = parseJson(outcome.out);

    const QJsonObject show = commandRow(root, QStringLiteral("show_commands"));
    EXPECT_FALSE(show.value("availability").toObject().value("available").toBool());
    EXPECT_EQ(show.value("availability").toObject().value("reason").toString(), QStringLiteral("missing-host-capability"));
    EXPECT_EQ(show.value("requirements").toObject().value("host_capabilities").toArray().at(0).toString(),
              QStringLiteral("widgets"));

    const QJsonObject list = commandRow(root, QStringLiteral("list_commands"));
    EXPECT_TRUE(list.value("availability").toObject().value("available").toBool());
    EXPECT_TRUE(list.value("usage").toString().startsWith(QStringLiteral("usage: list_commands")));

    const QJsonObject box = commandRow(root, QStringLiteral("test_createbox"));
    EXPECT_TRUE(box.value("usage").toString().contains(QStringLiteral("<length:number>")))
        << "每行都带声明生成的用法";

    const QJsonObject repl = commandRow(root, QStringLiteral("repl"));
    EXPECT_EQ(repl.value("owner").toString(), QString());
}

TEST(CliApplicationTest, CommandListPrintsGeneratedUsage)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome outcome = runCli({ "--no-config", "list-commands" });
    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_NE(outcome.out.find("usage: test_createbox"), std::string::npos);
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
        runCli({ String(u8"--config"), String(file.u8string()), String(u8"list-plugins"), String(u8"--json") });
    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_EQ(readFile(file), original);
}

TEST(CliApplicationTest, ReplQuitRefusalNamesTheDocumentsThatCannotClose)
{
    QStandardPaths::setTestModeEnabled(true);

    // The rule is a pure function so it is testable without a terminal: that is the half of the quit policy a console
    // host cannot pin end to end (the REPL's own reads need a TTY).
    static char arg0[]  = "vntest-cli";
    static char* argv[] = { arg0, nullptr };
    auto         app     = fw::createCliApplication(testConfig(), fw::CliInvocation{}, 1, argv);
    ASSERT_NE(app, nullptr);

    fw::DocumentManager* const  documents = app->documentManager();
    ASSERT_NE(documents, nullptr);
    EXPECT_TRUE(fw::cliReplQuitRefusal(*documents).empty()) << "no open document blocks anything";

    fw::DocumentTypeRegistration registration;
    registration.type_id = u8"test_document";
    registration.create  = [](const fw::CommandArguments&) { return std::make_unique<TestDocument>(); };
    ASSERT_TRUE(documents->registerType(registration));
    ASSERT_NE(documents->create(u8"test_document"), nullptr);

    const String refusal = fw::cliReplQuitRefusal(*documents);
    EXPECT_FALSE(refusal.empty());
    EXPECT_NE(refusal.as_std_str().find("Test document"), std::string::npos);
    EXPECT_NE(refusal.as_std_str().find("test_document"), std::string::npos);
}
