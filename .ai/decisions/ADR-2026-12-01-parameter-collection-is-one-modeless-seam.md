# ADR-2026-12-01: Parameter collection is one modeless seam

- Status: accepted
- Date: 2026-12-01
- Related: `../design/appfw-command-arguments.md` §2.5, §2.11, D14, T19, T20,
  `../backlog/appfw-command-arguments.md` T19, T20, T21,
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
pointer queries with the presented camera (design N17).

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. A `PickedPoint` parameter kind with its own collector | Looks explicit at the declaration | The value, token conversion and validation are already `Point3d`; a second kind repeats them the way `OutputFile` did in D14 (G1, G4). It also cannot say "typed or picked" without a third kind |
| B. A command-level setting naming the collection path | Explicit and discoverable | Host policy inside the command declaration; a console host has no 3D view, so the setting is a lie there. "Prompting is a property of the entry" (§2.11) already owns the fact (G1, G5) |
| C. Collect every parameter through the ConsolePanel input line, one at a time | One surface, no modal state | Loses the one-interaction batch for a reduced set; a visual host should not ask five fields in a command line. G8: the cost is paid by commands with no such need |
| D. One seam (`UserIO::readInputAsync()`), a modeless visual collector, and a view-pick producer on the existing `Point3d` row (chosen) | One grammar, one validator, one collector; the view stays interactive | The collector's lifetime must outlive the awaited task and be cancelled on teardown, which `exec()` made free |

## Decision

- `executeCommandFromUi()` collects through `UserIO::readInputAsync()` and never calls `askCommandInput()` itself. A
  ribbon item and a console line reach the same collector, and the host - not the command - decides how to ask.
- The visual implementation of `readInputAsync()` is **modeless**: the generated form opens with `open()` and a promise
  completed by accept or reject. The command stays suspended on the task, and the main window keeps processing input.
- A generated row's picker affordance is derived from facts the declaration already carries. `File` and `Directory`
  have dialogs today; `Point3d` gains a "pick in view" affordance. A pick writes canonical `x,y,z` into that row and
  submission runs the same validator that validates a typed value. No new kind and no second grammar.
- Tool selection is a rule in `InputRouter`, not a branch in `SceneView`: while a point pick is armed, the next view
  press routes to `OrbitCameraManipulator::pickAt()` and then disarms. The ray uses the presented camera (N17).
- Cancellation completes the same task with no arguments, exactly as cancelling the modal form does today.
- Modality is not the guard against command overlap: `VisualUserIO::onLineEntered()` already refuses a new command while
  `runningCount() > 0`. The modeless collector does not need to lock the window to preserve that rule.

## Consequences

- Good: one collection seam, one validator, and no branch over parameter kinds. The declaration still says `Point3d`,
  which is what the value is; "picked" is how the host obtained it.
- Good: a command can wait for a point from the view while the user still sees and can navigate the scene.
- Good: the file picker stops being a special case - it and the view picker are both producers of a canonical token.
- Bad / cost: a modeless collector must be kept alive by the awaiting coroutine and explicitly cancelled when its
  window or the application goes away. A modal `exec()` made that lifetime implicit.
- Bad / cost: while collection is open the view is live, so the collection state has to be visible, and a pick-armed
  press must be distinguishable from an orbit gesture before it is consumed.
- Scope: T19 (a product-supplied editor panel) stays a separate item. It replaces the whole collector for a command
  whose UI the declaration cannot express; it is not a per-parameter switch between collection paths. T20's
  `Point3dField` is the row this ADR's picker attaches to.
- Trigger (when to reopen): a second interactive parameter kind (an object selection, a region) turns the single
  pick affordance into a tool table with real rows, or a product-supplied editor proves the default collector is the
  wrong surface.

## Evidence

- `src/fw/appfw/src/gui/CommandParameterDialog.cpp`: `ask()` uses `exec()` - the fact this ADR removes.
- `src/fw/appfw/src/gui/CommandTarget.cpp`: `executeCommandFromUi()` calls `askCommandInput()` directly for a GUI item.
- `src/fw/appfw/src/gui/VisualUserIO.cpp`: `readInputAsync()` asks on the main thread, `getPoint3dAsync()` reads a
  console-line value, and `onLineEntered()` guards on `runningCount()`.
- `src/fw/appfw/src/CommandManager.cpp`: the text entry passes `prompt_missing=true`, the programmatic entries do not;
  missing required values are collected through one host-abstracted `readInputAsync()` interaction.
- `src/viz/graphics/sdk/vine/graphics/InputRouter.hpp`: picking and tool selection are the documented next rule.
- `src/viz/graphics/sdk/vine/graphics/OrbitCameraManipulator.hpp`: `pickAt()` is the existing screen ray pick.
- `src/fw/appfw/src/gui/SurfaceWindow.cpp`: `observePresentRecord()` aims pointer queries with `presentedCamera()`.
- `src/fw/appfw/sdk/vine/appfw/Command.hpp`: `CommandParameterKind::Point3d` and the parameter-set declaration.
- `.ai/design/appfw-command-arguments.md` §2.5 and §2.11: the undeclared-command fallback and the one-collector rule.
