# async notes (`src/base/async`)

> **Known flake (observed 2026-10-13, unfixed)**: `test_async` **sometimes hangs** - in one full CTest
> run it ran for **over 7 minutes, accumulated 0.2 s of CPU across 20 threads** (the process was alive
> but stopped progressing), while another run the same day passed. Neither the hang nor the pass produces
> a new log line, so the suspicion is a deadlock on the waiter/waker path (the boundary of the three
> iron rules). Trigger = the next time it blocks the gate; finding it needs a stack trace, so do not
> re-derive it as a new problem.

> Detailed design, the differences from cppcoro/P2300 and the known risks: `.ai/design/async-design.md`.

> This file holds only "what to remember the moment you start working".

## Structure

- Pure header-only; `vn::Async` is an INTERFACE target (depending only on `vn::Global` + `vn::Core`).
- 35 headers: 28 public plus seven under `detail/` (`LockGuard.hpp`, `WaiterQueue.hpp`, `ResumeClaim.hpp`, `TimerService.hpp`, `TaskPromise.hpp`, `BlockingDrive.hpp`, `Composition.hpp`); all under `sdk/vine/async/`, classes in `namespace vn::async`.
- Tasks: `Task<T>` (lazy, single consumer), `SharedTask<T>` (copyable, caches the result),
  `DetachedTask` (eager, self-destroying), `Scope`.
- Combinators: `whenAll` / `whenAny` (vector and variadic, including all-void variadic), `withTimeout`,
  `retry`, `transform`, `andThen`.
- Primitives: `AsyncManualResetEvent`, `AsyncLatch`, `AsyncMutex` (+`AsyncLockGuard`), `AsyncConditionVariable`,
  `AsyncSemaphore`, `AsyncReaderWriterLock`, `AsyncQueue`, `TaskCompletionSource`, `sleepFor` (a shared
  timer service), `yield`.
- Concepts: `Awaitable` (expands `operator co_await` the way co_await does), `Scheduler`,
  `StorableValue`, `ProducedValue`.
- **One mechanism, one place (2026-12-16 structure pass)**: the intrusive waiter queues use
  `detail::WaiterQueue<Node>` / `detail::WaiterLink<Node>` (`detail/WaiterQueue.hpp`); the admission predicate
  of each primitive is a `tryAcquire*Locked` helper shared by its `try*` and `await_suspend`; both composition
  child types end in `detail::leaveFinalSuspend` and all four drivers in `detail::finishComposition` (one extra
  frame for a Destroy composition, the same frame StopAndWait already paid as `waitForChildren`); `Task::result`
  and `runToCompletion` share `detail::driveBlocking`; `TaskCompletionSource`'s shared surface is
  `detail::TaskCompletionSourceBase<T>` with `set*`/`trySet*` calling the shared `complete*` helpers (.NET's split); `withEnvironmentToken`
  returns the task directly (no forwarding frame).
- **Contract-first removals (same pass)**: no branch for states the contract excludes - `TaskEnvironment::setToken`
  asserts a non-empty task, `TimerService::postWake` takes a non-null action, `WaitTask` asserts its event,
  `QueuePushAwaiter::await_suspend` has no unreachable `capacity == 0` arm, waiter `unlink` asserts membership.
- **Naming and layout pass (2026-12-17, design 2.14)**: public renames `AsyncEvent` -> `AsyncManualResetEvent`,
  `WhenOptions` -> `CompositionOptions`, `Schedulable` -> `Scheduler`, `Finally`/`makeFinally` -> `ScopeExit`/`makeScopeExit`,
  `AsyncLatch::countDown` -> `count_down`; headers `AsyncManualResetEvent.hpp`, `ScopeExit.hpp`, and
  `TaskCombinators.hpp` split into `Transform.hpp` + `AndThen.hpp`. Shared machinery moved under `detail/`
  (`TimerService.hpp`, `TaskPromise.hpp`, `BlockingDrive.hpp`, `Composition.hpp`, `ResumeClaim.hpp`), so `Sleep.hpp`/
  `Task.hpp`/`When.hpp` are the public surface again. Every waiter list is intrusive `WaiterQueue` now (SharedTask, TCS
  and AsyncQueue moved off `std::vector<coroutine_handle<>>`, so registration allocates nothing and no `std::erase`
  runs); `detail::ResumeClaim` is the one claim shared by `ScheduleAwaiter` and `WakePeerAwaiter::HandOff`;
  timer words are `requestStop`/`stop_requested` and `abandon` (not `requestAbort`/`cancel`).
- **Naming follow-up pass (2026-12-17, design 2.15)**: the explicit-options overload is
  `withTimeout(CompositionOptions{...}, task, timeout)` (the no-option `withTimeout(task, timeout)` stays a separate
  overload); `detail::WakePeerAndContinue` -> `detail::WakePeerAwaiter` and `hasWokenPeer()` -> `hasWaitingPeer()`;
  `AndThen.hpp` drops `AndThenResult` for two overloads whose return type names
  `std::invoke_result_t<F, T>::value_type` (mirrors `Transform.hpp`); `TimerNode::scheduled` removed (`in_timers` is
  the one fact), `detail::deferWake` -> `detail::deferScopeWake` in `Scope.hpp` (pair of `detail::deferCompositionWake`).
- **Review pass (2026-12-17, design 2.16)**: `SleepAwaiter::await_resume` clears `scheduled_` (no
  `abandon()` on a settled node); `~AsyncSemaphore`/`~AsyncReaderWriterLock` assert their lifetime
  invariant and `AsyncSemaphore(count)` asserts `count >= 0`; event/CV awaiter destructors check
  `queued_` before locking; `finishComposition` rethrows `first_exception` (the four drivers no
  longer do); stale `AsyncReaderWriterLock` invariant list and `AsyncSemaphore::release` note
  corrected; `tryPop` throwing-move and `Scope::join` event-arming notes corrected; `resumeOn` is
  `[[nodiscard]]` (`Task::result`/`runToCompletion` deliberately are not, design D15).
- **Audit pass (2026-12-23, design 2.18)**: `ScopeState::outcome_reported` keeps an unjoined batch's
  `first_exception` across the next `spawn()` until `join()` reports it; `SharedTask` emplaces its cached
  result instead of optional move-assigning it (move-constructible-only values compile); `QueuePopAwaiter`
  constructs its returned optional before `pop_front()` so a throwing move cannot free a slot without
  reaching `WakePeerAwaiter`; `BlockingDrive` holds its `WaitEvent` by `shared_ptr` through cross-thread
  finalization; `TimerService` destroys a posted wake's owner outside the timer mutex. Tests:
  `ScopeTest.AChildFailureSurvivesTheNextSpawnUntilJoin`,
  `SharedTaskTest.SupportsAMoveOnlyValueWithoutMoveAssignment`,
  `AsyncQueueTest.APopWhoseMoveThrowsStillHandsItsFreedSlotToAProducer`.
- **Structure/naming follow-up (2026-12-23, design 2.19)**: `TaskCompletionSourceAwaiter` consumes a move-only
  result once under the state lock, clears the slot, and throws `std::logic_error` to a second consumer;
  `TaskCompletionSource`/`AsyncQueue`/`withCancellation` constrain their value types at the boundary
  (`StorableValue`/`ProducedValue`); `detail::WhenBaton`/`WhenCancelCallback` become `CompositionBaton`/
  `CompositionCancelCallback`; `BlockingDrive`'s finalizer local is `wait_event` (no field shadow); `completeWithValue`
  and `QueuePushAwaiter` take their value by rvalue reference and `runSharedTask` stores the awaited value directly
  (one fewer move each); design 2.13's completion-surface wording matches the shared `complete*` helpers. Test:
  `TaskCompletionSourceTest.MoveOnlyValueThrowsOnSecondConsumer`.
- **Boundary and contract pass (2026-12-24, design 2.20)**: `StorableValue` now requires
  `std::move_constructible<T>` for non-void values, so an immovable result is rejected at every
  template boundary instead of failing inside `std::optional::emplace`/the coroutine promise;
  `AsyncConditionVariable()` is no longer `noexcept` (its shared state is `std::make_shared`; an
  allocation failure throws instead of terminating) and documents the allocation; `resumeOn()` carries
  `[[nodiscard]]` again; `withTimeout` states its task must be non-empty, `runToCompletion` states
  `pump()` must not throw, `TaskCompletionSource::setException(exception_ptr)` documents the null
  rejection, `SharedTask::isCompleted()` qualifies `value()` as non-void and `SharedTask::value()`
  documents its throws; `detail::WaiterQueue::forEach` has conditional `noexcept`. Backlog A5 records
  TimerService's allocation exposure (design 6.2).
- **Structure/naming follow-up (2026-12-24, design 2.21)**: every intrusive waiter now spells its
  coroutine handle `handle_` (the mutex/semaphore/reader-writer awaiters and `detail::ResumeClaim`
  used `waiter_`); `TaskCompletionSourceBase`'s protected `impl_` is `state_`; `ThreadPoolScheduler`
  holds `vn::ThreadPool& pool_` instead of a pointer that was never null; `dequeueReaderLocked` and
  `takeFromLocked` state the lock contract in their names; `detail::WaitTask` keeps `handle_` private
  behind `start(event)`/`promise()`; `WakePeerAwaiter::HandOff` constructor parameters drop trailing
  underscores; `Task` and `Generator` have one public block; `withTimeout`'s no-option overload names
  its default `Destroy` policy. No public API/ABI or behavior change.
- **Naming/structure pass (2026-12-17, design 2.17)**: `SharedTask::result()`/`isReady()` ->
  `value()`/`isCompleted()` (no longer collides with `Task::result()`); `withStopToken()` ->
  `withEnvironmentToken()`; the module spells the token `CancellationToken` throughout;
  `Scope::join` takes `JoinPolicy::Abandon`/`StopAndWait` instead of borrowing the composition policy;
  composition detail names: `whenVoidDriver`, `whenAllTupleDriver`, `composeVoidChild`,
  `composeResultChild`, `any_finished`; `ParkAwaiter` and the wake/finish helpers name
  `CompositionState` (no per-state templates); `makeWaitTask` takes `Task<T>` by value (coroutine
  frame copies by value only); `withTimeout` races via variadic `whenAny`; default `whenAll`/`whenAny`
  overloads delegate to the `CompositionOptions{}` overload; `AsyncQueue` has one charged closed
  message (`throwQueueClosed`), `TimerNode::early_queued`.
- **Naming alignment pass (2026-12-24, design 2.22)**: `CancelPolicy` -> `CompositionPolicy`
  (it decides a composition's child disposition, not only cancellation; `Scope::JoinPolicy` stays
  separate); `AnyTask` alias removed in favor of `std::vector<Task<void>>` (`detail::toAnyTasks` ->
  `detail::toVoidTasks`); `AsyncLatch::isReady()` -> `try_wait()` to mirror `std::latch`;
  `AsyncReaderWriterLock` private predicates use the read/write vocabulary (`tryAcquireRead` /
  `tryAcquireWrite` and their `Locked` forms). `Task::result()` is deliberately unchanged
  (.NET-style blocking read, D4); `resumeOn`/`scheduleOn` map to P2300's single-hop/start-on shapes
  and keep their names; token-level `stop` words and async-level `Cancel*` words are a documented
  layer vocabulary. No behavior or layout change.

## The three iron rules

1. **One completion wakes N waiters**: dequeue one under the lock per round and resume outside it; never
   "swap the whole set out and resume them one by one" (that is where `SharedTask`'s 2026-09-17 UAF came
   from). The generation counter (`AsyncManualResetEvent::set_epoch_`) is the boundary, not a tail pointer.
2. **When a symmetric transfer is possible, `return handle`** rather than `h.resume()` (otherwise every
   await level adds a frame and a `yield` loop overflows the stack).
3. **Never hold a lock across a resume, and never resume on the canceller's stack** (the latter is why
   `TimerService::requestStop` has its `early_` queue; the fourth `test_gui` full regression found this).

## Composition lifetime (2026-11-28 redesign; design 2.10)

- **`Destroy` frees only a suspended child.** `runOn` / `run` no longer hop: the callable is queued on the pool and the
task parks on a `TaskCompletionSource`, so the frame a composition frees is never the one a worker is executing. Before
this, `withTimeout(runOn(pool, f), d)` was a heap-use-after-free on every run (timer thread freed the frame under
`std::invoke`).
- **A pool hop is a claim.** `detail::ResumeClaim` (`detail/ResumeClaim.hpp`) is armed by the awaiter and withdrawn in
its destructor; the worker resumes only what `take()` still hands out. `ScheduleAwaiter` and `WakePeerAwaiter::HandOff`
share it. A `Destroy` loser no longer leaves a resume of a freed frame in the pool queue.
- Residual, stated and not fixable here: a caller's own coroutine that `co_await scheduleOn(...)` and then keeps working,
and the window between `await_suspend` publishing a handle and returning (`async-design.md` 6.8).
- **Final `await_suspend` frame rule**: `[expr.await]` suspends before `await_suspend` is entered, and its handle may be
resumed/destroyed while `await_suspend` still runs; `await_suspend` must not touch the frame or awaiter after publishing. In
`WhenChild`/`WhenAnyChild` the finalizer clears `in_await_suspend` and then makes the release `finalizing.fetch_sub` its last
frame access; the driver's load of zero synchronizes with that (design §6.4).
- **Finalizer drain handshake is `seq_cst`**: `waiting_for_finalizers` (driver request) and `finalizing` (child count) form a
  two-variable store/load handshake. Both sides use `seq_cst`; release/acquire on two different atomics is the
  store-buffering pattern and can lose the wake-up (design §2.6, §6.4).
- **A completing loop holds its state**: `resumeWaitersOneByOne` takes the `shared_ptr` by value; latch and condition
variable hold their state for the call, so the last waiter may destroy the primitive. `AsyncManualResetEvent` cannot (its list IS
the object) and says so.
- **A throw from `await_suspend` is the language's**: caught, coroutine resumed, exception rethrown at the `co_await`. The
`tryRegisterWaiter` + `failure_` plumbing (and `WaiterList.hpp`) was deleted with the false premise that it had to be
`noexcept`.
- `whenAny` on an empty list throws in **both** spellings; `whenAll`'s empty list is satisfied. `retry` takes a token,
never retries `TaskCancelledException`, and forwards the token to its delay.

## Contracts and boundaries

- A suspended coroutine **must not** be destroyed concurrently with the thread that is completing it
  (`async_global.hpp`); **abandoning the wait** is supported (the awaiter deregisters itself).
- Cancellation is an explicit `CancellationToken` (= `std::stop_token`); on cancellation/timeout a
  combinator **destroys** its unfinished children outright, rather than P2300's "request stop, then wait
  for it to finish".
- `AsyncConditionVariable` keeps a notification for a zero wait with a **sticky flag** (a deliberate
  deviation from `std::condition_variable`).
- `Task` / `SharedTask` / `TaskCompletionSource` / `withCancellation` value types are constrained by
  `StorableValue`, and `Generator` / `AsyncQueue` by `ProducedValue`: **move-constructible, and no
  references, arrays or function types**, and the producing two reject `void` (use a pointer or
  `reference_wrapper`).
- Variadic `whenAll` / `whenAny` support only "all void" or "all non-void"; a mixed set goes through
  `vector<Task<void>>` + `discard()`.
- **Awaitable shape rule (2026-12-16 redesign)**: operations that hand the caller a resource tied to an object
  (`AsyncMutex::lock()` / `scopedLock()`, `AsyncSemaphore::acquire()`, `AsyncReaderWriterLock::readLock()` / `writeLock()`,
  `AsyncManualResetEvent`) return direct awaiters (no frame/allocation, object must outlive the wait/guard). Operations that produce a value or
  must outlive the primitive and be stored/composed (`AsyncLatch::wait()`, `AsyncConditionVariable::wait()`,
  `AsyncQueue::push()` / `pop()`, combinators) return lazy `Task<T>`.
- `AsyncLockGuard`, `AsyncReaderGuard` and `AsyncWriterGuard` are aliases of `detail::BasicLockGuard<Lock, Unlock>` and all expose
  `unlock()`, `owns_lock()`, `mutex()` and `operator bool`. `AsyncMutex::scopedLock()` is the member guard acquisition
  (`co_await mutex.scopedLock()`); the free `lockAsync()` and top-level `AsyncLockGuardAwaiter` are gone. `AsyncMutex::lock()` /
  `unlock()` stay as the manual std-style pair; `AsyncConditionVariable::wait(guard)` re-arms the guard with `scopedLock()`.
- **Composition options are `CompositionOptions{token, policy}` (2026-12-16 redesign; renamed 2026-12-17)** for
  `whenAll` / `whenAny` / `withTimeout`. `policy` is `std::optional<CompositionPolicy>`: nullopt means the combinator's default
  (`StopAndWait` for `whenAll`, `Destroy` for `whenAny` / `withTimeout`). Default no-option overloads remain
  (`whenAll(tasks...)`, `whenAll(vector)`) and delegate to the options overload, and explicit options are always first:
  `whenAll(CompositionOptions{...}, tasks...)` / `whenAll(CompositionOptions{...}, vector)`. `whenAny` / `withTimeout` follow the same pattern.
  `Scope::join` has its own `JoinPolicy` (`Abandon` default, `StopAndWait`), because a scope's children are self-owned.
- Std-mirroring members keep the std spelling (snake_case) and are a **deliberate exception** to the repository's
  camelCase rule (D6): guard `owns_lock`, `AsyncMutex::try_lock` / `lock` / `unlock`, `AsyncSemaphore::try_acquire` / `release`,
  `AsyncConditionVariable::notify_one` / `notify_all`, and `AsyncLatch::count_down` / `try_wait`.
- `AsyncSemaphore` serves waiters FIFO: `try_acquire()` and a new `acquire()` refuse/queue while a waiter is parked, and
  `release()` hands permits to the queue before leftover count (matches `tokio::sync::Semaphore` fairness; `std::counting_semaphore`
  allows barging). `AsyncReaderWriterLock` destruction of the last granted reader hands the lock on (design §6.5, T12).
  `AsyncSemaphore` is intrusive like `AsyncManualResetEvent`/`AsyncMutex`: it must outlive queued waiters and any `release()`
  resuming one. Every waiter list is intrusive `WaiterQueue` now, including `SharedTask`, `TaskCompletionSource` and `AsyncQueue`.
- `AsyncLatch::count_down()` copies its shared state at entry (before the count lock) and calls `done.set()` only on the 1→0
  transition; a waiter released inside `set()` may destroy the latch object.
- `ScopeExit`'s move constructor dismisses the source before moving `F` (folly `ScopeGuard` order), so a throwing callback move
  leaves the source inactive instead of running a moved-from callback from its destructor.
- `TimerService` (in `detail/TimerService.hpp`) keys deadlines by `(deadline, id)` and erases the entry on abandon / early wake
  instead of retaining an expired weak entry until the original deadline.
- `TaskCompletionSource::trySetException(nullptr)` throws `std::invalid_argument`, exactly like `setException()`; `false` means
  only "already completed" (matches .NET `TrySetException`). A move-only result is consumed once (copy-constructible
  values are copied per task); a second consumer throws `std::logic_error` instead of receiving a moved-from value.
- `QueuePopAwaiter::await_resume()` builds its optional from the front item before `pop_front()`
  (a throwing move leaves the element and its slot in the queue), so a successful pop reaches the
  `WakePeerAwaiter` hand-off with no later move able to strand a producer; `tryPop()` still wakes a
  parked pusher before its return move. `SharedTask` emplaces its cached value (movable-only T works).
- A posted wake's `PostedWake::owner` is reset outside the timer mutex, so no owner destructor runs
  under `TimerService::mutex_`. `BlockingDrive`'s `WaitEvent` is shared-owned by `driveBlocking` and
  `WaitTask`; the finalizer keeps a local share through `set()` because the waiter may wake and destroy
  both the driver frame and its stack event while `binary_semaphore::release()` is still returning.
- **Blocking for a result has exactly two doors** (2026-09-26): `Task::result()` = pure blocking (C#'s
  `task.Result`, with the same deadlock trap: if the body's next step needs the calling thread to keep
  pumping, it locks itself up) / `runToCompletion(task, pump)` = the same drive with a `pump()` every
  200 µs (the pump comes from the caller; async installs **no global pump**). `SyncWait.hpp` and `syncWait()` are deleted. <!-- drift-ok -->

## Duplicate implementations (resolved)

- `vn::appfw::async::sleep()` was **deleted** (2026-09-17): it duplicated `vn::async::sleepFor()` and had
  no callers left; two `test_asyncqt` cases were removed with it. `appfw::async::Scheduler` (Qt event
  loop scheduling) is not a duplicate and stays.

## Traps

- **The thread that creates a coroutine frame must outlive the coroutine**: create a `DetachedTask` on a
  thread that will exit, let it suspend and resume it from another thread ⇒ the stack segment holding
  the frame disappears with that thread and the resume is a SIGSEGV (measured 2026-09-17: in `gdb` the
  crash site's `this` pointed into an exited thread's stack). To resume across threads, keep the creating
  thread in an event loop or in `Task::result()`: `test_asyncqt`'s
  `MainThreadDispatcherResumesOnApplicationThread` is the pattern - the application thread creates, a
  timer thread resumes first (asserting "definitely not on the application thread"), then it hops back.
- **An immediately invoked coroutine lambda dangles its captures**: `[&]() -> DetachedTask { ... }()`
  (or `[declared](...) -> DetachedTask { ... }(args)`) runs eagerly to its first suspension while the
  closure temporary is still alive; the frame keeps only a pointer to that closure, destroyed at the
  end of the statement, so every capture read after the resume is UB (async_global.hpp's caveat).
  Named coroutine functions copy parameters into the frame and are the fix (`VisualUserIO.cpp`,
  `tests/test_gui/test_gui.cpp`, `tests/test_asyncqt/QtAsyncTest.cpp`); `runGuarded(Body body)` is safe
  because its coroutine frame holds the closure by value. A captureless immediate lambda reads no capture.

## Commands

- Build and run: `cmake --build build --target test_async && ./build/bin/test_async`.
- ASan/TSan: `scripts/asan_check.sh`; the deterministic stale-resume probe (padding inside the frame plus
  settling after `Task::result()`) is recorded in `.ai/bugs/shared-task-batch-resume-uaf.md`.
