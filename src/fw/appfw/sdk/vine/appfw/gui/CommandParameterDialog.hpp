#pragma once

#include <functional>
#include <optional>
#include <vector>

#include <vine/String.hpp>

#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/appfw/gui/Window.hpp>

VN_APPFWGUI_NS_BEGIN

/**
 * @brief A modeless form built from a command's declared parameters.
 *
 * @details
 * - The declaration is the form: one row per `CommandParameter` of the chosen `CommandParameterSet`, labelled by the
 *   parameter's description, pre-filled from its default, and edited with the widget its kind names - a text field
 *   for `String`, a whole-number field for `Integer`, a number field for `Double`, an `x,y,z` field for `Point3d`, a
 *   drop-down of the declared `choices` for `Choice`, and a path field with a Browse button for `File` and
 *   `Directory` - a `File` whose `require_existing` is false opens a SAVE dialog, since the command writes that path.
 *   A declaration with several sets puts a set drop-down above the rows.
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
 *
 * @note Application (GUI) thread only. The form holds no command state and never dispatches anything.
 */
class VN_APPFW_API CommandParameterDialog : public Window {
    VN_OBJECT_META_DECL;

  public:
    /**
     * @brief Called once with the answer, on the application thread.
     *
     * @details `std::nullopt` means the user cancelled or closed the form; empty `CommandArguments` is a real answer
     *          (a declaration with no parameters has nothing to ask, yet the command still runs).
     */
    using AnswerHandler = std::function<void(std::optional<CommandArguments>)>;

    /**
     * @brief Constructs an empty form.
     *
     * @param owner Owner window the dialog is centred on; may be null for a parentless dialog. A collector that keeps
     *              the form alive across the owner's lifetime passes null on purpose: Qt would otherwise delete the
     *              widget - and with it this wrapper - while the read is still waiting.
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
    void askModeless(AnswerHandler handler);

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
