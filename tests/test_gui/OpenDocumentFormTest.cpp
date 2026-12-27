// The shell's `open_document` input form (`OpenDocumentForm`): the file picker itself, offering every registered
// readable file format and answering `--input file:<path>` (the suffix selects the format and its type). The cases
// drive the form the shell registers for the command over a local document manager, so the format list is this
// case's own.

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

#include <QCoreApplication>
#include <QDialog>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QStringList>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/Translation.hpp>

#include "OpenDocumentForm.hpp"

namespace
{

/// The content payload the test types hand to their writable formats.
struct OpenFormPayload final : public vn::Object {
    VN_OBJECT_META_DECL;
};

VN_OBJECT_META_IMPL(OpenFormPayload, vn::Object)

/**
 * @brief A type registration with a content callback, so a writable format can be registered for it.
 */
vn::appfw::DocumentTypeRegistration formType(const char8_t* type_id)
{
    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id = type_id;
    registration.content = [](const vn::appfw::Document&) -> std::unique_ptr<vn::Object> {
        return std::make_unique<OpenFormPayload>();
    };
    return registration;
}

/**
 * @brief One format of a type: its name, its one suffix hint (null = none) and which codec callbacks it carries.
 */
vn::appfw::DocumentFormatRegistration formFormat(const char8_t* type_id, const char8_t* name, const char8_t* suffix,
                                                 bool readable, bool writable)
{
    vn::appfw::DocumentFormatRegistration format;
    format.type_id = type_id;
    format.name    = name;
    if (suffix != nullptr) {
        format.extensions = { vn::String(suffix) };
    }
    if (readable) {
        format.read = [](const vn::appfw::DocumentSource&, const vn::appfw::CommandArguments&, vn::progress::ProgressRange) -> std::unique_ptr<vn::Object> {
            return std::make_unique<OpenFormPayload>();
        };
    }
    if (writable) {
        format.write = [](const vn::Object&, const vn::appfw::DocumentSource&) { return true; };
    }
    return format;
}

/// Converts a framework UTF-8 string to Qt text, as the form's labels do.
QString toQString(const vn::String& text)
{
    return QString::fromUtf8(reinterpret_cast<const char*>(text.data()), static_cast<int>(text.size()));
}

/**
 * @brief Lets the event loop run @p act after the picker shows and returns its one answer.
 *
 * @param form     The form to ask; borrowed, destroyed by the caller after the call.
 * @param act      What the user does on the next event-loop turn.
 * @param answered Set to true once the form answered.
 * @return The answer, or nullopt on cancel/close or when the pump's budget runs out.
 */
std::optional<vn::appfw::CommandArguments> answerAfter(vn::app_shell::OpenDocumentForm& form,
                                                       const std::function<void(QFileDialog*)>& act, bool& answered)
{
    std::optional<vn::appfw::CommandArguments> answer;
    answered = false;
    QFileDialog* const dialog = form.impl<QFileDialog>();
    QTimer::singleShot(0, dialog, [dialog, act] { act(dialog); });
    form.askModeless([&](std::optional<vn::appfw::CommandArguments> value) {
        answer   = std::move(value);
        answered = true;
    });

    QElapsedTimer clock;
    clock.start();
    while (!answered && clock.elapsed() < 2000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(1);
    }
    return answer;
}

} // namespace

// The picker's type list is every readable file format of every type, plus "All files": a write-only format and a
// suffix-less readable one are not file choices (the latter is reached by naming it, never by picking a file).
TEST(OpenDocumentFormTest, OffersEveryReadableFileFormatAndNoOther)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(manager.registerType(formType(u8"open_form_one")));
    ASSERT_TRUE(manager.registerType(formType(u8"open_form_two")));
    ASSERT_TRUE(manager.registerFormat(formFormat(u8"open_form_one", u8"one", u8"osfone", true, true)));
    ASSERT_TRUE(manager.registerFormat(formFormat(u8"open_form_two", u8"two", u8"osftwo", true, false)));
    ASSERT_TRUE(manager.registerFormat(formFormat(u8"open_form_one", u8"wo", u8"osfwo", false, true)));
    ASSERT_TRUE(manager.registerFormat(formFormat(u8"open_form_two", u8"mem", nullptr, true, false)));

    vn::app_shell::OpenDocumentForm form(manager, vn::String());
    QFileDialog* const                dialog = form.impl<QFileDialog>();
    ASSERT_NE(dialog, nullptr);
    EXPECT_EQ(dialog->windowTitle(), toQString(vn::appfw::translate("app_shell", "Open a document")))
      << "an empty title falls back to the generic caption";
    EXPECT_EQ(dialog->acceptMode(), QFileDialog::AcceptOpen);
    EXPECT_EQ(dialog->fileMode(), QFileDialog::ExistingFile);

    const QStringList filters = dialog->nameFilters();
    ASSERT_EQ(filters.size(), 3) << "two readable file formats and the all-files group";
    EXPECT_EQ(filters[0], QStringLiteral("one (*.osfone)"));
    EXPECT_EQ(filters[1], QStringLiteral("two (*.osftwo)"));
    EXPECT_EQ(filters[2], toQString(vn::appfw::translate("app_shell", "All files (*)")));
}

// Accepting a chosen file sends `--input file:<path>`: the canonical source text, the shape the generated dialog
// writes and the dispatcher validates.
TEST(OpenDocumentFormTest, ChoosingAFileAnswersItsCanonicalSourceText)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(manager.registerType(formType(u8"open_form_pick")));
    ASSERT_TRUE(manager.registerFormat(formFormat(u8"open_form_pick", u8"pick", u8"osfpick", true, false)));

    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::filesystem::path file = std::filesystem::path(dir.path().toStdString()) / "cube.ospick";
    {
        std::ofstream stream(file);
        stream << "triangle";
    }
    ASSERT_TRUE(std::filesystem::exists(file));

    vn::app_shell::OpenDocumentForm form(manager, vn::String(u8"Open a file"));
    QFileDialog* const                dialog = form.impl<QFileDialog>();
    ASSERT_NE(dialog, nullptr);
    EXPECT_EQ(dialog->windowTitle(), QStringLiteral("Open a file"));

    bool       answered = false;
    const auto answer   = answerAfter(
      form,
      [&file](QFileDialog* target) {
          target->setDirectory(toQString(vn::String(file.parent_path().u8string())));
          target->selectFile(toQString(vn::String(file.u8string())));
          // `QFileDialog` hides `done` as protected: call it through the QDialog interface (the virtual still lands
          // on QFileDialog's override and ends the dialog as accepted).
          static_cast<QDialog*>(target)->done(QDialog::Accepted);
      },
      answered);
    ASSERT_TRUE(answered);
    ASSERT_TRUE(answer.has_value());
    ASSERT_EQ(answer->tokens().size(), 2u);
    EXPECT_EQ(answer->tokens()[0], vn::String(u8"--input"));
    EXPECT_EQ(answer->tokens()[1], vn::appfw::sourceText(vn::appfw::fileSource(file)))
      << "the chosen path travels as its canonical file: source text";
}

// Cancel and the title bar's close button both answer nothing: the collector reads that as a cancellation.
TEST(OpenDocumentFormTest, CancelAnswersNothing)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(manager.registerType(formType(u8"open_form_cancel")));
    ASSERT_TRUE(manager.registerFormat(formFormat(u8"open_form_cancel", u8"pick", u8"osfcancel", true, false)));

    vn::app_shell::OpenDocumentForm form(manager, vn::String());
    bool                              answered = false;
    const auto                        answer   = answerAfter(form, [](QFileDialog* target) { target->reject(); }, answered);
    EXPECT_TRUE(answered);
    EXPECT_FALSE(answer.has_value());
}
