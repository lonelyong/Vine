# ADR-2026-12-06: a close is refused, a quit is asked by the product

- Status: accepted (landed: the refusal value, the post-frame close, the named refusal, the window close gate, the
  unattended `QuitPolicy` and the two-phase teardown; plugin ABI 25u)
- Date: 2026-12-06
- Related: `../design/appfw-close-and-quit.md`, `../design/appfw-command-manager.md` 2.8, `tests/test_gui`

## Background

A running command chain borrows the document it resolved as its target for the whole frame, and the in-memory
operations mutate the document's model in place on a worker. Closing that document destroys the object the frame
holds; the document's own `canClose()` cannot object, because a task in progress has not committed and the
document is not dirty yet.

The application teardown has the mirror problem: it destroys the command manager, the user IO, the plugins and the
bus, so a frame still live when it starts resumes into freed memory.

Three things were decided together because they are one question asked at two scopes:

1. What happens when the thing still in use is a document?
2. What happens when the thing still in use is the whole process?
3. Who asks the user, and where can the question be answered at all?

## Options

| Option | Benefit | Cost |
| --- | --- | --- |
| A. Refuse the close with a reason; the product may refuse a quit through a window gate | Nothing is destroyed under a live frame; the user keeps control; the framework keeps no UI policy | The user must resolve the blocking work; a product that wants a question must install the gate |
| B. Cancel the work and close automatically | One click, always succeeds | Discards the user's work; unsound mid-frame - the document is borrowed until the frame ends, so the cancel would have to be awaited inside the close, which the document cannot do |
| C. Queue the close until the document is idle | Never refuses, never discards | The close becomes asynchronous and unbounded: an interactive command that never ends keeps the document unclosable anyway, and the tab has to show a state that has no meaning ("closing") |
| D. A framework quit prompt with a three-state answer (wait / cancel work / quit anyway) | The framework can express every outcome | The three outcomes are actions on product state (cancel a task, save a document); an answer type makes the framework perform them and puts UI policy in the framework |
| E. Let the execution own the document (`intrusive_ptr` in `CommandTarget`) | The document cannot die under the frame | It changes the ownership vocabulary every command reads and must answer `commitChange()` after the tab is gone (`G10`); rejected already for the busy policy (`ADR-2026-12-05` `D10`) |
| F. An unattended answer (cancel the work / wait for it) as a host setting | An agent gets a defined outcome and a truthful exit code without a prompt | One more setting; `WaitForWork` can outlive the caller's patience, so the escalation rule is part of the contract |

## Decision

- **A close is refused, not cancelled.** `DocumentManager::close()` asks one gate - installed by the application and
  composed from `CommandManager::isTargetBusy()` - before it asks the document's `canClose()`. A refusal changes
  nothing and carries its reason back to the party that requested the close.
- **The gate speaks about other work.** A command never closes its own target inside its frame; it asks for the
  close to run after the frame, when its borrow has ended. The gate keeps no notion of "the asker", so no chain
  identity enters the public surface. It should also speak only about work that DECLARED it shares the document: the
  predicate reads the resolved dispatch target today, so a chain that declared no document need still blocks a close
  (`../design/appfw-close-and-quit.md` `P4`, tracked as `appfw-command-manager.md` `B7`).
- **The reason reaches the initiator, and the initiator presents it through `UserIO`.** The framework never picks a
  dialog.
- **Quitting is two phases.** The request phase (the last window is about to close, or a stop signal arrives) is
  where the answer is decided - a question for a window, a policy for a signal - and nothing is destroyed there. The
  teardown (`Application::shutdown()`) never asks: it releases the pending input read, cancels every chain, waits at
  most `exclusiveDrainTimeout()`, warns when the bound runs out, and then unloads.
- **The product composes its question.** Dirty documents and running work are product-visible facts; a product that
  wants "wait" or "cancel it and quit" performs that action and then answers the gate. There is no answer enum.
- **Unattended is a fact, the answer is a setting.** `isInteractive() == false` says nobody can be asked (a pipe, a
  batch run, `--non-interactive`, a `Server` host). What is settable is `QuitPolicy`: `CancelWork` is today's `SIGINT`
  path (stop every chain, release the read, exit with the shell's interrupted status), `WaitForWork` lets the work
  finish and exits with the work's own code. A signal is answered by the policy and never prompts; a window close may
  still be asked through the gate. `WaitForWork` has no framework deadline - a second request escalates to
  `CancelWork`, and the orchestrator's hard kill is the last resort.
- **A document close under unattended is still a refusal.** Cancelling chains is an action the manager can perform;
  closing a document mid-frame is not, so "unattended" changes the process answer only. An agent that wants the
  document closed cancels the task and closes again.
- **Abandonment is named.** After the bound the teardown proceeds; a command still live then is outside every
  guarantee the framework makes.

## Consequences

- Good: the two destructive acts have one predicate each, one owner each, and no consumer has to learn a second
  answer. The framework's UI policy stays at zero: it exposes gates and presents text.
- Good: a command cannot accidentally refuse itself (`F3` fixes the one place that does today), because the timing
  rule removes the asker from the question rather than widening the predicate.
- Good: a script or an agent never meets a prompt it cannot answer, and the exit code says whether the work finished
  (0 / the work's status) or was cancelled (130 / 143), so an automated caller can tell the two apart.
- Good: `SIGINT` and a window close stop being two unrelated behaviours: one is answered by the policy, the other by
  the gate, and both end through the same teardown.
- Bad / cost: a product that wants a quit prompt must install the window gate and own its dialog; the framework
  does not offer one.
- Bad / cost: `WaitForWork` can keep the process alive until the caller escalates, so the second-request rule has to
  be documented where the tool lists its options (`P9`).
- Trigger (when to reopen): a product needs a quit outcome the two-valued gate cannot express - that means the
  product owns state it cannot act on before answering, and the options table has to be revisited.

## Evidence

- The gate composition and the teardown order: `src/fw/appfw/src/Application.cpp` (`setCloseGate()`, `shutdown()`).
- The unattended cancel path: `src/fw/appfw/src/cli/CliApplication.cpp` (SIGINT watcher); the pre-host counterpart is
  covered by `CliFrontEndTest.ProductActionObservesSigint` and policy selection by `CliOptionsTest`; the host
  process-level script was retired with the one-shot `exec` action (`ADR-2026-12-27-cli-has-no-one-shot-exec-action.md`). The exit-code contract is `CliExitCode` in `cli/CliOptions.hpp`.
- The predicate: `src/fw/appfw/src/CommandManager.cpp` `isTargetBusy()`; a probe that runs a `NeedsDocument`
  command closing its own target observes the predicate true and `close()` false, with the document still open.
- The gate contract and the reason: `src/fw/appfw/sdk/vine/appfw/DocumentManager.hpp`.
- External precedent for the two-phase shape: Qt's `QWidget::closeEvent()` ignored versus `aboutToQuit`, Windows'
  `WM_CLOSE` versus `WM_QUERYENDSESSION`, macOS' `applicationShouldTerminate` returning "later".

## Correction (2026-12-06)

- The declaration rule stated in the third Decision bullet has LANDED: `CommandManager::Chain` carries
  `declares_document` (OR-ed by `enter()`, so a nested child's declaration counts for the whole chain), and
  `isTargetBusy()` / `busyCommandName()` both read it. A chain that declared no document need no longer blocks the
  close of the document its dispatch carried (`appfw-close-and-quit.md` `P4`); `appfw-command-manager.md` `B7` is
  closed and gone.
- An action that must observe the END of its chain now declares `CommandRequirements::top_level_only`, and the manager
  refuses a nested run with `NotApplicable` before the body runs. `afterExecution()` orders a step against its own run
  only, so a nested close used to close the document or be refused depending on whether the parent happened to
  suspend, answering `Success` either way (`P13`, `P14`). The value crosses the plugin boundary, so plugin ABI is
  26u; 25u marked the batch this ADR's status names.

## Correction (2026-12-06, close identity)

- A close that runs after the frame which requested it now names the document by `DocumentId`, not by the pointer the
  frame borrowed. `DocumentManager` issues an id when it adopts a document, never reuses it, and both
  `close(Document*)` and `close(DocumentId)` run the same path. The deferred `close_document` step captures the id
  while the borrow is live. This closes the lifetime hole where a closed document's address could be reused by a later
  document before the step ran (`../design/appfw-close-and-quit.md` `2.13`, `P15`).
- `CloseRefusal` gains `NotOpen`, so "the manager does not hold it" is no longer reported as `None` with
  `closed() == false`. `None` now means exactly "it closed".
- `presentCloseRefusal()` is the one presentation of a gate sentence through `UserIO`; the tab, the floating window
  and `close_document` call it instead of each copying the rule. `Document` and `NotOpen` remain silent.
- Plugin ABI is 27u; every plugin is rebuilt.
