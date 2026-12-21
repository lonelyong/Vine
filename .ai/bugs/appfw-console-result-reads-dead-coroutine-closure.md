# Console: a command's result was rendered against a dead coroutine lambda's captured declaration

- **Status**: Fixed (2026-12-21); `GuiTest.AConsoleCommandThatSuspendedOnItsFormStillReportsItsOutputs` covers it.
- **Found**: 2026-12-21, reported from the product owner: with `open_mesh`'s parameter form open, closing the main
  window from the taskbar left the process hanging.
- **Module**: `src/fw/appfw`
- **Files**: `gui/VisualUserIO.cpp` (`onLineEntered`, `reportCommandResult`)

## Symptom and impact

With `open_mesh`'s parameter form open, closing the main window from the taskbar hung the process. The shutdown's
`cancelPendingInput()` reached the waiting read and the read was released, but the console dispatch never finished
rendering the cancelled result: the UI thread spun inside `commandResultText()` over a destroyed declaration.

## Root cause

`onLineEntered()` started the command in an immediately invoked capturing coroutine lambda:

`[declared](Impl* self, vn::async::Task<CommandResult> task) -> vn::async::DetachedTask { ... }(this, ...)`

`declared` (the command's output declaration, `std::vector<CommandOutput>`) was a lambda capture, so it lived in the
closure object - a temporary destroyed at the end of the full expression. The detached run is eager but suspends at
its first `co_await` (the command's own dialog), so the coroutine frame held only the pointer to the dead closure.
When the read ended (shutdown, Escape, closing the form) the coroutine resumed and `commandResultText()` walked a
`std::span` built from the destroyed vector:

- with the freed closure slot still zeroed by the vector's own destructor, every declared output silently disappeared
  from the console line;
- once the form's event loop had reused that stack memory, the garbage length made the render loop run practically
  forever - the hang (the reported stack sat in `CommandResult::outputs()` / `std::vector::size()` at
  `CommandResultText.cpp` line 221).

The async module states this rule in `async_global.hpp` ("Coroutine-lambda caveat"): a coroutine lambda keeps its
captures in the closure object, which a temporary destroys at the end of the full expression; pass values as
coroutine parameters (copied into the coroutine state) or keep the closure alive.

## Fix

`VisualUserIO::Impl::reportCommandResult()` is a named static coroutine function taking `declared` as a parameter,
so the declaration is copied into the coroutine frame and lives as long as the run; `onLineEntered()` calls it
instead of the lambda. `onLineEntered()` was the only production site: every other `DetachedTask` lambda under
`src/` is capture-less, and `runGuarded()` takes its body by value (the parameter is a member of its frame).
The same immediately invoked `[&]` form in the GUI and Qt async tests was converted to named coroutine helpers
(`readFormInput` / `readFormInputAndDiscard`, `scheduleAndQuit`, `sleepThenResumeAndQuit`).

## Verification

- `GuiTest.AConsoleCommandThatSuspendedOnItsFormStillReportsItsOutputs` types a command that declares one required
  parameter and one declared output into the console, answers its form (the dispatch suspended on it), and requires
  `echo: typed-label` on the panel: the result was rendered against the declaration the run started under. With the
  dangling capture the declared output is lost (the dead vector's slot is zeroed by its destructor) or the render
  spins.

## Design constraints

**G4** (the declaration is owned by the run that renders against it), **G10** (the closure object's lifetime ends at
the full expression, so the declaration cannot be borrowed from it across the suspension) and **G11** (the failure
surfaced as a hang inside `std::vector::size()` with no frame naming the dead object).
