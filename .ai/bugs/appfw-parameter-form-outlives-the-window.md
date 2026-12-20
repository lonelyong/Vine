# The parameter form outlived the main window and kept the process alive

- **Status**: Fixed (2026-12-10); `GuiTest.TheParameterFormIsAnOwnedWindowOfTheMainWindow` covers it.
- **Found**: 2026-12-10, reported from the product owner: with a command's parameter form open, the main window could
  be closed and the form stayed on screen.
- **Module**: `src/fw/appfw`
- **Files**: `gui/VisualUserIO.cpp` (`showArgumentsFormNow`, `dismissArgumentsForm`, `~VisualUserIO`),
  `gui/CommandParameterDialog.hpp`, `gui/CommandInputForm.hpp`

## Symptom and impact

With a command's parameter form open, the main window could be closed and the form remained visible - and the process
kept running with no main window, so the application never quit. The pending read also held the single interaction
slot for a form whose window was gone.

## Root cause

The modeless collector built the form with `CommandParameterDialog(nullptr)`. A parentless top-level `QDialog` is a
PRIMARY window, and `QApplication::quitOnLastWindowClosed` - the default, and the only quit path the GUI front end
states - waits for every primary window with `Qt::WA_QuitOnClose`. Closing the main window was therefore not "the last
window closed", nothing tied the form to the window whose button had opened it, and the application stayed up with
only the form on screen.

The parentless construction was deliberate, and the comment said why: "the host window may be destroyed while the read
is pending, and Qt would take the wrapper down with it". With the wrapper owning its widget (`UIElement` deletes
itself with a widget it owns), the collector's `std::unique_ptr<CommandInputForm>` would have dangled. The lifetime
problem was real; the answer was to state it, not to leave the form unowned.

## Fix

1. The generated dialog is constructed with `MainWindow::current()` as its owner, so it is an owned window of the
   window that asked; destroying that window destroys the form, and the window manager keeps it above its owner.
2. `VisualUserIO` clears `Qt::WA_QuitOnClose` on every form widget (a product form included): a parameter form is
   never a primary window, so closing the main window still ends the application, whose shutdown cancels the read and
   releases the form.
3. The collector states the pair's lifetime instead of avoiding it: `arguments_form` is a raw pointer released only
   while `arguments_form_alive` (a `QPointer`) says the wrapper and its widget are still there, and a dedicated
   `dismissArgumentsForm()` releases the previous form when the next read starts and when the I/O is destroyed.

## Verification

- `GuiTest.TheParameterFormIsAnOwnedWindowOfTheMainWindow`: the form's parent is the window's widget, it carries no
  `WA_QuitOnClose`, it is still `Qt::NonModal`, a cancelled read takes it down, and destroying the window destroys it.
- The collector cases still pass: `GuiTest.ACommandItemAsksForTheDeclaredParametersAndRunsThem`,
  `GuiTest.ASecondCollectionIsRefusedWhileOneIsOpen`, `GuiTest.CancellingPendingInputReleasesTheCollector`,
  `GuiTest.AConsoleCommandIsRefusedWhileTheParameterFormIsOpen`, `GuiTest.ARegisteredFormAnswersThroughTheCollectorAndSeesTheTarget`,
  `GuiTest.AFallingBackFactoryUsesTheGeneratedForm`, `GuiTest.AFormIsAskedForACommandWithoutADeclaration` and every
  `CommandParameterDialogTest` case.

## Design constraints

`G4` (the window relationship is stated in the headers and the design page, not implied by a comment), `G10` (the
form's lifetime has one owner per half - the wrapper's is the collector's, the widget's is the window's) and `G11` (a
form that survives its window is a visible orphan, not a silent leak).
