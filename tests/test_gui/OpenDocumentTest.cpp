// The shell's one open flow (`open_document`): it takes or asks for a source and opens it through a registered format
// of a document type (`appfw-document-model.md` 2.12, F10, T15). The cases drive the real command over the suite's
// application, with types and formats they register themselves: the file-first suffix resolution (no type named), the
// type-scoped resolution (a type named) and the explicit-format door for a source with no file suffix.

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#include <QApplication>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLineEdit>
#include <QPushButton>
#include <QWidget>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/ContentDocument.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/gui/VisualUserIO.hpp>

#include "commands/OpenDocumentCommand.hpp"

namespace
{

/// The payload the open-source test type's format reads and its opener accepts.
struct OpenSourcePayload final : public vn::Object {
    VN_OBJECT_META_DECL;

    vn::String title;
};

VN_OBJECT_META_IMPL(OpenSourcePayload, vn::Object)

/// A minimal content document for the open-source cases.
class OpenSourceDocument final : public vn::appfw::ContentDocument {
  public:
    OpenSourceDocument(vn::String type_id, vn::String title)
      : type_id_(std::move(type_id))
      , title_(std::move(title))
    {}

    vn::String typeId() const override
    {
        return type_id_;
    }

    vn::String title() const override
    {
        return title_;
    }

  private:
    vn::String type_id_;
    vn::String title_;
};

/**
 * @brief Registers one test type whose opener accepts OpenSourcePayload, on the application's document manager.
 */
bool registerOpenSourceType(vn::appfw::DocumentManager& documents, const char8_t* type_id)
{
    vn::appfw::DocumentTypeRegistration type;
    type.type_id = type_id;
    type.content = [](const vn::appfw::Document&) -> std::unique_ptr<vn::Object> {
        return std::make_unique<OpenSourcePayload>();
    };
    if (!documents.registerType(type)) {
        return false;
    }
    const vn::String id(type_id);
    return documents.registerOpener<OpenSourcePayload>({
      .type_id = id,
      .open    = [id](const OpenSourcePayload& payload) -> std::unique_ptr<vn::appfw::Document> {
          return std::make_unique<OpenSourceDocument>(id, payload.title);
      },
    });
}

/**
 * @brief Registers one format of a test type whose read returns a title derived from the source's address.
 */
bool registerOpenSourceFormat(vn::appfw::DocumentManager& documents, const char8_t* type_id, const char8_t* name,
                              const char8_t* suffix)
{
    vn::appfw::DocumentFormatRegistration format;
    format.type_id = type_id;
    format.name    = name;
    if (suffix != nullptr) {
        format.extensions = { vn::String(suffix) };
    }
    format.read = [](const vn::appfw::DocumentSource& source, const vn::appfw::CommandArguments&, vn::progress::ProgressRange) -> std::unique_ptr<vn::Object> {
        auto payload   = std::make_unique<OpenSourcePayload>();
        payload->title = source.address;
        return payload;
    };
    return documents.registerFormat(format);
}

/**
 * @brief Registers the shell's open flow command on the suite's command manager (replacing a previous registration).
 */
bool registerOpenSourceCommand(vn::appfw::CommandManager& commands)
{
    static_cast<void>(commands.unregisterCommand(vn::String(u8"open_document")));
    return commands.registerCommand<vn::app_shell::OpenDocumentCommand>(vn::String(u8"open_document"));
}

/**
 * @brief Executes `open_document` with the values given (each one optional) on the suite's command manager.
 */
vn::appfw::CommandResult runOpen(const vn::appfw::Application& app, const vn::String& type_id = {},
                                 const vn::String& format = {}, const vn::String& input = {})
{
    std::vector<std::pair<vn::String, vn::appfw::CommandValue>> values;
    if (!type_id.empty()) {
        values.emplace_back(vn::String(u8"type"), vn::appfw::CommandValue(type_id));
    }
    if (!format.empty()) {
        values.emplace_back(vn::String(u8"format"), vn::appfw::CommandValue(format));
    }
    if (!input.empty()) {
        values.emplace_back(vn::String(u8"input"), vn::appfw::CommandValue(input));
    }
    vn::appfw::CommandArguments arguments = vn::appfw::CommandArguments::fromValues(std::move(values));
    vn::appfw::CommandTarget    target;
    return vn::appfw::MainThreadDispatcher::runToCompletion(
      app.commandManager()->executeCommandAsync(vn::String(u8"open_document"), arguments, target));
}

} // namespace

TEST(OpenDocumentTest, AReadableFormatReachesTheOpenCommandAndSelectsTheDocument)
{
    auto* app = vn::appfw::Application::current();
    ASSERT_NE(app, nullptr);
    auto* documents = app->documentManager();
    auto* commands  = app->commandManager();
    ASSERT_NE(documents, nullptr);
    ASSERT_NE(commands, nullptr);

    constexpr char8_t kType[] = u8"open_source_test";
    ASSERT_TRUE(registerOpenSourceType(*documents, kType));
    ASSERT_TRUE(registerOpenSourceFormat(*documents, kType, u8"tpkg", u8"tpkg"));
    ASSERT_TRUE(registerOpenSourceCommand(*commands));

    const std::filesystem::path path(u8"/tmp/open_source_fixture.tpkg");
    const vn::appfw::CommandResult result =
      runOpen(*app, vn::String(kType), {}, vn::appfw::sourceText(vn::appfw::fileSource(path)));

    ASSERT_EQ(vn::appfw::CommandStatus::Success, result.status()) << result.message().as_std_str();

    vn::appfw::Document* document = documents->current();
    ASSERT_NE(document, nullptr) << "the command selects the opened document";
    EXPECT_EQ(document->typeId(), vn::String(kType));
    EXPECT_EQ(document->format(), vn::String(u8"tpkg")) << "the opening format is recorded on the document";
    EXPECT_TRUE(document->source() == vn::appfw::fileSource(path));
    EXPECT_EQ(document->title(), vn::String(vn::appfw::fileSource(path).address))
      << "the format's read built the payload the type's opener turned into the document";

    ASSERT_TRUE(result.output<vn::String>(u8"document").has_value());
    EXPECT_EQ(*result.output<vn::String>(u8"document"), document->title());
    ASSERT_TRUE(result.output<vn::String>(u8"type").has_value());
    EXPECT_EQ(*result.output<vn::String>(u8"type"), vn::String(kType));

    ASSERT_TRUE(documents->close(document).isClosed());
    static_cast<void>(commands->unregisterCommand(vn::String(u8"open_document")));
}

TEST(OpenDocumentTest, AFileSuffixAloneSelectsTheTypeAndFormat)
{
    auto* app = vn::appfw::Application::current();
    ASSERT_NE(app, nullptr);
    auto* documents = app->documentManager();
    auto* commands  = app->commandManager();
    ASSERT_NE(documents, nullptr);
    ASSERT_NE(commands, nullptr);

    constexpr char8_t kType[] = u8"open_source_auto";
    ASSERT_TRUE(registerOpenSourceType(*documents, kType));
    ASSERT_TRUE(registerOpenSourceFormat(*documents, kType, u8"osauto", u8"osauto"));
    ASSERT_TRUE(registerOpenSourceCommand(*commands));

    // No type and no format named: the file suffix selects the one format that claims it (app-wide uniqueness).
    const std::filesystem::path path(u8"/tmp/open_source_fixture.osauto");
    const vn::appfw::CommandResult result =
      runOpen(*app, {}, {}, vn::appfw::sourceText(vn::appfw::fileSource(path)));

    ASSERT_EQ(vn::appfw::CommandStatus::Success, result.status()) << result.message().as_std_str();

    vn::appfw::Document* document = documents->current();
    ASSERT_NE(document, nullptr);
    EXPECT_EQ(document->typeId(), vn::String(kType)) << "the suffix named the type";
    EXPECT_EQ(document->format(), vn::String(u8"osauto")) << "and the format";
    EXPECT_TRUE(document->source() == vn::appfw::fileSource(path));
    ASSERT_TRUE(result.output<vn::String>(u8"document").has_value());
    EXPECT_EQ(*result.output<vn::String>(u8"document"), document->title());
    ASSERT_TRUE(result.output<vn::String>(u8"type").has_value());
    EXPECT_EQ(*result.output<vn::String>(u8"type"), vn::String(kType));

    ASSERT_TRUE(documents->close(document).isClosed());
    static_cast<void>(commands->unregisterCommand(vn::String(u8"open_document")));
}

TEST(OpenDocumentTest, ANamedFormatOpensASourceWithNoFileSuffix)
{
    auto* app = vn::appfw::Application::current();
    ASSERT_NE(app, nullptr);
    auto* documents = app->documentManager();
    auto* commands  = app->commandManager();
    ASSERT_NE(documents, nullptr);
    ASSERT_NE(commands, nullptr);

    constexpr char8_t kType[] = u8"open_source_named";
    ASSERT_TRUE(registerOpenSourceType(*documents, kType));
    // A readable format with NO file suffix: it takes no part in the suffix table and is named by `format`.
    ASSERT_TRUE(registerOpenSourceFormat(*documents, kType, u8"memfmt", nullptr));
    ASSERT_TRUE(registerOpenSourceCommand(*commands));

    // The named format is the selector: the source's scheme is handed to the format's read, which accepts it.
    const vn::appfw::CommandResult result =
      runOpen(*app, vn::String(kType), vn::String(u8"memfmt"), vn::String(u8"mem:0x1234"));
    ASSERT_EQ(vn::appfw::CommandStatus::Success, result.status()) << result.message().as_std_str();

    vn::appfw::Document* document = documents->current();
    ASSERT_NE(document, nullptr);
    EXPECT_EQ(document->typeId(), vn::String(kType));
    EXPECT_EQ(document->format(), vn::String(u8"memfmt"));
    EXPECT_EQ(document->title(), vn::String(u8"0x1234")) << "the format's read built the payload from the memory source";
    EXPECT_EQ(document->source().scheme, vn::String(u8"mem"));

    // A format name is unique within its type: naming a format without a type is refused.
    const vn::appfw::CommandResult no_type = runOpen(*app, {}, vn::String(u8"memfmt"), vn::String(u8"mem:0x1234"));
    EXPECT_EQ(vn::appfw::CommandStatus::Failed, no_type.status());
    EXPECT_NE(no_type.message().find(vn::String(u8"type")), vn::String::npos);

    // An unknown format of a registered type is refused naming the format.
    const vn::appfw::CommandResult unknown_format =
      runOpen(*app, vn::String(kType), vn::String(u8"absent"), vn::String(u8"mem:0x1234"));
    EXPECT_EQ(vn::appfw::CommandStatus::Failed, unknown_format.status());
    EXPECT_NE(unknown_format.message().find(vn::String(u8"absent")), vn::String::npos);

    // A type whose readable formats declare no file suffix has no file open flow (and no suffix to resolve).
    const vn::appfw::CommandResult no_suffix_flow = runOpen(*app, vn::String(kType), {}, vn::String(u8"mem:0x1234"));
    EXPECT_EQ(vn::appfw::CommandStatus::Failed, no_suffix_flow.status());
    EXPECT_NE(no_suffix_flow.message().find(vn::String(kType)), vn::String::npos);

    ASSERT_TRUE(documents->close(document).isClosed());
    static_cast<void>(commands->unregisterCommand(vn::String(u8"open_document")));
}

TEST(OpenDocumentTest, AnUnknownSuffixANonFileSchemeAndATypeWithoutOpenFlowAreRefused)
{
    auto* app = vn::appfw::Application::current();
    ASSERT_NE(app, nullptr);
    auto* documents = app->documentManager();
    auto* commands  = app->commandManager();
    ASSERT_NE(documents, nullptr);
    ASSERT_NE(commands, nullptr);

    constexpr char8_t kType[]  = u8"open_source_refusal";
    constexpr char8_t kNoFlow[] = u8"open_source_noflow";
    ASSERT_TRUE(registerOpenSourceType(*documents, kType));
    ASSERT_TRUE(registerOpenSourceFormat(*documents, kType, u8"abc", u8"abc"));
    // A type whose only readable format has no file suffix: it has no file open flow.
    ASSERT_TRUE(registerOpenSourceType(*documents, kNoFlow));
    ASSERT_TRUE(registerOpenSourceFormat(*documents, kNoFlow, u8"memory", nullptr));
    ASSERT_TRUE(registerOpenSourceCommand(*commands));

    // An unknown suffix: the refusal names both the suffix and the type's readable suffixes.
    const vn::appfw::CommandResult unknown = runOpen(*app, vn::String(kType), {}, u8"file:/tmp/notes.bogus");
    EXPECT_EQ(vn::appfw::CommandStatus::Failed, unknown.status());
    EXPECT_NE(unknown.message().find(vn::String(u8".bogus")), vn::String::npos);
    EXPECT_NE(unknown.message().find(vn::String(u8".abc")), vn::String::npos) << "the sentence names the readable suffixes";
    EXPECT_EQ(documents->current(), nullptr) << "a refusal opens nothing";

    // An unknown suffix with NO type named: the refusal names the readable suffixes of every registered type.
    const vn::appfw::CommandResult global_unknown = runOpen(*app, {}, {}, u8"file:/tmp/notes.bogus");
    EXPECT_EQ(vn::appfw::CommandStatus::Failed, global_unknown.status());
    EXPECT_NE(global_unknown.message().find(vn::String(u8".bogus")), vn::String::npos);
    EXPECT_NE(global_unknown.message().find(vn::String(u8".abc")), vn::String::npos);

    // A file name with no suffix: refused the same way, naming the readable suffixes.
    const vn::appfw::CommandResult no_suffix = runOpen(*app, vn::String(kType), {}, u8"file:/tmp/noextension");
    EXPECT_EQ(vn::appfw::CommandStatus::Failed, no_suffix.status());
    EXPECT_NE(no_suffix.message().find(vn::String(u8".abc")), vn::String::npos);

    // A non-file scheme without a named format: refused naming the scheme (no format is guessed).
    const vn::appfw::CommandResult remote = runOpen(*app, vn::String(kType), {}, u8"ftp:server/cube.abc");
    EXPECT_EQ(vn::appfw::CommandStatus::Failed, remote.status());
    EXPECT_NE(remote.message().find(vn::String(u8"ftp")), vn::String::npos);

    // A type with no readable format having a file suffix has no file open flow.
    const vn::appfw::CommandResult no_flow = runOpen(*app, vn::String(kNoFlow), {}, u8"file:/tmp/anything.abc");
    EXPECT_EQ(vn::appfw::CommandStatus::Failed, no_flow.status());
    EXPECT_NE(no_flow.message().find(vn::String(kNoFlow)), vn::String::npos);

    // An unregistered type is refused naming it.
    const vn::appfw::CommandResult unknown_type = runOpen(*app, u8"open_source_absent", {}, u8"file:/tmp/a.abc");
    EXPECT_EQ(vn::appfw::CommandStatus::Failed, unknown_type.status());
    EXPECT_NE(unknown_type.message().find(vn::String(u8"open_source_absent")), vn::String::npos);

    static_cast<void>(commands->unregisterCommand(vn::String(u8"open_document")));
}

namespace
{

/// Restores VisualUserIO interactivity when a case changes it.
class InteractiveGuard {
  public:
    explicit InteractiveGuard(vn::appfw::gui::VisualUserIO* io)
      : io_(io)
      , previous_(io != nullptr && io->isInteractive())
    {
        if (io_ != nullptr) {
            io_->setNonInteractive(false);
        }
    }

    ~InteractiveGuard()
    {
        if (io_ != nullptr) {
            io_->setNonInteractive(!previous_);
        }
    }

  private:
    vn::appfw::gui::VisualUserIO* io_;
    bool                          previous_;
};

/// Finds the generated read-parameter form currently shown (its Double rows are two QLineEdit fields).
QDialog* findParameterDialog()
{
    for (QWidget* widget : QApplication::allWidgets()) {
        auto* dialog = qobject_cast<QDialog*>(widget);
        if (dialog == nullptr || !dialog->isVisible()) {
            continue;
        }
        if (dialog->findChildren<QLineEdit*>().size() == 2) {
            return dialog;
        }
    }
    return nullptr;
}

/// Pumps events and posted calls until @p ready or the timeout expires.
bool pumpUntilTrue(const std::function<bool()>& ready)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!ready() && std::chrono::steady_clock::now() < deadline) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (auto* app = vn::appfw::Application::current(); app != nullptr) {
            app->mainThreadDispatcher()->deliverPostedCalls();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return ready();
}

/// Clicks the form's OK button, which runs CommandParameterDialog::confirm().
void acceptDialog(QDialog* dialog)
{
    if (auto* box = dialog->findChild<QDialogButtonBox*>(); box != nullptr) {
        if (QPushButton* ok = box->button(QDialogButtonBox::Ok); ok != nullptr) {
            ok->click();
            return;
        }
    }
    for (QPushButton* button : dialog->findChildren<QPushButton*>()) {
        if (button->isDefault()) {
            button->click();
            return;
        }
    }
    dialog->accept();
}

/// One format with two optional Double read parameters and typed defaults, recording what its read received.
struct ReadParameterCalls {
    double alpha = 0.0;
    double beta  = 0.0;
    int    reads = 0;
};

bool registerReadParameterFormat(vn::appfw::DocumentManager& documents, const char8_t* type_id, const char8_t* name,
                                const char8_t* suffix, std::shared_ptr<ReadParameterCalls> calls,
                                const bool required_alpha = false)
{
    vn::appfw::DocumentFormatRegistration format;
    format.type_id = type_id;
    format.name    = name;
    if (suffix != nullptr) {
        format.extensions = { vn::String(suffix) };
    }

    vn::appfw::CommandParameter alpha;
    alpha.name          = u8"alpha";
    alpha.kind          = vn::appfw::CommandParameterKind::Double;
    alpha.required      = required_alpha;
    if (!required_alpha) {
        alpha.default_value = vn::appfw::CommandValue(1.0);
    }
    vn::appfw::CommandParameter beta;
    beta.name          = u8"beta";
    beta.kind          = vn::appfw::CommandParameterKind::Double;
    beta.default_value = vn::appfw::CommandValue(2.0);
    format.read_parameters.is_default = true;
    format.read_parameters.parameters = { alpha, beta };
    if (!required_alpha) {
        format.read_defaults = [] {
            return vn::appfw::CommandArguments::fromValues({
              { vn::String(u8"alpha"), vn::appfw::CommandValue(1.25) },
              { vn::String(u8"beta"), vn::appfw::CommandValue(2.25) },
            });
        };
    }
    format.read = [calls](const vn::appfw::DocumentSource& source, const vn::appfw::CommandArguments& values,
                          vn::progress::ProgressRange) -> std::unique_ptr<vn::Object> {
        ++calls->reads;
        calls->alpha = values.value<double>(u8"alpha").value_or(0.0);
        calls->beta  = values.value<double>(u8"beta").value_or(0.0);
        auto payload   = std::make_unique<OpenSourcePayload>();
        payload->title = source.address;
        return payload;
    };
    return documents.registerFormat(format);
}

} // namespace

// Interactive open_document: after the source and format resolve, the generated read-parameter form pre-fills the
// provider defaults; accepting passes those values to the reader, cancelling opens nothing.
TEST(OpenDocumentTest, ReadParametersArePromptedAfterFileSelectionAndCancelledCleanly)
{
    auto* app = vn::appfw::Application::current();
    ASSERT_NE(app, nullptr);
    auto* documents = app->documentManager();
    auto* commands  = app->commandManager();
    auto* io        = vn::obj_cast<vn::appfw::gui::VisualUserIO>(app->userIO());
    ASSERT_NE(documents, nullptr);
    ASSERT_NE(commands, nullptr);
    ASSERT_NE(io, nullptr);
    InteractiveGuard interactive(io);

    constexpr char8_t kType[] = u8"open_read_parameters_prompt";
    ASSERT_TRUE(registerOpenSourceType(*documents, kType));
    auto calls = std::make_shared<ReadParameterCalls>();
    ASSERT_TRUE(registerReadParameterFormat(*documents, kType, u8"paramfmt", u8"oparp", calls));
    ASSERT_TRUE(registerOpenSourceCommand(*commands));

    const std::filesystem::path path(u8"/tmp/open_parameter_fixture.oparp");
    const vn::String            input = vn::appfw::sourceText(vn::appfw::fileSource(path));

    std::optional<vn::appfw::CommandResult> result;
    std::atomic<bool>                       finished{ false };
    std::thread runner([&] {
        result = runOpen(*app, {}, {}, input);
        finished.store(true);
    });

    QDialog* dialog = nullptr;
    ASSERT_TRUE(pumpUntilTrue([&] {
        dialog = findParameterDialog();
        return dialog != nullptr;
    })) << "the read-parameter form must appear after the source resolves";
    const QList<QLineEdit*> fields = dialog->findChildren<QLineEdit*>();
    ASSERT_EQ(fields.size(), 2);
    EXPECT_EQ(fields[0]->text(), QStringLiteral("1.25")) << "defaults provider pre-fills the form";
    EXPECT_EQ(fields[1]->text(), QStringLiteral("2.25"));
    fields[0]->setText(QStringLiteral("3.5"));
    fields[1]->setText(QStringLiteral("4.5"));
    acceptDialog(dialog);
    ASSERT_TRUE(pumpUntilTrue([&] { return finished.load(); })) << "open_document did not complete";
    runner.join();

    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->status(), vn::appfw::CommandStatus::Success) << result->message().as_std_str();
    EXPECT_EQ(calls->reads, 1);
    EXPECT_DOUBLE_EQ(calls->alpha, 3.5) << "the accepted dialog values are what the reader receives";
    EXPECT_DOUBLE_EQ(calls->beta, 4.5);
    vn::appfw::Document* document = documents->current();
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(documents->close(document).isClosed());
    EXPECT_EQ(documents->current(), nullptr);

    // A second open cancelled at the parameter form installs no document and never calls the reader.
    finished.store(false);
    std::thread cancelled_runner([&] {
        result = runOpen(*app, {}, {}, input);
        finished.store(true);
    });
    dialog = nullptr;
    ASSERT_TRUE(pumpUntilTrue([&] {
        dialog = findParameterDialog();
        return dialog != nullptr;
    }));
    dialog->reject();
    ASSERT_TRUE(pumpUntilTrue([&] { return finished.load(); }));
    cancelled_runner.join();
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->status(), vn::appfw::CommandStatus::Cancelled);
    EXPECT_EQ(calls->reads, 1) << "a cancelled prompt must not read";
    EXPECT_EQ(documents->current(), nullptr);

    static_cast<void>(commands->unregisterCommand(vn::String(u8"open_document")));
}

// A non-interactive host does not ask: optional defaults resolve silently, while a missing required parameter refuses
// before the reader runs.
TEST(OpenDocumentTest, NonInteractiveOpenUsesReadDefaultsWithoutPrompting)
{
    auto* app = vn::appfw::Application::current();
    ASSERT_NE(app, nullptr);
    auto* documents = app->documentManager();
    auto* commands  = app->commandManager();
    auto* io        = vn::obj_cast<vn::appfw::gui::VisualUserIO>(app->userIO());
    ASSERT_NE(documents, nullptr);
    ASSERT_NE(commands, nullptr);
    ASSERT_NE(io, nullptr);
    InteractiveGuard interactive(io);
    io->setNonInteractive(true);

    constexpr char8_t kType[] = u8"open_read_parameters_noninteractive";
    ASSERT_TRUE(registerOpenSourceType(*documents, kType));
    auto calls = std::make_shared<ReadParameterCalls>();
    ASSERT_TRUE(registerReadParameterFormat(*documents, kType, u8"quietfmt", u8"oqet", calls));
    ASSERT_TRUE(registerOpenSourceCommand(*commands));

    const std::filesystem::path path(u8"/tmp/open_parameter_noninteractive.oqet");
    const vn::String            input = vn::appfw::sourceText(vn::appfw::fileSource(path));
    const vn::appfw::CommandResult result = runOpen(*app, {}, {}, input);
    ASSERT_EQ(vn::appfw::CommandStatus::Success, result.status()) << result.message().as_std_str();
    EXPECT_EQ(calls->reads, 1);
    EXPECT_DOUBLE_EQ(calls->alpha, 1.25);
    EXPECT_DOUBLE_EQ(calls->beta, 2.25);
    EXPECT_EQ(findParameterDialog(), nullptr) << "a non-interactive host never shows the form";
    vn::appfw::Document* document = documents->current();
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(documents->close(document).isClosed());

    // A required parameter with no default refuses in a non-interactive host before any read runs.
    constexpr char8_t kRequiredType[] = u8"open_read_parameters_required";
    ASSERT_TRUE(registerOpenSourceType(*documents, kRequiredType));
    auto required_calls = std::make_shared<ReadParameterCalls>();
    ASSERT_TRUE(registerReadParameterFormat(*documents, kRequiredType, u8"reqfmt", u8"oqer", required_calls, true));
    const vn::appfw::CommandResult refused =
      runOpen(*app, {}, {}, vn::appfw::sourceText(vn::appfw::fileSource(std::filesystem::path(u8"/tmp/open_required.oqer"))));
    EXPECT_EQ(vn::appfw::CommandStatus::Failed, refused.status());
    EXPECT_NE(refused.message().find(vn::String(u8"--alpha")), vn::String::npos);
    EXPECT_EQ(required_calls->reads, 0);
    EXPECT_EQ(documents->current(), nullptr);

    static_cast<void>(commands->unregisterCommand(vn::String(u8"open_document")));
}
