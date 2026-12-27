# ADR-2026-12-27: Shutdown drain pumps posted application-thread calls

- Status: accepted
- Date: 2026-12-27
- Related: `../design/appfw-command-manager.md` 2.3 / 2.8 / 3.1.4 / 5.2 / 5.3 / 6.3, `../design/appfw-close-and-quit.md` 2.6 / 2.8 / 3.1.6 / 6.8, `../design/appfw-startup-phases.md` 4.2 / 6.2, `src/fw/appfw/src/CommandManager.cpp`, `src/fw/appfw/src/MainThreadDispatcher.cpp`

## Background

Ctrl+C in `brepstudio-cli` while `open_document` read a large STEP file exited with two warnings:

- `Application shutdown: command chains did not stop within the drain bound`
- `CommandManager destroyed while command chains are still running`

`Application::shutdown()` runs after the event loop has stopped. It calls `CommandManager::cancelAllAndWait()`, which
blocked on `Task::result()` until the 2 s drain bound expired. A cancelled `LongRunning` command that hopped to a worker
was parked on `MainThreadDispatcher::resumeOnMainThread()`, whose posted `MetaCall` needs the application thread to
deliver it. With the loop stopped and the application thread blocked inside the drain, that continuation could never
run, so the chain stayed live for the whole bound and the manager was destroyed with a live frame. The old
`cancelAllAndWait()` contract warned callers not to call it from a thread whose event loop was needed to resume chains -
a condition `Application::shutdown()` itself could not satisfy.

Pumping the queue is necessary but not sufficient. `cancelAllAndWait()` snapshots and cancels the live chains before it
waits, while the pump delivers *every* call posted to the application thread (`QEvent::MetaCall`), including queued
signal/slot invocations and `postToMainThread()` callbacks, not only the continuations of the cancelled chains. Once
those calls can run during the drain, a queued callback can call `execute*()` and create a new top-level chain that
the snapshot never saw; that chain could still be live after `cancelAllAndWait()` returns and after the teardown
proceeds. Closing admission for the duration of the drain is therefore part of making the pump correct.

This ADR decides the drain wait and its admission boundary only; the concurrent STEP-parse cancellation gap is
`ADR-2026-12-27-step-parse-cancels-through-its-stream.md`.

## Options

| Option | Benefit | Cost / why it lost |
|---|---|---|
| A `CommandManager::cancelAllAndWait()` waits through `MainThreadDispatcher::runToCompletion()` (pumps posted application-thread calls while waiting) and refuses new top-level chains for the duration of the call | Reuses the one existing pump; keeps continuations on the application thread (`G1`, `G6`); the wait contract says what it delivers and refuses (`G4`); the caller keeps one call (`G7`); the bound and out-of-bounds warning stay (`G10`); a drain-gate scope closes the snapshot race and remains testable (`G11`) | All posted `MetaCall` callbacks run re-entrantly during the drain; the blocking drive pumps in 200 us slices; the wider pump and drain refusal must be part of the public contract |
| B Make `resumeOnMainThread()` continue inline during shutdown (publish a "loop stopped" state and bypass posting) | No pump and no re-entrancy | `resumeOnMainThread()` would mean two different threads depending on shutdown state, contradicting its contract (`G1`, `G4`); UI/document work would run on a worker (`G10`); `postToMainThread()` callers would still need a pump, so the shutdown hazard remains for every posted operation (`G5`) |
| C Keep the event loop alive until chains drain before exiting (async shutdown) | No blocking wait in the teardown | Changes the two-phase quit model and every host's exit path instead of keeping one teardown order (`G3`, `G7`); a command that ignores its stop token can keep the loop - and the process - alive (`G10`); the bounded teardown contract and `CancelWork` exit status need a second mechanism (`G4`) |
| D Run a nested full event loop / `processEvents()` while draining | The queue keeps moving | Timers, paint and input would run during teardown and could start or resume work outside the cancelled snapshot (`G4`, `G10`); the re-entrant work makes teardown failures hard to locate (`G11`) |
| E Patch `OpenDocumentCommand` (skip `resumeOnMainThread()` when cancelled) or let the CLI wait differently | Small local change | Every worker-hop command has the same need, so the rule is copied per command or host (`G1`, `G5`, `G6`); the next command or host rediscovers the trap |

## Decision

**Option A.**

- **Wait through the existing pump.** `CommandManager::cancelAllAndWait()` drives `Impl::waitChainsDrained()` with
  `MainThreadDispatcher::runToCompletion()`. On the application thread the pump delivers posted `MetaCall` events
  (every call posted to that thread, not only command continuations) while the driven wait polls chain liveness, so a
  cancelled chain parked on `resumeOnMainThread()` or another posted call can unwind. Timers, paint and input are not
  delivered. Off the application thread the pump is a no-op and the wait keeps its bounded polling behavior.
  `Task::result()` is not used because it blocks without delivering the queue. The manager remains the owner of the
  drain and the caller keeps its one-call contract (`G1`, `G4`, `G7`).
- **Close admission for the drain.** `Impl::beginDrain()` builds the chain snapshot, increments the drain-caller
  count and bumps the cancellation generation under the same `Impl::mutex` that `admit()` checks, then requests stop on
  the snapshot. A top-level command arriving while the count is non-zero answers
  `CommandStatus::NotApplicable` with "The application is shutting down." (`commandAvailability()` reports the same
  reason and text); nested children of an already-running chain stay part of that chain. Any command admitted before
  the critical section is in the snapshot; any arriving after it sees the closed door - there is no gap between the
  snapshot and the refused window. A scope guard clears the count however the call returns (drained, timed out or
  unwinding), so the manager stays reusable for tests and tools that call `cancelAllAndWait()` without terminating
  the process.
- **State the contract once.** `CommandManager.hpp` (`cancelAllAndWait()`),
  `MainThreadDispatcher.hpp` (`runToCompletion()`, `resumeOnMainThread()`) and `Application.hpp` state the pump scope,
  the drain refusal, the off-application-thread no-op and the 200 us wait slice; the design pages summarize and link
  here (`G1`, `G4`, `G11`). The synchronous plugin door (`PluginManager::loadAll()`) and
  `EventBus::shutdownGracefully()` use the same pump, so the framework has one answer to "this blocking call needs the
  application thread's queue" (`G1`, `G6`).
- **Why A wins.** It fixes both observed warnings and the snapshot race with one mechanism owned by the manager, not
  by a command or a host. The costs are explicit and bounded: all posted `MetaCall` callbacks may run re-entrantly
  during the drain; the wait slices the pump every 200 us (about 10,000 pump calls over a 2 s bound, only on the
  shutdown path); and new top-level chains are refused only for the duration of the call, not made permanently
  impossible by a reusable manager (`G10`). An uncooperative command still hits the bound and is reported, never
  hidden (`G11`).

## Consequences

- Good: a cancelled worker-hop command drains within the bound on the application thread; `Application::shutdown()`
  no longer emits the drain/destroyed-live-chain pair for cooperative commands.
- Good: a posted callback delivered by the drain cannot start a top-level chain outside the cancelled snapshot;
  refusal is a value (`NotApplicable`) and `commandAvailability()` agrees with dispatch.
- Good: off the application thread the pump is a no-op and the wait remains bounded; a caller blocking another thread
  is told it must arrange for the application thread to serve its queue.
- Bad / cost (`G10`): posted `MetaCall` events can execute re-entrantly during the drain. They are the continuations
  and `afterExecution()` cleanups the teardown must let run before plugins unload, but they are all posted calls, not
  a command-only subset; the drain gate is what keeps that re-entrancy from creating new chains.
- Bad / cost (`G10`): the blocking drive polls the pump in 200 us slices; a 2 s bound pumps on that cadence. This is a
  shutdown path, not a per-frame path, and the timeout remains the upper bound.
- Residual (`G10`): user code delivered by the pump can touch documents or UI while the drain has cancelled a chain;
  the teardown order (drain commands before unloading plugins, unload plugins before draining the bus) still holds.
- Trigger (when to reopen): a command whose posted continuation cannot finish within a single drain slice, or a
  shutdown path that needs admission closed after `cancelAllAndWait()` returns as well as during the call.

## Evidence

- Code: `src/fw/appfw/src/CommandManager.cpp` (`cancelAllAndWait`, `Impl::beginDrain` / `endDrain` / `admit`),
  `src/fw/appfw/sdk/vine/appfw/CommandManager.hpp`, `src/fw/appfw/sdk/vine/appfw/MainThreadDispatcher.hpp`,
  `src/fw/appfw/sdk/vine/appfw/Application.hpp`.
- Tests: `HeadlessBootTest.ShutdownDrainsACommandWaitingToResumeOnTheApplicationThread`,
  `HeadlessBootTest.ShutdownDrainRefusesATopLevelCommandStartedByAPostedCall`,
  `HeadlessBootTest.CancelAllAndWaitStaysBoundedWhilePumpingTheApplicationThread` (`test_appfw`); the GUI drain cases
  `CommandManager_CancelAllAndWaitDrainsChains`, `CommandManager_PendingUserInputBlocksDrainUntilCancelled` (`test_gui`).
- Design: `../design/appfw-command-manager.md` 2.3 / 3.1.4 / 5.3 / 6.3, `../design/appfw-close-and-quit.md` 2.6 / 2.8 /
  3.1.6 / 6.8.
