#pragma once

#include "appfw_global.hpp"

#include <cstdint>

#include <vine/String.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief Which rule refused a close request.
 *
 * @details
 * - `Gate` is the framework's answer: a live command declared this document, so the close gate refused. The gate's
 *   sentence is `CloseResult::reason()`.
 * - `Document` is the document's own answer (`canClose()`), which carries no sentence: what refuses and what to say
 *   about it belong to the document type's product.
 * - `Question` is the application's answer: `canClose()` refused, the application installed a close question, and the
 *   answer was "do not close". It carries the answer's sentence when the question stated one (a save that failed says
 *   why) and none when the user cancelled - the person who answered needs no explanation.
 * - `NotOpen` is the manager's answer: it holds no document with the requested id, so no close was attempted and
 *   nothing changed. This is a different outcome from `None`, which means the document did close.
 * - `None` is the only value a successful close reports.
 *
 * The values are APPENDED, never reordered: a plugin compares them across the module boundary.
 */
enum class CloseRefusal : std::uint8_t
{
    None,     // The document closed.
    Gate,     // The close gate refused; reason() carries its sentence.
    Document, // The document's canClose() refused.
    NotOpen,  // No open document has the requested id; nothing was attempted.
    Question, // canClose() refused and the application's close question did not allow the close.
};

/**
 * @brief The outcome of one close request: which rule answered, and the sentence it stated.
 *
 * @details
 * - The result is returned rather than only logged because the party that ASKED for the close is the one that can
 *   present it: the window's tab, a floating window, the console command. A close that reports only "no" is the
 *   failure mode this type exists to remove.
 * - THE OUTCOME IS ONE FACT, HELD ONCE: the refusal kind is the whole answer, and `None` means the document closed -
 *   `isClosed()` derives from it, so an outcome cannot say "closed" and name a refusing rule at the same time (`G1`,
 *   `G4`). A second `bool` member would be the same fact spelled twice, and its default would be a contradiction.
 * - `refusal()` says WHICH rule answered, because they answer to different owners: the gate's sentence is the
 *   framework's to show, while the document's veto is product knowledge with no framework sentence.
 *
 * This header is the OUTCOME vocabulary (`CloseResult` / `CloseRefusal` / its presentation). The INPUT of a close rule
 * is `CloseAnswer` in `CloseAnswer.hpp`; `DocumentManager.hpp` includes both because a document close is one ask and
 * one outcome.
 */
class VN_APPFW_API CloseResult {
  public:
    CloseResult() = delete;

    /**
     * @brief Constructs the outcome of one close request.
     *
     * @param refusal Which rule answered; `None` means the document closed, `NotOpen` means nothing was attempted.
     * @param reason  The refusing rule's sentence; empty when it stated none, and always empty for `None` / `NotOpen`.
     */
    CloseResult(CloseRefusal refusal, String reason = {});

  public:
    /**
     * @brief Returns whether the document was closed.
     *
     * @return true exactly when refusal() is `None`; there is no other state it can report.
     */
    bool isClosed() const noexcept;

    /**
     * @brief Returns which rule answered the close.
     *
     * @return The rule's kind; `None` exactly when the document closed, `NotOpen` when the manager did not hold it.
     */
    CloseRefusal refusal() const noexcept;

    /**
     * @brief Returns the refusing rule's sentence, or an empty string.
     *
     * @return The sentence of the rule that refused - the close gate's, or the close question's when it stated one;
     *         empty for `Document`, `NotOpen`, `None`, and a question the user answered with "do not close".
     */
    const String& reason() const noexcept;

  private:
    CloseRefusal refusal_;
    String       reason_;
};

/**
 * @brief Presents a close refusal through the current application's `UserIO`, when the outcome carries a sentence.
 *
 * @details
 * - THE ONE PRESENTATION OF A CLOSE REFUSAL: the window's close gate (which holds a `CloseAnswer`), the document's
 *   tab, a floating window and `close_document` (which hold a `CloseResult`) all reach the user through this rule, so
 *   the sentence a rule stated is shown the same way wherever the ask came from (`G1`, `G6`).
 * - A refusing rule's sentence is shown when it stated one (the close gate always does; a close question does when it
 *   could not settle the refusal). A `Document` refusal and `NotOpen` are silent, and so is a cancelled answer: the
 *   first two have nothing to say, and the third was answered by the person who asked for the close.
 * - This is the framework's presentation of its own answer, not a dialog: it writes one line through the application's
 *   text channel. A product that wants a modal asks inside its own gate, where the question belongs.
 * - A process with no current application, or one that has no `UserIO`, presents nothing; the outcome is still the
 *   caller's to read.
 *
 * @param result The close outcome to present; only a refusal that stated a sentence is written.
 */
VN_APPFW_API void presentCloseRefusal(const CloseResult& result);

VN_APPFW_NS_END
