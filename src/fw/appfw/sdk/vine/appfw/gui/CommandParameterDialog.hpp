#pragma once

#include <functional>
#include <optional>
#include <vector>

#include <vine/String.hpp>

#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/appfw/gui/CommandInputForm.hpp>

VN_APPFWGUI_NS_BEGIN

/**
 * @brief A modeless form built from a command's declared parameters.
 *
 * @details
 * - The declaration is the form: one row per `CommandParameter` of the chosen `CommandParameterSet`, labelled by the
 *   parameter's `label` (else its description), pre-filled from its default, and edited with the widget its kind
 *   names - a text field for `String`, a whole-number field for `Integer`, a number field for `Double`, an `x,y,z`
 *   field for `Point3d`, a drop-down of the declared `choices` for `Choice`, and a path field with a Browse button for
 *   `File` and `Directory` - a `File` whose `require_existing` is false opens a SAVE dialog, since the command writes
 *   that path. A `String` that `names_object` is a drop-down of the target's own names when the host answers any
 *   (`objectNames()`), and a text field otherwise. A declaration with several sets puts a set drop-down above the
 *   rows.
 * - ONE HOST HOOK: `objectNames()` is the only thing a host adds to the declaration's form, and it exists because the
 *   candidate names are a fact of the OPEN document, which the declaration may not carry (`D16`). Everything else a
 *   product's form would be tempted to restate - the fields, the tokens, the blank-required refusal, the "answer
 *   exactly once" rule - is here, so a product form is a subclass with one override and no copy of this logic (`G1`,
 *   `G7`).
 * - A CAPTION IS A WORD, A DESCRIPTION A SENTENCE: a row shows `label` as its caption and, when the declaration states
 *   both, the description as the field's placeholder - which is where "what an empty value means" belongs (a blank
 *   name field says "empty keeps the package's name" without this form inventing a second sentence).
 * - What the form produces is a `CommandArguments` in the text entry's shape: the chosen set's discriminant (unless
 *   it is the default one) followed by `--name value` pairs, the values written with `CommandValue::toString()`.
 *   Dispatch validates that record against the same declaration, so the form adds no second grammar - it only turns
 *   the declaration into widgets (`appfw-command-arguments.md` 2.11).
 * - A row is omitted when it holds nothing (an empty text field, or the drop-down's "not set" entry): an absent
 *   optional parameter keeps its meaning - the command reads `std::nullopt` - instead of becoming an empty string.
 *   A required parameter with no value keeps the dialog open and says so, which is the one check the form performs
 *   itself; the kind's range and the business rules stay with the command and are reported by dispatch.
 * - The form is MODELESS: `askModeless()` shows it and returns, so the rest of the window stays usable while the user
 *   fills it in. The answer arrives exactly once through the handler, on accept, cancel or window close. The caller
 *   owns the form and decides when to destroy it; the form never deletes itself.
 * - It is an OWNED WINDOW of the window it is given: it stays above that window and is destroyed with it, and it is
 *   never the application's primary window - closing the main window still ends the application (the shutdown then
 *   cancels the read and releases the form). A dialog that was nobody's child would be a second primary window, and
 *   the main window's close would leave it on screen.
 *
 * @note Application (GUI) thread only. The form holds no command state and never dispatches anything.
 */
class VN_APPFW_API CommandParameterDialog : public CommandInputForm {
    VN_OBJECT_META_DECL;

  public:
    /**
     * @brief Constructs an empty form.
     *
     * @param owner Window that OWNS the dialog; may be null for a parentless one. The dialog is centred on it, stays
     *              above it, and is destroyed with it - a form is a window of the window that asked. The wrapper keeps
     *              presenting the widget: when the owner destroys it, the wrapper deletes itself with it, which is why
     *              the collector holds a `QPointer` and releases the form only while the widget is alive.
     */
    explicit CommandParameterDialog(Window* owner = nullptr);
    ~CommandParameterDialog() override;

  public:
    /**
     * @brief Fills the form from a declaration; replaces any form built before.
     *
     * @details
     * - The dialog takes a copy of the declaration, so the caller's table may be a temporary.
     * - The set a call without a discriminant uses is preselected; with no set marked default the first set is.
     * - Choosing another set rebuilds the rows from THAT set's parameters and defaults, because a set is a
     *   different spelling of the call, not a superset of another one.
     *
     * @param title Window title; an empty title falls back to a generic one.
     * @param sets  The command's declared parameter sets, in declaration order.
     */
    void setDeclaration(const String& title, std::vector<CommandParameterSet> sets);

    /**
     * @brief Shows the form non-modally and answers once through `handler`.
     *
     * @details
     * - Accept, Cancel and the window's close button all finish the form; the handler runs exactly once and on the
     *   application thread. A second call replaces the handler of a form that has not been answered yet.
     * - An empty declaration answers an empty `CommandArguments` immediately without showing anything: there is
     *   nothing to ask, but the caller still needs an answer to dispatch.
     * - A required field left blank keeps the form open, so the handler is not called until the row is filled in.
     * - The form is left alive after answering; hiding and destroying it is the caller's job.
     *
     * @param handler Called once with the arguments to dispatch, or `std::nullopt` when the user cancelled.
     */
    void askModeless(AnswerHandler handler) override;

  protected:
    /**
     * @brief The names a `names_object` parameter may take: what the target document calls its own objects.
     *
     * @details
     * - A SCENE OFFERS ITS OBJECTS, A DEFINITION ITS LINKS, and the document type decides - so the answer is a fact of
     *   the TARGET, never of the declaration, which is cached at registration and may not name the state of an open
     *   document (`D16`).
     * - THE BASE NAMES NONE, and a form that names none asks for the value as text: the console, a headless turn and a
     *   host that has not overridden this keep working, and the command's own resolution is what accepts or refuses a
     *   typed name (`G4`).
     * - The form asks this while it builds its rows, so the answer describes the document AS IT IS THEN; a form lives
     *   for one read, and a set change rebuilds from the same declaration rather than caching a list.
     *
     * @return The names to offer, in the order a user reads them; empty when this form can offer none.
     */
    [[nodiscard]] virtual std::vector<vn::String> objectNames() const;

  private:
    void rebuild();
    void confirm();
    /**
     * @brief The single finish path: OK, Cancel and the close button all come through here, so the handler runs once.
     */
    void onFinished(int result);

    struct Impl;
    Impl*       dptr();
    const Impl* dptr() const;
};

VN_APPFWGUI_NS_END
