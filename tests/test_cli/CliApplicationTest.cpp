#include <gtest/gtest.h>

#include <cstdio>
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

#include <vine/Object.hpp>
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
    config.name                 = u8"test_cli";
    config.product_id           = String::fromUtf8(VN_TEST_PRODUCT_ID);
    config.built_in_plugin_dir  = std::filesystem::path(VN_CLI_PLUGIN_DIR);
    config.info.name            = u8"Vine Test CLI";
    config.info.version         = u8"1.0.0";
    return config;
}

/// What a test may install on the constructed host before run() starts it (a document type, an open document, ...).
using CliSetup = std::function<void(fw::Application&)>;

/**
 * @brief Runs the console host in this process with the given tokens.
 *
 * @param tokens Command line to parse and run.
 * @param setup  Optional hook run after the host exists and before its boot, so a test can register a document type
 *               or create a document the command under test acts on.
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
 * @brief The payload the test document's format reads and its opener accepts.
 */
struct TestDocumentPayload : public vn::Object {
    VN_OBJECT_META_DECL;
};

VN_OBJECT_META_IMPL(TestDocumentPayload, vn::Object)

/**
 * @brief A document a test can save: its format's write decides the outcome and counts the calls.
 */
class TestDocument final : public fw::Document
{
  public:
    explicit TestDocument(bool dirty)
      : dirty_(dirty)
    {}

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
        return dirty_;
    }

  private:
    bool dirty_ = false;
};

/**
 * @brief Registers TestDocument through the real registry and creates + selects one: the state a save command acts on.
 *
 * @param app           Host to install into.
 * @param has_source    Whether the document is backed by a source a save could write to.
 * @param save_succeeds Whether the format's write reports success.
 * @param dirty         Whether the document starts with unsaved changes.
 * @param save_calls    Counts the format's write calls; must outlive the application.
 * @return true when the type was registered and a document was created and selected.
 */
bool installTestDocument(fw::Application& app, bool has_source, bool save_succeeds, bool dirty, int& save_calls,
                         const fw::DocumentSource& source = fw::DocumentSource{ String(u8"test"), String(u8"memory") })
{
    fw::DocumentManager* const  documents = app.documentManager();
    fw::DocumentTypeRegistration registration;
    registration.type_id = u8"test_document";
    registration.create  = [dirty](const vn::appfw::CommandArguments&) { return std::make_unique<TestDocument>(dirty); };
    registration.content = [](const fw::Document&) -> std::unique_ptr<vn::Object> {
        return std::make_unique<TestDocumentPayload>();
    };
    if (!documents->registerType(registration)) {
        return false;
    }
    documents->registerOpener<TestDocumentPayload>({
      .type_id = u8"test_document",
      .open    = [dirty](const TestDocumentPayload&) -> std::unique_ptr<fw::Document> {
          return std::make_unique<TestDocument>(dirty);
      },
    });

    // One readable and writable format: a document opened through it has a recorded source and a writable format.
    fw::DocumentFormatRegistration format;
    format.type_id    = u8"test_document";
    format.name       = u8"test";
    format.extensions = { vn::String(u8"tdoc") };
    format.read       = [](const vn::appfw::DocumentSource&, vn::progress::ProgressRange) -> std::unique_ptr<vn::Object> {
        return std::make_unique<TestDocumentPayload>();
    };
    format.write = [save_succeeds, &save_calls](const vn::Object&, const vn::appfw::DocumentSource&) {
        ++save_calls;
        return save_succeeds;
    };
    if (!documents->registerFormat(format)) {
        return false;
    }

    fw::Document* const document =
      has_source ? documents->openFormat(u8"test_document", u8"test", source)
                 : documents->create(u8"test_document");
    return document != nullptr && documents->setCurrent(document);
}

/**
 * @brief A document whose type declares the writable file formats given to installSaveAsDocument.
 */
class SaveAsDocument final : public fw::Document
{
  public:
    String typeId() const override
    {
        return u8"save_as_document";
    }

    String title() const override
    {
        return u8"Save as document";
    }

    bool isDirty() const override
    {
        return true;
    }
};

/**
 * @brief The payload the save-as document type hands to its writes.
 */
struct SaveAsPayload : public vn::Object {
    VN_OBJECT_META_DECL;
};

VN_OBJECT_META_IMPL(SaveAsPayload, vn::Object)

/**
 * @brief Registers and selects a document whose type has the given writable file formats (empty = no writable format).
 *
 * @param app           Host to install into.
 * @param extensions    The save suffixes the type's format declares.
 * @param save_as_calls Counts the format's write calls; must outlive the application.
 * @return true when the type was registered and a document was created and selected.
 */
bool installSaveAsDocument(fw::Application& app, const std::vector<vn::String>& extensions, int& save_as_calls)
{
    fw::DocumentManager* const  documents = app.documentManager();
    fw::DocumentTypeRegistration registration;
    registration.type_id = u8"save_as_document";
    registration.create  = [](const vn::appfw::CommandArguments&) { return std::make_unique<SaveAsDocument>(); };
    registration.content = [](const fw::Document&) -> std::unique_ptr<vn::Object> {
        return std::make_unique<SaveAsPayload>();
    };
    if (!documents->registerType(registration)) {
        return false;
    }

    if (!extensions.empty()) {
        fw::DocumentFormatRegistration format;
        format.type_id    = u8"save_as_document";
        format.name       = u8"package";
        format.extensions = extensions;
        format.write      = [&save_as_calls](const vn::Object&, const vn::appfw::DocumentSource&) {
            ++save_as_calls;
            return true;
        };
        if (!documents->registerFormat(format)) {
            return false;
        }
    }

    fw::Document* const document = documents->create(u8"save_as_document");
    return document != nullptr && documents->setCurrent(document);
}

} // namespace

TEST(CliApplicationTest, GuiOnlyCommandIsNotApplicable)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome outcome = runCli({ "--no-config", "exec", "show_commands" });
    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::NotApplicable));
    EXPECT_TRUE(outcome.out.empty());
    EXPECT_FALSE(outcome.err.empty());
}

TEST(CliApplicationTest, TextCommandRunsHeadless)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome outcome = runCli({ "--no-config", "exec", "list_commands" });
    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_NE(outcome.out.find("list_commands"), std::string::npos);
    EXPECT_EQ(outcome.out.find("show_commands"), std::string::npos)
        << "a command whose declaration needs Widgets is not part of this host's vocabulary";
}

TEST(CliApplicationTest, ListCommandsFiltersAndHidesTheHostsUnsupportedCommands)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome filtered = runCli({ "--no-config", "exec", "list_commands", "document" });
    EXPECT_EQ(filtered.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_NE(filtered.out.find("create_document"), std::string::npos);
    EXPECT_EQ(filtered.out.find("list_commands"), std::string::npos) << "the filter is applied, not only the host rule";

    const RunOutcome empty = runCli({ "--no-config", "exec", "list_commands", "definitely_not_a_command" });
    EXPECT_EQ(empty.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_NE(empty.out.find("No command matches"), std::string::npos);
}

TEST(CliApplicationTest, ListTextCommandsQueryTheHeadlessHost)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome plugins = runCli({ "--no-config", "exec", "list_plugins" });
    EXPECT_EQ(plugins.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_NE(plugins.out.find("app_shell"), std::string::npos);

    const RunOutcome types = runCli({ "--no-config", "exec", "list_document_types" });
    EXPECT_EQ(types.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_NE(types.out.find("demo"), std::string::npos);

    const RunOutcome config = runCli({ "--no-config", "exec", "list_config" });
    EXPECT_EQ(config.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_NE(config.out.find("general.language"), std::string::npos);

    const RunOutcome tasks = runCli({ "--no-config", "exec", "list_tasks" });
    EXPECT_EQ(tasks.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_NE(tasks.out.find("No task is running"), std::string::npos);
}

TEST(CliApplicationTest, AListingCommandRendersItsRowsAsATable)
{
    QStandardPaths::setTestModeEnabled(true);

    // The command declares the rows and nothing else; the text channel renders them as one table whose headers are the
    // declared field names, and the same block the GUI console panel shows.
    const RunOutcome plugins = runCli({ "--no-config", "exec", "list_plugins" });
    ASSERT_EQ(plugins.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_NE(plugins.out.find("app_shell"), std::string::npos);
    EXPECT_NE(plugins.out.find("NAME"), std::string::npos) << "the header is the declared field's name";
    EXPECT_NE(plugins.out.find("description:"), std::string::npos)
        << "a description is too wide for a column and is printed under its row";
    EXPECT_EQ(plugins.out.rfind("NAME", 0), 0) << "the table's own header starts the block";
    EXPECT_EQ(plugins.out.find("rows:"), std::string::npos)
        << "the table IS the rendering: an output's name is never a heading above it";
    EXPECT_TRUE(plugins.err.empty()) << "a declared answer needs no painted rows on stderr";
}

TEST(CliApplicationTest, AListingCommandsJsonDocumentCarriesItsRows)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome outcome = runCli({ "--no-config", "exec", "--format", "json", "list_plugins" });
    ASSERT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Success));
    // Format mode: stdout is exactly one document, and the human result channel is OFF, so the painted rows are on no
    // stream at all - the document is the run's only answer.
    const QJsonObject document = parseJson(outcome.out);
    EXPECT_EQ(document.value("status").toString(), QStringLiteral("success"));
    EXPECT_EQ(outcome.err.find("app_shell"), std::string::npos) << "a format run does not print the human rows";

    const QJsonArray outputs = document.value("outputs").toArray();
    ASSERT_EQ(outputs.size(), 1);
    const QJsonObject rows_output = outputs.at(0).toObject();
    EXPECT_EQ(rows_output.value("name").toString(), QStringLiteral("rows"));
    EXPECT_EQ(rows_output.value("kind").toString(), QStringLiteral("list"));

    // The rows are the records the command listed, not a count of them: the free-form text channel is no longer the
    // only place a caller can read them.
    const QJsonArray rows = rows_output.value("value").toArray();
    ASSERT_GE(rows.size(), 1) << "the shared plugin tree is loaded";
    const QJsonObject first = rows.at(0).toObject();
    EXPECT_FALSE(first.value("name").toString().isEmpty());
    EXPECT_FALSE(first.value("state").toString().isEmpty()) << "the record carries the stable state spelling";
    EXPECT_TRUE(first.contains("description"));
}

TEST(CliApplicationTest, AFormatNamesTheSameDocumentAsJson)
{
    QStandardPaths::setTestModeEnabled(true);

    // `--json` is the alias, not a second door: the two spellings print the same bytes, because both resolve the one
    // registered `json` format.
    const RunOutcome aliased = runCli({ "--no-config", "exec", "--json", "list_plugins" });
    const RunOutcome named   = runCli({ "--no-config", "exec", "--format", "json", "list_plugins" });

    ASSERT_EQ(aliased.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_EQ(named.code, aliased.code);
    EXPECT_EQ(named.out, aliased.out) << "one format, one document";
    EXPECT_EQ(named.err, aliased.err);
}

TEST(CliApplicationTest, AnUnknownFormatIsRefusedBeforeTheCommandRuns)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome outcome = runCli({ "--no-config", "exec", "--format", "nope", "list_plugins" });
    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Usage));
    EXPECT_NE(outcome.err.find("no output format is named 'nope'"), std::string::npos);
    EXPECT_NE(outcome.err.find("json"), std::string::npos) << "the refusal names what IS installed";
    EXPECT_TRUE(outcome.out.empty()) << "the command did not run for an answer no host could print";
}

TEST(CliApplicationTest, AQueryTakesAJsonDocumentAndNoFormat)
{
    QStandardPaths::setTestModeEnabled(true);

    // A query prints its own one document, which is not a command result: `--json` asks for it, and `--format` is
    // refused at that door instead of promising a document nothing produces.
    const RunOutcome format = runCli({ "--no-config", "list-plugins", "--format", "json" });
    EXPECT_EQ(format.code, static_cast<int>(fw::CliExitCode::Usage));
    EXPECT_NE(format.err.find("names a command result; a query prints '--json'"), std::string::npos);

    const RunOutcome json = runCli({ "--no-config", "list-plugins", "--json" });
    EXPECT_EQ(json.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_TRUE(parseJson(json.out).contains("plugins"));
}

TEST(CliApplicationTest, JsonAndADifferentFormatCannotBeCombined)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome outcome = runCli({ "--no-config", "exec", "--json", "--format", "detail", "list_plugins" });
    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Usage));
    EXPECT_NE(outcome.err.find("ask for two different documents"), std::string::npos);
}

TEST(CliApplicationTest, ListCommandFormatsNamesTheDocumentAFormatFlagCanAskFor)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome outcome = runCli({ "--no-config", "exec", "list_cmd_formats" });
    ASSERT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_NE(outcome.out.find("json"), std::string::npos) << "the built-in document is listed";
    EXPECT_NE(outcome.out.find("NAME"), std::string::npos) << "the table starts at its header";

    // The same listing as a document: one row per registered format, keyed by the declared fields.
    const RunOutcome document = runCli({ "--no-config", "exec", "--format", "json", "list_cmd_formats" });
    ASSERT_EQ(document.code, static_cast<int>(fw::CliExitCode::Success));
    const QJsonArray rows = parseJson(document.out).value("outputs").toArray().at(0).toObject().value("value").toArray();
    ASSERT_FALSE(rows.isEmpty());
    bool found = false;
    for (const QJsonValue& row : rows) {
        if (row.toObject().value("name").toString() == QStringLiteral("json")) {
            found = true;
            EXPECT_FALSE(row.toObject().value("description").toString().isEmpty());
        }
    }
    EXPECT_TRUE(found);
}

TEST(CliApplicationTest, AJsonRunCarriesTheAnswerAsOneDocument)
{
    QStandardPaths::setTestModeEnabled(true);

    // `show_help` answers in prose, so it is the run's WORDS: `message` carries it, and a format run puts the same text
    // in its one document instead of dropping it. Nothing is painted on either stream.
    const RunOutcome outcome = runCli({ "--no-config", "exec", "--json", "show_help" });
    ASSERT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Success));

    const QJsonObject document = parseJson(outcome.out);
    EXPECT_EQ(document.value("status").toString(), QStringLiteral("success"));
    EXPECT_NE(document.value("message").toString().toStdString().find("Vine help"), std::string::npos)
        << "the words of the run are part of the document";
    EXPECT_TRUE(document.value("outputs").toArray().isEmpty()) << "a sentence is not a declared output";
    EXPECT_EQ(outcome.err.find("Vine help"), std::string::npos) << "the human channel stays off";

    // Text mode shows the same words once: the message the host renders.
    const RunOutcome painted = runCli({ "--no-config", "exec", "show_help" });
    ASSERT_EQ(painted.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_NE(painted.out.find("Vine help"), std::string::npos);
    EXPECT_EQ(painted.out.rfind("Vine help"), painted.out.find("Vine help")) << "prose is not shown twice";
}

TEST(CliApplicationTest, ATextListingTravelsAsItsDeclaredRows)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome painted = runCli({ "--no-config", "exec", "show_render_backends" });
    ASSERT_EQ(painted.code, static_cast<int>(fw::CliExitCode::Success));
    const std::size_t newline = painted.out.find('\n');
    ASSERT_NE(newline, std::string::npos);
    const std::string first_line = painted.out.substr(0, newline);

    const RunOutcome outcome = runCli({ "--no-config", "exec", "--json", "show_render_backends" });
    ASSERT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_EQ(outcome.err.find(first_line), std::string::npos) << "a format run does not paint the listing";

    const QJsonArray outputs = parseJson(outcome.out).value("outputs").toArray();
    ASSERT_EQ(outputs.size(), 1);
    const QJsonObject rows_output = outputs.at(0).toObject();
    EXPECT_EQ(rows_output.value("name").toString(), QStringLiteral("rows"));
    EXPECT_EQ(rows_output.value("kind").toString(), QStringLiteral("list"));

    const QJsonArray rows = rows_output.value("value").toArray();
    ASSERT_FALSE(rows.isEmpty()) << "the backend plugin is loaded";
    EXPECT_TRUE(rows.at(0).toObject().contains("name"));
    EXPECT_TRUE(rows.at(0).toObject().contains("api")) << "the record keeps the fields apart, not the line's brackets";
}

TEST(CliApplicationTest, AJsonRunAnswersNoCurrentDocumentAsAnAbsentValue)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome none = runCli({ "--no-config", "exec", "--format", "json", "current_document" });
    ASSERT_EQ(none.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_TRUE(parseJson(none.out).value("outputs").toArray().isEmpty())
        << "an empty selection is a legal state: the declared value is absent and the status stays success";

    int              save_calls = 0;
    const RunOutcome with_one   = runCli({ "--no-config", "exec", "--format", "json", "current_document" }, [&save_calls](fw::Application& app) {
        ASSERT_TRUE(installTestDocument(app, true, true, false, save_calls));
    });
    ASSERT_EQ(with_one.code, static_cast<int>(fw::CliExitCode::Success));

    const QJsonArray outputs = parseJson(with_one.out).value("outputs").toArray();
    ASSERT_EQ(outputs.size(), 1);
    const QJsonObject document = outputs.at(0).toObject();
    EXPECT_EQ(document.value("name").toString(), QStringLiteral("document"));
    EXPECT_EQ(document.value("kind").toString(), QStringLiteral("record"));

    const QJsonObject row = document.value("value").toObject();
    EXPECT_EQ(row.value("number").toInt(), 1);
    EXPECT_EQ(row.value("title").toString(), QStringLiteral("Test document"));
    EXPECT_EQ(row.value("type_id").toString(), QStringLiteral("test_document"));
    EXPECT_EQ(row.value("current").toInt(), 1);
    EXPECT_TRUE(row.contains("modified")) << "the row carries the same fields list_documents rows do";
    EXPECT_EQ(row.value("source").toString(), QStringLiteral("test:memory"));
    EXPECT_TRUE(row.contains("path")) << "a non-file source has no file path";
    EXPECT_EQ(row.value("path").toString(), QString());
}

TEST(CliApplicationTest, CurrentDocumentReportsTheFilePathForAFileSource)
{
    QStandardPaths::setTestModeEnabled(true);

    const std::filesystem::path file = std::filesystem::temp_directory_path() / "current_document_source.viewtest";
    int                         save_calls = 0;
    const RunOutcome            outcome =
      runCli({ "--no-config", "exec", "--format", "json", "current_document" }, [&save_calls, &file](fw::Application& app) {
          ASSERT_TRUE(installTestDocument(app, /*has_source=*/true, /*save_succeeds=*/true, /*dirty=*/false, save_calls,
                                          fw::fileSource(file)));
      });
    ASSERT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Success));

    const QJsonArray outputs = parseJson(outcome.out).value("outputs").toArray();
    ASSERT_EQ(outputs.size(), 1);
    const QJsonObject row = outputs.at(0).toObject().value("value").toObject();
    EXPECT_EQ(row.value("source").toString(), QString::fromStdString(fw::sourceText(fw::fileSource(file)).as_std_str()));
    EXPECT_EQ(row.value("path").toString(), QString::fromStdString(vn::String(file.u8string()).as_std_str()));
}

TEST(CliApplicationTest, ListDocumentsReportsTheCurrentDocument)
{
    QStandardPaths::setTestModeEnabled(true);

    int              save_calls = 0;
    const RunOutcome outcome    = runCli({ "--no-config", "exec", "list_documents" }, [&save_calls](fw::Application& app) {
        ASSERT_TRUE(installTestDocument(app, true, true, false, save_calls));
    });
    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Success));

    // One row per open document, in the declared columns: the number switch_document accepts, the title, the type id
    // and the two flags - no hand-drawn `*` marker, because the host owns the drawing now.
    EXPECT_NE(outcome.out.find("NUMBER  TITLE"), std::string::npos) << "the headers are the declared field names";
    EXPECT_NE(outcome.out.find("SOURCE"), std::string::npos) << "the row carries the source and path columns";
    EXPECT_NE(outcome.out.find("PATH"), std::string::npos);
    EXPECT_NE(outcome.out.find("Test document"), std::string::npos);
    EXPECT_NE(outcome.out.find("test_document"), std::string::npos);
    EXPECT_NE(outcome.out.find("test:memory"), std::string::npos);
    EXPECT_EQ(outcome.out.find("1. Test document"), std::string::npos) << "the listing is a table, not numbered prose";
}

TEST(CliApplicationTest, CurrentDocumentReportsTheNumberedCurrentOne)
{
    QStandardPaths::setTestModeEnabled(true);

    int              save_calls = 0;
    const RunOutcome with_one   = runCli({ "--no-config", "exec", "current_document" }, [&save_calls](fw::Application& app) {
        ASSERT_TRUE(installTestDocument(app, true, true, false, save_calls));
    });
    EXPECT_EQ(with_one.code, static_cast<int>(fw::CliExitCode::Success));
    // A single record is its fields, one `name: value` line each - the same shape a caller reads in the JSON document.
    EXPECT_NE(with_one.out.find("document:"), std::string::npos);
    EXPECT_NE(with_one.out.find("  number: 1"), std::string::npos) << "the number switch_document accepts";
    EXPECT_NE(with_one.out.find("  title: Test document"), std::string::npos);
    EXPECT_NE(with_one.out.find("  type_id: test_document"), std::string::npos);
    EXPECT_NE(with_one.out.find("  source: test:memory"), std::string::npos) << "the current document's source";
    EXPECT_NE(with_one.out.find("  path:"), std::string::npos) << "the path field is declared even when it is empty";

    const RunOutcome none = runCli({ "--no-config", "exec", "current_document" });
    EXPECT_EQ(none.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_NE(none.out.find("No document is current"), std::string::npos) << "an empty selection is a message, not a table";
    EXPECT_EQ(none.out.find("document:"), std::string::npos) << "the declared value stays absent";
}

TEST(CliApplicationTest, SwitchDocumentAcceptsTheListedNumberOrATitle)
{
    QStandardPaths::setTestModeEnabled(true);

    int              save_calls = 0;
    const auto       two_documents = [&save_calls](fw::Application& app) {
        ASSERT_TRUE(installTestDocument(app, true, true, false, save_calls));
        ASSERT_NE(app.documentManager()->create(u8"test_document"), nullptr);
    };

    const RunOutcome by_number = runCli({ "--no-config", "exec", "switch_document", "2" }, two_documents);
    EXPECT_EQ(by_number.code, static_cast<int>(fw::CliExitCode::Success));

    const RunOutcome out_of_range = runCli({ "--no-config", "exec", "switch_document", "9" }, two_documents);
    EXPECT_EQ(out_of_range.code, static_cast<int>(fw::CliExitCode::NotApplicable));
    EXPECT_NE(out_of_range.err.find("No document number 9"), std::string::npos);

    int              one_save = 0;
    const RunOutcome by_title = runCli({ "--no-config", "exec", "switch_document", "Test document" }, [&one_save](fw::Application& app) {
        ASSERT_TRUE(installTestDocument(app, true, true, false, one_save));
    });
    EXPECT_EQ(by_title.code, static_cast<int>(fw::CliExitCode::Success));
}

TEST(CliApplicationTest, ACommandNameIsNotATopLevelAction)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome run = runCli({ "--no-config", "list_commands" });
    EXPECT_EQ(run.code, static_cast<int>(fw::CliExitCode::Usage));
    EXPECT_NE(run.err.find("unknown action 'list_commands'"), std::string::npos);
    EXPECT_NE(run.err.find("use 'exec list_commands'"), std::string::npos);
}

TEST(CliApplicationTest, UnknownCommandIsAUsageError)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome outcome = runCli({ "--no-config", "exec", "definitely_not_a_command" });
    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Usage));
    EXPECT_NE(outcome.err.find("is not registered"), std::string::npos);

    const RunOutcome unknown_action = runCli({ "--no-config", "definitely_not_a_command" });
    EXPECT_EQ(unknown_action.code, static_cast<int>(fw::CliExitCode::Usage));
    EXPECT_NE(unknown_action.err.find("unknown action 'definitely_not_a_command'"), std::string::npos);
    EXPECT_NE(unknown_action.err.find("use 'exec definitely_not_a_command'"), std::string::npos);
}

TEST(CliApplicationTest, NonInteractiveCommandWithMissingParametersIsAUsageError)
{
    QStandardPaths::setTestModeEnabled(true);

    // The one-shot run is the NAME entry: it never asks, so a declared command with missing
    // required parameters answers InvalidArguments (the usage exit code) instead of blocking.
    const RunOutcome outcome = runCli({ "--no-config", "--non-interactive", "exec", "test_createbox" });
    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Usage));
    EXPECT_NE(outcome.err.find("--length"), std::string::npos);
}

TEST(CliApplicationTest, MalformedCommandLineIsAUsageError)
{
    QStandardPaths::setTestModeEnabled(true);

    // A command line that does not match the declaration is a caller error (exit 2), not a
    // command that ran and failed (exit 1).
    const RunOutcome outcome = runCli({ "--no-config", "exec", "test_createbox", "--bogus" });
    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Usage));
    EXPECT_NE(outcome.err.find("--bogus"), std::string::npos);
}

TEST(CliApplicationTest, CommandHelpIsSuccess)
{
    QStandardPaths::setTestModeEnabled(true);

    // `--help` as the first argument token is answered by the framework with the generated usage
    // (Success, exit 0) instead of running the command; the declaration is read, not the instance.
    const RunOutcome outcome = runCli({ "--no-config", "exec", "test_createbox", "--help" });
    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_NE(outcome.out.find("usage: test_createbox"), std::string::npos);
    EXPECT_NE(outcome.out.find("<length:number>"), std::string::npos);
    EXPECT_NE(outcome.out.find("corners"), std::string::npos) << "usage 要列出每个参数集";
    EXPECT_NE(outcome.out.find("arguments:"), std::string::npos) << "the positional table follows the usage";
    EXPECT_NE(outcome.out.find("按长宽高"), std::string::npos) << "the declared description is the row's text";
}

TEST(CliApplicationTest, HelpCommandAnswersTheSameTextAsTheHelpOption)
{
    QStandardPaths::setTestModeEnabled(true);

    // `exec help <command>` is a host query on the NAME entry, so a one-shot call reaches the same generated text as
    // `<command> --help`; it never instantiates the command. The `help` ACTION answers about actions instead.
    const RunOutcome viaQuery = runCli({ "--no-config", "exec", "help", "test_createbox" });
    const RunOutcome viaFlag  = runCli({ "--no-config", "exec", "test_createbox", "--help" });
    EXPECT_EQ(viaQuery.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_EQ(viaFlag.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_EQ(viaQuery.out, viaFlag.out);

    const RunOutcome shortFlag = runCli({ "--no-config", "exec", "test_createbox", "-h" });
    EXPECT_EQ(shortFlag.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_EQ(shortFlag.out, viaFlag.out);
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

    const RunOutcome command = runCli({ "--no-config", "--no-plugins", "exec", "list_commands" });
    EXPECT_EQ(command.code, static_cast<int>(fw::CliExitCode::Usage));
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

TEST(CliApplicationTest, SaveConfigWritesOnExit)
{
    QStandardPaths::setTestModeEnabled(true);

    QTemporaryDir temp;
    ASSERT_TRUE(temp.isValid());
    const std::filesystem::path file = std::filesystem::path(temp.path().toStdString()) / "config.json";
    const std::string original       = "{\n  \"general\": { \"language\": { \"type\": \"string\", \"value\": \"en\" } }\n}\n";
    writeFile(file, original);

    const RunOutcome outcome =
        runCli({ String(u8"--config"), String(file.u8string()), String(u8"--save-config"), String(u8"exec"),
                 String(u8"list_commands") });
    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_NE(readFile(file), original);
}

TEST(CliApplicationTest, CreateDocumentCreatesAndSelectsTheType)
{
    QStandardPaths::setTestModeEnabled(true);

    // Success is the command's own answer that create() and setCurrent() both happened: demo_plugin registers a
    // creatable type and this is the console shape of the GUI's --open <type-id>.
    const RunOutcome outcome = runCli({ "--no-config", "exec", "create_document", "demo" });

    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Success)) << outcome.err;
}

TEST(CliApplicationTest, CreateDocumentUnknownTypeNamesWhatIsRegistered)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome outcome = runCli({ "--no-config", "exec", "create_document", "definitely_not_a_type" });

    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Failed));
    EXPECT_NE(outcome.err.find("definitely_not_a_type"), std::string::npos);
    EXPECT_NE(outcome.err.find("demo"), std::string::npos) << "the refusal lists the types that ARE registered";
}

TEST(CliApplicationTest, SaveDocumentWithoutADocumentIsNotApplicable)
{
    QStandardPaths::setTestModeEnabled(true);

    // NeedsDocument refuses before the body: an explanation (exit 3), not a failure (exit 1).
    const RunOutcome outcome = runCli({ "--no-config", "exec", "save_document" });

    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::NotApplicable));
    EXPECT_NE(outcome.err.find("needs an open document"), std::string::npos);
}

TEST(CliApplicationTest, SaveDocumentWithoutASourceIsNotApplicable)
{
    QStandardPaths::setTestModeEnabled(true);
    int save_calls = 0;

    const RunOutcome outcome = runCli({ "--no-config", "exec", "save_document" }, [&save_calls](fw::Application& app) {
        ASSERT_TRUE(installTestDocument(app, /*has_source=*/false, /*save_succeeds=*/true, /*dirty=*/true, save_calls));
    });

    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::NotApplicable));
    EXPECT_NE(outcome.err.find("no source"), std::string::npos);
    EXPECT_EQ(save_calls, 0) << "the type was never asked to write a source it does not have";
}

TEST(CliApplicationTest, SaveDocumentWritesTheDocument)
{
    QStandardPaths::setTestModeEnabled(true);
    int save_calls = 0;

    const RunOutcome outcome = runCli({ "--no-config", "exec", "save_document" }, [&save_calls](fw::Application& app) {
        ASSERT_TRUE(installTestDocument(app, /*has_source=*/true, /*save_succeeds=*/true, /*dirty=*/true, save_calls));
    });

    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Success)) << outcome.err;
    EXPECT_EQ(save_calls, 1) << "the command called Document::save() on the dispatch target";
}

TEST(CliApplicationTest, SaveDocumentReportsAWriteFailure)
{
    QStandardPaths::setTestModeEnabled(true);
    int save_calls = 0;

    const RunOutcome outcome = runCli({ "--no-config", "exec", "save_document" }, [&save_calls](fw::Application& app) {
        ASSERT_TRUE(installTestDocument(app, /*has_source=*/true, /*save_succeeds=*/false, /*dirty=*/true, save_calls));
    });

    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Failed));
    EXPECT_NE(outcome.err.find("could not be saved"), std::string::npos);
    EXPECT_EQ(save_calls, 1);
}

TEST(CliApplicationTest, SaveDocumentAsWithoutASaveFormatIsNotApplicable)
{
    QStandardPaths::setTestModeEnabled(true);
    int save_as_calls = 0;

    // 类型没声明保存格式：没有可问的问题，也不该去问（NotApplicable 而不是 Failed）。
    const RunOutcome outcome = runCli({ "--no-config", "exec", "save_document_as" }, [&save_as_calls](fw::Application& app) {
        ASSERT_TRUE(installSaveAsDocument(app, {}, save_as_calls));
    });

    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::NotApplicable));
    EXPECT_NE(outcome.err.find("cannot be saved to a file"), std::string::npos);
    EXPECT_EQ(save_as_calls, 0) << "没有格式就没有问，更没写";
}

TEST(CliApplicationTest, SaveDocumentAsIsCancelledWhenNoFileIsChosen)
{
    QStandardPaths::setTestModeEnabled(true);
    int save_as_calls = 0;

    // --non-interactive：宿主声明没人能答，读取直接拒绝而不是把命令挂在 stdin 上。
    const RunOutcome outcome =
      runCli({ "--no-config", "--non-interactive", "exec", "save_document_as" }, [&save_as_calls](fw::Application& app) {
          ASSERT_TRUE(installSaveAsDocument(app, { vn::String(u8"vdevpkg") }, save_as_calls));
      });

    EXPECT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Cancelled));
    EXPECT_NE(outcome.err.find("no file was chosen"), std::string::npos);
    EXPECT_EQ(save_as_calls, 0) << "没选文件就不写：文档的来源和脏标记原样留着";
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

    fw::DocumentManager* const documents = app->documentManager();
    ASSERT_NE(documents, nullptr);
    EXPECT_TRUE(fw::cliReplQuitRefusal(*documents).empty()) << "no open document blocks anything";

    int save_calls = 0;
    ASSERT_TRUE(installTestDocument(*app, /*has_source=*/true, /*save_succeeds=*/true, /*dirty=*/true, save_calls));

    const String refusal = fw::cliReplQuitRefusal(*documents);
    EXPECT_FALSE(refusal.empty());
    EXPECT_NE(refusal.as_std_str().find("Test document"), std::string::npos);
    EXPECT_NE(refusal.as_std_str().find("test_document"), std::string::npos);
}

TEST(CliApplicationTest, ListCommandsShowsTheDocumentCommands)
{
    QStandardPaths::setTestModeEnabled(true);

    const RunOutcome outcome = runCli({ "--no-config", "list-commands" });

    ASSERT_EQ(outcome.code, static_cast<int>(fw::CliExitCode::Success));
    EXPECT_NE(outcome.out.find("create_document"), std::string::npos);
    EXPECT_NE(outcome.out.find("save_document"), std::string::npos);
    EXPECT_NE(outcome.out.find("save_document_as"), std::string::npos)
      << "a document that was created has nowhere to be written back to, so the save-as is part of the set";
    EXPECT_NE(outcome.out.find("usage: create_document <type:text>"), std::string::npos)
        << "the generated usage comes from the declared parameter";
}
