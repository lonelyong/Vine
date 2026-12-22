#include "CloseQuestion.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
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
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/RecentDirectories.hpp>
#include <vine/appfw/RecentDocuments.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/UserIO.hpp>
#include <vine/appfw/gui/MainWindow.hpp>

#include "ProductText.hpp"

namespace robotstudio
{

namespace
{

/**
 * @brief The window the question is modal to: the product's main window, which is what the user is looking at.
 *
 * @return The native widget, or nullptr when no window is up (a boot-time question is not one of this product's).
 */
QWidget* dialogOwner()
{
    auto* window = vn::appfw::gui::MainWindow::current();
    return window != nullptr ? window->impl<QWidget>() : nullptr;
}

/**
 * @brief Reports whether there is a person to ask at all.
 *
 * @details
 * - `UserIO::isInteractive()` is the framework's one "can anybody answer" fact (`appfw-close-and-quit.md` 2.10); a
 *   product that asks its own question reads the same fact, so an unattended run refuses the close instead of
 *   blocking on a dialog nobody sees.
 *
 * @return true when a question would reach somebody.
 */
bool canAsk()
{
    auto* app = vn::appfw::Application::current();
    auto* io  = app != nullptr ? app->userIO() : nullptr;
    return io != nullptr && io->isInteractive();
}

/**
 * @brief The answer for a write that did not happen: the document stays open and the sentence says why.
 *
 * @details
 * - The sentence is the ANSWER, not a second dialog: the framework presents every refusing rule's sentence through
 *   `UserIO` (`F2`), so the document close and the quit show one line, not two different presentations.
 *
 * @param document The document that could not be written.
 * @return A refusal whose sentence the framework presents.
 */
vn::appfw::CloseAnswer refuseSave(const vn::appfw::Document& document)
{
    const QString sentence = productText(vn::appfw::translate(u8"robotstudio", u8"\"%1\" could not be saved, so it stays open."))
                               .arg(productText(document.title()));
    return vn::appfw::CloseAnswer::refuse(commandText(sentence));
}

/**
 * @brief The writable formats of the document's type that have a file suffix, the recorded format first.
 *
 * @param documents Manager whose format registry is read.
 * @param document  Document whose type and recorded format decide the candidates.
 * @return The candidates in the order the dialog offers them; empty when the type has no writable file format.
 */
std::vector<vn::appfw::DocumentFormatInfo> writableFileFormats(vn::appfw::DocumentManager& documents,
                                                              const vn::appfw::Document& document)
{
    std::vector<vn::appfw::DocumentFormatInfo> candidates;
    for (const vn::appfw::DocumentFormatInfo& format : documents.formats(document.typeId())) {
        if (format.can_write && !format.extensions.empty()) {
            candidates.push_back(format);
        }
    }
    const auto recorded = std::find_if(candidates.begin(), candidates.end(),
                                       [&document](const vn::appfw::DocumentFormatInfo& format) {
                                           return format.name == document.format();
                                       });
    if (recorded != candidates.end() && recorded != candidates.begin()) {
        std::rotate(candidates.begin(), recorded, recorded + 1);
    }
    return candidates;
}

/**
 * @brief Reports whether the document can be written at all: a save in place or a save-as to a file format.
 *
 * @param document Document to test.
 * @return true when the close question offers Save.
 */
bool canWriteDocument(const vn::appfw::Document& document)
{
    auto* app       = vn::appfw::Application::current();
    auto* documents = app != nullptr ? app->documentManager() : nullptr;
    if (documents == nullptr) {
        return false;
    }
    return documents->canSave(document) || !writableFileFormats(*documents, document).empty();
}

/**
 * @brief Writes a document that has never been saved: the type's own formats, and a file the user picks.
 *
 * @details
 * - THE PICKER IS THE PRODUCT'S, because this runs inside a synchronous close (a click, not a frame), where the
 *   framework's asynchronous file read cannot be awaited (`appfw-close-and-quit.md` 2.9).
 * - THE CANDIDATES ARE THE FORMAT REGISTRY'S: the type's writable formats with a file suffix, the recorded format
 *   first; the picked path's suffix names the format the manager writes through (`appfw-document-model.md` 2.12).
 *
 * @param document The document to write.
 * @return The write's answer: allowed, refused with its sentence, or cancelled when the user named no file.
 */
vn::appfw::CloseAnswer saveNewDocument(vn::appfw::Document& document)
{
    vn::appfw::Application* const app       = vn::appfw::Application::current();
    vn::appfw::DocumentManager*   documents = app != nullptr ? app->documentManager() : nullptr;
    if (documents == nullptr) {
        return vn::appfw::CloseAnswer::refuse(
          vn::appfw::translate(u8"robotstudio", u8"This document cannot be saved to a file."));
    }

    const std::vector<vn::appfw::DocumentFormatInfo> candidates = writableFileFormats(*documents, document);
    if (candidates.empty()) {
        return vn::appfw::CloseAnswer::refuse(
          vn::appfw::translate(u8"robotstudio", u8"This document cannot be saved to a file."));
    }

    QStringList name_filters;
    for (const vn::appfw::DocumentFormatInfo& format : candidates) {
        QString patterns;
        for (const vn::String& extension : format.extensions) {
            if (!patterns.isEmpty()) {
                patterns += QStringLiteral(" ");
            }
            patterns += QStringLiteral("*.") + productText(extension);
        }
        name_filters << QStringLiteral("%1 (%2)").arg(productText(format.name), patterns);
    }

    // The picker starts where the product's dialogs last were, with the suggested name filled in: the same rule the
    // framework's own pickers follow (RecentDirectories::startPath()), asked of the same service.
    std::filesystem::path start_path = vn::appfw::suggestedFileName(document.title(), candidates.front().extensions);
    if (auto* recents = app->recentDirectories(); recents != nullptr) {
        start_path = recents->startPath(start_path);
    }
    const QString chosen = QFileDialog::getSaveFileName(
      dialogOwner(), productText(vn::appfw::translate(u8"robotstudio", u8"Save the document as")),
      productText(vn::String(start_path.u8string())), name_filters.join(QStringLiteral(";;")));
    if (chosen.isEmpty()) {
        // No file named is not a failed write: nothing changed, and nothing has to be said about it.
        return vn::appfw::CloseAnswer::cancel();
    }

    const std::filesystem::path chosen_path(commandText(chosen).as_std_u8str());
    if (auto* recents = app->recentDirectories(); recents != nullptr) {
        recents->remember(chosen_path);
    }

    // The picked path's suffix is the one selector: it must name a writable format of the type.
    const std::u8string suffix = chosen_path.extension().u8string();
    const std::optional<vn::appfw::DocumentFormatInfo> format =
      suffix.empty() ? std::nullopt
                     : documents->formatForExtension(document.typeId(), vn::String(suffix.data(), suffix.size()));
    if (!format.has_value() || !format->can_write) {
        return vn::appfw::CloseAnswer::refuse(
          vn::appfw::translate(u8"robotstudio", u8"No writable format matches the chosen file name."));
    }

    if (!documents->saveAs(document, vn::appfw::fileSource(chosen_path), format->name)) {
        return refuseSave(document);
    }
    // The document now has a source: the recent list records it here, because no manager event announces a source
    // that appeared under a live document.
    if (auto* recent = app->recentDocuments(); recent != nullptr) {
        recent->remember(document);
    }
    return vn::appfw::CloseAnswer::allow();
}

/**
 * @brief The write half of the question: a source to write back to, or a new file when there is none.
 *
 * @param document The document to write.
 * @return The write's answer (see Save in `CloseQuestion.hpp`).
 */
vn::appfw::CloseAnswer saveDocument(vn::appfw::Document& document)
{
    vn::appfw::Application* const app       = vn::appfw::Application::current();
    vn::appfw::DocumentManager*   documents = app != nullptr ? app->documentManager() : nullptr;
    if (documents != nullptr && documents->canSave(document)) {
        return documents->save(document) ? vn::appfw::CloseAnswer::allow() : refuseSave(document);
    }
    return saveNewDocument(document);
}

/**
 * @brief Asks the user, with the product's words and the product's buttons.
 *
 * @details
 * - SAVE / DISCARD / CANCEL rather than a yes/no pair: a close that loses content is a decision with three answers,
 *   and the framework's `MessageBox` presets carry neither the words nor the destructive role, so the box is built
 *   here (`G4`, `G7`; `appfw-close-and-quit.md` 2.5).
 * - Escaping the box is the cancel answer: closing it is "do not close".
 *
 * @param document The document the question is about.
 * @return The user's answer; Cancel when nobody can be asked.
 */
KeepChangesAnswer askInDialog(const vn::appfw::Document& document)
{
    if (!canAsk()) {
        // Nobody to ask: never discard content on the user's behalf (`appfw-close-and-quit.md` 2.12).
        return KeepChangesAnswer::Cancel;
    }

    QMessageBox box(dialogOwner());
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle(productText(vn::appfw::translate(u8"robotstudio", u8"Unsaved changes")));
    box.setText(productText(vn::appfw::translate(u8"robotstudio", u8"\"%1\" has unsaved changes.")).arg(productText(document.title())));
    box.setInformativeText(productText(vn::appfw::translate(u8"robotstudio", u8"Do you want to save them before closing?")));

    // A document with no way to be written (no source, no writable format) is offered Discard and Cancel only.
    const bool   can_save = canWriteDocument(document);
    QPushButton* save     = can_save ? box.addButton(productText(vn::appfw::translate(u8"robotstudio", u8"Save")), QMessageBox::AcceptRole) : nullptr;
    auto* const  discard  = box.addButton(productText(vn::appfw::translate(u8"robotstudio", u8"Discard")), QMessageBox::DestructiveRole);
    auto* const  cancel   = box.addButton(productText(vn::appfw::translate(u8"robotstudio", u8"Cancel")), QMessageBox::RejectRole);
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

} // namespace

CloseQuestion::CloseQuestion(Ask ask, Save save)
  : ask_(std::move(ask))
  , save_(std::move(save))
{}

vn::appfw::CloseAnswer CloseQuestion::resolve(vn::appfw::Document& document) const
{
    switch (ask_(document)) {
        case KeepChangesAnswer::Save:
            return save_(document);
        case KeepChangesAnswer::Discard:
            // The user answered the very question `canClose()` raised: the content may go.
            return vn::appfw::CloseAnswer::allow();
        case KeepChangesAnswer::Cancel:
            break;
    }
    return vn::appfw::CloseAnswer::cancel();
}

const CloseQuestion& closeQuestion()
{
    static const CloseQuestion question{ askInDialog, saveDocument };
    return question;
}

namespace
{

/**
 * @brief The sentence for work still acting on one of the open documents, or empty when none is.
 *
 * @details
 * - The product's words, because the framework's close-gate sentence is about closing one document and this one is
 *   about ending the process; both name the command, which is the fact the task list already shows.
 *
 * @param documents The open documents.
 * @param commands  The command layer, which answers whether a chain acts on one of them.
 * @return The sentence to present, or an empty string.
 */
vn::String busySentence(vn::appfw::DocumentManager& documents, vn::appfw::CommandManager& commands)
{
    for (const vn::appfw::Document* document : documents.documents()) {
        if (document == nullptr || !commands.isTargetBusy(document)) {
            continue;
        }
        const vn::String command = commands.busyCommandName(document);
        if (command.empty()) {
            return vn::appfw::translate(u8"robotstudio", u8"A command is still running; wait for it to finish before quitting.");
        }
        const QString text = productText(vn::appfw::translate(u8"robotstudio", u8"\"%1\" is still running; wait for it to finish before quitting."))
                               .arg(productText(command));
        return commandText(text);
    }
    return {};
}

/**
 * @brief The open document with this id, or null when it closed while a question was open.
 *
 * @param documents The open documents.
 * @param id        The identity captured before the question ran.
 * @return The document, or nullptr.
 */
vn::appfw::Document* documentById(vn::appfw::DocumentManager& documents, const vn::appfw::DocumentId id)
{
    for (vn::appfw::Document* document : documents.documents()) {
        if (document != nullptr && documents.documentId(document) == id) {
            return document;
        }
    }
    return nullptr;
}

/**
 * @brief The open documents' ids, taken now.
 *
 * @param documents The open documents.
 * @return One id per open document.
 */
std::vector<vn::appfw::DocumentId> openIds(vn::appfw::DocumentManager& documents)
{
    std::vector<vn::appfw::DocumentId> ids;
    for (const vn::appfw::Document* document : documents.documents()) {
        if (document != nullptr) {
            ids.push_back(documents.documentId(document));
        }
    }
    return ids;
}

} // namespace

vn::appfw::CloseAnswer askToQuit(vn::appfw::DocumentManager& documents,
                                 vn::appfw::CommandManager& commands,
                                 const CloseQuestion&      question)
{
    // 1. WORK FIRST, as a document close does (`appfw-close-and-quit.md` 2.15): a save offered while a task acts on a
    //    document promises content that task may still change, and a quit is what destroys the chains.
    if (vn::String refusal = busySentence(documents, commands); !refusal.empty()) {
        return vn::appfw::CloseAnswer::refuse(std::move(refusal));
    }

    // 2. THE UNSAVED CONTENT, with the same question a document close asks. A PASS REPEATS UNTIL IT ASKS NOTHING NEW:
    //    every question runs a modal, so the open set can change while one is open - a document can close (its id
    //    stops matching and it is skipped) or a new one can be created and left dirty, and a quit that read the set
    //    once would discard it. Ids are remembered so no document is asked twice and the walk is finite; a person
    //    answering each dialog is its natural bound, and an unattended host cancels at the first one.
    std::vector<vn::appfw::DocumentId> asked;
    bool                               any_asked = false;
    for (bool progressed = true; progressed;) {
        progressed = false;
        for (const vn::appfw::DocumentId id : openIds(documents)) {
            if (std::ranges::find(asked, id) != asked.end()) {
                continue;
            }
            vn::appfw::Document* document = documentById(documents, id);
            if (document == nullptr || document->canClose()) {
                continue;
            }
            asked.push_back(id);
            any_asked  = true;
            progressed = true;

            const vn::appfw::CloseAnswer answer = question.resolve(*document);
            if (!answer.allowed) {
                // A "do not close" carries nothing to say; a write that failed carries its own sentence. Either way the
                // answer is passed on unchanged, so the framework presents exactly what the question decided.
                return answer;
            }
        }
    }

    // 3. WORK AGAIN once a question ran, for the reason a document close re-asks its gate: a dialog leaves the event
    //    loop live, a chain can start acting on a document while the user answers, and quitting destroys the chains.
    if (any_asked) {
        if (vn::String refusal = busySentence(documents, commands); !refusal.empty()) {
            return vn::appfw::CloseAnswer::refuse(std::move(refusal));
        }
    }
    return vn::appfw::CloseAnswer::allow();
}

} // namespace robotstudio
