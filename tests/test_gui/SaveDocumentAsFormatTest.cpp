// The shell's save-as flow against the format registry (`save_document_as`, appfw-document-model.md 2.6, 2.12, F10,
// T16): the dialog's named filters are the type's writable formats with a file suffix, the recorded format first; the
// picked path's suffix is the one selector; a successful write records source + format and enters the recent list.
//
// The case drives the real command over the suite's application and answers the console prompt through the console
// panel, the same way UserIOTest drives a UserIO read.

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <QPlainTextEdit>
#include <QString>
#include <QWidget>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/ContentDocument.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/RecentDocuments.hpp>
#include <vine/appfw/gui/ConsolePanel.hpp>
#include <vine/appfw/gui/VisualUserIO.hpp>

#include "commands/SaveDocumentAsCommand.hpp"

namespace
{

struct SaveAsFormatPayload final : public vn::Object {
    VN_OBJECT_META_DECL;

    vn::String title;
};

VN_OBJECT_META_IMPL(SaveAsFormatPayload, vn::Object)

class SaveAsFormatDocument final : public vn::appfw::ContentDocument {
  public:
    SaveAsFormatDocument(vn::String type_id, vn::String title)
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

struct SaveAsFormatCalls {
    int writes_one = 0;
    int writes_two = 0;
};

} // namespace

TEST(SaveDocumentAsFormatTest, ThePromptListsTheWritableFormatsRecordedFirstAndTheChosenSuffixSelectsTheFormat)
{
    auto* app = vn::appfw::Application::current();
    ASSERT_NE(app, nullptr);
    auto* documents = app->documentManager();
    auto* commands  = app->commandManager();
    auto* recent    = app->recentDocuments();
    ASSERT_NE(documents, nullptr);
    ASSERT_NE(commands, nullptr);
    ASSERT_NE(recent, nullptr);

    recent->clear();

    constexpr char8_t kType[] = u8"save_as_format_test";
    auto calls = std::make_shared<SaveAsFormatCalls>();

    vn::appfw::DocumentTypeRegistration type;
    type.type_id = kType;
    type.content = [](const vn::appfw::Document& document) -> std::unique_ptr<vn::Object> {
        auto payload   = std::make_unique<SaveAsFormatPayload>();
        payload->title = document.title();
        return payload;
    };
    ASSERT_TRUE(documents->registerType(type));
    ASSERT_TRUE(documents->registerOpener<SaveAsFormatPayload>({
      .type_id = vn::String(kType),
      .open    = [](const SaveAsFormatPayload& payload) -> std::unique_ptr<vn::appfw::Document> {
          return std::make_unique<SaveAsFormatDocument>(u8"save_as_format_test", payload.title);
      },
    }));

    // "two" is registered FIRST (writable only); "one" is second and readable + writable, so a document opened through
    // it records format "one" and the dialog must offer "one" FIRST (the recorded format leads).
    vn::appfw::DocumentFormatRegistration two;
    two.type_id    = kType;
    two.name       = u8"two";
    two.extensions = { vn::String(u8"two") };
    two.write      = [calls](const vn::Object&, const vn::appfw::DocumentSource&) {
        ++calls->writes_two;
        return true;
    };
    ASSERT_TRUE(documents->registerFormat(two));

    vn::appfw::DocumentFormatRegistration one;
    one.type_id    = kType;
    one.name       = u8"one";
    one.extensions = { vn::String(u8"one") };
    one.read       = [](const vn::appfw::DocumentSource& source, const vn::appfw::CommandArguments&, vn::progress::ProgressRange) -> std::unique_ptr<vn::Object> {
        auto payload   = std::make_unique<SaveAsFormatPayload>();
        payload->title = source.address;
        return payload;
    };
    one.write = [calls](const vn::Object&, const vn::appfw::DocumentSource&) {
        ++calls->writes_one;
        return true;
    };
    ASSERT_TRUE(documents->registerFormat(one));

    vn::appfw::Document* document = documents->openFormat(kType, u8"one", vn::appfw::DocumentSource{ u8"file", u8"/tmp/save_as_source.one" });
    ASSERT_NE(document, nullptr);
    ASSERT_EQ(document->format(), vn::String(u8"one"));

    auto* io = vn::obj_cast<vn::appfw::gui::VisualUserIO>(app->userIO());
    ASSERT_NE(io, nullptr);
    vn::appfw::gui::ConsolePanel panel;
    io->setConsolePanel(&panel);

    static_cast<void>(commands->unregisterCommand(vn::String(u8"save_document_as")));
    ASSERT_TRUE(commands->registerCommand<vn::app_shell::SaveDocumentAsCommand>(vn::String(u8"save_document_as")));

    std::optional<vn::appfw::CommandResult> result;
    std::thread runner([&] {
        vn::appfw::CommandTarget target;
        target.document = document;
        result          = commands->executeCommandAsync(vn::String(u8"save_document_as"), vn::appfw::CommandArguments{}, target).result();
    });

    auto* output = panel.impl<QWidget>()->findChild<QPlainTextEdit*>();
    ASSERT_NE(output, nullptr);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!output->toPlainText().contains(QStringLiteral(".one .two")) && std::chrono::steady_clock::now() < deadline) {
        ASSERT_TRUE(app->mainThreadDispatcher()->deliverPostedCalls());
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    const QString prompt = output->toPlainText();
    ASSERT_TRUE(prompt.contains(QStringLiteral(".one .two")))
      << "the prompt lists the writable formats' suffixes, the recorded format first: " << prompt.toStdString();

    const std::filesystem::path chosen = std::filesystem::temp_directory_path() / "vn_save_as_format_chosen.two";
    panel.line_entered.trigger(vn::String(chosen.u8string()));
    runner.join();

    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->status(), vn::appfw::CommandStatus::Success) << result->message().as_std_str();
    EXPECT_EQ(calls->writes_two, 1) << "the chosen suffix selected the 'two' format";
    EXPECT_EQ(calls->writes_one, 0);
    EXPECT_TRUE(document->source() == vn::appfw::fileSource(chosen));
    EXPECT_EQ(document->format(), vn::String(u8"two")) << "the successful save-as records the chosen format";
    EXPECT_FALSE(document->isDirty()) << "the successful write marks the document saved";

    bool remembered = false;
    for (const vn::appfw::RecentDocument& entry : recent->entries()) {
        if (entry.source == vn::appfw::fileSource(chosen)) {
            remembered = true;
        }
    }
    EXPECT_TRUE(remembered) << "a successful save-as is recorded in the recent list";

    io->setConsolePanel(nullptr);
    ASSERT_TRUE(documents->close(document).isClosed());
    recent->clear();
    static_cast<void>(commands->unregisterCommand(vn::String(u8"save_document_as")));
}
