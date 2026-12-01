#pragma once

#include <optional>
#include <span>
#include <vector>

#include <vine/String.hpp>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/gui/Window.hpp>

VN_APPFWGUI_NS_BEGIN

/**
 * @brief A modal form built from a command's declared parameters.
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
 *
 * @note Application (GUI) thread only. `ask()` runs modally and returns after the user answered.
 */
class VN_APPFW_API CommandParameterDialog : public Window {
    VN_OBJECT_META_DECL;

  public:
    /**
     * @brief Constructs an empty form.
     *
     * @param owner Owner window the dialog is centred on; may be null for a parentless dialog.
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
     * @brief Runs the form modally and answers the call it describes.
     *
     * @details
     * - An empty declaration answers an empty `CommandArguments` without showing anything: there is nothing to ask.
     *
     * @return The arguments to dispatch, or `std::nullopt` when the user cancelled.
     */
    std::optional<CommandArguments> ask();

  private:
    void rebuild();
    void confirm();

    struct Impl;
    Impl*       dptr();
    const Impl* dptr() const;
};

/**
 * @brief Builds the generated form from a declaration, runs it modally and answers the call it describes.
 *
 * @details
 * - This is the one place a GUI turns a declaration into a dialog, so the synchronous GUI entry
 *   (`gui::executeCommandFromUi()`) and the visual `UserIO::readInputAsync()` share it instead of each building its own
 *   form (G1/G6).
 * - The answer is the text entry's record (the set discriminant unless default, then `--name value`); the caller
 *   dispatches it, and the one validator decides whether it fits.
 *
 * @param owner Owner window the dialog is centred on; may be null.
 * @param title Window title; empty falls back to a generic one.
 * @param sets  Declared parameter sets, in declaration order.
 * @return The arguments, or `std::nullopt` when the user cancelled.
 */
VN_APPFW_API std::optional<vn::appfw::CommandArguments>
    askCommandInput(Window* owner, const String& title, std::span<const vn::appfw::CommandParameterSet> sets);

VN_APPFWGUI_NS_END
