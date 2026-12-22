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

namespace robotstudio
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
 * @brief The product's answer to "this document cannot close silently; may it close now?".
 *
 * @details
 * - THE POLICY IS SEPARATE FROM THE DIALOG (`G1`, `G11`): `resolve()` decides what an answer MEANS, while the two acts
 *   an answer needs are handed in. A suite drives every answer without a modal dialog, and the Qt adapter below stays
 *   the thin presentation it should be.
 * - `Save` is the WRITE half, not "call the manager's save unconditionally": a document that can be saved in place
 *   (`DocumentManager::canSave()` - its recorded format is writable and its source is valid) is written back to its
 *   source, one that cannot is written to a file the user picks; both are "save" to the user, and which one applies
 *   is the manager's fact (`canSave()`), not a second answer.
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
     *   framework's one presentation - the product does not draw a second dialog for it (`F2`).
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
 * @brief The one question this product asks, wired to its dialog and its write half.
 *
 * @details
 * - One instance for both entry points - a document's close and the application's quit - so the words, the buttons and
 *   the save-as are the same wherever the question comes from (`G6`).
 * - Built on first use and never replaced, so a `std::function` handed out from it stays valid for the process; the
 *   plugin removes that function from the manager on unload, because the code lives in its module.
 *
 * @return The question, borrowed.
 */
const CloseQuestion& closeQuestion();

/**
 * @brief The product's answer to a window close (a quit): may the application end now?
 *
 * @details
 * - THE SAME ORDER AS A DOCUMENT CLOSE (`appfw-close-and-quit.md` `2.14`, `2.15`): work still acting on a document is
 *   answered first, because a save offered while a task runs promises content that task may still change; then every
 *   document that cannot close silently asks the question; and the work is checked AGAIN, because those questions run
 *   modals during which a chain can start - and quitting is what destroys the chains.
 * - THE OPEN SET IS READ BY ID for every question: the dialog may run an event loop, so a document can close while
 *   another one is being asked about. An id that stopped matching is a document that is already gone.
 * - A cancelled question answers `CloseAnswer::cancel()`: the user said "do not quit", and the person who said it needs
 *   no sentence.
 *
 * @param documents The open documents to ask about.
 * @param commands  The command layer, which answers whether a chain acts on one of them.
 * @param question  The question to ask; defaults to this product's wired one.
 * @return Whether the window may close, and what to tell the user when it may not.
 */
[[nodiscard]] vn::appfw::CloseAnswer askToQuit(vn::appfw::DocumentManager& documents,
                                              vn::appfw::CommandManager& commands,
                                              const CloseQuestion&      question = closeQuestion());

} // namespace robotstudio
