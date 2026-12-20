#pragma once

#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandAvailability.hpp>

#include <vine/appfw/gui/CentralDocumentHost.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/MainWindow.hpp>

VN_APPFWGUI_NS_BEGIN

/**
 * @brief Resolves the target a command dispatched now should act on.
 *
 * @details
 * - The window's central document host knows which view is on screen, and that view is the presentation a command
 *   acts on: `target.document` is its document and `target.view` is the view itself. The document is taken FROM the
 *   view on purpose - a view knows its document, the reverse is not true (see ADR-2026-10-24-command-target.md).
 * - `target.view` is the current view whenever one is shown, and nothing else about it is summarized: an ability the
 *   command needs (a 3D area = `gui::View3D`, a render mode, an editable selection) is asked of the view through the
 *   interface that names it, never through a taxonomy the framework keeps. `CommandRequirements::needs_view`
 *   declares PRESENCE; the command
 *   checks the ability itself and refuses with `NotApplicable` when the cast fails.
 * - Nothing shown, central area not ours, or no window at all (a console-only host) resolves to an EMPTY target -
 *   a legal state, not a failure: document-level commands still run, view-level ones get the uniform refusal.
 * - Resolution happens at DISPATCH time and travels with the execution, so a command never asks "what is current"
 *   while it runs: two windows or two panes can each carry their own answer.
 * - Why not let the command read `GuiApplication::centralDocumentHost()->currentView()` instead (three lines, no
 *   window, no cast)? Because that answers "what is current NOW": a command that awaits lets the user switch tabs
 *   meanwhile, and the rest of its work would then land on the wrong document. The window argument is what lets the
 *   answer belong to the dispatcher (and lets a test point at its own host).
 * - One visible view per window is the whole story (tabs, no MDI - see ADR-2026-10-24-tabs-not-mdi.md), and a view
 *   that draws several areas answers which one itself, so the initiating widget never has to be consulted.
 *
 * @param window Window the dispatch came from; may be null, and so may its dock manager and central host.
 * @return The target; every layer may be null.
 */
inline vn::appfw::CommandTarget resolveCommandTarget(MainWindow* window)
{
    vn::appfw::CommandTarget target;
    if (window == nullptr) {
        return target;
    }

    CentralDocumentHost* host = window->centralDocumentHost();
    if (host == nullptr) {
        return target;
    }

    DocumentView* view = host->currentView();
    if (view == nullptr) {
        return target;
    }

    target.document  = &view->document();
    target.view      = view;
    return target;
}

/**
 * @brief Reads a target's view as the `DocumentView` the command layer carries opaquely.
 *
 * @details
 * - This is the ONE place that casts: `CommandTarget::view` is an `Object` so that the command layer can name the
 *   target without importing GUI types (see CommandTarget in `vine/appfw/CommandAvailability.hpp`).
 *
 * @param target Target handed to the execution.
 * @return The view, or null when the target has no presentation.
 *
 * @note This is also where a view ability is asked for: cast the returned view to the capability interface that
 *       names the ability (for the 3D area: `dynamic_cast<gui::View3D*>(view)`, see `View3D.hpp`), and refuse with
 *       `NotApplicable` when that answers null.
 */
inline DocumentView* targetView(const vn::appfw::CommandTarget& target)
{
    return obj_cast<DocumentView>(target.view);
}

/**
 * @brief Runs a command from a command-bearing control: asks for its declared parameters, then dispatches it.
 *
 * @details
 * - This is the GUI's entry of the invocation matrix (`appfw-command-arguments.md` F12): the target is resolved at
 *   dispatch, the declaration is read from the registration cache (never by instantiating the command), and a
 *   command that declares parameters is collected through `UserIO::readInputAsync()` - the one seam every prompting
 *   entry shares. The visual implementation opens a modeless `CommandParameterDialog`; a console host prompts item by
 *   item. The values a click sends are the values the CLI can send. A command that declares none is dispatched as
 *   before.
 * - The call returns while the form is open; the command is dispatched from the read's continuation. The form holds
 *   the single interaction slot, so a second collection while one is open answers nothing, and host shutdown cancels
 *   the waiter through `UserIO::cancelPendingInput()`.
 * - May be called from ANY thread: this entry closes the Backstage, resolves the target and shows the form, so a call
 *   that arrives from elsewhere is posted to the application thread and returns - the command then asks through the
 *   same form a click does. With no event loop to post to it logs and does nothing (nobody could answer the form).
 * - Like the console entry, this one refuses a new command while one is already running. A second click on an Open
 *   button whose first invocation is still waiting for a file would otherwise start a command whose own read is
 *   refused by that same slot, ending in "Command cancelled" with no clue what happened.
 * - Running a command leaves the Backstage first: the command's own window (a parameter form, a file picker, a
 *   dock) belongs on the main window, so the overlay is closed before the command runs rather than after - closing
 *   afterwards would hand activation back to the main window and could raise it over what the command just showed.
 *   A command that wants the Backstage asks for it explicitly (the shell's About opens its page) and runs after
 *   this, so its `open()` wins.
 * - The arguments the form produces are tokens in the text entry's shape (the set discriminant plus `--name value`),
 *   so the one validator dispatch owns decides whether the call fits - the form keeps no grammar of its own.
 * - Cancelling the form dispatches nothing: an empty call is not what the user meant either.
 *
 * @param command Command or alias name the control names; an empty name does nothing.
 */
VN_APPFW_API void executeCommandFromUi(const String& command);

/**
 * @brief Runs a command from a command-bearing control with the values the control already states.
 *
 * @details
 * - This is the entry for a surface that IS one call: a menu entry meaning "new positioner", "export as STL". The
 *   values it carries are dispatched unchanged, and the one validator decides whether they fit the declaration -
 *   the same check a form's values and a script's values pass (`G4`, `G6`).
 * - The checks a form-asking entry performs are shared with it: an empty name does nothing, a busy interaction slot
 *   refuses the click visibly, and the Backstage leaves before the command runs.
 * - May be called from any thread, like the form-asking overload: a call that arrives from elsewhere is posted to the
 *   application thread and returns, because the Backstage and the dispatch resolve there.
 * - It differs from `executeCommandFromUi(name)` in one thing only: no form is opened, because the entry has
 *   nothing left to ask.
 *
 * @param command Command or alias name the control names; an empty name does nothing.
 * @param values  The values the surface states for this entry.
 */
VN_APPFW_API void executeCommandFromUi(const String& command, const CommandArguments& values);

VN_APPFWGUI_NS_END
