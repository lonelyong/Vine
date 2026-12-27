#include <vine/apps/CloseQuestion.hpp>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include <QFileDialog>
#include <QMessageBox>
#include <QPushButton>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentFileFlow.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/RecentDirectories.hpp>
#include <vine/appfw/UserIO.hpp>
#include <vine/appfw/gui/MainWindow.hpp>

namespace vn::apps
{

namespace
{

/// Converts a Vine string to the QString Qt widgets take.
QString productText(const String& text)
{
    return QString::fromUtf8(reinterpret_cast<const char*>(text.data()), static_cast<int>(text.size()));
}

/// Converts a QString back to the UTF-8 Vine string framework answers take.
String commandText(const QString& text)
{
    const QByteArray bytes = text.toUtf8();
    return String::fromUtf8(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
}

/// The window the question is modal to: the product's main window, or null at boot.
QWidget* dialogOwner()
{
    auto* window = appfw::gui::MainWindow::current();
    return window != nullptr ? window->impl<QWidget>() : nullptr;
}

/// Reports whether there is a person to ask at all.
bool canAsk()
{
    auto* app = appfw::Application::current();
    auto* io  = app != nullptr ? app->userIO() : nullptr;
    return io != nullptr && io->isInteractive();
}

/// Returns the refusal for a write that did not happen, naming the document.
appfw::CloseAnswer refuseSave(const CloseQuestionTexts& texts, const appfw::Document& document)
{
    const QString sentence = productText(texts.save_failed).arg(productText(document.title()));
    return appfw::CloseAnswer::refuse(commandText(sentence));
}

/// Reports whether the document can be written at all: in place or through a save-as format.
bool canWriteDocument(const appfw::Document& document)
{
    auto* app       = appfw::Application::current();
    auto* documents = app != nullptr ? app->documentManager() : nullptr;
    if (documents == nullptr) {
        return false;
    }
    return documents->canSave(document) ||
           !appfw::DocumentFileFlow::saveFilters(*documents, document.typeId(), document.format()).empty();
}

/// Writes a document that has never been saved through the product's synchronous save-as picker.
appfw::CloseAnswer saveNewDocument(const CloseQuestionTexts& texts, appfw::Document& document)
{
    appfw::Application* const app       = appfw::Application::current();
    appfw::DocumentManager*   documents = app != nullptr ? app->documentManager() : nullptr;
    if (documents == nullptr) {
        return appfw::CloseAnswer::refuse(texts.cannot_save);
    }

    const std::vector<appfw::UserIO::FileFilter> filters =
      appfw::DocumentFileFlow::saveFilters(*documents, document.typeId(), document.format());
    if (filters.empty()) {
        return appfw::CloseAnswer::refuse(texts.cannot_save);
    }

    QStringList name_filters;
    for (const appfw::UserIO::FileFilter& filter : filters) {
        const String group = appfw::UserIO::filterGroupText(filter);
        if (!group.empty()) {
            name_filters << productText(group);
        }
    }

    std::filesystem::path start_path = appfw::suggestedFileName(document.title(), filters.front().extensions);
    if (auto* recents = app->recentDirectories(); recents != nullptr) {
        start_path = recents->startPath(start_path);
    }
    const QString chosen = QFileDialog::getSaveFileName(
      dialogOwner(), productText(texts.save_dialog_title), productText(String(start_path.u8string())),
      name_filters.join(QStringLiteral(";;")));
    if (chosen.isEmpty()) {
        return appfw::CloseAnswer::cancel();
    }

    const std::filesystem::path chosen_path(commandText(chosen).as_std_u8str());
    if (auto* recents = app->recentDirectories(); recents != nullptr) {
        recents->remember(chosen_path);
    }

    const std::optional<appfw::DocumentFormatInfo> format =
      appfw::DocumentFileFlow::writableFormatForPath(*documents, document.typeId(), chosen_path);
    if (!format.has_value()) {
        const String writable = appfw::DocumentFileFlow::writableSuffixText(*documents, document.typeId());
        return appfw::CloseAnswer::refuse(texts.no_writable_format + writable + u8")");
    }

    if (!documents->saveAs(document, appfw::fileSource(chosen_path), format->name)) {
        return refuseSave(texts, document);
    }
    return appfw::CloseAnswer::allow();
}

/// The write half of the question: save in place, or pick a new file when there is no writable origin.
appfw::CloseAnswer saveDocument(const CloseQuestionTexts& texts, appfw::Document& document)
{
    appfw::Application* const app       = appfw::Application::current();
    appfw::DocumentManager*   documents = app != nullptr ? app->documentManager() : nullptr;
    if (documents != nullptr && documents->canSave(document)) {
        return documents->save(document) ? appfw::CloseAnswer::allow() : refuseSave(texts, document);
    }
    return saveNewDocument(texts, document);
}

/// Asks the user with the product's Save / Discard / Cancel buttons; Cancel when nobody can be asked.
KeepChangesAnswer askInDialog(const CloseQuestionTexts& texts, const appfw::Document& document)
{
    if (!canAsk()) {
        return KeepChangesAnswer::Cancel;
    }

    QMessageBox box(dialogOwner());
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle(productText(texts.unsaved_title));
    box.setText(productText(texts.unsaved_text).arg(productText(document.title())));
    box.setInformativeText(productText(texts.save_prompt));

    const bool   can_save = canWriteDocument(document);
    QPushButton* save     = can_save ? box.addButton(productText(texts.save_label), QMessageBox::AcceptRole) : nullptr;
    auto* const  discard  = box.addButton(productText(texts.discard_label), QMessageBox::DestructiveRole);
    auto* const  cancel   = box.addButton(productText(texts.cancel_label), QMessageBox::RejectRole);
    box.setDefaultButton(can_save ? save : cancel);
    box.setEscapeButton(cancel);
    box.exec();

    if (save != nullptr && box.clickedButton() == save) {
        return KeepChangesAnswer::Save;
    }
    if (box.clickedButton() == discard) {
        return KeepChangesAnswer::Discard;
    }
    return KeepChangesAnswer::Cancel;
}

/// The product's sentence for work still acting on one open document, or empty when none is.
String busySentence(const CloseQuestionTexts& texts, appfw::DocumentManager& documents,
                    appfw::CommandManager& commands)
{
    for (const appfw::Document* document : documents.documents()) {
        if (document == nullptr || !commands.isTargetBusy(document)) {
            continue;
        }
        const String command = commands.busyCommandName(document);
        if (command.empty()) {
            return texts.busy_no_command;
        }
        const QString text = productText(texts.busy_command).arg(productText(command));
        return commandText(text);
    }
    return {};
}

/// The open document with this id, or null when it closed while a question was open.
appfw::Document* documentById(appfw::DocumentManager& documents, const appfw::DocumentId id)
{
    for (appfw::Document* document : documents.documents()) {
        if (document != nullptr && documents.documentId(document) == id) {
            return document;
        }
    }
    return nullptr;
}

/// The open documents' ids, taken now.
std::vector<appfw::DocumentId> openIds(appfw::DocumentManager& documents)
{
    std::vector<appfw::DocumentId> ids;
    for (const appfw::Document* document : documents.documents()) {
        if (document != nullptr) {
            ids.push_back(documents.documentId(document));
        }
    }
    return ids;
}

} // namespace

CloseQuestion::CloseQuestion(Ask ask, Save save)
  : ask_(std::move(ask))
  , save_(std::move(save))
{}

appfw::CloseAnswer CloseQuestion::resolve(appfw::Document& document) const
{
    switch (ask_(document)) {
        case KeepChangesAnswer::Save:
            return save_(document);
        case KeepChangesAnswer::Discard:
            return appfw::CloseAnswer::allow();
        case KeepChangesAnswer::Cancel:
            break;
    }
    return appfw::CloseAnswer::cancel();
}

CloseQuestion makeCloseQuestion(CloseQuestionTexts texts)
{
    return CloseQuestion{
        [texts](const appfw::Document& document) { return askInDialog(texts, document); },
        [texts](appfw::Document& document) { return saveDocument(texts, document); },
    };
}

appfw::CloseAnswer askToQuit(appfw::DocumentManager& documents, appfw::CommandManager& commands,
                             const CloseQuestion& question, const CloseQuestionTexts& texts)
{
    if (String refusal = busySentence(texts, documents, commands); !refusal.empty()) {
        return appfw::CloseAnswer::refuse(std::move(refusal));
    }

    std::vector<appfw::DocumentId> asked;
    bool                           any_asked = false;
    for (bool progressed = true; progressed;) {
        progressed = false;
        for (const appfw::DocumentId id : openIds(documents)) {
            if (std::ranges::find(asked, id) != asked.end()) {
                continue;
            }
            appfw::Document* document = documentById(documents, id);
            if (document == nullptr || document->canClose()) {
                continue;
            }
            asked.push_back(id);
            any_asked  = true;
            progressed = true;

            const appfw::CloseAnswer answer = question.resolve(*document);
            if (!answer.allowed) {
                return answer;
            }
        }
    }

    if (any_asked) {
        if (String refusal = busySentence(texts, documents, commands); !refusal.empty()) {
            return appfw::CloseAnswer::refuse(std::move(refusal));
        }
    }
    return appfw::CloseAnswer::allow();
}

} // namespace vn::apps
