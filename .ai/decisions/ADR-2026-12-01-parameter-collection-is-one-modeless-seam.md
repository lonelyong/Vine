# ADR-2026-12-01: Parameter collection is one modeless seam

- Status: accepted
- Implementation status: the one-seam / modeless collector half landed on 2026-12-02; the view-pick producer half is
  not in the tree and has no trigger. T21 was deleted from the backlog because the collector item is done and the
  view pick was given only as an example of what the modeless seam enables.
- Date: 2026-12-01
- Related: `../design/appfw-command-arguments.md` §2.5, §2.11, D14, T19, T20,
  `../backlog/appfw-command-arguments.md` T19, T20,
  `../design/graphics-architecture.md` §2.5

## Background

`CommandParameterKind::Point3d` names a value that parses from `x,y,z`. The visual host asks for it through
`VisualUserIO::getPoint3dAsync()`, which reads the ConsolePanel input line; the generated form's `Point3dField`
(T20) is the same idea in a row. Neither can answer a command that needs the user to **pick a point in the 3D view**.

The obstacle is not the value model, it is the collection UI. `CommandParameterDialog::ask()` uses `exec()`, so while
parameters are being collected the main window cannot be clicked - the 3D view is unreachable. The seam is also only
half unified: `executeCommandFromUi()` calls `askCommandInput()` directly for a ribbon item, while a console line
reaches prompting through `CommandManager` and `UserIO::readInputAsync()`. §2.11 says there is one collector; the code
has two entries into it.

The pieces a view pick needs already exist: `OrbitCameraManipulator::pickAt()` ray-picks a screen point,
`InputRouter` documents tool selection as its next rule, and `SurfaceWindow::observePresentRecord()` already aims
pointer queries with the presented camera (design N17). Only the collector half was implemented: the modeless seam
is in the tree, but no command needs a point picked in the view, so the producer half stays unimplemented.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. A `PickedPoint` parameter kind with its own collector | Looks explicit at the declaration | The value, token conversion and validation are already `Point3d`; a second kind repeats them the way `OutputFile` did in D14 (G1, G4). It also cannot say "typed or picked" without a third kind |
| B. A command-level setting naming the collection path | Explicit and discoverable | Host policy inside the command declaration; a console host has no 3D view, so the setting is a lie there. "Prompting is a property of the entry" (§2.11) already owns the fact (G1, G5) |
| C. Collect every parameter through the ConsolePanel input line, one at a time | One surface, no modal state | Loses the one-interaction batch for a reduced set; a visual host should not ask five fields in a command line. G8: the cost is paid by commands with no such need |
| D. One seam (`UserIO::readInputAsync()`), a modeless visual collector, and a view-pick producer on the existing `Point3d` row (chosen) | One grammar, one validator, one collector; the view stays interactive | The collector's lifetime must outlive the awaited task and be cancelled on teardown, which `exec()` made free |

## Decision

- **Landed**: `executeCommandFromUi()` collects through `UserIO::readInputAsync()` and never builds a form itself. A
  ribbon item and a console line reach the same collector, and the host - not the command - decides how to ask.
- **Landed**: the visual implementation of `readInputAsync()` is **modeless**. `CommandParameterDialog::askModeless()`
  shows the form and answers once through a handler; `VisualUserIO` owns the form, keeps it in the same single
  interaction slot as every console read, and resumes the command from the shared `done` event. The click returns
  while the user fills the form in.
- **Landed**: cancellation completes the same task with no arguments. Closing the form, `cancelPendingInput()` and
  host shutdown all release the waiter; the second collection while one is open is refused by the same slot rule.
- **Landed**: modality is not the guard against command overlap: `VisualUserIO::onLineEntered()` refuses a typed
  command while `runningCount() > 0`, and `executeCommandFromUi()` applies the same guard to ribbon and Backstage
  clicks. Without the GUI half, a second click on an Open button starts a command whose own file read is refused by
  the single slot, which surfaces as a misleading "Command cancelled". The modeless collector does not lock the window
  to preserve that rule.
  > **Correction (2026-12-06).** The GUI half now asks the SLOT, not the run count: `UserIO::hasPendingInput()` (plugin
  > ABI 24u) answers whether a read is waiting, and `executeCommandFromUi()` refuses only then. The old rule answered a
  > question the serialization gate already answers, so a ribbon switch that declares no document target stayed
  > clickable while it was refused with "A command is running, please wait" - the gate said yes, the entry said no.
  > The console keeps its run-count rule (a REPL is one line long). `appfw-command-arguments.md` C9 states the
  > corrected rule.
- **Deferred, trigger-gated**: a generated row's picker affordance is derived from facts the declaration already
  carries. `File` and `Directory` have dialogs today; `Point3d` would gain a "pick in view" affordance writing canonical
  `x,y,z` into that row, with submission running the same validator. No new kind and no second grammar.
- **Deferred, trigger-gated**: tool selection would be a rule in `InputRouter`, not a branch in `SceneView`: while a
  point pick is armed, the next view press routes to `OrbitCameraManipulator::pickAt()` and then disarms, using the
  presented camera (N17). Without a consumer this would be a tool table with one row - G8 says wait for the trigger.

## Consequences

- Good: one collection seam, one validator, and no branch over parameter kinds. The declaration still says `Point3d`,
  which is what the value is; "picked" is how the host obtained it.
- Good: a command can wait for a point from the view while the user still sees and can navigate the scene.
- Good: the file picker stops being a special case - it and the view picker are both producers of a canonical token.
- Bad / cost: a modeless collector must be kept alive by the awaiting coroutine and explicitly cancelled when its
  window or the application goes away. A modal `exec()` made that lifetime implicit. This is paid now: the form has no
  Qt parent, is owned by `VisualUserIO`, and is dismissed through a QPointer-guarded post from any cancelling thread.
- Bad / cost (deferred half): while a pick is armed the view stays live, so the collection state has to be visible and
  a pick-armed press must be distinguishable from an orbit gesture before it is consumed.
- Scope: T19 (a product-supplied editor panel) stays a separate item. It replaces the whole collector for a command
  whose UI the declaration cannot express; it is not a per-parameter switch between collection paths. T20's
  `Point3dField` is the row this ADR's picker attaches to.
- Trigger (when to reopen): a second interactive parameter kind (an object selection, a region) turns the single
  pick affordance into a tool table with real rows, or a product-supplied editor proves the default collector is the
  wrong surface.

## Evidence

- `src/fw/appfw/src/gui/CommandParameterDialog.cpp`: `askModeless()` shows the form and `onFinished()` answers once.
  Before the change, `ask()` used `exec()` - the fact this ADR removes.
- `src/fw/appfw/src/gui/CommandTarget.cpp`: `executeCommandFromUi()` awaits `UserIO::readInputAsync()` and dispatches
  from the continuation. Before the change it called `askCommandInput()` directly for a GUI item.
- `src/fw/appfw/src/gui/VisualUserIO.cpp`: `readArguments()` uses the shared single-read slot; the form is owned by
  `Impl` and dismissed from `endRead()`. `getPoint3dAsync()` still reads a console-line value, and `onLineEntered()`
  guards on `runningCount()`.
- `src/fw/appfw/src/CommandManager.cpp`: the text entry passes `prompt_missing=true`, the programmatic entries do not;
  missing required values are collected through one host-abstracted `readInputAsync()` interaction.
- `src/viz/graphics/sdk/vine/graphics/InputRouter.hpp`: picking and tool selection are the documented next rule.
- `src/viz/graphics/sdk/vine/graphics/OrbitCameraManipulator.hpp`: `pickAt()` is the existing screen ray pick.
- `src/fw/appfw/src/gui/SurfaceWindow.cpp`: `observePresentRecord()` aims pointer queries with `presentedCamera()`.
- `src/fw/appfw/sdk/vine/appfw/Command.hpp`: `CommandParameterKind::Point3d` and the parameter-set declaration.
- `.ai/design/appfw-command-arguments.md` §2.5 and §2.11: the undeclared-command fallback and the one-collector rule.

## Correction (2026-12-10)

- **The collector no longer passes null.** The cost note above said the modeless form "has no Qt parent, is owned by
  `VisualUserIO`, and is dismissed through a QPointer-guarded post". In use that made the form a PRIMARY window: a
  parentless top-level `QDialog` keeps `QApplication::quitOnLastWindowClosed` waiting, so closing the main window left
  the form on screen over a window that was gone and the process never quit.
- The generated dialog is now constructed with `MainWindow::current()` as its owner (`CommandParameterDialog(owner)`
  already supported a parent) and `VisualUserIO` clears `Qt::WA_QuitOnClose` on every form widget. A form is an owned
  window of the window that asked - never a primary window: destroying the window destroys it, and closing the last
  primary window still ends the application, whose shutdown cancels the read and releases the form.
- The lifetime duty the parentless rule was avoiding is now stated instead of implied: the wrapper deletes itself
  with the widget it presents (`UIElement` ownership), so the collector holds `arguments_form` as a raw pointer used
  only while `arguments_form_alive` (a `QPointer`) says the pair is alive, and `dismissArgumentsForm()` never deletes
  a wrapper Qt already deleted.
- Residual (platform): `QWidget::close()` on the owner does not hide a child window - Qt leaves owned windows to the
  window manager, and the offscreen test platform does nothing - so the form goes when the application exits, not at
  the instant the owner hides. `GuiTest.TheParameterFormIsAnOwnedWindowOfTheMainWindow` pins the ownership, the
  attribute and the destruction; `appfw-command-arguments.md` 6.13 states the trap.
