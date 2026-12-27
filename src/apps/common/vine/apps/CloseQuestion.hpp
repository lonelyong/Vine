#pragma once

#include <cstdint>
#include <functional>

#include <vine/String.hpp>
#include <vine/appfw/CloseAnswer.hpp>

namespace vn::appfw
{

class CommandManager;
class Document;
class DocumentManager;

} // namespace vn::appfw

namespace vn::apps
{

/**
 * @brief What the user answered when a document that cannot close silently asked whether to keep its changes.
 *
 * @details
 * - The three answers a close needs: write the content somewhere a save would keep it, let it go, or do not close at
 *   all. They are the user's choice, so they carry no sentence - the question and its answers are the product's words.
 */
enum class KeepChangesAnswer : std::uint8_t
{
    Save,    // Write the document; the close may proceed only when the write succeeded.
    Discard, // The content may be lost; the close proceeds.
    Cancel,  // The close does not happen.
};

/**
 * @brief The product-owned wording and labels of one close question.
 *
 * @details
 * - The text itself stays in each product's translation catalog: every field is filled by a literal
 *   `vn::appfw::translate(<product id>, ...)` call at the product call site, so translation extraction still sees it.
 * - `%1` templates are formatted with Qt's `arg()` rule; the two busy texts are used by @ref askToQuit.
 */
struct CloseQuestionTexts {
    vn::String save_failed;        ///< Template with `%1` for the document title when a write failed.
    vn::String cannot_save;        ///< Sentence when the document has no writable file format.
    vn::String no_writable_format; ///< Prefix for an unknown picked suffix; the writable suffix text and `)` follow.
    vn::String save_dialog_title;  ///< Title of the product's synchronous save-as picker.
    vn::String unsaved_title;      ///< Title of the unsaved-changes box.
    vn::String unsaved_text;       ///< Template with `%1` for the document title in the box text.
    vn::String save_prompt;        ///< Informative sentence asking whether to save before closing.
    vn::String save_label;         ///< Accept button label.
    vn::String discard_label;      ///< Destructive button label.
    vn::String cancel_label;       ///< Reject button label.
    vn::String busy_no_command;    ///< Quit refusal when a command still acts on a document without a name.
    vn::String busy_command;       ///< Template with `%1` for the command name in a busy quit refusal.
};

/**
 * @brief The product's answer to "this document cannot close silently; may it close now?".
 *
 * @details
 * - The policy is separate from the dialog: `resolve()` decides what an answer MEANS, while the two acts an answer
 *   needs are handed in. A suite drives every answer without a modal dialog, and the Qt adapter stays the thin
 *   presentation it should be.
 * - `Save` is the WRITE half, not "call the manager's save unconditionally": a document that can be saved in place
 *   (`DocumentManager::canSave()` - its recorded format is writable and its source is valid) is written back to its
 *   source, one that cannot is written to a file the user picks; both are "save" to the user, and which one applies is
 *   the manager's fact (`canSave()`), not a second answer.
 * - It is installed through `DocumentManager::setCloseQuestion()`, which asks it only after the document's own rule
 *   refused the close and after the close gate reported work still acting on it - the framework owns that order.
 */
class CloseQuestion {
  public:
    /// Asks the user; must not write. Returns what they chose.
    using Ask = std::function<KeepChangesAnswer(const vn::appfw::Document&)>;

    /// Writes the document so a save would keep it, and says what happened: `allow()` = written, `refuse(sentence)` =
    /// not written and the sentence says why, `cancel()` = the user named no file (nothing changed, nothing to say).
    using Save = std::function<vn::appfw::CloseAnswer(vn::appfw::Document&)>;

    /**
     * @brief Builds one question from its two acts.
     *
     * @param ask  Asks the user; required.
     * @param save Writes the document for the Save answer; required.
     */
    CloseQuestion(Ask ask, Save save);

    /**
     * @brief Answers the close question for one document.
     *
     * @details
     * - Save answers with the write's own outcome, so a refused write keeps the document open and says why through the
     *   framework's one presentation - the product does not draw a second dialog for it.
     * - Discard allows the close and Cancel refuses it silently.
     *
     * @param document The document whose own rule refused the close.
     * @return The application's answer: allowed, refused with a sentence, or cancelled.
     */
    [[nodiscard]] vn::appfw::CloseAnswer resolve(vn::appfw::Document& document) const;

  private:
    Ask  ask_;
    Save save_;
};

/**
 * @brief Builds the standard unsaved-changes question with Qt's modal dialog and the manager's save flow.
 *
 * @details
 * - Save writes in place when `DocumentManager::canSave()` allows it, otherwise asks for a file through a synchronous
 *   `QFileDialog` and calls `saveAs()`; a failed write answers with the refusal sentence from @p texts.
 * - An unattended host (`UserIO::isInteractive()` false) answers Cancel without showing a dialog, so content is never
 *   discarded on the user's behalf.
 *
 * @param texts Product-owned wording; copied into the returned question.
 * @return The close question to install through `DocumentManager::setCloseQuestion()`.
 */
CloseQuestion makeCloseQuestion(CloseQuestionTexts texts);

/**
 * @brief Answers a window close (a quit): may the application end now?
 *
 * @details
 * - The same order as a document close: work still acting on a document is answered first, because a save offered
 *   while a task runs promises content that task may still change; then every document that cannot close silently
 *   asks @p question; and the work is checked again, because the questions run modals during which a chain can start.
 * - The open set is read by id for every question: a document can close while another one is being asked about.
 * - A cancelled question answers `CloseAnswer::cancel()`; a failed save carries its sentence unchanged.
 *
 * @param documents The open documents to ask about.
 * @param commands  The command layer, which answers whether a chain acts on one of them.
 * @param question  The per-document question to ask; borrowed.
 * @param texts     Product-owned busy sentences; borrowed for the call.
 * @return Whether the window may close, and what to tell the user when it may not.
 */
[[nodiscard]] vn::appfw::CloseAnswer askToQuit(vn::appfw::DocumentManager& documents,
                                              vn::appfw::CommandManager& commands,
                                              const CloseQuestion&       question,
                                              const CloseQuestionTexts&  texts);

} // namespace vn::apps
