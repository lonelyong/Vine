# async review 3: silent batch failures, hidden type requirements, and state lifetime on error paths

> **Status**: draft, non-authoritative - a working record. The five findings below were fixed in the same
> batch; the normative text is `.ai/design/async-design.md` §2.4, §2.8, §2.18 and §6.7.
> **Last verified**: 2026-12-23, tree `5f4234c6` plus the fix batch.
> **Scope**: `src/base/async/sdk/vine/async/**` (35 headers) and `tests/test_async/AsyncTest.cpp`, against
> `.ai/design/async-design.md`, `.ai/memory/async.md`, `.ai/backlog/async.md` and reviews 1-2.
> **Sources**: `src/base/async/sdk/vine/async/{Scope,SharedTask,AsyncQueue,detail/BlockingDrive,detail/TimerService}.hpp`,
> `tests/test_async/AsyncTest.cpp`, `/usr/include/c++/16/bits/semaphore_base.h`.
> **Numbering**: `R#` belongs to this page; the design's `F#` / `C#` / `R#` / `N#` / `T#` / `D#` keep their
> owners' meanings.

## 1. Why this round

Reviews 1 and 2 found the structural lifetime defects around completions (loops holding their state, the park
slot, the finalizer drain, lazy member coroutines) and fixed them. This pass re-reads the tree for the less
visible edges of the same rules: state that survives one operation too long, documented type requirements the
implementation quietly widens, and error paths that leave ownership half-transferred. No architecture change was
needed; each fix is a small state/order correction in the owning header.

## 2. Findings

### R1 (high, measured): spawning another child erased an unjoined `Scope` failure

- **Where**: `Scope::spawn()` cleared `state_->first_exception` whenever `pending == 0`.
- **Probe before**: `scope.spawn(fail()); scope.spawn(ok()); scope.join()` returned normally; a single
  `spawn(fail()); join()` threw `boom`.
- **Why**: a child can finish (synchronously or between spawns) and take `pending` back to zero before any join
  observes its outcome; treating that as a fresh batch silently discarded the failure.
- **Fix**: `ScopeState::outcome_reported` is set by `joinScope()` when it reads the completed batch's outcome;
  `spawn()` clears `first_exception` only after that report. Stop source, `detached_` and the event still start a
  fresh batch at `pending == 0`.
- **Test**: `ScopeTest.AChildFailureSurvivesTheNextSpawnUntilJoin`.

### R2 (medium, measured): `SharedTask<T>` required move assignment of its value

- **Where**: `detail::runSharedTask()` assigned `state->result.value = std::move(value)`; that optional assignment
  requires `T` move-assignable.
- **Probe**: a type with a move constructor and deleted move assignment fails to compile at `SharedTask.hpp:124`,
  although the class says the value type only has to be movable (and `TaskCompletionSource`, `AsyncQueue`, `Task`
  already use `emplace`).
- **Fix**: `state->result.value.emplace(std::move(*value))` inside the existing catch boundary.
- **Test**: `SharedTaskTest.SupportsAMoveOnlyValueWithoutMoveAssignment` (uses `MoveOnlyValue`).

### R3 (medium, measured): a throwing pop move freed the slot without the producer hand-off

- **Where**: `QueuePopAwaiter::await_resume()` popped the element and returned a local `optional<T>` by value. A
  move of that return value could throw after `pop_front()`; `popWithState()` then never reached its
  `WakePeerAwaiter` hand-off, leaving a parked bounded producer on a free slot.
- **Probe before**: sweeping the throwing move on a bounded queue with a parked producer failed at move 2: `pop`
  threw, the producer did not finish within 200 ms and only `close()` released it.
- **Fix**: the returned optional is constructed in place before the pop, and `pop_front()` + `peer_waiting_` run in
  a guard destructor only when construction succeeded (`std::uncaught_exceptions() == 0`). A throwing move leaves
  the element and its slot in the queue; a successful return has no later move before the hand-off.
- **Test**: `AsyncQueueTest.APopWhoseMoveThrowsStillHandsItsFreedSlotToAProducer`.

### R4 (medium, by reading): the blocking drive's stack `WaitEvent` could end during `release()`

- **Where**: `WaitTask::FinalAwaiter::await_suspend()` held a raw `WaitEvent*` to `driveBlocking()`'s stack.
- **Why**: `std::binary_semaphore::release()` (`libstdc++ 16`, `semaphore_base.h:146-149`) performs
  `fetch_add(release)` and then notifies via the semaphore address. The blocked waiter's `acquire()` can return
  right after the fetch_add, destroy the driver frame and return from `driveBlocking()` - ending the stack event
  while the completing thread is still in the notify call.
- **Fix**: `WaitEvent` is shared-owned by `driveBlocking()` and `WaitTask`'s promise; the finalizer copies its
  share before `set()` and keeps the event alive through the call. Cost: one shared allocation per blocking drive.
- **Acceptance**: existing cross-thread blocking tests (`TaskTest.RunToCompletionPumpsUntilTheTaskFinishesElsewhere`,
  `ThreadPoolSchedulerTest.RunOnPool`); the notify window is too narrow for sanitizer determinism.

### R5 (low, by reading): a posted wake's owner was destroyed under the timer lock

- **Where**: `TimerService::run()` ran `PostedWake::action` unlocked, re-locked, then let the local `PostedWake`
  destroy its `owner` shared_ptr at the end of the block.
- **Why**: an owner may be queue state holding user `T` values or an owned task frame; a destructor that touches
  a timer operation (for example destroying a task with a `SleepAwaiter`, which calls `TimerService::abandon()`)
  tries to lock the mutex the timer thread already holds.
- **Fix**: `wake.owner.reset()` before `lock.lock()`, so owner destruction also runs outside the timer mutex.

## 3. Checked and cleared

- `AsyncManualResetEvent::set` and `AsyncConditionVariable::notify_all` generation boundaries, the composition
  finalizer `finalizing`/`waiting_for_finalizers` handshake, `WhenBaton` park/wake/unpark, and the granted-reader
  hand-off still hold as written.
- `resumeWaitersOneByOne`, `resumeSharedWaiters`, `AsyncLatch::count_down` and the CV notify paths still hold
  their state through their loops; `SharedTaskAwaiter` registers/unregisters under the state lock.
- `AsyncQueue` push/pop handoff ordering, capacity claim, close drain and throwing-move handling for `tryPop`
  remain as reviewed; `tryPop()` already posts its pusher wake before its return move.
- `TaskCompletionSource`, `AsyncLatch`, `AsyncConditionVariable`, `AsyncQueue` and `Scope::join` capture their
  shared state before returning a lazy task (review 2 B11 remains fixed).
- `Retry` still takes a token, never retries `TaskCancelledException`, and forwards the token to its delay;
  backlog A1-A4 remain trigger-gated.

## 4. Evidence

```
# R1 standalone probe, before fix
join ok (BUG: failure lost)
# after fix
join threw: boom

# R2 compile probe (move ctor, deleted move assign)
SharedTask.hpp:124: error: object of type 'std::optional<M>' cannot be assigned ...
# after fix: prints 7

# R3 probe sweep (1..8 throwing move positions), before fix at move 2
pop threw throw move, done=0
after wait done=0              # producer still parked; close() only then woke it
# after fix: pop succeeds/holds the element; producer handoff or slot retained for every position

# Debug suite (rebuilt)
./build/bin/test_async --gtest_brief=1
211 tests from 33 test suites ran; PASSED 211.

# ASan + TSan (build-asan / build-tsan, same three new cases plus the suite)
211/211 pass in Debug; 210/210 pass in ASan and TSan when excluding the pre-existing Clang 23
coroutine-parameter cleanup report in AsyncQueueTest.AThrowingMoveFailsThePushInsteadOfTerminating,
which reproduces on the unmodified header for a temporary `q.push(ThrowingMove{})` whose coroutine
frame-parameter move throws; the new pop-handoff case itself passes under both sanitizers.
```

## 5. Record updates

- Design: §2.4 (`WaitEvent` ownership), §2.8 and §6.7 (pop construction/hand-off), new §2.18, T21-T24,
  status note in §9.2, reference to this page.
- Memory: audit pass bullet and contract notes for `Scope`, `SharedTask`, `AsyncQueue` and the blocking drive.
- Bug records: `async-scope-unjoined-failure-lost.md`, `async-shared-task-nonassignable-value.md`,
  `async-queue-pop-throw-strands-producer.md`, `async-blocking-drive-event-lifetime.md`,
  `async-timer-posted-owner-under-lock.md`.
