#pragma once

#include "appfw_global.hpp"

#include <utility>

#include <vine/String.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief The answer of ONE rule asked whether something may close: allowed, refused with a sentence, or cancelled.
 *
 * @details
 * - EVERY CLOSE RULE ANSWERS THIS, and there are three of them per act: the close gate (other work acting on the
 *   document), the document's own `canClose()` (the type replaced by `Document` as its subject), and the application's
 *   close question - plus the window gate, where the whole quit is one composed rule. One answer type means a reader
 *   learns "may this loss happen?" once (`G1`, `G4`), instead of a `String` whose empty value means "allowed" on one
 *   seam and a `bool` on the next.
 * - THREE ANSWERS, NOT TWO: the close may happen; it may be REFUSED with something to tell the user; or the user may
 *   have said "do not close" in the product's own question, which needs no sentence - the person who answered it
 *   knows why nothing happened (`appfw-close-and-quit.md` `F2`, `F8`).
 * - A rule that has nothing to say uses `cancel()`; the framework presents `reason` and never invents one.
 *
 * This is the INPUT of a rule. What the framework reports about a close is `CloseResult` / `CloseRefusal`
 * (`DocumentManager.hpp`): which rule answered, or that nothing was open - one stored fact, with `isClosed()` derived
 * from it.
 */
struct VN_APPFW_API CloseAnswer {
    /// True when the close may happen.
    bool allowed = true;

    /// What to tell the user when it may not; empty when there is nothing to say (the user cancelled).
    String reason;

    /**
     * @brief Allows the close.
     *
     * @return The answer that lets the loss happen.
     */
    static CloseAnswer allow()
    {
        return {};
    }

    /**
     * @brief Refuses the close and states why.
     *
     * @param reason What to tell the user; presented through `UserIO` by whoever asked.
     * @return The answer that keeps the object open.
     */
    static CloseAnswer refuse(String reason)
    {
        return { false, std::move(reason) };
    }

    /**
     * @brief Records that the user answered "do not close".
     *
     * @return The answer that keeps the object open and presents nothing.
     */
    static CloseAnswer cancel()
    {
        return { false, String{} };
    }
};

VN_APPFW_NS_END
