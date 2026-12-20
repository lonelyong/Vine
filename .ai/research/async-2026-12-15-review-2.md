# async review 2: naming semantics, the post-redesign tree, and the bugs the suite does not reach

> **Status**: draft, non-authoritative - a working record. Every finding names a `file:line` or a measured command
> output; no file outside this page and its index entry was changed by the round.
> **Last verified**: 2026-12-15, tree `399f5340` on `dev`.
> **Appended 2026-12-15 (second pass)**: §8 adds B11-B14, N11-N12, S1-S3 and D6 - lazy member coroutines, the test
> suite as a subject, and header hygiene. §1-§7 are unchanged.
> **Scope**: `src/base/async/sdk/vine/async/**` (27 headers, 7,943 lines), `tests/test_async`, `tests/test_asyncqt`, against
> `.ai/design/async-design.md`, `.ai/memory/async.md`, `.ai/backlog/async.md`, the first review
> (`async-2026-11-27-review-1.md`), the naming commits `6c4079b5` and `b736a86c`, and `.github/copilot-instructions.md`.
> Three questions: which defects remain after the 2026-11-28 redesign, which names state a contract the code does not
> keep, and which records in `.ai/` have drifted from the tree.
> **Sources**: `src/base/async/sdk/vine/async/*.hpp`, `tests/test_async/AsyncTest.cpp`, `.ai/design/async-design.md`,
> `.ai/memory/async.md`, `.ai/backlog/async.md`, `.ai/research/async-2026-11-27-review-1.md`,
> `.ai/bugs/async-*.md`, `.github/copilot-instructions.md`.
> **Numbering**: `B#` (behaviour/defect), `N#` (naming and semantics), `S#` (test-suite audit) and `D#` (record drift)
> belong to this page; the design page's `F#` / `C#` / `R#` / `N#` / `D#` / `T#` and review 1's `Q#` keep their owners'
> meanings.
> **Rule of evidence**: each finding names a source line, a test, or a command result quoted beside it. A finding marked
> *by reading* is a code-path argument, not a reproduced crash.

## 1. Why this round

The first review (`async-2026-11-27-review-1.md`) was followed by the 2026-11-28 redesign: `runOn` parks on a
`TaskCompletionSource` instead of hopping, a hop is a claim its awaiter withdraws, the completion loops hold their state,
both `whenAny` spellings refuse an empty list, `retry` takes a token, and the registration-failure plumbing is gone
(design §2.10, §2.2, §2.7; review 1 §9). This round re-reads the tree as it now stands, with two emphases the first pass
did not carry: **names that promise one thing while the code does another**, and **defects that survive the redesign**.
The suite was rebuilt and run rather than read by index: 189 of 189 cases pass in Debug (23.5 s).

## 2. What the tree states

- `vn::Async` is a header-only INTERFACE target (`src/base/async/CMakeLists.txt`), so every non-template free function
  defined in a header must be `inline`; only `When.hpp` breaks this today (B2).
- `CancelPolicy` is shared by `whenAll` / `whenAny` / `withTimeout` and `Scope::join`, but `Scope::join` reads `Destroy`
  as "stop waiting, leave the children running" (`Scope.hpp:253-266`; design §3.1.2 C2; test comment
  `AsyncTest.cpp:3873`) while `Cancellation.hpp:34-43` defines it as "the unfinished children are destroyed as soon as
  the composition completes". One enum value, two contracts (N1).
- `When.hpp` states the composition lifetime rule as "a composition frees only a suspended child" (design §2.10, §6.4)
  and uses `WhenBaton` (`park` / `wake` / `unpark`) plus an `in_await_suspend` flag to enforce it. The flag covers only
  the child that calls `wake()`; a sibling still inside its own `final_suspend::await_suspend` is not covered (B1).
- The public surface returns two different awaitable shapes without a stated rule: direct awaiters (`AsyncMutex::lock()`,
  `AsyncSemaphore::acquire()`, `AsyncReaderWriterLock::readLock()/writeLock()`, `AsyncEvent::operator co_await`) and lazy
  `Task` objects (`AsyncConditionVariable::wait()`, `AsyncLatch::wait()`, `AsyncQueue::push()/pop()`) (N5).
- `.ai/memory/async.md:12-17` still records `AsyncDefectRegressionTest.YieldLoopStackIsConstant` as a reliable red; on this
  tree the rebuilt Debug binary passes it and all 189 cases (D2).

## 3. Findings

### 3.1 Behaviour and defects

#### B1 (high, by reading): a composition's `Destroy` can free a sibling that is still inside `final_suspend::await_suspend`

`WhenChild::FinalAwaiter::await_suspend` (`When.hpp:321-367`) decrements `--state->remaining` (`:335`, `:348`) and only
when `finish` is true sets `in_await_suspend`, calls `state->baton.wake()` and returns the handle (`:359-362`). A sibling
whose `finish` is false still executes the decrement and `return std::noop_coroutine()` (`:366`) inside the same
`await_suspend`. If that sibling is preempted between its decrement and its return, the finishing child hands the driver
back, the driver completes and destroys `children` (`When.hpp:569-571` / `:1152-1154`), and the preempted sibling's frame
is destroyed while the coroutine is **not suspended** - undefined behaviour under `[coroutine.handle.destroy]`. The typed
path is the same shape: `WhenAnyChild::FinalAwaiter::await_suspend` (`When.hpp:767-809`) does
`first_done.exchange` (`:774`), `--state->remaining` (`:796`) and the wake at `:801-803`. In `whenAny`'s Destroy mode the
loser can be anywhere inside its `await_suspend` (after losing the exchange) when the winner resumes the driver.

Two further observations on the same mechanism:

- A cancellation wake is a second resumer: `deferWhenWake` (`When.hpp:219-223`) calls `baton.wake().resume()` on the timer
  thread. If it takes `parked_` while a child is inside the wake window (`in_await_suspend == true`), the driver can
  complete and destroy that child from the timer thread.
- `~WhenChild` / `~WhenAnyChild` assert `!handle_.promise().in_await_suspend` (`When.hpp:419`, `:867`). The flag is a
  plain `bool` (`When.hpp:301`, `:747`) written on the child's thread and read in the destructor on the driver's thread
  without synchronisation - a data race in Debug builds, and it only watches the child that called `wake()`, never a
  sibling.

Fix direction: track an atomic count of children currently inside `final_suspend::await_suspend`; only let the child whose
exit brings that count to zero return the driver handle (or have `Destroy` wait until the count reaches zero before
freeing `children`). The generation idea is already in the module; the same boundary is missing here.

#### B2 (high, measured): three non-template functions in `When.hpp` have no `inline`, breaking the header-only target

`detail::whenDriver` (`When.hpp:473`), `whenAll(std::vector<AnyTask>, ...)` (`When.hpp:600`) and
`whenAny(std::vector<AnyTask>, ...)` (`When.hpp:624`) are ordinary free functions defined in a header. `vn::Async` is an
INTERFACE library, so a second translation unit including `When.hpp` (or `WithTimeout.hpp`, which includes it) fails to
link. Measured by adding a second probe TU to `test_async` and building Debug:

```
ZzProbeTest.obj : error LNK2005: "class vn::async::Task<void> __cdecl vn::async::detail::whenDriver(...)"
already defined in AsyncTest.obj
ZzProbeTest.obj : error LNK2005: whenAll(...) already defined in AsyncTest.obj
ZzProbeTest.obj : error LNK2005: whenAny(...) already defined in AsyncTest.obj
test_async.exe : fatal error LNK1169: one or more multiply defined symbols found
```

`src/apps/vntest/plugins/demo_plugin/src/DemoScene.cpp:25` and `tests/test_gui/test_gui.cpp:120` include `When.hpp`, each
in a binary that currently has one such TU - latent, not yet failing. Fix: add `inline` to the three definitions (a scan
of all 27 headers finds no other non-inline free function).

#### B3 (medium, measured): `withTimeout(..., CancelPolicy::StopAndWait)` waits out the whole timeout after the task wins

`detail::timeoutTask` (`WithTimeout.hpp:50-56`) sleeps on the caller's token:
`co_await sleepFor(timeout, std::move(token))`. Under `whenAny`'s `StopAndWait` policy the composition's
`request_stop()` goes to the children's **environment** token (`When.hpp:1177-1185`), which `timeoutTask` never reads, so
the internal timer ignores the stop request and keeps sleeping. Probe: an immediately completing task with a 400 ms
timeout under `StopAndWait`:

```
withTimeout(StopAndWait) immediate task: value=1 elapsed_ms=406
```

`WithTimeout.hpp:66-68` documents that "a task that ignores its environment token would then hold the composition until it
finishes on its own", but the internal timer is the composition's own child and should cooperate. No test covers
`withTimeout` with `StopAndWait`. Fix direction: let `withTimeout` pass the caller's token into `whenAny` (so cancellation
is the composition's) and make `timeoutTask` sleep on `co_await currentStopToken()`; then a stop request (completion or
cancellation) wakes the timer at once.

#### B4 (medium, by reading): `ScheduleAwaiter::await_suspend` writes `claim_` after `enqueue`

`ThreadPoolScheduler.hpp:94-113`: `pool_.enqueue([claim]{...})` publishes the closure at `:100-111`, and only then
`:112` executes `claim_ = std::move(claim)`. A worker can take the claim and resume the coroutine before the assignment;
the resumed coroutine's `await_resume()` calls `claim_.reset()` (`:118-121`) on the same `shared_ptr` member while
`await_suspend` is still writing it - a data race on `claim_`. (The resume-before-`await_suspend`-returns window itself is
the residual cost design §6.8 states; the member race is separate and removable.) Fix: assign `claim_` before `enqueue`
and reset it if `enqueue` throws.

#### B5 (medium, by reading): a failed `runShared` spawn poisons a `SharedTask`

`SharedTaskAwaiter::await_suspend` (`SharedTask.hpp:161-184`) sets `state_->started = true` under the lock (`:170-173`),
releases it and calls `detail::runShared(state_)` (`:176`). Creating the `DetachedTask` coroutine allocates its frame; if
that throws `std::bad_alloc`, the exception reaches the current awaiter (as the `@throws` note says) but the shared state
keeps `started == true`, `completed == false` and the source task still in `state_->source`. Every later awaiter sees
`started` true, skips `runShared` and parks forever. Fix: spawn first and mark `started` only on success, or roll
`started` back in a `catch (...)` before rethrowing.

#### B6 (medium, measured): a closed `AsyncQueue` answers four ways, and `push()` uses `logic_error` for a runtime race

- `pop()` on a closed empty queue: `std::runtime_error("async::AsyncQueue: closed")` (`AsyncQueue.hpp:387`).
- `push()` on a closed queue: `std::logic_error("async::AsyncQueue: push on closed queue")` (`AsyncQueue.hpp:509`, `:523`)
  - reached both by a new push and by a parked producer woken by `close()`.
- `tryPush()` returns `false` (`:637-639`), `tryPop()` returns `nullopt` (`:692-695`); both are documented.

Measured probe output:

```
push on closed: logic_error: async::AsyncQueue: push on closed queue
pop on closed: runtime_error: async::AsyncQueue: closed
```

A close racing a parked pusher is an expected runtime condition, not a programming error, and the class comment
(`:560-562`) names `runtime_error` only for poppers; `push()`'s own `@return` (`:603-608`) does not mention throwing at
all. Fix: one exception type (or a dedicated `QueueClosedException`) and `@throws` on both suspending operations.

#### B7 (low, measured): `timeoutTask<T>` emits MSVC C4033 on every instantiation, and its comment is wrong

`WithTimeout.hpp:39-41` says `[[noreturn]]` "gives the coroutine no fall-through path, so it cannot fall off the end
without a value"; MSVC 19.52.37025 still emits on every `withTimeout<T>` instantiation:

```
WithTimeout.hpp(53,1): warning C4033: 'vn::async::detail::timeoutTask' must return a value
note: flowing off the end of a coroutine is undefined behavior when the promise type does not declare "return_void"
```

A standalone compile shows a direct `throw` also warns; the shape that compiles clean is a `co_return` whose operand is a
`[[noreturn]]` helper (`co_return throwTimeoutValue<T>();` was tested clean). Either adopt that shape or change the
comment and suppress the warning at the call site - the current comment claims a guarantee the compiler does not give.

#### B8 (low, documentation): `Scope::detach()`'s `@brief` contradicts its implementation

`Scope.hpp:104-115`: the brief says "Asks the children of the current batch to stop, and stops tracking them for stop
requests". The body only sets `detached_ = true` (`:112-115`); `~Scope` skips `requestStop()` (`:155-160`), while an
explicit `requestStop()` (`:125-128`) still works after `detach()`. `ScopeTest.ADetachedScopeLeavesItsChildrenAlone`
(`AsyncTest.cpp:3890-3904`) asserts `cancelled == false`, i.e. detach prevents a stop request rather than making one.
Rewrite the brief to "leaves the current batch alone: the destructor does not request a stop for it" and note that the
next `spawn()` re-arms tracking.

#### B9 (low, threading): `Scope::requestStop()` / `detach()` are unsynchronised against `spawn()`

`Scope.hpp:283-289` holds `source_` and `detached_` as plain members. `spawn()` writes both under `state_->mutex`
(`:179-191`), while `requestStop()` (`:125-128`), `detach()` (`:112-115`) and `~Scope` (`:155-160`) touch them without a
lock. `pendingChildren()` (`:139-144`) does lock, which invites a reader to treat the object as cross-thread safe. Either
state "all mutating calls are single-threaded" or move the two members under the mutex.

#### B10 (low, comments / dead code)

- `AsyncConditionVariable.hpp:313-318` still argues that a waiter registering during `notify_all` "finds a non-empty list
  (and is popped)". With the generation bound (`:335-358`) a waiter registered during the loop is stamped with the new
  `notify_epoch` and is **not** popped by this call; the sentence contradicts the paragraph directly above it.
- `When.hpp:901-904` has an `if constexpr (std::is_void_v<T>)` branch with `co_return;`, but `WhenAnyChild<T>`'s promise
  only defines `return_value(T)` (`:823`) and no `return_void()`, so the branch cannot compile if ever instantiated
  (`whenAny` already requires `!is_void`). Remove the dead branch.

### 3.2 Naming and semantics

| # | Where | Finding | Reference / direction |
|---|---|---|---|
| N1 | `Cancellation.hpp:29-55` vs `Scope.hpp:231-266` | `CancelPolicy::Destroy` means "destroy unfinished children" in `whenAll`/`whenAny`/`withTimeout`, but "abandon the wait, leave children running" in `Scope::join`. The enum's own doc states only the first meaning; design §3.1.2 C2 notes the exception, the header does not. | `Cancellation.hpp` says the child "is never told it was dropped", yet `Scope::join` does not drop it. Split a `JoinPolicy` or rename the value (`Abandon`/`LeaveRunning`) and state both contracts where the policy is chosen. |
| N2 | `Task.hpp:545-563` vs `SharedTask.hpp:282-296` | Same method name `result()`, opposite contracts: `Task::result()` blocks, starts, consumes and returns `T` by value (read once); `SharedTask::result()` never starts the task, throws `logic_error` before completion, returns `const T&` and is repeatable. The header calls `SharedTask` "C# Task-like", where `.Result` blocks and starts. | Rename to `value()` / `cachedResult()` (or document the collision at both declarations); the reference lifetime rule R8 already exists, the name rule does not. |
| N3 | `AsyncQueue.hpp:72-175` | `WakePeerAndContinue` is an awaiter (`await_ready` / `await_suspend` / `await_resume`) but is not named `*Awaiter`. Commit `6c4079b5` states the module's own rule: "WhenPark was the only awaiter in the tree not called `*Awaiter` - ... 16 others", and renamed it `ParkAwaiter`. | Rename `WakePeerAwaiter` (or `QueueHandOffAwaiter`); `HandOff` stays the payload name. |
| N4 | `AsyncMutex.hpp:173` | `AsyncLockGuard::owns_lock()` is snake_case; the documented snake_case exception is only `try_lock` / `try_acquire` (design D6, memory `async.md:77`), both mirroring `std`. `owns_lock` mirrors `std::unique_lock::owns_lock` too. | Add `owns_lock` to the D6/memory exception list, or rename to `holdsLock()`. |
| N5 | `AsyncMutex.hpp:93-97,240-243`, `AsyncSemaphore.hpp:83-87`, `AsyncReaderWriterLock.hpp:141-275`, `AsyncConditionVariable.hpp:225-256`, `AsyncLatch.hpp:107-111`, `AsyncQueue.hpp:610-675` | Awaitable-returning operations have two shapes with no stated rule: direct awaiters (non-storable, non-composable, tied to `this`) vs lazy `Task<T>` (composable). The guard families also differ: `AsyncLockGuard` has `unlock()` / `owns_lock()` / `mutex()` (`AsyncMutex.hpp:159-192`), `AsyncReaderGuard` / `AsyncWriterGuard` (`AsyncReaderWriterLock.hpp:18-97`) have none and duplicate the same body; `lockAsync()` is a free function while `readLock()` / `writeLock()` are members, and `AsyncLockGuardAwaiter` (`AsyncMutex.hpp:203`) is named differently from `ReaderAwaiter` / `WriterAwaiter` (`AsyncReaderWriterLock.hpp:141,201`). | State the rule (suspending operations that produce a value return `Task<T>`; cheap lock handles return awaiters) and align the guard API; the two guard classes can share one template or base. |
| N6 | `When.hpp:600,624,953-998,1022-1067,1092,1164,1231-1293,1323-1366` | `whenAll` / `whenAny` container overloads take `(tasks, token, policy)`; variadic overloads take `(token, tasks...)`, `(policy, tasks...)`, `(policy, token, tasks...)`. Switching between the two spellings reorders arguments, and `policy` sits before `token` in one family and after it in the other. | Pick one order (options first, or an options struct) for all overloads. |
| N7 | `When.hpp:602-604` vs `:955,963,983,1000,1023-1067,1237,1325-1366`; `ThreadPoolScheduler.hpp:229`; `StopToken.hpp:59-70` | `whenAll(std::vector<AnyTask>)` states "Forwarded, not wrapped in another coroutine: the driver is already lazy and owns the children, so an extra frame would buy nothing", yet every other forwarding overload wraps with `co_return co_await` / `co_await` (`whenAll` typed variadic, void variadic, `whenAny` variadic, `run()`), adding one heap frame and one suspension round-trip per call. | Return the inner `Task` directly where the signature matches (`return detail::whenAllDriver(...)` / `return runOn(...)`); `withCancellation` needs its frame only because it checks the token lazily. |
| N8 | `When.hpp:249,719,295,739,452,646,897` | Internal naming asymmetry: `WhenState` (used by both All and Any, carries `any_finished`) vs `WhenAnyState<T>` (typed Any); `WhenChild` vs `WhenAnyChild<T>`; `composeChild` / `composeChildResult` / `composeAnyChild` (only the typed All helper carries `Result`). | Align to `composeChild` / `composeResultChild` / `composeAnyChild`, or rename the state/child pairs by the same pattern. |
| N9 | `Sleep.hpp:201-224` | `TimerService::requestAbort` (token stop: resume early and throw) and `TimerService::cancel` (abandon: never resume) both read as "cancel" with opposite effects. | Rename to `requestWake()` / `abandon()` (and `SleepAwaiter::abort_` / `AbortRequest` accordingly). |
| N10 | `Task.hpp:215,293`; `RunToCompletion.hpp:54` | `WaitEvent::waitFor` takes `std::chrono::microseconds` while every public duration is `milliseconds` (`sleepFor`, `withTimeout`, `retry`); `runToCompletion` hardcodes `200us` although design §2.4 says "200 µs by default"; `WaitTask::handle_` is a public field with a trailing underscore (public fields carry no `_`); `Task::result()`, `runToCompletion` and `resumeOn` lack `[[nodiscard]]` while `SharedTask::result()` has it. | Use `steady_clock::duration` or a template for `waitFor`; make the slice a parameter with the 200 µs default; fix the field name and markers. |

### 3.3 Record drift (references disagree with the tree)

- **D1** `.ai/design/async-design.md:14` says "28 headers and about 7.5k lines"; the tree has 27 headers and 7,943 lines.
  The §4.1 interface table omits `Sleep.hpp`, `Yield.hpp`, `Cancellation.hpp` and `async_global.hpp`.
- **D2** `.ai/memory/async.md:12-17` records `AsyncDefectRegressionTest.YieldLoopStackIsConstant` as reliably failing
  ("depth 319936 vs < 65536"). The rebuilt Debug binary passes it and all 189 tests; the note is stale.
- **D3** Renames landed in `b736a86c` left old names in records and one test comment: `async-scope-reuse-after-stop.md`
  says `Scope::add()` (now `spawn()`); `async-tcs-multiple-value-consumers.md` says `TcsState` / `TcsAwaiter` (now
  `TaskCompletionSourceState` / `TaskCompletionSourceAwaiter`); `async-queue-noexcept-failures.md:31` still describes
  `failure_` / `tryRegisterWaiter` (deleted in `23cee4b0`, design §2.2); `AsyncTest.cpp:4202` comment says "a later
  `add()`" while calling `spawn()`.
- **D4** `.ai/memory/async.md:103-104` points at "the design doc §7" for the TSan/ASan recipes, but §7 is Rejected
  Options; the recipes are not there.
- **D5** Review 1's §9 status is accurate for Q1/Q2/Q4/Q5/Q6c/Q6d and Q3 (stated in `sleepFor`, D13); Q6a/Q6b remain the
  open backlog items A3/A4 in `.ai/backlog/async.md`, unchanged.

## 4. Evidence

```
# suite (Debug, rebuilt from 399f5340)
./build/bin/Debug/test_async.exe
[==========] 189 tests from 30 test suites ran. (23502 ms total)
[  PASSED  ] 189 tests.

# B3 probe (standalone, headers as they stand, vnCored.lib)
withTimeout(StopAndWait) immediate task: value=1 elapsed_ms=406      # timeout = 400 ms

# B6 probe
push on closed: logic_error: async::AsyncQueue: push on closed queue
pop on closed: runtime_error: async::AsyncQueue: closed

# B7 (MSVC 19.52.37025, /std:c++20 /MDd)
WithTimeout.hpp(53,1): warning C4033: 'vn::async::detail::timeoutTask' must return a value
# a `co_return throwTimeoutValue<T>();` shape compiles without the warning

# B2 (second TU including WithTimeout.hpp added to test_async)
LNK2005: detail::whenDriver / whenAll / whenAny already defined in AsyncTest.obj
```

The temporary probe file was removed and `test_async` rebuilt afterwards; the working tree is clean (`git status` empty).

## 5. Checked and cleared

`AsyncEvent::set()`'s `set_epoch_` generation loop and `AsyncConditionVariable::notify_all`'s `notify_epoch` boundary hold
as written; `WhenBaton::park` / `wake` / `unpark` has no re-arm window and withdraws a destroyed park;
`TaskCompletionSource::resumeWaitersOneByOne` and `SharedTask::runShared` hold their state by value and pop one waiter
per lock; `AsyncLatch::countDown` and the condition variable hold their state for the call; `AsyncSemaphore::release`'s
permit accounting and `AsyncReaderWriterLock`'s grant accounting stay exact across barging; design §6.5 remains
unreachable under the contract; `Task::result()` on an empty task throws `logic_error`; `Generator`'s
`begin()` / `end()` position rules and `Finally`'s `noexcept` condition match their contracts; the 189-case suite passes.

## 6. Suggested order

| Order | Finding | Smallest change | Acceptance |
|---|---|---|---|
| 1 | B2 | add `inline` to the three `When.hpp` definitions | a second TU including `When.hpp` links |
| 2 | B1 | atomic count of children inside `final_suspend::await_suspend`; last exiting child hands the driver back (or Destroy waits for zero) | a two-thread `whenAll` / `whenAny` stress case under ASan/TSan; the assert reads an atomic |
| 3 | B3 | `whenAny` takes the caller token; `timeoutTask` sleeps on `co_await currentStopToken()` | `withTimeout(immediate, 400ms, {}, StopAndWait)` returns in well under the timeout |
| 4 | B4, B5 | `claim_` assigned before `enqueue`; roll `started` back on spawn failure | existing hop / shared-task cases + a failing-alloc probe |
| 5 | B6, B7 | one closed-queue exception + `@throws`; `co_return` noreturn helper for `timeoutTask` | closed push/pop probe; warning-free build |
| 6 | B8-B10, N1-N10, D1-D4 | doc and naming fixes, one batch | `check_ai_docs --strict`, `check_design_docs`, `check_cross_refs` |

## 7. References

- `.ai/design/async-design.md` - contracts, §2.2, §2.6, §2.7, §2.10, §3.1.2 C2, §6.4, §6.5, §6.8.
- `.ai/memory/async.md`, `.ai/backlog/async.md` (A3, A4), `.ai/bugs/async-*.md`.
- `.ai/research/async-2026-11-27-review-1.md` (Q1-Q6, §8, §9).
- `.github/copilot-instructions.md` (naming, comments, ownership vocabulary, review rules), `G1`/`G4`/`G6`/`G10`/`G12`.
- Naming commits `6c4079b5` (composition machinery) and `b736a86c` (primitives, `Scope::spawn`, `TaskCompletionSource*`).
- Peer semantics named in the headers/design: cppcoro `resume_on`/`schedule_on`, folly `coro::Baton`, Rust
  `thread::park` / Tokio `Parker`, P3149 `async_scope::spawn`, P2300/asio `set_stopped`/`request_stop`, C#
  `Task.Run`/`Task.Result`/`TaskCompletionSource`, `std::mutex::try_lock`/`std::counting_semaphore::try_acquire`.

## 8. Second pass (appended 2026-12-15): lazy member coroutines, the test suite, and header hygiene

**What this pass adds.** After §1-§7 were written, a second sweep covered what the first pass did not: member coroutines
whose body reads `this` only on first resume, the 4,362-line test file as a subject of its own, standalone header
compilation under `/W4`, and the remaining public surface with zero test references. Two new findings are measured
heap-use-after-free (MSVC 19.52 ASan) on the same toolchain as review 1 §4; one is a measured policy hole.

### 8.1 Behaviour and defects

#### B11 (high, measured): `TaskCompletionSource::task()` reads `this->impl_` on first resume, so a source destroyed before the task is awaited is a use-after-free

- Header promise: `TaskCompletionSource.hpp:24-27` - "Lives behind a shared_ptr so a task obtained from task() keeps the
  state alive even after the source itself is destroyed."
- Implementation: `task()` is itself a coroutine (`TaskCompletionSource.hpp:346-355`; the void specialization at
  `:495-499`). Its body runs at the task's first resume, not at call time, so `impl_` at `:349` / `:353` / `:497` is
  read through the coroutine frame's stored `this` after the source object is gone.
- Measured (MSVC 19.52, `/std:c++20 /MDd /fsanitize=address`):

```cpp
auto* src = new async::TaskCompletionSource<int>();
auto  t   = src->task();
delete src;
t.result();
```

```
ERROR: AddressSanitizer: heap-use-after-free ... READ of size 8 ... thread T0
    #3 vn::async::TaskCompletionSource<int>::task$_ResumeCoro$1   TaskCompletionSource.hpp:353
freed by thread T0 here:
    #1 vn::async::TaskCompletionSource<int>::`scalar deleting dtor'
    #2 main (delete src)
```

- Same lazy-`this` family: `AsyncLatch::wait()` (`AsyncLatch.hpp:107-111`, body copies `state_` at `:109`); the same
  probe (`new AsyncLatch(1); auto t = latch->wait(); delete latch; t.result();`) reports heap-use-after-free at
  `AsyncLatch.hpp:109`. By reading, the same shape exists in `AsyncConditionVariable::wait` (`:225-256` reads `state_`),
  `AsyncQueue::push` / `pop` (`:610-675` reads `state_`) and `Scope::join` (`:231-240` reads `state_`). Their docs require
  the primitive to outlive a *waiting* coroutine, which does not cover a task that has been created but not yet awaited -
  the window is the same and is silent.
- Fix direction: make the public member a non-coroutine that passes its `shared_ptr` state by value into a
  `detail::*WithState(state, ...)` coroutine; coroutine parameters are copied into the frame at call time, before the
  task is returned. One pattern closes all five; the weaker alternative is to state "await the task before the primitive
  dies" in each class comment, which contradicts `task()`'s own promise.

#### B12 (medium, measured): `Scope::join(already-stopped token, StopAndWait)` throws immediately without asking the children to stop or waiting

- `Scope.hpp:233` calls `throwIfCancelled(token)` before `policy` is looked at, while `join`'s doc (`:221-223`) says
  `StopAndWait` "replaces that abandoned wait with the scope's own stop request: the children are asked to stop ... and
  join() stays parked until the last of them has finished, then throws TaskCancelledException".
- Probe: a scope with one child sleeping 200 ms on its environment token; `source.request_stop()` before
  `join(source.get_token(), CancelPolicy::StopAndWait)`:

```
join(already-stopped, StopAndWait): threw=1 elapsed_ms=0 saw_stop=0 finished=0
```

The child never saw the stop request and was still running when `join` returned. `whenAll` / `whenAny`'s
already-cancelled rule ("without starting any task") does not transfer to `Scope::join`, whose children are already
running. Fix: apply the policy before the pre-check (for `StopAndWait`: request stop, wait for the last child, then throw
`TaskCancelledException`), or move `throwIfCancelled` below the policy branch.

#### B13 (low, measured): `/W4` warning and small header-hygiene gaps

- `When.hpp:325` (`auto state = h.promise().state;` inside the nested `FinalAwaiter::await_suspend`) triggers MSVC C4458
  ("declaration of 'state' hides class member") at `/W4` for every TU including `When.hpp` / `WithTimeout.hpp`; rename
  the local (`shared_state`). All 27 headers compile standalone; this is the only warning from the module itself.
- `Scope.hpp` uses `std::size_t` (`:33`, `:140`) without including `<cstddef>` (works only through transitive includes).
  `WithTimeout.hpp` includes `<atomic>` (`:5`) and `<memory>` (`:7`) without using either.
- `WhenAnyChild::start` (`When.hpp:878-882`) lacks the `assert(handle_)` that `WhenChild::start` has (`:432`).

#### B14 (low, documentation contradictions inside headers)

- `AsyncEvent.hpp:67-69`: "Waiters registered afterwards (e.g. a resumed coroutine synchronously starting a new wait on the
  same event) wait for the next set()." While `set_` is true, `Awaiter::await_suspend` returns false (`:247-249`) and the
  new wait completes inline; it waits for the next `set()` only after a `reset()` - which is what
  `SetDoesNotReleaseNextGeneration` actually does (`AsyncTest.cpp:1237-1240`: "reset + await").
- `Scope.hpp:78`: "The C++/folly co_scope equivalent" - P3149 spells `std::async_scope`, as the rename commit `b736a86c`
  itself notes; "co_scope" names neither.
- `AsyncQueue.hpp:557-558`: "push() enqueues a value (the returned task must be awaited or discarded)" - dropping a lazy
  `Task` without awaiting it runs nothing (`Task.hpp:26-29`); only awaiting, `result()` or `discard(...)` + await runs
  the body.

### 8.2 Naming and semantics (additional)

| # | Where | Finding | Reference / direction |
|---|---|---|---|
| N11 | `Cancellation.hpp:89-107` vs `StopToken.hpp:57-70` | Two entry points for injecting a stop token into a task's environment, with the same token type (`CancellationToken` is `std::stop_token`, `CancellationToken.hpp`), differing only in whether they pre-check: `withCancellation` calls `throwIfCancelled` then `setToken`; `withStopToken` only calls `setToken`. The names ("cancellation" vs "stop token") suggest different token kinds, not different pre-checks. | Merge into one function with an explicit policy, or rename to state the pre-check, and cross-reference both headers. |
| N12 | `TaskCompletionSource.hpp:346-355, 495-499`; `AsyncLatch.hpp:107-111`; `AsyncConditionVariable.hpp:225-256`; `AsyncQueue.hpp:610-675`; `Scope.hpp:231-240` | Member coroutines hide a lifetime rule in the coroutine transform: `this` is captured in the frame and members are read on first resume. B11 is the measured consequence; the same shape is why "must outlive every waiting coroutine" is not the real rule (the object must outlive the task creation, or the task must be awaited first). | State one rule where the state is stored: capture the state in a non-coroutine forwarder (preferred, makes the class doc true) or state "a task created by this member must be awaited before the object is destroyed". |

### 8.3 Test suite audit (`tests/test_async/AsyncTest.cpp`, 4,362 lines, 189 cases)

| # | Where | Finding |
|---|---|---|
| S1 | `AsyncTest.cpp:959-991` (`runBoundedly`) | The timeout path detaches a worker thread that captures `fn` and `finished` by reference (`:977-988`); `runBoundedly` then returns and destroys both while the thread is still inside `fn()` (which reads its captures through the dead lambda object) - a use-after-free in the failure path that would turn a clean `ASSERT_TRUE(finished)` failure into a crash. Used by `RunToCompletionRunsThePumpWhileTheTaskWaits` (`:1016`) and `RunToCompletionThrowsWhenThePostedStepThrows` (`:1058`). |
| S2 | `AsyncTest.cpp:3193-3232` (`SharedTaskResumesWaitersOneAtATime`), `:2370-2398` (`NotifyAllWinnerDestroysLoserIsSafe`), `:1235-1266` (`SetDoesNotReleaseNextGeneration`), `:2220-2246` (`WriterPreference`) | Timing-based synchronization: 50 ms settle sleep after `whenAny().result()` (`:3221`), 10 us sleep after `registered == 2` (`:2393`), 20 ms sleeps around `event.set()` (`:1253`, `:1260`), 10 ms sleep before asserting a waiter has not run (`:2236`). In `SharedTaskResumesWaitersOneAtATime` the main thread destroys the composition (including the losing waiter) as `result()` returns while the timer thread may still pop and `h.resume()` that loser in `runShared`; the interleaving where the timer thread pops first and the main thread erases and destroys second is the completion-window UB the framework contract forbids (`async_global.hpp:9-15`), so the 50 ms sleep hides rather than removes the race. Prefer an `AsyncEvent` / flag handshake; keep a stress case separate. |
| S3 | public surface vs test references | Zero test references to `TaskCompletionSource::isCompleted()`, `trySetException()` (both overloads), `AsyncQueue::isClosed()`, `AsyncLockGuard::owns_lock()` / `mutex()` / early `unlock()`, `setDetachedExceptionHandler()`, direct `throwIfCancelled()`, `AsyncLatch::countDown(n)` with `n != 1` (all six calls use the default). Missing regression cases for B3 (`withTimeout` + `StopAndWait`), B6 (closed push), B11 (source / latch destroyed before await), B12 (`Scope::join` with an already-stopped token), B2 (second TU including `When.hpp`). |

### 8.4 Record drift (additional)

- **D6** `AsyncTest.cpp:1767` still names the test `ScopeTest.AddAndJoin` after `Scope::add()` became `Scope::spawn()`
  (`b736a86c`); the stale `add()` comment at `:4202` was already D3.

### 8.5 Evidence (second pass)

```
# B11 (MSVC 19.52, /std:c++20 /MDd /fsanitize=address)
ERROR: AddressSanitizer: heap-use-after-free ... READ of size 8 ... thread T0
    #3 vn::async::TaskCompletionSource<int>::task$_ResumeCoro$1  TaskCompletionSource.hpp:353
freed by: delete src

# B11 family, AsyncLatch::wait()
ERROR: AddressSanitizer: heap-use-after-free ... READ of size 8 ... thread T0
    #3 vn::async::AsyncLatch::wait$_ResumeCoro$1  AsyncLatch.hpp:109

# B12
join(already-stopped, StopAndWait): threw=1 elapsed_ms=0 saw_stop=0 finished=0

# B13 (standalone compile of each of the 27 headers, /W4)
When.hpp(325): warning C4458: declaration of 'state' hides class member
(no other module warning; all 27 headers compile standalone)

# suite still 189/189 in Debug; check_ai_docs --strict, check_design_docs, check_cross_refs green
```

### 8.6 Order update

B11 joins the front of the order (before B1/B2: it is a measured UAF on the documented `task()` contract and affects
five classes through one pattern), then B12, then B1/B2 as in §6; S1/S2 and B13/B14/N11-N12/D6 are one cleanup batch.
The §6 table remains as written for the first pass; this list supersedes it.
