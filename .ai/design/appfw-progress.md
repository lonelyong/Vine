# appfw's ambient progress (`ProgressHost`)

> **Status**: current
> **Last verified**: 2026-12-27
> **Scope**: `ProgressHost`'s ownership, its push model, the one foreground slot with its background role, and the presenters that observe it (status bar, headless console, task list) and their contracts.
> **Sources**: `ProgressHost.hpp`, `OperationProgress.hpp`, `Command.hpp`, `gui/ProgressPresenter.hpp`, `ConsoleProgressReporter.hpp`, the app_shell task list (designed), `tests/test_gui`.
> **Backlog**: `../backlog/appfw-progress.md`

## 1. Overview

### 1.1 Problem and background

"what is the application doing right now" is application state: it must be reported across threads, subscribed by several presenters (status bar, console, splash), and at run
time there may be no foreground host. The host belongs to appfw because it needs Core's `Signal`; base's `vn::Progress` offers the dependency-free progress primitives only.

### 1.2 Goals

- `ProgressHost`: a process-level registry, a foreground stack, labels, a shared cancel source and change notification.
- One foreground slot per process: the stack is depth (nested children), a background host is outside it and never drives the main bar.
- Three consumers: `gui::ProgressPresenter` (the status bar), `ConsoleProgressReporter` (headless) and the task list (the shell's `show_tasks`).
- Zero wake-ups when idle: no timer is armed when there is no pending deadline.

### 1.3 Non-goals

- No polling model; notification is driven by state changes.
- The whole progress module does not move into appfw (`ProgressIndicator` / Range / Scope stay dependency-free).
- No foreground host is built in a constructor; a process that never runs a startup must not be judged "busy".
- No task history in the task list: it shows live hosts only. The `CommandManager::executed` event is the hook when "did the last one finish" is asked for (`../backlog/appfw-progress.md`).
- The registry does not decide which command may run; the command gate owns admission and the busy policy (`appfw-command-manager.md` 2.3).

### 1.4 One-paragraph conclusion

`ProgressHost` is appfw's process-level foreground stack plus a `Signal<>` change notification; presenters subscribe and marshal on their own, and base's
`ProgressIndicator` / Range / Scope keep doing the dependency-free progress arithmetic.

## 2. Design Points

### 2.1 The three layers

- **base / `vn::Progress`**: `ProgressIndicator` (a [0,1] scale, an atomic position, an external cancel token) and `ProgressRange` / `ProgressScope` (cutting the scale into
  intervals). No external dependency.
- **appfw / `vn::Appfw`**: `ProgressHost` — the process-level registry, the foreground stack, labels, the shared cancel source and change notification.
- **The presentation layer**: `gui::ProgressPresenter`, `ConsoleProgressReporter`.

The dependency direction: appfw → `vn::Progress`; `ProgressHost.hpp` returns ranges and scopes by value, so `vn::Progress` is a **PUBLIC** link dependency of appfw.
`VN_APPFW_PLUGIN_ABI_VERSION` is currently **22u**.

### 2.2 The push model

- `ProgressHost::changed()` returns a process-level `Signal<>` that fires when a host registers or unregisters, when the foreground stack is pushed or popped, when a label
  changes (setting the same value does not fire), when a host enters or leaves a **waiting** scope (a waiting host is omitted from the presentation reads), when a stop is requested through any copy of the
  host's shared cancel state (`Snapshot::cancelSource.stop_requested()` - the one fact the "Cancelling…" presentation reads, with no second flag), and when an
  indicator's position crosses a whole percentage point (including reaching the end and being reset).
- The signal **carries no payload**: the unregister notification is emitted from the host's destructor, and carrying a pointer would hand the observer an object that is
  dying. An observer **takes a value snapshot** (`currentSnapshot()` / `foregroundSnapshots()`), copied under the registry lock: re-sampling a pointer is not enough,
  because the operation destroys its host on whichever thread it ran on, so the pointer can die between the sample and the read.
- A snapshot names its host by `Snapshot::id` (a process-unique number, never reused) instead of a pointer - that is how a presenter tells "a new operation owns the bar"
  from "the same one reported again" - and it carries the shared `std::stop_source`, so the cancel button stays valid after the host is gone.
- An observer that needs MORE than one list takes **one read**: `currentView()` returns the foreground chain and every active host sampled under the same lock and derives
  `backgroundCount()` from them. Asking `foregroundSnapshots()` and `activeHostCount()` separately answers from two instants, so a host that registered between the calls
  can be counted as "background" while it already owns the bar (`G1`, `G10`).
- The firing thread is the thread that changed the state (possibly a worker): the presentation layer marshals on its own; firing happens outside the lock and never nests
  with the registry lock.
- `foreground` is a PROJECTION of the same copies as `active`, never a second sample: each host's indicator and label are read once, and the chain is by construction a
  subset of the registry from one instant (`G10`).
- A stage transition is ONE visible change, published exactly once: `scope(name, max)` stores the label, resets the
  scale, and lets the announcement happen - the reset announces itself when the previous position had been announced
  (a finished bar must be seen to restart), and `scope()` publishes the label when it had not, because a fresh run's
  reset announces nothing and would otherwise carry the previous name until its first percent step
  (`ProgressIndicator::announcedPosition()`). A synchronous observer that samples from `changed()`
  therefore never sees the new stage at the previous stage's position, and never sees the same transition twice
  (`G3`).

### 2.3 Where the sources merge

`ProgressIndicator::setPositionCallback(std::function<void()>)` calls back once only when "a whole percentage point is crossed / the end is reached / the position is
reset", while `increment()` is a per-item hot path. Measured (-O3, 20 million items): `next(1)` went from 10.0 to 9.9 ns/item and the 20 million items fired **101**
notifications.

### 2.4 A foreground slot is occupancy; the stack is depth (G1, G4)

- What: one top-level operation at a time drives the main bar. A nested `executeChild()` `LongRunning` child of a FOREGROUND chain pushes onto the same stack (depth, breadcrumb, innermost drives); a child of a background task stays off it with its parent, because the role belongs to the chain. A host outside the stack is a **background host** that runs in parallel and only feeds the badge. "One foreground task" means one slot, not one host.
- What a command reports into is NOT this stack query: the command manager hands each execution its own host as `CommandExecutionContext::progress()` (an `OperationProgress` surface), so the same code reports into its own host whether it owns the bar or runs beside it. `ProgressHost::foregroundHost()` answers only "which host drives the bar?" and is for presenters, tests and embedders.
- Why: two top-level tasks driving one bar would have to arbitrate ownership and would make the cancel button ambiguous; nesting is the only "many" the single bar can express, and its order is the command chain's own.
- Boundary: the registry does not enforce the policy. Which command may take the slot, and which may run as background, is the command gate's rule (`appfw-command-manager.md` 2.3); the registry only reports what is.

### 2.5 A background host is admitted by the gate, never promoted (G3, G8)

- What: a top-level `LongRunning` command that declares no document target and is admitted while the slot is held gets a background host: it is registered, counted and listed, but it is not pushed onto the foreground stack, does not claim `foreground_busy`, and never drives the main bar - its nested `LongRunning` children included. When the foreground task ends the background one stays background. The command reaches that host through `CommandExecutionContext::progress()`, never through `ProgressHost::foregroundHost()`.
- Why: promoting it would be queue semantics wearing a bar - the newest finish changes what the user is watching, and the ordering is hidden (`D7` of `appfw-command-manager.md`). A background task is visible where it matters (the badge and the task list) and silent where it would lie (the main bar).
- Boundary: a background task's work must not share the document (`appfw-command-manager.md` 2.3); the registry cannot check that and the declaration is the contract.

### 2.6 One registry, presenters with different time constants (G1, G11)

- What: the bar is a **delayed indicator** - it appears 400 ms after a foreground **chain** appears and hides 300 ms after the stack empties - while the task list is an **exact view** (a row exists exactly while its host is registered). The clock belongs to the operation, not to the host currently driving it: a nested child taking over keeps the deadline, so a chain of stages each shorter than 400 ms still shows its bar. Both read the same snapshots; neither owns task state. When the foreground task ends and only background tasks remain, the bar hides and the badge stays: the list is then the only place that shows what is still running. The presenter is an ordinary left-side item of the status bar (`appfw-status-bar.md` F2), and its cluster reads slim square-cornered progress track, fixed-width percentage readout, glyph cancel control, icon-and-count background badge, message last - only the message resizes, so no control moves when a stage name or percentage changes; the track paints no text and the percentage is a separate readout (`2.7`'s rule for the task list is the same one: `position == 0` means "no progress reported yet"). While indeterminate the readout stays reserved as a blank fixed-width cell, so the controls after it never shift when progress starts or stops. The presenter derives "determinate" from the LIVE position on every refresh, never from a remembered "has reported" flag: a host that starts a new scale reads as busy again (`N5`).
  **The message names every host on the chain by ONE rule**: its stage label, else the title it was created with, else an ellipsis. A single host reads as that name; a chain reads as `parent \u25B8 child`; a nested command that reports before naming its stage therefore still appears by what it is, never as a blank segment.
  **One refresh writes the WHOLE cluster** - track visibility/range/value, percentage readout and visibility, stage text, cancel control's enabled state, badge icon/count/tooltip and the visibility of the track, percentage, cancel and message - from one `currentView()` plus the show gate. Writing only the fields that "changed" is what used to let a value survive from an earlier operation (the old 100 %, a message without its bar, a cancel button in a background-only cluster); with a total write the widget state is a function of the view, never a memory of the previous run. The track, percentage readout and stage message follow the show gate TOGETHER: they appear after 400 ms and disappear when the host leaves, while the cluster itself may stay up for the background badge or the hide delay - a cluster up for either reason shows no track, percentage or message. The glyph icons are painted from the palette's text colours (with disabled mode) and re-tint on a theme change.
- **A wait is not work, and a stop request is visible at once.** A host in a waiting scope (an operation waiting for the user - a prompt or a
  picker - marked by `OperationProgress::waiting()`) is alive but not running: the registry's presentation reads omit it - and the foreground chain it blocks, so a
  parked chain is not counted as background either - and occupancy queries (`hasForegroundHost()`, `activeHostCount()`) keep counting it. Every presenter consumes
  those reads, so no presenter needs a waiting filter of its own: the status bar hides the track, percentage, cancel and stage, the task list omits the row and the console prints
  nothing; the show delay starts over when the work resumes. When `Snapshot::cancelSource.stop_requested()` turns true, the cluster stays up, the close-glyph
  cancel control becomes disabled and the line reads the translated "Cancelling…" (the underlying stage stays in the tooltip); the task list shows the same stage text and a disabled
  cancel. Because the fact is the shared stop state and its request fires `changed()`, the status bar, the task list and a cancel requested from anywhere else agree
  without polling, and a click on the cancel control is acknowledged even before the operation reaches its next cancellation checkpoint.
- Why: a bar that appears for every 50 ms command is noise, and a list that lags would be a second truth. The delay is the bar's own presentation policy, not a fact about the task. A bar with a cancel control during a prompt promises a cancellation that cannot reach the read (`UserIO::cancelPendingInput()` is the only unblock), and a cancel click with no visible response reads as a dead control (`G4`, `G11`).
- Boundary: the two are not redundant - one is ambient, the other is complete; their disagreement is a time-constant difference, never a state difference.

### 2.7 The task list reads value snapshots and owns no task state (G1, G5, C6)

- What: `TaskListPanel` (app_shell, dock id `vine.dock.tasks`, opened by `show_tasks`) asks `ProgressHost` for ONE `currentView()` per refresh and redraws on `changed()` - the presentation view from the same instant, so a row set and its foreground roles cannot describe two different registries. The view omits a host waiting for the user (and the chain it blocks), so it has no row while the wait lasts, and a row whose `cancelSource.stop_requested()` is true shows "Cancelling…" with its cancel button disabled. It needs one addition that landed with it: `Snapshot::title` - the task's identity (set once by the creator: the command manager uses the command's description, `StartupProgress` says "Starting") separate from the live `label` (the stage). A row shows the title, the label, the progress, the role (foreground rows in stack order, indented; background rows after) and a cancel button. `position == 0` is the same "no progress reported yet" rule the bar uses. Live hosts only.
- Why: the registry is already the task registry; a list that kept its own rows would be a second truth that drifts on every register/unregister (`G1`), and one presenter-side heuristic for "busy" would drift from the other's (`G5`).
- Boundary: the list is a presenter, not a manager - its only control is cancel, which requests a stop on that host's source. Nested foreground rows share their chain's stop source, so a row's cancel stops the operation, not one nesting level. The badge is the list's contextual second entry: the presenter exposes the activation and the shell connects it to `show_tasks`, so appfw names no shell command (`G2`).

### 2.8 A nested child is a TASK or a STAGE of its caller (`G1`, `G4`, `G14`)

- What: two `executeChild` shapes, and the difference is the progress surface the child is handed. `executeChild(name, args)`
  makes the child a **task**: it owns its scale, drives the bar with its own 0-100 % while it runs, and the badge and the
  task list count it. `executeChild(name, args, portion)` makes it a **stage**: it gets no host at all and reports inside a
  `ProgressRange` the caller carved from its own scale with `next(share)` (`2.5`'s role table now has this third row:
  "inside a portion, so it never reaches the registry").
- Why: a percentage that means "this stage" on one call and "the operation" on the next has two meanings, and a bar that
  walks forward, jumps back to 0 % for a child and then forward again is unreadable - it is read as a retry. A stage has no
  host, so "a background chain never touches the bar" and "a stage is not a task" become structural: the registry has
  nothing to count, promote or cancel for it (`G12`).
- Why the call and not a flag or a global mode: the caller knows whether the child is part of its own work or a job of its
  own, and the argument is the declaration - visible where a secondary developer reads it (`G1`, `G4`). A per-command flag
  would let one command be a stage in one call and a task in another while claiming one identity.
- Boundary: the child's CODE does not change between the modes - `scope(name, max)`, `setLabel()` and `isObserved()` mean one
  thing, and `range()` is "the root of this execution's scale" (a stage's root is its portion, already positioned and never
  reset). A helper that takes the surface (`appfw`'s `runOnWorker`) therefore works in both. The mode is visible only
  where it is DECLARED (the caller's call) and never as a flag the child branches on.
- Boundary: a stage borrows the message line the way it borrows the share - the framework writes the child's title while it
  runs and restores the owner's own label when it returns, on every outcome. A stage of a stage still names the host that
  owns the scale.
- Boundary: one child at a time (`C11`). The parent awaits its child, and the chain is a stack plus a breadcrumb, so a second
  live child would be recorded as one nested inside the other; work that runs beside a stage belongs inside it, where it
  carves its own portions (`base-progress.md` R7).

### 2.9 One worker/install split and one hop helper (G1, G4)

- **What**: `CommandProgress.hpp` states the command-layer pattern in four pieces: `kWorkerStageShare` (the share a
  worker call owns), `beginOperationProgress(progress, label)` (reset the execution's scale and name its first stage),
  `workerStage(root)` (carve the worker's range), `installStage(progress, root, label)` (the application-thread band
  that stays open until its block ends), and `runOnWorker(progress, range, label, work)` (the one hop onto a worker,
  handing the callable its range).
- **Why**: the calling thread is the application thread, so a synchronous read or kernel keeps the event loop from
  painting the bar or taking the cancel click; and without a band for the install half the run reaches 100 % in the
  worker and then sits there while the document is installed and the first frame is drawn. Two products copied this
  rule once (MeshStudio) and needed it again (RobotStudio), so it moved to the framework before the second copy
  existed (`G1`).
- **Boundary**: the helper takes the surface, never a `ProgressHost`; it reads the same in a task and a stage
  execution (`2.8`), and an unobserved execution gets inert scopes and an inert range, so a command keeps one code
  path. What the install stage DOES is the command's, not the helper's.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | The foreground stack | host registration / unregistration, `setForeground`, nested push / restore | landed |
| F2 | Change notification | `changed()` fires on a state change or a whole percentage point | landed |
| F3 | Status-bar presentation | `ProgressPresenter` subscribes + 400 / 300 ms single-shot timers | landed |
| F4 | Headless presentation | `ConsoleProgressReporter` subscribes + one-shot wake-up | landed |
| F5 | Cancellation | `ProgressIndicator`'s external cancel token, shared | landed |
| F6 | Background hosts and the badge | a host outside the foreground stack runs in parallel; the presenter shows a compact task-glyph plus count pill with the translated `Background %1` tooltip | landed (no command consumer yet) |
| F7 | The task list | every live host as a row (title, stage, progress, role, cancel), opened by `show_tasks` and the badge | landed |
| F8 | A nested child as a task or a stage | `executeChild(name, args)` = own scale; `executeChild(name, args, portion)` = a share of the caller's scale, no host, continuous bar | landed |
| F9 | The worker/install split | `CommandProgress.hpp`: one scale, the worker band, the install band and the one hop helper | landed |

### 3.1.1 F1 The foreground stack

- **Behaviour**: `ProgressHost` holds the process-level registry and the foreground stack; `setForeground(true)` promotes, a nested sub-command of a foreground chain pushes, and the destructor
  restores the parent host automatically; a nested sub-command of a background task stays off the stack.
- **Constraints** (C1): with no foreground host `foregroundHost()` is nullptr; the startup phase is a foreground host itself.
- **Requirements** (R1): a constructor builds no foreground host; a process that never runs a startup must have `isBusy()` false (the presenter's `isBusy()` answers "any host is active", the foreground or a background one).
- **Acceptance** (T1): `ProgressHostTest`'s registry / foreground-stack cases.
- **Caveat** (N1): the presenter's `isBusy()` = at least one host is active; `Application::isBusy()` = a foreground host exists (the gate's fact). They deliberately differ for a background task.

### 3.1.2 F2 Change notification

- **Behaviour**: `changed()` fires on register / unregister, push / pop, a label change, a whole percentage point / the end / a reset.
- **Constraints** (C2): the signal carries no payload; firing happens outside the lock; the unregister notification is emitted inside the host's destructor.
- **Requirements** (R2): setting the same label does not fire; observers take `currentSnapshot()` / `foregroundSnapshots()` and never dereference a sampled pointer.
- **Acceptance** (T2): `ProgressHostTest`'s `changed()` merging case (about 100 fires for 10,000 items).
- **Caveat** (N2): the firing thread may be a worker; the presentation layer marshals with its own `QMetaObject::invokeMethod`.

### 3.1.3 F3 Status-bar presentation

- **Behaviour**: `gui::ProgressPresenter` subscribes to `changed()` and then stops polling; it arms one single-shot `QTimer` each for "400 ms show delay" and "300 ms hide
  delay". The cluster is a slim palette-driven track with a fixed-width percentage readout, a palette-painted close-glyph cancel control, an icon-and-count background badge and the
  stage message last; a waiting host is absent from the view, which hides the track, percentage, cancel and message and restarts the show delay on resume; after a stop request the
  cancel control is disabled and the line shows "Cancelling…" (the stage stays in the tooltip), derived from `Snapshot::cancelSource.stop_requested()`.
- **Constraints** (C3): a cross-thread notification is posted to the native widget (`Qt::QueuedConnection`); the presenter dies with the widget.
- **Requirements** (R3): it holds no timer while idle.
- **Acceptance** (T3): `ProgressPresenterTest.*`.
- **Caveat** (N3): a queued call never outlives the widget.

### 3.1.4 F4 Headless presentation

- **Behaviour**: `ConsoleProgressReporter` subscribes to `changed()`; the show delay uses a one-shot wake-up from the async shared timer service. A line is due when the label changed, the position gained `step_percent`, the end was reached, or the position moved BACKWARDS - a restarted scale, which the "report growth" rule alone would never report again (`ReportsAScaleThatRestarts`).
- **Constraints** (C4): a generation counter turns a wake-up that comes due after `stop()` into a no-op; `sleeping_` guarantees only one is outstanding.
- **Requirements** (R4): `poll()` stays for a host-driven loop and for tests, and does not need a prior `start()`.
- **Acceptance** (T4): `ConsoleProgressReporterTest.*`.
- **Caveat** (N4): `ConsoleProgressOptions::interval` is the minimum line spacing, not a polling period.

### 3.1.5 F5 Cancellation

- **Behaviour**: `ProgressIndicator` carries an external cancel token, and `ProgressHost` shares the cancel source. A stop request through any copy of that shared
  state fires `changed()`; presenters derive "Cancelling…" from `Snapshot::cancelSource.stop_requested()`, and every `LongRunning` reader observes the token at its
  cancellation checkpoints (RobotStudio's package parser and mesh chunks included).
- **Constraints** (C5): a cancellation is a request; the host does not decide for the consumer whether to cancel. A prompt is not cancellable through the chain token:
  `UserIO::cancelPendingInput()` remains the only unblock, so a waiting host is neither drawn nor offered a cancel control.
- **Requirements** (R5): after `stop()` returns there is no further output (a mutex fence + the generation); a cancel click is acknowledged at once through the
  published stop state.
- **Acceptance** (T5): `ProgressHostTest`'s cancellation cases, `ProgressPresenterTest`'s cancel button and cancelling state, `PkgIOTest.ACancelledLoadStopsBeforeReading`.
- **Caveat** (N5): after the unregister notification an observer sees the **already restored** foreground (the parent host or nullptr).

### 3.1.6 F6 Background hosts and the badge

- **Behaviour**: a `ProgressHost` that is not on the foreground stack is a background host: it registers, counts and fires `changed()` like any other, the main bar ignores it, and `ProgressPresenter` shows a compact task-glyph plus count pill whose tooltip/accessibility text is the translated `Background %1` phrase (the count is `activeHostCount()` minus the stack size).
- **Constraints** (`C7`, `C8`).
- **Requirements** (`R6`).
- **Acceptance** (`T5`).
- **Caveat** (`N6`).

### 3.1.7 F7 The task list

- **Behaviour**: a dock panel (`vine.dock.tasks`, app_shell) lists every live host that is not waiting for the user: the foreground chain in stack order (indented, the innermost marked as driving the bar) and the background hosts after it. Each row carries the title, the stage label ("Cancelling…" once a stop was requested), progress (or busy while `position == 0`), the role and a cancel button (disabled once a stop was requested). The panel redraws from value snapshots on `changed()`; a row disappears when its host unregisters. It is opened by the shell's `show_tasks` command (a ribbon entry and the status-bar badge are its two entry points), which requires `Widgets` and declares no document target, so it stays usable while a foreground task runs. Live tasks only.
- **Constraints** (`C9`, `C10`).
- **Requirements** (`R7`).
- **Acceptance** (`T6`, `T7`, `T8`).
- **Caveat** (`N5`).

### 3.1.8 F8 A nested child as a task or a stage

- **Behaviour**: `executeChild(name, args)` runs the child as a separate task - its own host, its own scale, a row and a badge count, and a jump at the stage boundary. `executeChild(name, args, portion)` runs it as a stage of the caller: the caller carves `portion` with `next(share)` from its own scope, the child reports inside it through the same `scope(name, max)` / `setLabel()` calls, and no host is created - so the bar stays one continuous percentage and the registry never lists the stage.
- **Constraints** (`C11`, `C7`): the child's role, target and cancellation are its chain's; a default-constructed portion means \"unobserved\".
- **Requirements** (`R8`): the portion is consumed exactly once and never outlives the frame that carved it.
- **Acceptance** (`T10`).
- **Caveat** (`N7`): the caller must carve the portion and await the call immediately - a report in between is ordered after the share.

### 3.1.9 F9 The worker/install split

- **Behaviour**: `beginOperationProgress` resets and names the execution's one scale; `workerStage` carves the first
  `kWorkerStageShare`; `installStage` writes the install label and returns the remaining scope; `runOnWorker` writes the
  worker label and hops the callable onto a worker with the carved range. The install scope is held by the caller's
  application-thread block, so the bar reaches 100 % with the result. The shell's `open_document`,
  MeshStudio's `reload_document` / `simplify` and RobotStudio's package and geometry readers use it.
- **Constraints** (`C12`): stages are carved on the thread that owns the scope graph; the caller awaits the hop in the
  same frame that carved the range (`N7`).
- **Requirements** (`R9`): the helper never names a host; an execution without one runs the same code path unobserved.
- **Acceptance** (`T12`): `tests/test_appfw/CommandProgressTest.cpp`.
- **Caveat** (`N8`): the share is an estimate, not a promise; a very large result's install may own more, and the
  number is stated once for every command that hops.

## 4. Public Interface

### 4.1 The registry and the execution surface

| Interface | Contract | Notes |
| --- | --- | --- |
| `foregroundHost()` / `hasForegroundHost()` / `activeHosts()` / `foregroundStack()` | borrowed views of the foreground stack / registry, plus the one-bit "is the bar held" query | the host that drives the bar (`foregroundHost()`), the command gate's fact (`hasForegroundHost()`), and the identity a test asserts on; an observer uses the snapshots. A command asks its execution, not this query |
| `CommandExecutionContext::executeChild(name, args)` / `(name, args, portion)` | the child is a TASK / a STAGE of the caller (`2.8`) | a task owns a host and appears in the badge and the list; a stage owns nothing, reports inside `portion` and never reaches the registry |
| `CommandExecutionContext::progress()` / `OperationProgress` | the progress surface of ONE execution: `range()`, `scope()`, `setLabel()`, `waiting()`; inert when the command is not `LongRunning` | the command-facing half of the host. It borrows the manager's host, so it cannot promote the host; a background task reports here and the bar never reads it |
| `OperationProgress::waiting()` / `ProgressWait` | an RAII scope marking the operation as WAITING for the user (`2.6`); move-only, inert when unobserved | the host stays registered and holds its slot, but the presentation reads omit it and the chain it blocks; used around a prompt/picker await (`open_document` wraps `askSourceAsync()` in it) |
| `CommandProgress.hpp` (`beginOperationProgress` / `workerStage` / `installStage` / `runOnWorker`) | one scale split into the worker band and the install band, plus the one hop onto a worker | takes the execution's surface and makes the install finish the bar with the result (`2.9`) |
| `currentView()` / `View` | the foreground chain and every active host from ONE lock acquisition, plus `backgroundCount()` | the one read a presenter that needs the chain AND the background split takes; `foregroundSnapshots()` / `activeSnapshots()` stay as single-list conveniences |
| `currentSnapshot()` / `foregroundSnapshots()` / `activeSnapshots()` / `activeHostCount()` | presentation snapshots taken under the registry lock; `activeHostCount()` is occupancy | what a presenter draws: `id` / `position` / `title` / `label` / `cancelSource`, with waiting hosts and their blocked foreground chain omitted; `activeHostCount()` still counts them; `activeSnapshots()` is in registration order |
| `changed()` | `Signal<>` | no payload |
| `setForeground(bool)` / `isForeground()` | foreground promotion | nested push / restore |
| `label()` / `setLabel()` | returns by value / writes | an unchanged value fires nothing |
| `range()` / `scope(name, max)` | the top-level portion of one run; a non-empty name is written as the stage label and carried by the scope as the stage's identity | both reset the scale, so one run starts one of them (`base-progress.md` 6.3); a later `setLabel()` moves the label only, while `name()` stays the name the stage was opened with; a transition is published exactly once |

The task list needs nothing from the registry that the table above does not name: `currentView().active` is its row set,
`currentView().foreground` is the role (from the same read), `Snapshot::title` is the row's identity and `Snapshot::label`
its stage.
`Snapshot::determinate` is deliberately NOT part of it: `position == 0` is already the rule the bar uses, and a second
field would be a second answer to the same question.

### 4.2 The presenters

| Interface | Contract | Notes |
| --- | --- | --- |
| `gui::ProgressPresenter` | subscribe + single-shot timers | zero timers when idle |
| `ConsoleProgressReporter` | subscribe + one-shot wake-up | `poll()` for a host-driven loop / tests |

The task list is a third presenter: `TaskListPanel` in app_shell, docked as `vine.dock.tasks` and opened by
`show_tasks` (a ribbon entry and the status-bar badge). It reads `activeSnapshots()` / `foregroundSnapshots()` and owns
no task state (`2.7`); a row carries the task title, the stage, progress (or a busy bar while `position == 0`), the role
and a cancel button that stops the host's shared source. The badge half is appfw's: `ProgressPresenter::tasksRequested`
reports the click and the shell connects it to `show_tasks`, so the framework names no shell command.

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

| # | Constraint |
| --- | --- |
| C1 | With no foreground host `foregroundHost()` is nullptr; the startup phase is a foreground host itself. |
| C2 | `changed()` carries no payload; firing happens outside the lock; the unregister notification is emitted inside the host's destructor. |
| C3 | A cross-thread notification is posted to the native widget; the presenter dies with the widget. |
| C4 | A wake-up coming due after `stop()` is a no-op; only one is outstanding at a time. |
| C5 | A cancellation is a request; the host does not decide for the consumer. |
| C6 | An observer reads a snapshot, never a host pointer: the host may be destroyed on another thread at any point after the sample. |
| C7 | The foreground stack is one slot plus depth; a background host is outside it (its nested children included), never drives the main bar and is never promoted. |
| C8 | A host is registered by whoever runs the operation; the registry does not decide which command may run or which may run as background (the command gate does). |
| C9 | A row's cancel requests a stop on its host's shared source; nested foreground hosts share the chain's source, so cancelling one row stops the operation. |
| C10 | The bar is a delayed indicator (400 ms show / 300 ms hide); the task list is exact. Neither is authoritative for admission. |
| C11 | One child at a time: a second `executeChild` while one has not returned is refused with `Failed`. A stage child creates no host, so it cannot join the foreground stack, drive the bar or be listed. |
| C12 | The worker band of a command's scale is carved on the thread that owns the scope graph, and the install band is held open until the application-thread half ends. |
| C13 | A stop request through any copy of a host's shared cancel state fires `changed()`; presenters read the request from `Snapshot::cancelSource.stop_requested()` and never keep a second "cancelling" flag. |
| C14 | A host in a waiting scope stays registered and holds its foreground slot (the gate and `hasForegroundHost()` are unchanged); only the presentation reads (`currentView()`, `currentSnapshot()`, the snapshots) omit it and the foreground chain it blocks, and the occupancy queries still count it. |

### 5.2 Requirements (R#)

| # | Requirement |
| --- | --- |
| R1 | A constructor builds no foreground host; the presenter's `isBusy()` = at least one host is active, `Application::isBusy()` = a foreground host exists (the gate's fact). |
| R2 | Setting the same label fires nothing; observers re-sample. |
| R3 | A presenter holds no timer while idle. |
| R4 | `poll()` does not need a prior `start()`. |
| R5 | After `stop()` returns there is no further output. |
| R6 | The badge count is `currentView().backgroundCount()` (active minus the foreground chain from the same read); a background host never affects the main bar. |
| R7 | The task list shows every live host, live only, and its rows come from value snapshots - never from a widget-tree walk or a pointer sampled from the registry. |
| R8 | A stage's portion is consumed exactly once and is carved from a scope that outlives the child's frame; the child is awaited in that frame. |
| R9 | `runOnWorker` takes an `OperationProgress` and a carved range, never a host; an unobserved execution gets inert scopes and runs the same body. |
| R10 | Once a stop was requested the status bar disables the close-glyph cancel control and shows "Cancelling…" until the host unwinds; the task list shows the same stage text and a disabled cancel. |
| R11 | A waiting host (and the foreground chain it blocks) is absent from the presentation reads, so no presenter draws it as work and none implements its own filter; its show delay starts over when it resumes work. |

### 5.3 Invariants (N#)

| # | Invariant |
| --- | --- |
| N1 | Firing the signal holds no registry lock. |
| N2 | A snapshot is a value: it stays readable after its host is destroyed, and its `cancelSource` stays usable. |
| N3 | The startup phase shares the same foreground-stack semantics as an ordinary command. |
| N4 | One foreground slot per process; the stack is depth, not occupancy. |
| N5 | `position == 0` means "no progress reported yet" (the bar shows busy); the task list and the bar read the same rule from the live position, so a host that starts a new scale is busy again. |
| N6 | A stage owns no host: it cannot join the foreground stack, appear in the badge or the task list, or be cancelled separately from its operation. |
| N7 | A stage's portion is a step of its owner's scale, so reporting after the carve and before the await orders that report after the share. |
| N8 | `kWorkerStageShare` is an estimate stated once for every command that hops; a command never declares its own split beside it. |
| N9 | A host waits while at least one waiting scope is open on it; the count is on the host, so nested scopes release in any order, and waiting never changes occupancy. |

## 6. Caveats and Traps

### 6.1 A pointer taken from the registry

- How it fails: a presenter samples `foregroundHost()` / `activeHosts()` / `foregroundStack()` and dereferences the pointer later; the operation destroys its host on the thread that ran it, so the pointer dies between the sample
  and the read (`label()` / `indicator()` on freed memory).
- How to detect it: ASan/TSAN with a LongRunning command finishing while the presenter draws; or a review of every borrowed-identity call outside an operation.
- How to prevent it: take `currentSnapshot()` / `foregroundSnapshots()`; they copy under the registry lock, and the copy carries the identity and the cancel source.

### 6.2 A presenter's timers

- How it fails: polling or a resident timer while idle, so the CPU spins for nothing.
- How to detect it: a timer exists with no pending deadline.
- How to prevent it: arm single-shot timers for the 400 / 300 ms deadlines only; the console uses a one-shot wake-up.

### 6.3 The badge is not the task list

- How it fails: a presenter treats the badge (a count) as the list, so "which task, how far, cancel which" has no answer; or the list treats the bar's visibility as "a task is running" and misses the time the bar is hiding while background work continues.
- How to detect it: two foreground tasks in a row, or one foreground task ending while a background one runs - the badge and the bar disagree with the registry.
- How to prevent it: both question the registry - one `currentView()` per refresh gives the row set, the roles and the badge count from the same instant - never each other's presentation state.

### 6.4 A row's cancel stops the whole chain

- How it fails: a user cancels a nested child's row expecting only that step to stop, and the whole operation unwinds, because every host of one chain shares the chain's `std::stop_source`.
- How to detect it: a nested `LongRunning` child and a cancel on either row both return `Cancelled` for the parent.
- How to prevent it: label the action as "cancel the operation" and treat the chain - not the row - as the cancellation unit; a per-step cancel would need a per-step source the command layer does not own.

### 6.5 A background task that touches the document

- How it fails: a command that declares no document target but reaches `DocumentManager::current()` runs beside a document task and races the model.
- How to detect it: TSan on a background command started during a foreground one.
- How to prevent it: a command acts on `context->target()`; the background role is only for work that owns its data (`appfw-command-manager.md` 2.3).

### 6.6 The registry's foreground is not the manager's current chain

- How it fails: a presenter asks `CommandManager::currentCommand()` (the most recently dispatched chain) to decide who drives the bar, and a background task that started later is treated as the foreground one.
- How to detect it: start a background task while a foreground one runs; `currentCommand()` names the newer chain while the stack still holds the older.
- How to prevent it: the bar and the badge read `ProgressHost` only - one `currentView()` supplies the chain (the bar) and `backgroundCount()` (the badge). The two "foreground" words mean different things and only the registry's one is presentation state.

### 6.7 A command asks the bar for its host

- How it fails: a background command reads `ProgressHost::foregroundHost()` to find "its" host, gets the task that owns the bar, and its `range()`/`setLabel()` reset and rename the bar owner's indicator while its own host stays at zero.
- How to detect it: run a non-document `LongRunning` command beside a document `LongRunning` one (the shell's `open_document` beside meshstudio's `simplify` is the reachable case); the bar jumps or reaches 100 % before the foreground command finished.
- How to prevent it: report through `CommandExecutionContext::progress()`. The context hands the execution's own host as an inert-capable `OperationProgress`; the manager never gives a command the bar's host, and `foregroundHost()` stays a presentation/embedder query. The background-progress witness in `test_gui` pins it.

### 6.8 A prompt shown as running work

- How it fails: a `LongRunning` command asks the user (a file picker, a console prompt) while its host is already registered; the status bar shows a busy bar with a
  cancel button, and a click requests a stop the prompt never observes - the bar stays and the click looks dead.
- How to detect it: click an Open entry and watch the status bar before choosing a file; the bar appears and the cancel control does nothing.
- How to prevent it: wrap the prompt in `OperationProgress::waiting()` (the RAII `ProgressWait` scope); the presentation reads omit waiting hosts (and the chain they block), and the cancel
  control is only shown for work that can observe the token. The read phase after the prompt must still poll the token at its checkpoints.

### 6.9 A stage that is started as a task (or the reverse)

- How it fails: a parent wants one continuous bar but calls `executeChild(name, args)`, so the child owns its scale and the bar falls back to 0 % for its duration; or a parent wants a separate visible task but passes a portion, so the work happens with no row in the list and nobody can cancel it on its own. Both read as a framework defect while the call site is the one that answered wrong.
- How to detect it: the bar jumps back at a child boundary while the parent is expected to own the operation; or a background chain's child leaves a task the list never shows.
- How to prevent it: choose the overload by what the child IS - part of the caller's work (a stage, `portion`) or a job of its own (a task, no portion) - and say so in the command's own documentation.
- How it also fails: the parent carves the portion, reports something, and then awaits the child - the bar advances past the share and then back. Carve and await in one sequence (`N7`).

## 7. Rejected Options

| # | Option | Reason | ADR |
| --- | --- | --- | --- |
| D1 | keeping base's self-check callback + single observer | a degradation forced by the layer constraint; it lapses once the move is done. | — |
| D2 | moving the whole progress module into appfw | `ProgressIndicator` / Range / Scope are dependency-free primitives. | — |
| D3 | a resident console polling loop | event-driven plus a one-shot wake-up is enough, and it wakes nothing when idle. | — |
| D4 | a host polling its own indicator | that falls back to a pull model. | — |
| D5 | A per-task popup instead of a dock panel for the task list | No id, no single instance and it floats over the view it must not block; the shell already owns a dock manager (`G6`) | `../decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md` |
| D6 | Finished-task history in the list now | No consumer, and it drags the result vocabulary (`CommandResult::data()`) into a progress presenter (`G8`) | `../backlog/appfw-progress.md` |
| D7 | A command-level background mark | The role is dynamic - the same command takes the slot when it is free - so a static mark lies (`G4`) | `../decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md` |
| D8 | One `ProgressHost` handed from parent to child and back | The position belongs to the stage (`G14`); the hand-over needs a save/restore protocol and a parent reporting during the child is a race the type cannot prevent (`G4`, `G10`) | `ADR-2026-12-06-a-nested-child-is-a-task-or-a-stage.md` |
| D9 | A global "nesting mode" switch or a per-command flag | One percentage with two meanings inside one operation (`G1`) | `ADR-2026-12-06-a-nested-child-is-a-task-or-a-stage.md` |
| D10 | Each product's private worker-progress helper | Three copies of the label/stage/lifetime rule drift apart; the helper moved to appfw before the second copy existed (`G1`, `G5`) | none |

## 8. Tests and Acceptance

| # | Criterion | Case / command |
| --- | --- | --- |
| T1 | position arithmetic / range / scope / callback merging | `tests/test_progress/ProgressIndicatorTest.cpp` (9 cases) |
| T2 | registry / foreground stack / label / cancellation / `changed()` / snapshot lifetime / title / whole-registry view | `tests/test_gui/ProgressHostTest.cpp` (20 cases, including `SnapshotCarriesTheTitleTheCreatorChose`, `ActiveSnapshotsListEveryHostAsAValue` and `ViewAnswersTheChainAndTheBackgroundCountTogether`) |
| T3 | console throttling / silence / end to end / a restarted scale | `ConsoleProgressReporterTest.*` |
| T4 | status-bar cancellation / `isBusy()` | `ProgressPresenterTest.*` |
| T5 | a background host never drives the bar and the badge counts it, and the badge reports its activation without naming a command | `ProgressPresenterTest.BackgroundBadgeReportsItsActivation` |
| T6 | the task list shows every live host with title, stage, progress, role and cancel; a finished host's row disappears | not automated: `TaskListPanel` is an app_shell class and `test_gui` loads no plugins. The framework half it draws from is covered by T2 |
| T7 | `show_tasks` opens the shell's task list and stays usable while a foreground task runs | not automated for the same reason; the requirement that it stays usable is the no-document-target half of `CommandManager_DocumentCommandsWaitWhileTheSlotIsHeld` (`test_gui`) |
| T8 | the bar's delay and the list's exactness: a short task never shows the bar but appears in the list | not automated (the list); the bar's delay is `ProgressPresenterTest.ShowsBarForActiveHostAndHidesAfter` |
| T9 | the bar's message names each foreground host by stage -> title -> ellipsis, and the show delay is owned by the operation (a nested takeover keeps the deadline) | `ProgressPresenterTest.NamesANestedHostByItsTitleUntilItReportsAStage`, `ProgressPresenterTest.ANestedHostDoesNotRestartTheShowDelay` |
| T10 | a stage child reports into the caller's scale and creates no host; a background chain's stage never touches the bar; a second child is refused; an empty portion runs the child unobserved | `CommandManager_AStageChildReportsIntoItsParentsScale`, `CommandManager_AStageChildOfABackgroundChainNeverTouchesTheBar`, `CommandManager_ASecondChildIsRefusedWhileOneRuns`, `CommandManager_AnEmptyPortionRunsTheChildUnobserved` (`test_gui`) |
| T11 | a stage transition is ONE notification, whether the reset announces it or the label change does | `ProgressHostTest.ScopePublishesTheNewStageAtTheResetPosition` (asserts one observer callback), `ProgressHostTest.ScopePublishesALabelChangeTheResetCannotAnnounce` |
| T12 | the worker/install split: the worker band ends at `kWorkerStageShare`, the install band finishes the one scale, and an unobserved execution stays inert | `tests/test_appfw/CommandProgressTest.cpp` |
| T13 | a stop request through a snapshot copy fires `changed()` and is visible as `cancelSource.stop_requested()`; a waiting scope removes the host and its chain from the presentation reads while occupancy keeps counting it | `ProgressHostTest.CancelRequestFiresChangedAndIsVisibleInTheSnapshot`, `ProgressHostTest.WaitingHostIsOmittedFromPresentationReadsOnly` |
| T14 | a cancel click disables the close-glyph control and shows "Cancelling…" (stage in tooltip); a waiting host hides the bar and restarts the show delay on resume | `ProgressPresenterTest.CancelRequestShowsCancellingAndDisablesTheControl`, `ProgressPresenterTest.WaitingHostDoesNotShowTheBarAndResumesAfterTheDelay` |

## 9. Status and Evolution

### 9.1 Current status

`ProgressHost`, both presenters, the task list and the shared cancel source are landed; an idle system wakes nothing.
The background role has its consumer now: the command gate admits a non-document `LongRunning` beside a held bar as a
background task (`appfw-command-manager.md` 2.3 / F10), it shows in the badge and in the task list, and it is never
promoted when the foreground task ends. The task list's registry additions (`activeSnapshots()`, `Snapshot::title`)
landed with it; the decision and its rejected options are
`../decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md`.

### 9.2 Known gaps / backlog

None for the landed contract; a new requirement is judged by "does it really need polling or a resident timer". The
task list's history, the badge-click-to-row jump and elapsed time are `../backlog/appfw-progress.md`.

### 9.3 Compatibility / migration

`label()` returns by value now; `ConsoleProgressOptions::interval` means the minimum line spacing now.

49u adds `OperationProgress::waiting()` / `ProgressWait` (waiting hosts and their blocked foreground chain are omitted from the presentation reads) and publishes a
stop request through `changed()`; `ProgressHost`'s layout changed (the stop observer and the waiting count), so every plugin is rebuilt.
21u adds `CommandExecutionContext::progress()` (appended after `executeChild(name, args)`), so every `CommandExecutionContext` implementation is rebuilt. A command that reported through `ProgressHost::current()` must report through `context->progress()` instead; the returned `OperationProgress` is inert when the command is not `LongRunning`. `ProgressHost::current()` is renamed `foregroundHost()` (source-only): it names the host that drives the bar, never the execution's own host. 22u renames the admission side: `CommandContext` → `CommandAvailabilityContext` (with its export annotation), `context()` → `admission()`, `documentType()` → `documentTypeId()`; see `appfw-plugin-system.md` 9.3. 23u appends `executeChild(name, args, portion)` (`2.8`): a command that nests another one keeps its meaning - the two-argument overload is still a TASK - and a plugin built against 22u is refused.

## 10. References

### 10.1 Code

- `src/fw/appfw/sdk/vine/appfw/ProgressHost.hpp`
- `src/fw/appfw/sdk/vine/appfw/OperationProgress.hpp`, `src/fw/appfw/src/OperationProgress.cpp`
- `src/fw/appfw/sdk/vine/appfw/Command.hpp` (`CommandExecutionContext::progress()`)
- `src/fw/appfw/sdk/vine/appfw/gui/ProgressPresenter.hpp`
- `src/fw/appfw/sdk/vine/appfw/ConsoleProgressReporter.hpp`
- `src/base/progress/**`
- `src/plugins/app_shell/src/commands/` (the `show_tasks` command, following `ShowCommandsCommand`)

### 10.2 Documents and ADRs

- `appfw-startup-splash.md`
- `appfw-startup-phases.md`
- `appfw-command-manager.md` (the gate and the background admission, 2.3 / F10)
- `appfw-command-binding.md` (the busy availability and the item collection, 2.9-2.11)
- `../decisions/ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md`
- `../backlog/`

### 10.3 External material

- Core `Signal`'s thread-safety semantics.
