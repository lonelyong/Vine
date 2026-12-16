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
- 28 headers (27 public plus `detail/LockGuard.hpp`); all under `sdk/vine/async/`, classes in `namespace vn::async`.
- Tasks: `Task<T>` (lazy, single consumer), `SharedTask<T>` (copyable, caches the result),
  `DetachedTask` (eager, self-destroying), `Scope`.
- Combinators: `whenAll` / `whenAny` (vector and variadic, including all-void variadic), `withTimeout`,
  `retry`, `transform`, `andThen`.
- Primitives: `AsyncEvent`, `AsyncLatch`, `AsyncMutex` (+`AsyncLockGuard`), `AsyncConditionVariable`,
  `AsyncSemaphore`, `AsyncReaderWriterLock`, `AsyncQueue`, `TaskCompletionSource`, `sleepFor` (a shared
  timer service), `yield`.
- Concepts: `Awaitable` (expands `operator co_await` the way co_await does), `Schedulable`,
  `StorableValue`.

## The three iron rules

1. **One completion wakes N waiters**: dequeue one under the lock per round and resume outside it; never
   "swap the whole set out and resume them one by one" (that is where `SharedTask`'s 2026-09-17 UAF came
   from). The generation counter (`AsyncEvent::set_epoch_`) is the boundary, not a tail pointer.
2. **When a symmetric transfer is possible, `return handle`** rather than `h.resume()` (otherwise every
   await level adds a frame and a `yield` loop overflows the stack).
3. **Never hold a lock across a resume, and never resume on the canceller's stack** (the latter is why
   `Sleep.hpp::requestAbort` has its `early_` queue; the fourth `test_gui` full regression found this).

## Composition lifetime (2026-11-28 redesign; design 2.10)

- **`Destroy` frees only a suspended child.** `runOn` / `run` no longer hop: the callable is queued on the pool and the
task parks on a `TaskCompletionSource`, so the frame a composition frees is never the one a worker is executing. Before
this, `withTimeout(runOn(pool, f), d)` was a heap-use-after-free on every run (timer thread freed the frame under
`std::invoke`).
- **A pool hop is a claim.** `ScheduleAwaiter` publishes a `Claim`, `~ScheduleAwaiter` withdraws it, the worker resumes
only what it still owns (`HandOff` in `AsyncQueue.hpp` is the same shape). A `Destroy` loser no longer leaves a resume
of a freed frame in the pool queue.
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
variable hold their state for the call, so the last waiter may destroy the primitive. `AsyncEvent` cannot (its list IS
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
- `Task` / `SharedTask` / `Generator` value types are constrained by `StorableValue`: **no references,
  arrays or function types** (use a pointer or `reference_wrapper`).
- Variadic `whenAll` / `whenAny` support only "all void" or "all non-void"; a mixed set goes through
  `vector<AnyTask>` + `discard()`.
- **Awaitable shape rule (2026-12-16 redesign)**: operations that hand the caller a resource tied to an object
  (`AsyncMutex::lock()` / `scopedLock()`, `AsyncSemaphore::acquire()`, `AsyncReaderWriterLock::readLock()` / `writeLock()`,
  `AsyncEvent`) return direct awaiters (no frame/allocation, object must outlive the wait/guard). Operations that produce a value or
  must outlive the primitive and be stored/composed (`AsyncLatch::wait()`, `AsyncConditionVariable::wait()`,
  `AsyncQueue::push()` / `pop()`, combinators) return lazy `Task<T>`.
- `AsyncLockGuard`, `AsyncReaderGuard` and `AsyncWriterGuard` are aliases of `detail::BasicLockGuard<Lock, Unlock>` and all expose
  `unlock()`, `owns_lock()`, `mutex()` and `operator bool`. `AsyncMutex::scopedLock()` is the member guard acquisition
  (`co_await mutex.scopedLock()`); the free `lockAsync()` and top-level `AsyncLockGuardAwaiter` are gone. `AsyncMutex::lock()` /
  `unlock()` stay as the manual std-style pair; `AsyncConditionVariable::wait(guard)` re-arms the guard with `scopedLock()`.
- **Composition options are `WhenOptions{token, policy}` (2026-12-16 redesign)** for `whenAll` / `whenAny` / `withTimeout`.
  `policy` is `std::optional<CancelPolicy>`: nullopt means the combinator's default (`StopAndWait` for `whenAll`, `Destroy` for
  `whenAny` / `withTimeout`). Default no-option overloads remain (`whenAll(tasks...)`, `whenAll(vector)`), and explicit options are
  always first: `whenAll(WhenOptions{...}, tasks...)` / `whenAll(WhenOptions{...}, vector)`. `whenAny` / `withTimeout` follow the same pattern.
- All guard `owns_lock` plus `AsyncMutex::try_lock` / `AsyncSemaphore::try_acquire` use snake_case
  (matching std) and are a **deliberate exception** to the repository's camelCase rule.
- `AsyncSemaphore` serves waiters FIFO: `try_acquire()` and a new `acquire()` refuse/queue while a waiter is parked, and
  `release()` hands permits to the queue before leftover count (matches `tokio::sync::Semaphore` fairness; `std::counting_semaphore`
  allows barging). `AsyncReaderWriterLock` destruction of the last granted reader hands the lock on (design §6.5, T12).
  `AsyncSemaphore` is intrusive like `AsyncEvent`/`AsyncMutex`: it must outlive queued waiters and any `release()` resuming one.
- `AsyncLatch::countDown()` copies its shared state at entry (before the count lock) and calls `done.set()` only on the 1→0
  transition; a waiter released inside `set()` may destroy the latch object.
- `Finally`'s move constructor dismisses the source before moving `F` (folly `ScopeGuard` order), so a throwing callback move
  leaves the source inactive instead of running a moved-from callback from its destructor.
- `TimerService` keys deadlines by `(deadline, id)` and erases the entry on cancel / early wake instead of retaining an
  expired weak entry until the original deadline.
- `TaskCompletionSource::trySetException(nullptr)` throws `std::invalid_argument`, exactly like `setException()`; `false` means
  only "already completed" (matches .NET `TrySetException`).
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

## Commands

- Build and run: `cmake --build build --target test_async && ./build/bin/test_async`.
- ASan/TSan: `scripts/asan_check.sh`; the deterministic stale-resume probe (padding inside the frame plus
  settling after `Task::result()`) is recorded in `.ai/bugs/shared-task-batch-resume-uaf.md`.
