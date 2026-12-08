#include "CloseQuestion.hpp"

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include <QFileDialog>
#include <QMessageBox>
#include <QPushButton>
#include <QString>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/Document.hpp>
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
 * @brief Shows a one-button warning with the product's words.
 *
 * @details
 * - ONE DIALOG DIALECT: the close question needs custom buttons, so it is built with Qt; its two failure boxes follow the
 *   same shape instead of mixing the framework's presets with a QMessageBox (`G6`).
 *
 * @param text What went wrong, in the product's words.
 */
void warn(const QString& text)
{
    QMessageBox box(QMessageBox::Warning, productText(vn::appfw::translate(u8"robotstudio", u8"Could not save")), text,
                    QMessageBox::Ok, dialogOwner());
    box.exec();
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
 * @brief Tells the user why a save made them stay in the document.
 *
 * @details
 * - A failed write is the document type's own sentence, which it logged already (`Document::save()`); this box states
 *   the consequence the user sees - the close did not happen - so a dismissed dialog is not the only trace.
 *
 * @param document The document that could not be written.
 */
void reportSaveFailed(const vn::appfw::Document& document)
{
    warn(productText(vn::appfw::translate(u8"robotstudio", u8"\"%1\" could not be saved, so it stays open."))
           .arg(productText(document.title())));
}

/**
 * @brief Writes a document that has never been saved: the type's own formats, and a file the user picks.
 *
 * @details
 * - THE PICKER IS THE PRODUCT'S, because this runs inside a synchronous close (a click, not a frame), where the
 *   framework's asynchronous file read cannot be awaited (`appfw-close-and-quit.md` 2.9).
 * - The suggestion and the name filter are `Document` facts - the title and `saveExtensions()` - so this picker and
 *   the shell's save-as command build the same question from the same answer (`G1`, `G6`).
 *
 * @param document The document to write.
 * @return true when the chosen file now holds the document.
 */
bool saveNewDocument(vn::appfw::Document& document)
{
    const std::vector<vn::String> extensions = document.saveExtensions();
    if (extensions.empty()) {
        warn(productText(vn::appfw::translate(u8"robotstudio", u8"This document cannot be saved to a file.")));
        return false;
    }

    QString patterns;
    for (const vn::String& extension : extensions) {
        if (!patterns.isEmpty()) {
            patterns += QStringLiteral(" ");
        }
        patterns += QStringLiteral("*.") + productText(extension);
    }

    const std::u8string suggested_text = vn::appfw::suggestedFileName(document.title(), extensions).u8string();
    const QString       chosen         = QFileDialog::getSaveFileName(
      dialogOwner(), productText(vn::appfw::translate(u8"robotstudio", u8"Save the document as")),
      QString::fromUtf8(reinterpret_cast<const char*>(suggested_text.data()), static_cast<int>(suggested_text.size())), patterns);
    if (chosen.isEmpty()) {
        // No file named is not a failed write: nothing changed, and the close is answered "do not close".
        return false;
    }

    if (document.saveAs(vn::appfw::fileSource(std::filesystem::path(commandText(chosen).as_std_u8str())))) {
        return true;
    }
    reportSaveFailed(document);
    return false;
}

/**
 * @brief The write half of the question: a source to write back to, or a new file when there is none.
 *
 * @param document The document to write.
 * @return true when the document's content is now kept somewhere a save would read it.
 */
bool saveDocument(vn::appfw::Document& document)
{
    if (document.source().valid()) {
        if (document.save()) {
            return true;
        }
        reportSaveFailed(document);
        return false;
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

    auto* const save    = box.addButton(productText(vn::appfw::translate(u8"robotstudio", u8"Save")), QMessageBox::AcceptRole);
    auto* const discard = box.addButton(productText(vn::appfw::translate(u8"robotstudio", u8"Discard")), QMessageBox::DestructiveRole);
    auto* const cancel  = box.addButton(productText(vn::appfw::translate(u8"robotstudio", u8"Cancel")), QMessageBox::RejectRole);
    box.setDefaultButton(save);
    box.setEscapeButton(cancel);
    box.exec();

    if (box.clickedButton() == save) {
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

bool CloseQuestion::resolve(vn::appfw::Document& document) const
{
    switch (ask_(document)) {
        case KeepChangesAnswer::Save:
            return save_(document);
        case KeepChangesAnswer::Discard:
            // The user answered the very question `canClose()` raised: the content may go.
            return true;
        case KeepChangesAnswer::Cancel:
            break;
    }
    return false;
}

CloseQuestion makeCloseQuestion()
{
    return CloseQuestion{ askInDialog, saveDocument };
}

bool askToKeepChanges(vn::appfw::Document& document)
{
    static const CloseQuestion question = makeCloseQuestion();
    return question.resolve(document);
}

} // namespace robotstudio
