#pragma once

#include "appfw_global.hpp"

#include <vine/Signal.hpp>
#include <vine/String.hpp>

#include "Document.hpp"

VN_APPFW_NS_BEGIN

/**
 * @brief A document whose content lives in memory and changes under the user's edits.
 *
 * @details
 * - `Document` deliberately holds no content: it owns identity and lifetime and asks the type four questions. A
 *   content document is the other half - a type that keeps editable content, reports whether that content differs
 *   from what its source holds, and announces a content change once.
 * - The change signal carries THIS document, not a diff: a subscriber re-reads what it draws (the view rebuilds
 *   its scene, a panel re-reads its numbers) and the cost of that refresh belongs to the subscriber (`G4`).
 * - "Dirty" means "the content differs from what `save()` would have written"; a type whose content is disposable
 *   or auto-saved reports the same flag truthfully by never calling commitChange().
 * - The type still owns the content and the close policy; the manager records the source and the format. This base
 *   does NOT impose a close rule: a document that cannot write its source yet may keep accepting a close (see
 *   `appfw-document-model.md` D5 and the product-session rule in `apps-product-template.md`).
 *
 * @note An in-memory edit calls commitChange() exactly once, after the content is consistent: two calls for one
 *       edit rebuild every subscriber twice and, once undo exists, record two entries.
 * @note `adoptContent()` is the reverse verb: content that now EQUALS its source (a reload, a first open through
 *       a document that already exists) clears dirty and still announces once, so a subscriber never observes
 *       "new content + still dirty".
 */
class VN_APPFW_API ContentDocument : public Document {
  public:
    /**
     * @brief Fired once after the content changed, or after content equal to its source was adopted.
     *
     * @details
     * - A subscriber receives this document and re-reads what it needs; the signal carries no payload beyond the
     *   document because the content type is the type's own business.
     */
    Signal<ContentDocument&> changed;

  public:
    ~ContentDocument() override = default;

    /**
     * @brief Reports whether the content differs from what its source holds.
     *
     * @return true after a committed edit and before a successful save or an adoption.
     */
    bool isDirty() const final
    {
        return dirty_;
    }

  public:
    /**
     * @brief Announces one committed in-memory edit: marks dirty and fires changed() exactly once.
     *
     * @details
     * - A type that derives facts from its content (counts, bounds, a flattened view) overrides this, recomputes
     *   them, then calls `ContentDocument::commitChange()`; the override is public so a command holding the typed
     *   document can use the same verb.
     * - A no-op edit must NOT call this: "nothing changed" stays clean (`G4`).
     */
    virtual void commitChange();

  protected:
    /**
     * @brief Installs content that now equals its source: clears dirty and fires changed() exactly once.
     *
     * @details
     * - The type replaces its content first, then calls this: a subscriber sees the new content and
     *   `isDirty() == false` as one fact, with no "new content, still dirty" instant.
     * - This is not an edit, so it records no history entry; an undo stack that exists is cleared by the caller.
     */
    void adoptContent();

    /**
     * @brief Clears dirty without firing changed(): a successful save wrote the current content.
     *
     * @details
     * - The manager calls this through Document::markSaved() after a format's write succeeded; saving changes no
     *   content, so there is nothing to announce - subscribers already show what was written.
     */
    void markSaved() override;

  protected:
    ContentDocument() = default;

  private:
    /// Whether the content differs from what the source holds; false until the first commit or adoption.
    bool dirty_{ false };
};

VN_APPFW_NS_END
