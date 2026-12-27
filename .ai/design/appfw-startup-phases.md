# appfw's startup beats, the serving beat and the startup work thread

> **Status**: current
> **Last verified**: 2026-12-27
> **Scope**: the four beats (`startupStart()` → `startup()` → `startupEnd()` → `started()`), the thread contract, failure / cancellation / exit; the splash is in `appfw-startup-splash.md`.
> **Sources**: `Application.hpp`, `PluginManager.hpp`, `CliApplication.cpp`, `tests/test_appfw`, `tests/test_cli`.
> **Backlog**: `../backlog/appfw-startup.md`

## 1. Overview

### 1.1 Problem and background

While one long piece of work holds the main thread during startup, the UI does not repaint, the window does not answer, and the cancel button cannot be reached.
Measured, "cold start to a drawable main window" splits into: splash on screen → first frame 7 ms; plugin libraries loaded / instantiated 1 ms; demo content loaded
1693 ms; `render_control->init()` (attach + warm-up) 413 ms. About 80% is content loading (I/O + decoding), not a one-off cost of rendering.

### 1.2 Goals

- Startup splits into four beats, with the order written in one place.
- A beat that can be awaited is expressed as a coroutine; the host's heavy work is the host's to put on the pool.
- A startup exception is fatal and a cancellation is not a failure; progress updates per phase.
- The application thread's longest continuous occupancy has a gate (150 ms by default).
- A command-driven host serves in a beat where the boot's foreground progress slot is already closed, so its commands are admitted.
- The end of the boot is an observable fact, so a plugin's first top-level command needs no guessed timer and no `isBusy()` poll.

### 1.3 Non-goals

- The framework does not own threads for the host; there is no `run(work)` overload.
- The startup driver does not move to a new thread; there is no startup animation or progress bar.
- `render_control->init()` does not move to the pool; it is a synchronous attach.

### 1.4 One-paragraph conclusion

`run()` calls `exec()` first and then pushes one startup step; `startupSequence()` lays out `startupStart()` → `startup()` → `startupEnd()` flat, with one
`resumeOnMainThread()` after each beat. It then closes the startup progress sink and runs `started()`, the beat a command-driven host serves in. An
exception goes through `failStartup()`, a cancellation through `cancelStartup()`, and neither goes through `startupEnd()`.

## 2. Design Points

### 2.1 The four beats

```cpp
class Application {
  public:
    virtual int run();

  protected:
    virtual vn::async::Task<void> startupStart();   // beat 1 (must suspend: wait until what it put up is really on screen)
    virtual vn::async::Task<void> startup();        // beat 2 (framework: plugin loading; the host overrides it to add its own work)
    virtual vn::async::Task<void> startupEnd();     // beat 3 (the wrap-up, fully synchronous)
    virtual vn::async::Task<void> started();        // beat 4 (the boot is over; a command-driven host serves here)
};
```

`startupSequence()` is a member coroutine (`DetachedTask`, eager) that lays the beats out flat (comments elided;
the operator flow is the point):

```cpp
beginStartupProgress()->stage(translate("appfw", "Starting"));
enum class Ending { Succeeded, Cancelled, Failed };   // one question, three different exits
Ending     ending = Ending::Succeeded;
const auto finish_if_over = [this] { /* abandoned -> true; cancelled -> cancelStartup(), true; else false */ };
try {
    co_await startupStart();  co_await MainThreadDispatcher::resumeOnMainThread();
    if (finish_if_over()) co_return;
    co_await startup();       co_await MainThreadDispatcher::resumeOnMainThread();
    if (finish_if_over()) co_return;
    co_await startupEnd();    co_await MainThreadDispatcher::resumeOnMainThread();
    if (finish_if_over()) co_return;
    endStartupProgress();     // the boot is over before the host serves
    co_await started();       co_await MainThreadDispatcher::resumeOnMainThread();
}
catch (const Exception& error) {                       // TaskCancelledException carries CANCELLED
    ending = error.code() == Exception::CANCELLED ? Ending::Cancelled : Ending::Failed;
}
catch (const std::exception&) { ending = Ending::Failed; }
catch (...) { ending = Ending::Failed; }

if (ending == Ending::Succeeded) co_return;
co_await MainThreadDispatcher::resumeOnMainThread();    // `co_await` is not allowed in a catch handler
if (bootAbandoned()) co_return;                        // no loop left to stop
ending == Ending::Cancelled ? cancelStartup() : failStartup();
```

The fourth beat exists because `StartupProgress` owns a **foreground** `ProgressHost`: while the sink is current, the command serialization gate
refuses ordinary top-level commands. A host whose entire job is command dispatch (the CLI) therefore cannot serve from `startup()`; it serves
from `started()`, after the sink is closed. A GUI host leaves the default empty and keeps serving through its event loop.

### 2.2 The thread contract

- Every beat ends on the main thread: the framework guarantees it for the host inside `startup()`, and a leaf calls `resumeOnMainThread()` itself.
- A plugin's `preLoad/load/postLoad` run on the application thread (`load()` builds controls, views and native windows).
- The host's pure computation / I/O / decoding may go to the pool; reporting through `StartupProgress` is safe across threads.
- The main thread never blocks waiting for a worker; if it did, the loop would stop and this design would be pointless.

### 2.3 Lifetime and exit

- An exception: any beat throwing → log it → `failStartup()` (closes the reporting door + `exit(1)`), without `startupEnd()`. Before
  `exit()` it gives the host one presentation chance through `startupFailed(reason)` (default: nothing, the failure is already logged;
  `GuiApplication`: a modal error box owned by the startup frame or the hidden main window).
- A required plugin (a plugin that ships with the application, `PluginScope::BuiltIn`, or a dependency it declares) that did not load
  is a boot failure: `loadPluginsAtBoot()` throws `PluginManager::requiredLoadFailure()`, so it takes the same `failStartup()` path
  (no main window). An installed (third-party) plugin that failed to load only means "one plugin did not load": log a warning and
  start normally.
- A host that finishes its serving beat calls `exit(code)` itself; the sink is already closed, so `shutdown()` sees a completed boot, not an abandoned one.
- Cancellation: `StartupProgress::stopToken()` / `requestCancel()`; `cancelStartup()` unloads the loaded plugins + closes the reporting door + `exit(0)`, and is not a failure.
- A cancellation that arrives as an exception is the same cancellation: `vn::async::CancellationToken` *is* `std::stop_token`, so
the work a phase awaits (`sleepFor(d, token)`, `whenAll(…, token)`, `withCancellation`) throws `TaskCancelledException`
(`Exception::CANCELLED`). The driver classifies it as `cancelStartup()`, never as `failStartup()`, because that is what the
command layer does with the same exception. `PluginManager::loadAllAsync()` classifies it the same way: the batch is
released, but the log says "cancelled", not "failed".
- Abandonment: the loop can stop while a phase is waiting (`exit()` from a plugin, a host, the last window closing).
`shutdown()` then closes the reporting door, marks the boot abandoned, and the phases still to come return instead of running
- otherwise the main window would go up in an application that is already being torn down, and `isBusy()` would stay true for
the rest of the process.
- The framework has no startup wrap-up wait; `shutdown()` does not manage the host's own background work.

### 2.4 The end of the boot is observable (G1, G4, G11)

- **What**: `Application::bootFinished()` is a signal fired once by `startupSequence()`, after `endStartupProgress()` and before
  `co_await started()`. The boot's own work is over at that point and the host has not served yet; the handler runs on the
  application thread, with the main window already shown (`startupEnd()` ran) and the serialization gate open, which is exactly
  the window N6 names. The serving beat (`started()`) follows the notification.
- **Why**: the beat a plugin needs - the application is up and about to serve - was a HOST virtual, so a plugin could not
  observe it. Without that fact every product that has post-boot
  work - open the files the process was launched with, restore a session, connect a device - would guess with a posted timer or a
  `0 ms` `QTimer`, and every guess races the startup sink and is refused by the gate (`6.4`). One framework fact replaces N guesses
  (`G1`, `G7`).
- **Boundary**: it says WHEN, never WHAT. It carries no arguments and names no product behaviour; the subscriber reads the command
  line, the document set or its own configuration itself. It fires on the successful path only - a cancelled, failed or abandoned
  boot has no window and no serving phase - and a handler's exception is contained (logged, boot continues) like every manager
  event, because a plugin bug must not be classified as a failed startup.

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Driving the four beats | `startupSequence()` lays out the beats, back to the main thread after each | landed |
| F2 | The host's startup work | the host overrides `startup()` and puts heavy work in `co_await vn::async::run(...)` | landed |
| F3 | Plugin loading | `loadAllAsync()` is the startup door; `loadAll()` the synchronous one | landed |
| F4 | Cancellation | a stop token; `cancelStartup()` goes through `exit(0)` | landed |
| F5 | The occupancy gate | `VN_GATE_BOOT_OCCUPANCY_MS`, 150 ms by default | landed |
| F6 | Synchronous init | `RenderControl::init()` is paid once on the application thread | landed |
| F7 | The serving beat | `started()` runs after the progress sink is closed, so a command-driven host's commands are admitted | landed |
| F8 | The boot-over notification | `bootFinished()` fires once per successful boot, between `endStartupProgress()` and `started()` | landed |

### 3.1.1 F1 Driving the four beats

- **Behaviour**: `run()` calls `exec()` first and then pushes the startup step; `startupSequence()` `co_await`s the four beats in order.
- **Constraints** (C1): `resumeOnMainThread()` after every beat; the next beat and the wrap-up run on the application thread.
- **Requirements** (R1): the four beats are declared as one group at the end of the class; `startupStart` / `startup` / `startupEnd` / `started` are all protected.
- **Acceptance** (T1): `test_appfw`'s startup-step / main-thread assertions; `test_cli`'s command-dispatch cases.
- **Caveat** (N1): `co_await` cannot appear inside a catch block, so the failure path gets its own `resumeOnMainThread()`.

### 3.1.2 F2 The host's startup work

- **Behaviour**: the host overrides `startup()`, first `co_await Application::startup()` (plugins load first), then puts the heavy work on the pool with
  `co_await vn::async::run(...)`.
- **Constraints** (C2): the framework does not own threads for the host; there is no `std::thread` / join / detach / handshake / flag.
- **Requirements** (R2): the host must `resumeOnMainThread()` before touching the UI from a worker thread.
- **Acceptance** (T2): `test_appfw`'s thread-id / main-thread-timer assertions.
- **Caveat** (N2): background work the host launches and lets outlive the loop is the host's own contract.

### 3.1.3 F3 Plugin loading

- **Behaviour**: `loadAllAsync()` is the startup door (a coroutine; the manager does not turn the loop); `loadAll()` is the synchronous door
  (`runToCompletion(task, pump)`, where the pump only dispatches `deliverPostedCalls()`). The boot's own half is `Application::loadPluginsAtBoot()`,
  which `startup()` awaits - so the virtual reads as one call, and a host that overrides it writes `co_await Application::startup()` for exactly that step.
  A required plugin failure becomes an exception out of `loadPluginsAtBoot()` (`failStartup()` + `startupFailed()`); an installed
  plugin's failure only logs the warning.
- **Constraints** (C3): the synchronous door must not use `Task::result()` — it blocks without dispatching, so a hook coming back to the main thread deadlocks.
- **Requirements** (R3): every exit of a plugin hook writes `co_return;`; a required plugin (built-in or a dependency it declares) that did not load
  fails the boot, an installed one's failure leaves the boot running; the ABI revision the boot runs under is in §9.3.
- **Acceptance** (T3): `TheSynchronousDoorLoadsAPluginThatComesBackToTheApplicationThread`,
  `ABuiltInPluginFailureFailsTheBoot`, `ARequiredPluginLeftOutByThePlanFailsTheBootBeforeAnythingLoads`, `AFailedRequiredLoadIsClearedByTheNextPass`,
  `AnInstalledPluginFailureKeepsTheBootRunning`.
- **Caveat** (N3): the manager does not pump the queue or post a 0 ms timer itself, or it would run other people's timers.

### 3.1.4 F4 Cancellation

- **Behaviour**: `StartupProgress::stopToken()` / `requestCancel()`; the framework looks at it after every beat and before every plugin, and a `TaskCancelledException` thrown by work a phase awaits is the same request.
- **Constraints** (C4): cancellation is not a failure; `cancelStartup()` goes through `exit(0)` and the main window never appears.
- **Requirements** (R4): a plugin takes the same token from `PluginLoadContext::stopToken()`.
- **Acceptance** (T4): `test_appfw`'s cancellation cases, and `ACancelledWaitEndsTheBootWithoutCallingItAFailure` for the exception spelling.
- **Caveat** (N4): a plugin outside startup gets a token that never stops. The startup frame has no cancel affordance (`BootSplash` refuses to be closed): a host or a tool asks through the sink.

### 3.1.5 F5 The occupancy gate

- **Behaviour**: the application thread's longest continuous occupancy is written to stderr (measured by a 10 ms timer);
  the application's startup occupancy `<= VN_GATE_BOOT_OCCUPANCY_MS` (150 ms by default), measured by running the app and reading its boot line.
- **Constraints** (C5): moving a piece back onto the application thread makes the gate red outright; a missing log line also counts as red.
- **Requirements** (R5): prove it with `VN_GATE_BOOT_OCCUPANCY_MS=1` on the same gate.
- **Acceptance** (T5): `[FAIL] app ... the boot held the application thread for N ms`.
- **Caveat** (N5): the default is twice the measured value, so a busy machine does not go red for nothing.

### 3.1.6 F6 Synchronous init

- **Behaviour**: `RenderControl::init()` attaches synchronously: device / session / pipelines + the warm-up frame are all paid once on the application thread.
- **Constraints** (C6): `initAsync()` is only `co_return init()`; it neither suspends nor goes to the pool.
- **Requirements** (R6): the constructor only assembles; the host calls `init()` / `initAsync()` in its own order.
- **Acceptance** (T6): `RenderControlTest.InitAsyncCompletesWithoutSuspending`.
- **Caveat** (N6): attach reads the scene graph, so the host must not change the scene from another thread while attach is running.

### 3.1.7 F7 The serving beat

- **Behaviour**: `started()` runs after `endStartupProgress()`, so a command-driven host's top-level commands are admitted; the CLI serves its one command or its REPL there.
- **Constraints** (C8): the serving beat is a HOST virtual; a GUI host leaves the default (nothing) and keeps serving through its event loop.
- **Requirements** (R7): a command-driven host does its serving work in the override, not in `startup()`.
- **Acceptance** (T9): `test_cli`'s command-dispatch cases.
- **Caveat** (N6): the first admitted command is the beat's own, so a dispatch attempted from `startup()` is refused (`6.4`).

### 3.1.8 F8 The boot-over notification

- **Behaviour**: `bootFinished()` fires once per successful boot, on the application thread, after `startupEnd()` has shown the main window and after the reporting door closed, and before `co_await started()`. A connected handler may start its first top-level command.
- **Constraints** (C9): firing is the driver's; a host cannot fire, skip or reorder it. The announcement carries nothing but the application (`EventArgs`), and it is contained: a handler's exception is logged and the boot continues.
- **Requirements** (R8): a subscriber that has long work starts its own coroutine from the handler and returns; it never awaits the work in the slot.
- **Acceptance** (T10): `HeadlessBootTest.TheServingBeatIsAnnouncedOnceAndAdmitsATopLevelCommand`.
- **Caveat** (N7): a boot that was cancelled, failed or abandoned never fires it; a plugin loaded after the boot sees nothing, because the fact is one-shot.

## 4. Public Interface

### 4.1 `Application`

The host's half is the public `run()` and the four protected hooks. Everything else this page names - `beginStartupProgress()`, `endStartupProgress()`, `startupCancelled()`, `bootAbandoned()`, `failStartup()`, `cancelStartup()` - is private to the class and belongs to the driver: a host does not open, close or fail a boot from outside; it overrides the phases.

| Interface | Contract | Notes |
| --- | --- | --- |
| `run()` | the startup loop + the four beats | blocks until exit; one run per Application |
| `startupStart()` / `startup()` / `startupEnd()` / `started()` | the hooks a leaf overrides | protected, declared at the end of the class |
| `bootFinished()` | the boot-over signal | fires once, between `endStartupProgress()` and `started()`; a handler may start a top-level command |

### 4.2 `MainThreadDispatcher`

| Interface | Contract | Notes |
| --- | --- | --- |
| `isMainThread()` / `hasEventLoop()` | queries | application-thread tests |
| `postToMainThread()` / `invokeOnMainThread()` | post / borrow synchronously | `true` means queued: a queued call is dropped if the loop stops before it runs |
| `resumeOnMainThread()` | resume a coroutine | a no-op when already on the main thread; otherwise posts to the queue, which a pump on the application thread delivers (`PluginManager::loadAll()`, `EventBus::shutdownGracefully()`, `CommandManager::cancelAllAndWait()`); a wait called off that thread pumps nothing |
| `deliverPostedCalls()` | the pump | dispatches `QEvent::MetaCall` only (every posted method call, not only continuations) |
| `runToCompletion()` | drive a coroutine/wait while pumping | delivers posted calls on the application thread in 200 us slices; no-op off that thread; used by the synchronous plugin door and `CommandManager::cancelAllAndWait()` |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

| # | Constraint |
| --- | --- |
| C1 | `resumeOnMainThread()` after every beat; the next beat and the wrap-up run on the application thread. |
| C2 | The framework owns no threads; the host puts its heavy work on the pool itself. |
| C3 | The synchronous door must not use `Task::result()`; the pump dispatches posted calls only. |
| C4 | Cancellation is not a failure; `cancelStartup()` goes through `exit(0)`. |
| C5 | The occupancy gate defaults to 150 ms; moving work back onto the application thread goes red outright. |
| C6 | `initAsync()` neither suspends nor goes to the pool. |
| C7 | A cancellation that arrives as `TaskCancelledException` is a cancellation: it takes `cancelStartup()`, never `failStartup()`. |
| C8 | `started()` is the serving beat; the boot's sink is closed before it, so it is the first point a top-level command is admitted. |
| C9 | `bootFinished()` is fired by the driver only, once per successful boot, after the sink closes; a handler's exception is logged and the boot continues. |

### 5.2 Requirements (R#)

| # | Requirement |
| --- | --- |
| R1 | The four beats are protected and declared at the end of the class. |
| R2 | The host calls `resumeOnMainThread()` before touching the UI from a worker thread. |
| R3 | Every exit of a plugin hook writes `co_return;`; the ABI revision is stated in §9.3. |
| R4 | A plugin takes the same stop token; one outside startup gets a token that never stops. |
| R5 | A missing gate log line counts as red too. |
| R6 | During attach the host must not change the scene from another thread. |
| R7 | A command-driven host serves from `started()`, never from `startup()`. |
| R8 | A long piece of work started from a `bootFinished()` handler runs in its own coroutine; the handler returns instead of awaiting it. |

### 5.3 Invariants (N#)

| # | Invariant |
| --- | --- |
| N1 | Startup runs entirely inside the loop. |
| N2 | The reporting door opens before the first beat and closes before the serving beat. |
| N3 | Neither a startup exception nor a cancellation goes through `startupEnd()`. |
| N4 | The main thread never blocks waiting for a worker. |
| N5 | A boot the loop abandoned closes its reporting door in `shutdown()` and runs none of its remaining phases. |
| N6 | `started()` runs with the progress sink already closed: this is the first point where a top-level command is admitted. |
| N7 | `bootFinished()` fires once, on the successful path only, after the main window is up and before `started()`; a plugin loaded after the boot never sees it. |

## 6. Caveats and Traps

### 6.1 Inlining the host's work back onto the main thread

- How it fails: the main thread is held, the window does not repaint, the cancel point cannot be reached, and the occupancy gate goes red.
- How to detect it: `VN_GATE_BOOT_OCCUPANCY_MS` is exceeded; the 10 ms timer does not tick.
- How to prevent it: the host overrides `startup()` and does `co_await vn::async::run(work)`.

### 6.2 Using `Task::result()` on the synchronous door

- How it fails: the step where a hook "comes back to the application thread" never gets dispatched → deadlock; the same
  trap makes a cancelled worker-hop command burn the shutdown drain bound (`appfw-close-and-quit.md` `P8`).
- How to detect it: `loadAll()` hangs, or shutdown warns that a command chain did not stop within the drain bound.
- How to prevent it: use `MainThreadDispatcher::runToCompletion()` (the pump being `deliverPostedCalls()`); the
  synchronous plugin door and `CommandManager::cancelAllAndWait()` both do.

### 6.3 Stopping the loop while a phase is waiting

- How it fails: the boot's coroutine is still parked when `exec()` returns, so nothing closes the reporting door; `isBusy()`
  stays true and every top-level command is refused for the rest of the process. Without the abandonment check the parked
  phase would also resume later and run `startupEnd()` - showing a main window for a loop that is gone.
- How to detect it: `Application::shutdown()` logs "the boot still in flight" and the next `isBusy()` call answers true.
- How to prevent it: `shutdown()` closes a door it finds open and sets the abandoned flag; every suspension point of
  `startupSequence()` and the end of the plugin load ask `bootAbandoned()` and return. The application has to outlive its
  boot either way - the boot's frames are detached and cannot be joined.

### 6.4 Dispatching a command from `startup()`

- How it fails: the startup progress sink is a foreground `ProgressHost`, so `CommandManager` refuses an ordinary top-level
  command with "another operation is in progress" - or, in a host that maps the refusal to a usage error, with the wrong exit
  code and no output. The plugin load and the command both look healthy in the log, yet the command never runs.
- How to detect it: a command driven from a startup override returns a serialization-gate refusal; `list-commands` works
  because it does not execute a command.
- How to prevent it: do command dispatch in `started()`, which runs after `endStartupProgress()`. The CLI is the consumer: its
  one-shot run and its REPL live there. A plugin that has post-boot work subscribes to `bootFinished()`, which fires at the same
  moment; do not work around the rule by posting twice or by polling `isBusy()` - the rule is the beat, not the timing.

## 7. Rejected Options

| # | Option | Reason | ADR |
| --- | --- | --- | --- |
| D1 | a framework `run(work)` overload | only the tests would use it; "a flag + a bounded wait" costs more than the convenience door. | — |
| D2 | moving the startup driver to a new thread + animation | most of the application thread's occupancy is the plugin block, which must be on the application thread; no animation can be bought that way. | — |
| D3 | putting `render_control->init()` on the pool | attach needs handles and sessions, and running it concurrently with content assembly is complicated; not now. | — |
| D4 | `Task::result()` on the synchronous door | it blocks without dispatching, so a hook coming back to the main thread deadlocks. | — |
| D5 | a plugin guesses the serving beat (a posted call, a `0 ms` timer, polling `isBusy()`) | the startup sink is current while those run, so the command is refused; the guess is a second answer to "is the boot over", one per product (G1, G7). | `../decisions/ADR-2026-12-10-a-launched-file-is-opened-by-the-command.md` |

## 8. Tests and Acceptance

| # | Criterion | Case / command |
| --- | --- | --- |
| T1 | the startup step runs inside the loop and every beat returns to the main thread | `test_appfw` startup assertions |
| T2 | the host's work runs on another thread while the main thread keeps dispatching | `test_appfw` thread-id / timer assertions |
| T3 | the synchronous door loads a plugin that comes back to the main thread | `TheSynchronousDoorLoadsAPluginThatComesBackToTheApplicationThread` |
| T4 | the cancellation / failure paths | `test_appfw` cancellation / failure cases |
| T5 | the occupancy gate | running the app and reading its boot line |
| T6 | `initAsync()` does not suspend | `RenderControlTest.InitAsyncCompletesWithoutSuspending` |
| T7 | a cancellation delivered as `TaskCancelledException` exits 0 and skips the last phase | `HeadlessBootTest.ACancelledWaitEndsTheBootWithoutCallingItAFailure` |
| T8 | a loop stop during a phase closes the door and skips the rest | `HeadlessBootTest.ALoopStopDuringAPhaseLeavesNoReportingDoorAndSkipsTheRest` |
| T9 | a command-driven host serves after the sink is closed | `test_cli` command-dispatch cases |
| T10 | the boot-over announcement is once-only, ordered after `startupEnd()` and before `started()`, and a top-level command is admitted in its handler | `HeadlessBootTest.TheServingBeatIsAnnouncedOnceAndAdmitsATopLevelCommand` |

## 9. Status and Evolution

### 9.1 Current status

The four beats, the asynchronous plugin door, cancellation, the occupancy gate and the synchronous init are all landed; the
end of the boot is observable through `bootFinished()` (F8), which fires just before the serving beat.

### 9.2 Known gaps / backlog

- Moving the startup driver to a thread / animation is not done (see D2).
- Moving `render_control->init()` to the pool is not done (see D3).
- Attaching an unmapped window on Windows is still unmeasured; see `../backlog/appfw-startup.md`.

### 9.3 Compatibility / migration

The old names `beginStartup` / `finishStartup` / `runStartup` and the `run(work)` overload exist only in git history; new code is written against the four beats
`startupStart` / `startup` / `startupEnd` / `started`. `VN_APPFW_PLUGIN_ABI_VERSION` is **14u**; the number itself lives in `Plugin.hpp` and
`appfw-plugin-system.md` §9.3 owns its history - this page only says which revision the boot's hooks require.

## 10. References

### 10.1 Code

- `src/fw/appfw/sdk/vine/appfw/Application.hpp`
- `src/fw/appfw/sdk/vine/appfw/PluginManager.hpp`
- `src/fw/appfw/sdk/vine/appfw/MainThreadDispatcher.hpp`
- `src/fw/appfw/src/cli/CliApplication.cpp`
- `tests/test_appfw`, `tests/test_cli`

### 10.2 Documents and ADRs

- `appfw-startup-splash.md`
- `appfw-plugin-system.md`
- `appfw-render-surface.md`
- `../backlog/appfw-startup.md`

### 10.3 External material

- Qt's event loop and the semantics of `QEvent::MetaCall`.
