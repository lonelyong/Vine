// The shell's `create_document` input form (`CreateDocumentForm`): a GUI user picks a registered creatable type by
// display name and icon instead of typing its id. The cases drive the form the shell registers for the command over a
// local document manager, so the candidate list is this case's own.

#include <gtest/gtest.h>

#include <functional>
#include <memory>
#include <optional>
#include <utility>

#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QThread>
#include <QTimer>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/appfw/ContentDocument.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/Translation.hpp>

#include "CreateDocumentForm.hpp"

namespace
{

constexpr char8_t kCircleSvg[] =
  u8R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><circle cx="12" cy="12" r="8"/></svg>)SVG";
constexpr char8_t kSquareSvg[] =
  u8R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><rect x="4" y="4" width="16" height="16"/></svg>)SVG";

/// A minimal content document the test types build, so a registration carries a real create factory.
class FormDocument final : public vn::appfw::ContentDocument {
  public:
    FormDocument(vn::String type_id, vn::String title)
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
 * @brief A type registration whose create factory answers a document of @p type_id.
 *
 * @param type_id      Registered id.
 * @param display_name User-visible name; null leaves it empty.
 * @param description  Longer text; null leaves it empty.
 * @param icon         Inline SVG; null leaves it empty.
 * @return The registration, ready for `registerType()`.
 */
vn::appfw::DocumentTypeRegistration creatableType(const char8_t* type_id, const char8_t* display_name,
                                                  const char8_t* description, const char8_t* icon)
{
    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id = type_id;
    if (display_name != nullptr) {
        registration.display_name = display_name;
    }
    if (description != nullptr) {
        registration.description = description;
    }
    if (icon != nullptr) {
        registration.icon = icon;
    }
    const vn::String id(type_id);
    registration.create = [id](const vn::appfw::CommandArguments&) -> std::unique_ptr<vn::appfw::Document> {
        return std::make_unique<FormDocument>(id, vn::String(u8"Untitled"));
    };
    return registration;
}

/// Converts a framework UTF-8 string to Qt text, as the form's labels do.
QString toQString(const vn::String& text)
{
    return QString::fromUtf8(reinterpret_cast<const char*>(text.data()), static_cast<int>(text.size()));
}

/// The dialog button of a standard role; null when the form built none.
QPushButton* dialogButton(QDialog* root, QDialogButtonBox::StandardButton which)
{
    auto* box = root != nullptr ? root->findChild<QDialogButtonBox*>() : nullptr;
    return box != nullptr ? box->button(which) : nullptr;
}

/// Whether any label of the form says exactly @p text.
bool showsLabel(QDialog* root, const vn::String& text)
{
    if (root == nullptr) {
        return false;
    }
    const QString wanted = toQString(text);
    for (QLabel* label : root->findChildren<QLabel*>()) {
        if (label->text() == wanted) {
            return true;
        }
    }
    return false;
}

/**
 * @brief Lets the event loop run @p act after the form shows and returns its one answer.
 *
 * @param form     The form to ask; borrowed, destroyed by the caller after the call.
 * @param act      What the user does on the next event-loop turn.
 * @param answered Set to true once the form answered.
 * @return The answer, or nullopt on cancel/close or when the pump's budget runs out.
 */
std::optional<vn::appfw::CommandArguments> answerAfter(vn::app_shell::CreateDocumentForm& form,
                                                       const std::function<void()>&    act, bool& answered)
{
    std::optional<vn::appfw::CommandArguments> answer;
    answered = false;
    QDialog* const root = form.impl<QDialog>();
    QTimer::singleShot(0, root, act);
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

// The candidate list is the registry's creatable types, by display name and icon: an open-only type and a type whose
// creation declares a required parameter are not offered, because `create(type_id)` would refuse them.
TEST(CreateDocumentFormTest, OffersOnlyTypesCreateCanBuildByDisplayNameAndIcon)
{
    vn::appfw::DocumentManager documents;
    ASSERT_TRUE(documents.registerType(creatableType(u8"alpha", u8"Alpha Model", u8"First description", kCircleSvg)));
    ASSERT_TRUE(documents.registerType(creatableType(u8"beta", nullptr, u8"Second description", kSquareSvg)));

    vn::appfw::DocumentTypeRegistration open_only;
    open_only.type_id      = u8"open_only";
    open_only.display_name = u8"Open Only";
    ASSERT_TRUE(documents.registerType(open_only));

    vn::appfw::DocumentTypeRegistration needs_kind = creatableType(u8"needs_kind", u8"Needs a kind", nullptr, nullptr);
    vn::appfw::CommandParameter         kind;
    kind.name     = u8"kind";
    kind.kind     = vn::appfw::CommandParameterKind::String;
    kind.required = true;
    needs_kind.creation.parameters.push_back(kind);
    ASSERT_TRUE(documents.registerType(needs_kind));

    vn::app_shell::CreateDocumentForm form(documents, vn::String(u8"New document"));
    QDialog*                           root = form.impl<QDialog>();
    ASSERT_NE(root, nullptr);
    auto* list = root->findChild<QListWidget*>();
    ASSERT_NE(list, nullptr);
    ASSERT_EQ(list->count(), 2) << "open-only and required-creation types are not offered";
    EXPECT_EQ(list->item(0)->text(), QStringLiteral("Alpha Model"));
    EXPECT_EQ(list->item(1)->text(), QStringLiteral("beta")) << "an empty display name falls back to the type id";
    EXPECT_FALSE(list->item(0)->icon().isNull());
    EXPECT_EQ(list->currentRow(), 0) << "the first creatable type is preselected";
    EXPECT_TRUE(showsLabel(root, vn::String(u8"First description"))) << "the selected type's description is shown";

    list->setCurrentRow(1);
    EXPECT_FALSE(showsLabel(root, vn::String(u8"First description")));
    EXPECT_TRUE(showsLabel(root, vn::String(u8"Second description"))) << "the description follows the selection";
}

// OK sends `--type <id>` for the selected row: the generated dialog's own spelling, validated by the same dispatcher.
TEST(CreateDocumentFormTest, TheChosenTypeAnswersTheTypeArgument)
{
    vn::appfw::DocumentManager documents;
    ASSERT_TRUE(documents.registerType(creatableType(u8"alpha", u8"Alpha", nullptr, nullptr)));
    ASSERT_TRUE(documents.registerType(creatableType(u8"beta", u8"Beta", nullptr, nullptr)));

    vn::app_shell::CreateDocumentForm form(documents, vn::String(u8"New document"));
    QDialog*                           root = form.impl<QDialog>();
    auto*                              list = root->findChild<QListWidget*>();
    ASSERT_NE(list, nullptr);

    QPushButton* create = dialogButton(root, QDialogButtonBox::Ok);
    ASSERT_NE(create, nullptr);
    EXPECT_EQ(create->text(), toQString(vn::appfw::translate("app_shell", "Create")));

    bool       answered = false;
    const auto answer   = answerAfter(
      form,
      [root, list] {
          list->setCurrentRow(1);
          QPushButton* button = dialogButton(root, QDialogButtonBox::Ok);
          ASSERT_NE(button, nullptr);
          button->click();
      },
      answered);
    ASSERT_TRUE(answered);
    ASSERT_TRUE(answer.has_value());
    ASSERT_EQ(answer->tokens().size(), 2u);
    EXPECT_EQ(answer->tokens()[0], vn::String(u8"--type"));
    EXPECT_EQ(answer->tokens()[1], vn::String(u8"beta"));
}

// Activating a row (double-click or Enter) answers the same call without pressing OK.
TEST(CreateDocumentFormTest, ActivatingATypeAnswersWithoutOk)
{
    vn::appfw::DocumentManager documents;
    ASSERT_TRUE(documents.registerType(creatableType(u8"alpha", u8"Alpha", nullptr, nullptr)));
    ASSERT_TRUE(documents.registerType(creatableType(u8"beta", u8"Beta", nullptr, nullptr)));

    vn::app_shell::CreateDocumentForm form(documents, vn::String(u8"New document"));
    auto*                              list = form.impl<QDialog>()->findChild<QListWidget*>();
    ASSERT_NE(list, nullptr);

    bool       answered = false;
    const auto answer   = answerAfter(form, [list] { list->itemActivated(list->item(0)); }, answered);
    ASSERT_TRUE(answered);
    ASSERT_TRUE(answer.has_value());
    ASSERT_EQ(answer->tokens().size(), 2u);
    EXPECT_EQ(answer->tokens()[1], vn::String(u8"alpha"));
}

// Cancel and the title bar's close button both answer nothing: the collector reads that as a cancellation.
TEST(CreateDocumentFormTest, CancelOrCloseAnswersNothing)
{
    vn::appfw::DocumentManager documents;
    ASSERT_TRUE(documents.registerType(creatableType(u8"alpha", u8"Alpha", nullptr, nullptr)));

    {
        vn::app_shell::CreateDocumentForm form(documents, vn::String(u8"New document"));
        QDialog*                           root    = form.impl<QDialog>();
        bool                               answered = false;
        const auto                         answer   = answerAfter(
          form,
          [root] {
              QPushButton* cancel = dialogButton(root, QDialogButtonBox::Cancel);
              ASSERT_NE(cancel, nullptr);
              cancel->click();
          },
          answered);
        EXPECT_TRUE(answered);
        EXPECT_FALSE(answer.has_value());
    }
    {
        vn::app_shell::CreateDocumentForm form(documents, vn::String(u8"New document"));
        QDialog*                           root    = form.impl<QDialog>();
        bool                               answered = false;
        const auto                         answer   = answerAfter(form, [root] { root->close(); }, answered);
        EXPECT_TRUE(answered);
        EXPECT_FALSE(answer.has_value());
    }
}

// With nothing creatable the form says so, offers no list and disables Create; the read still ends on Cancel.
TEST(CreateDocumentFormTest, WithNothingCreatableTheFormSaysSoAndCannotConfirm)
{
    vn::appfw::DocumentManager documents;
    vn::appfw::DocumentTypeRegistration open_only;
    open_only.type_id = u8"open_only";
    ASSERT_TRUE(documents.registerType(open_only));

    vn::app_shell::CreateDocumentForm form(documents, vn::String());
    QDialog*                           root = form.impl<QDialog>();
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(root->findChild<QListWidget*>(), nullptr) << "no empty list is shown";
    EXPECT_TRUE(showsLabel(root, vn::appfw::translate("app_shell", "This application has no document type that can be created.")));
    EXPECT_EQ(root->windowTitle(), toQString(vn::appfw::translate("app_shell", "New document")))
      << "an empty title falls back to the generic caption";
    QPushButton* create = dialogButton(root, QDialogButtonBox::Ok);
    ASSERT_NE(create, nullptr);
    EXPECT_FALSE(create->isEnabled());
}
