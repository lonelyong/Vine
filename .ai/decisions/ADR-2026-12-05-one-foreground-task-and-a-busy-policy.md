# ADR-2026-12-05: one foreground task, a document-target busy policy, and a background role

- Status: accepted
- Date: 2026-12-05
- Related: `../design/appfw-command-manager.md` (2.3, 2.8, 2.9, 3.1.10, 3.1.11),
  `../design/appfw-progress.md` (2.4-2.7, 3.1.6, 3.1.7), `../design/appfw-command-binding.md` (2.9-2.11),
  `ADR-2026-12-05-meshstudio-progress-and-cancellation-seam.md`

## Background

The ambient progress bar is already live (`appfw-progress.md`): a `LongRunning` command gets a `ProgressHost`, the
shell's status bar renders `gui::ProgressPresenter`, and the button's cancel stops the foreground operation. What is
missing is the policy around the bar:

- The serialization gate refuses **every** top-level command while a `LongRunning` command runs, including a view
  command that shares nothing with it (`frame_selection` during a simplify).
- The bound items stay enabled, so a click is refused only at dispatch: the item promises what the gate denies.
- `ProgressHost` supports background hosts and the presenter draws a `Background N` badge, but no command is ever
  admitted as one, so the capability has no consumer.
- `DocumentManager::close()` destroys a document; a running command holds a borrowed `CommandTarget::document` and
  its worker mutates `model()` in place, so closing the document mid-run is a use-after-free (and `canClose()` cannot
  see it: a task that has not committed yet leaves the document clean).
- A command body that does its work synchronously runs on the application thread and freezes the event loop, so the
  bar would never paint and the cancel button could never be clicked.

`ADR-2026-12-05-meshstudio-progress-and-cancellation-seam.md` made the first command report progress. This ADR
decides which commands may run while one runs, what the UI says about it, and how closing and quitting behave.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A One foreground slot; the busy gate refuses only commands that declare a document target; a non-document `LongRunning` admitted while the slot is held runs as a background task; the availability answer includes the busy fact; no queue | The UI tells the truth; view commands stay live; independent work still runs; one slot and no hidden ordering | A coarse criterion (a read-only document command waits); the gate and the availability answer must read one fact; the background role needs a presenter |
| B Keep the global gate and grey every item while busy | The simplest rule | Blocks view-only commands that share nothing; greys navigation-adjacent items; would flicker on very short tasks |
| C Queue a refused task | Nothing is refused | Hidden ordering state, cancellation of queued items, and no UI entry (document commands are greyed), so no consumer (`G8`) |
| D The next task automatically takes over | No refusal to explain | Silent loss of running work; `Exclusive` already declares an intentional takeover |
| E Per-target serialization now (edit document B while a task runs on A) | The most precise rule | The gate grows a target-identity comparison before any consumer needs it (`G8`); backlog |
| F A command-level foreground/background mark | A visible hint on the button | The role is dynamic (the same command runs foreground when the slot is free), so a static mark lies (`G4`) |
| G Disable by walking the window / widget tree | One call disables everything | Misses windows created later, crosses plugin code, runs on the wrong thread, and couples appfw to the widget tree (`G5`, `G7`); the per-item subscription already covers every window |

## Decision

**Option A.**

- **One slot.** The process has one foreground slot. A top-level `LongRunning` command occupies it; a nested child
  pushes onto its parent's chain (depth, not occupancy); a background host is outside the stack and never drives the
  main bar.
- **Two halves of the gate.** The **boot half** (`ProgressHost::current() != nullptr` while no command holds
  `foreground_busy`) keeps the existing global refusal: the serving beat is unchanged. The **command half**
  (`foreground_busy`) refuses a top-level command iff it declares a document target (`needs_document` or a non-empty
  `document_types`, via `Command::effectiveRequirements()`). The criterion is "shares the document", not "modifies
  it": `export` reads the model being mutated in place, so it waits; `frame_selection` touches view state only, so it
  does not. `Exclusive` bypasses the command half as before.
- **A busy refusal is `NotApplicable`, not `Failed`.** Nothing went wrong and the item was greyed for the same reason;
  the honest status is "not available right now", and `executeDetached()` already reports that as a hint.
- **The background role.** A top-level `LongRunning` command admitted while the slot is held (which the document
  criterion already restricted to no document target) runs as a background task: its host is not pushed on the
  foreground stack, it does not claim `foreground_busy`, and it is observed through the registry count / task list.
  When the foreground task ends the background one is **not** promoted; promotion would be queue semantics. The
  claim and the release stay one RAII object, and `holds_gate` means "this frame claimed the slot", so a background
  guard cannot clear a flag it never set.
- **One availability answer.** `CommandManager::commandAvailability()` includes the busy fact for document-target
  commands (never `Exclusive`), evaluated after the declared requirements so "no document open" keeps its reason.
  The manager fires `availabilityChanged` once when the slot is claimed and once when it is released (outside its
  lock, N3). The binding changes nothing: it already re-asks on that event, so the item's grey and the gate's refusal
  are the same answer.
- **No collection of disable targets.** The unit of disabling is the item, not the window. Every `RibbonButton` /
  `RibbonAction` (and the Backstage and quick-access items built on them) holds its own `CommandBinding`
  subscription; the "collection" is the signal's subscriber list. No window registry and no widget walk exist, so a
  floating palette, a child dialog or a plugin-created window participates exactly when its items bind a command.
  The busy fact is process-global; the target is per window (a floating palette acts on its owning main window's
  target; a second main window resolves its own, backlog `T9`).
- **Closing and quitting.** The manager records the resolved document on the chain (children inherit the parent's
  fixed target). `CommandManager::isTargetBusy(const Document*)` answers it, and `Application` composes that as
  `DocumentManager`'s close gate, checked before `canClose()`. Quitting calls `cancelAllAndWait()` (bounded) before
  the application is destroyed. The execution does not take ownership of the document: `CommandTarget` stays
  borrowed, because a closed-then-finished task would have to answer `commitChange()` with no open-set entry.
- **The task body runs off the application thread.** A long body hops to a worker (`co_await vn::async::runOn(...)`)
  and reports from there; presenters and bindings marshal their own updates. The framework does not schedule the
  body and cannot detect the violation; the acceptance test is that the bar advances while the command runs.
- **The task list.** A second presenter over the same registry: `ProgressHost::activeSnapshots()` (value copies) plus
  a `title` on the snapshot, rendered in an app_shell dock panel (`vine.dock.tasks`) opened by a `show_tasks` command,
  with the status-bar badge as the contextual second entry. Live tasks only; a row's cancel stops its chain (nested
  rows share the chain's stop source).

## Consequences

- Good: the item's state and the gate's answer cannot disagree (`G1`, `G4`); a view command keeps working during a
  long document operation (`G13`: view state is not model state); a genuinely independent command (a file-only
  `convert`) still runs, as a background task with the badge (`G8` finds the background consumer).
- Good: no queue means no hidden ordering, no queued cancellation and no "why did my click do nothing" (`G3`).
- Bad / cost: the criterion is coarse - a read-only document command waits, and a same-document task batch is refused
  until per-target serialization lands (backlog). The item greys immediately, so a sub-400 ms task flashes; that is
  honest (the gate refuses during it) and accepted.
- Bad / cost: the manager must know each chain's document for the close gate (one record per chain) and a busy
  refusal changes from `Failed` to `NotApplicable` (a behavior change for callers that matched the status).
- Trigger (when to reopen): per-target serialization (a user edits document B while a task runs on A), a task queue
  (a product with an ordering UI), a `Background` command flag (a command that must never take the front), finished
  task history (the `executed` event), and per-window binding state (`T9`).

## Evidence

- Design: `../design/appfw-command-manager.md` 2.3 / 2.8 / 2.9 / 3.1.10 / 3.1.11,
  `../design/appfw-progress.md` 2.4-2.7 / 3.1.6 / 3.1.7, `../design/appfw-command-binding.md` 2.9-2.11.
- Code the rule lands in: `src/fw/appfw/src/CommandManager.cpp` (`admit`, `ChainGuard`, the LongRunning host block),
  `src/fw/appfw/src/gui/CommandBinding.cpp` (the availability answer), `src/fw/appfw/src/gui/ProgressPresenter.cpp`
  (the badge), `src/plugins/app_shell/src/commands/` (`show_tasks`).
- Tests this lands: gate halves and the background role in `tests/test_appfw`; the busy availability and the
  cross-window item in `tests/test_gui`; `CommandManager::isTargetBusy` and the close gate in `tests/test_appfw`.
- Trigger evidence: `../backlog/appfw-command-manager.md` and `../backlog/appfw-progress.md`.

## Correction (2026-12-06)

- The boot half is read as `ProgressHost::hasForegroundHost()`, and the bar's host query is now
  `ProgressHost::foregroundHost()` (renamed from `current()`). A command no longer reads either: it reports through
  `CommandExecutionContext::progress()`, the execution's own `OperationProgress` surface, so a background task can
  never write the bar owner's indicator. Plugin ABI 21u.
