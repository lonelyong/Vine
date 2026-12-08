#pragma once

#include <cstdint>
#include <functional>

#include <vine/String.hpp>

namespace vn::appfw
{

class Document;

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
 * - `Save` is the WRITE half, not "call `Document::save()`": a document that has a source is written back to it, one
 *   that has none is written to a file the user picks - both are "save" to the user, and which one applies is a fact
 *   about the document (`source()`), not a second answer.
 * - It is installed through `DocumentManager::setCloseQuestion()`, which asks it only after the document's own rule
 *   refused the close and after the close gate reported work still acting on it - the framework owns that order.
 */
class CloseQuestion {
  public:
    /// Asks the user; must not write. Returns what they chose.
    using Ask = std::function<KeepChangesAnswer(const vn::appfw::Document&)>;

    /// Writes the document somewhere a save would keep it; true when it now holds the content.
    using Save = std::function<bool(vn::appfw::Document&)>;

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
     * - Save answers the close with the write's own outcome, so a refused write keeps the document open and reports
     *   nothing here: the write half reports its own failure.
     * - Discard allows the close, and Cancel refuses it.
     *
     * @param document The document whose own rule refused the close.
     * @return true when the close may proceed.
     */
    [[nodiscard]] bool resolve(vn::appfw::Document& document) const;

  private:
    Ask  ask_;
    Save save_;
};

/**
 * @brief The question as this product asks it: a modal Save / Discard / Cancel box, then the save it may need.
 *
 * @details
 * - THE PRODUCT OWNS THE DIALOG (`G7`): the framework exposes a seam and never chooses a presentation, so the words,
 *   the buttons and the file picker a save-as needs live here.
 * - A host nobody can answer (a headless run, `--non-interactive`) answers Cancel, because a close must never discard
 *   content by itself (`appfw-close-and-quit.md` 2.12).
 *
 * @return The question, ready to install on a document manager.
 */
[[nodiscard]] CloseQuestion makeCloseQuestion();

/**
 * @brief Answers the close question for one document as the GUI product asks it.
 *
 * @details
 * - The function form `DocumentManager::setCloseQuestion()` takes: a plain function, so the installed callback captures
 *   nothing and cannot outlive what it borrowed.
 *
 * @param document The document whose own rule refused the close.
 * @return true when the close may proceed.
 */
[[nodiscard]] bool askToKeepChanges(vn::appfw::Document& document);

} // namespace robotstudio
