# the async module (`src/base/async`)

> **Status**: current
> **Last verified**: 2026-12-24
> **Scope**: the lifetime, combinators, cancellation and blocking drive of a header-only coroutine runtime.
> **Sources**: `src/base/async/sdk/vine/async/**`, `tests/test_async`.
> **Backlog**: `../backlog/async.md`

## 1. Overview

### 1.1 Problem and background

`vn::async` is a header-only coroutine runtime (`vn::Async` is an INTERFACE target depending only on `vn::Global` + `vn::Core`); its
headers live in `src/base/async/sdk/vine/async/` and are listed in §4.1. It provides tasks, combinators, synchronisation primitives
and schedulers, while writing the lifetime windows such as “one completion wakes several waiters” down as rules that cannot be violated.

### 1.2 Goals

- `Task<T>` (lazy, single consumer), `SharedTask<T>` (copyable, result cached), `DetachedTask` (eager, self-destroying), `Scope`.
- Combinators: `whenAll` / `whenAny` / `withTimeout` / `retry` / `transform` / `andThen` / `makeScopeExit`.
- Synchronisation primitives: `AsyncManualResetEvent`, `AsyncLatch`, `AsyncMutex`, `AsyncConditionVariable`, `AsyncSemaphore`,
  `AsyncReaderWriterLock`、`AsyncQueue`、`TaskCompletionSource`、`sleepFor`、`yield`。
- Scheduling: `InlineScheduler`, `resumeOn`, `scheduleOn`, `ThreadPoolScheduler`.

### 1.3 Non-goals

- It owns no thread pool (`vn::ThreadPool` lives in base/core), no cancellation token (`vn::CancellationToken` =
  `std::stop_token`) and no Qt event-loop scheduling (`appfw::async::Scheduler`).
- No implicit global pump; the caller passes the pump to the blocking drive.
- `Task<T&>` and a variadic `whenAll` that mixes void are not made core shapes.

### 1.4 One-paragraph conclusion

A coroutine frame's lifetime has one iron rule: **when one completion wakes several waiters, take one waiter out of the queue per round under the
lock, resume it outside the lock, and stop at the generation the call started with**; every other design decision (symmetric transfer,
the two blocking gates, the explicit cancellation policy) serves that rule. Two consequences run through the whole module: a borrowed
handle is registered and withdrawn by its owner (never merely written into shared state), and a capability that cannot do what it was
asked reports that instead of dropping the request.

## 2. Design Points

### 2.1 The lifetime contract

- A suspended coroutine **cannot** be destroyed by another thread while the object it awaits is completing it.
- **Abandoning a wait is supported**: before destroying a waiting coroutine, the awaiter unregisters itself in its destructor; the library guarantees that “a destroyed waiter is never resumed”.
- Every awaiter carries its own unregister logic (`AsyncManualResetEvent::Awaiter::queued_`, `ConditionVariableAwaiter::queued_`,
  `AsyncMutex::LockAwaiter::handle_`, `TaskCompletionSourceAwaiter::handle_`, `SharedTaskAwaiter::handle_`,
  `SleepAwaiter::scheduled_` and so on).
- The duty covers a slot that is not a list. A composition has exactly one waiter, so its park slot (`detail::CompositionBaton`) is a borrowed
  handle in shared state, and `~ParkAwaiter` withdraws it (§2.6). Without that, a posted cancellation wake arriving after the driver was
  destroyed resumes a freed frame - the one path “no waiter pointer across a resume” cannot reach, because the waiter is found through
  the state rather than through a list.
- A member coroutine returns a `Task` whose frame captures the primitive's shared state by value, so destroying the primitive before
  the task is awaited is safe (`TaskCompletionSource::task`, `AsyncLatch::wait`, `AsyncConditionVariable::wait`, `AsyncQueue::push`
  and `pop`, `Scope::join`).

### 2.2 One completion, several waiters: one out of the queue per round under the lock, resume outside

A resumed waiter may synchronously destroy its siblings (when the `whenAny` winner completes it destroys the still-suspended losers), and it may register a new waiter.
Therefore:

- no waiter pointer / handle may be held across `resume()`;
- you cannot “swap the whole list out and then resume one by one” — after the swap a sibling can no longer unregister itself, and the loop would resume a freed frame
  (the `SharedTask` defect was exactly this);
- the boundary is decided by a **generation number** (`AsyncManualResetEvent::set_epoch_`, `ConditionVariableState::notify_epoch_`), not by a “tail pointer” — a
  destroyed waiter can be the boundary node — and not by “the list is empty”.
- “Emptiness” is the boundary of a *drain*, not of a notify. A waiter resumed inside the loop can re-check its predicate, find it still
  false, and register again; ending on emptiness then releases that waiter too, so a predicate loop hands the notifier an endless stream
  of the same waiter and `notify_all` never returns. A generation bound releases exactly the waiters that were queued when the call started.

Obeying this: `AsyncManualResetEvent::set`, `AsyncConditionVariable::notify_one/notify_all`, `AsyncSemaphore::release`,
`AsyncReaderWriterLock::resume`、`detail::resumeWaitersOneByOne`、`detail::resumeSharedWaiters`、
`TimerService::run`。
Two further rules this chapter owns, both about who holds what while a waiter is being resumed:

- **The completing side owns the state it loops on.** `detail::resumeWaitersOneByOne` takes the
  `shared_ptr` by value; `AsyncLatch::count_down` copies its state before taking the count lock and
  `AsyncConditionVariable::notify_one/notify_all` copy theirs before the lock, each holding it for the whole call. A
  resumed waiter may therefore destroy the primitive it was waiting on - the last waiter of a latch that closes the
  session owning it is the measured shape (`TaskCompletionSource.hpp`, `AsyncLatch.hpp`). The intrusive primitives
  (`AsyncManualResetEvent`, `AsyncMutex`, `AsyncSemaphore`, `AsyncReaderWriterLock`) require the object to outlive every waiter
  instead, because the waiter nodes live in the coroutine frames and the release loop touches the object again.
- **A registration failure is the language's to carry.** Registration is intrusive and allocates nothing (2.14); a
  throw that does escape an `await_suspend` - `AsyncQueue::push` enqueueing a value, the detached driver a `SharedTask`
  starts - is caught by the language, which resumes the coroutine and rethrows at the `co_await`, so it becomes the
  task's error exactly like a failure one step earlier. The awaiters therefore register directly. The helper that
  captured the failure for `await_resume` to rethrow (`detail::tryRegisterWaiter`, and the header it lived in) is gone:
  the premise it rested on - that a throw from `await_suspend` terminates - is not the language's rule (`G8`, `G12`).
`AsyncQueue` goes further: its waker may itself be the object that gets destroyed (a producer woken by `pop()` can win a `whenAny`,
and the following `Destroy` destroys the queue coroutine). Posting the wake to the timer thread is not enough — the waker still runs on its own thread,
and `Destroy` would destroy a frame that is running. So the queue's handoff is **suspend yourself first** (`detail::WakePeerAwaiter`):
an action on the timer thread wakes the peer first and resumes itself afterwards; when the peer wins the combinator, what gets destroyed is the already suspended queue frame.
The woken side re-checks its condition on waking and registers again when it does not hold, so a wake is allowed to be “spurious”.
The cost is that `pop()` / `push()` return only after the peer has run; `tryPush` / `tryPop` / `close` cannot suspend themselves
and can only post a wake.

### 2.3 Symmetric transfer

The `Task` awaiter, `TaskFinalAwaiter`, `WhenChild::FinalAwaiter`, `WhenAnyChild::FinalAwaiter` and
`YieldAwaiter::await_suspend` all **return handle** instead of `h.resume()`: an inline resume leaves one more frame on the machine stack for every await level
  (measured 336 B per `yield` at -O0, so 200k of them overflow the stack). A new awaiter first asks “can this return handle instead?”.
In a composition child the returned handle is the driver's, which is also what leaves the child **suspended** until the driver has run - the lifetime
  requirement §2.6 is about, not just the stack one.

### 2.4 Blocking for the result: two gates

- `Task::result()`: drives the body to completion on the calling thread (lazy as before); **it blocks, it does not dispatch**. The counterpart of C#'s `task.Result`,
  safe only when “nobody on that thread needs to turn the loop” (tools, tests, headless).
- `runToCompletion(task, pump)`: the same drive, calling `pump()` once per 200 µs slice. appfw's gate passes
  `MainThreadDispatcher::deliverPostedCalls()`; async installs no “global pump”.
- Pinned by tests: the pump is called exactly once when the task suspends; a task that never suspends must not pump at all; `result()` may be read once,
  and a second read throws `std::logic_error`.
- The completion event is shared-owned (`std::shared_ptr<detail::WaitEvent>` held by `driveBlocking` and the `WaitTask` promise;
  the finalizer copies its share before `set()`). A task may complete on another thread and the waiter wakes inside
  `binary_semaphore::release()` - before the release call has returned - then destroys the driver and its stack; the finalizer's
  copy keeps the event alive through the call. The cost is one shared allocation per blocking drive.

### 2.5 Differences from other coroutine libraries

| Topic | This module | Why |
| --- | --- | --- |
| `Task<T&>` | not supported; `StorableValue` refuses to wrap it at the template boundary | the result is cached in an `std::optional`; supporting a reference would change three places for little gain. |
| the `Awaitable` concept | additionally checks that `await_ready` converts to bool and that `await_suspend` is only `void`/`bool`/a handle value | only a concept that looks up “like co_await” can accept this module's own awaitables. |
| `Generator`'s ranges contract | adds `iterator_concept` + postfix `++` + `operator->` | C++20 ranges only requires postfix `++`, and without it `weakly_incrementable` fails. |
| the cancellation model | an explicit `CancellationToken` + `CompositionPolicy` (`StopAndWait` / `Destroy`) | both camps — P2300's environment token and C#'s explicit token — are served; the default follows the wider use. |
| a notify with no waiter | `AsyncConditionVariable` keeps it with a sticky flag | “release the AsyncMutex + register a wait” cannot be atomic, and dropping it deadlocks; `folly::coro::Baton::post` on an unawaited baton also wakes the next waiter, so the deviation has a mainstream precedent. |
| a composition waking its driver | the child hands the driver's handle back and returns it (§2.6), with the `finalizing` counter as its last frame access | [expr.await] suspends the coroutine before `await_suspend` is entered and allows another thread to resume or destroy it while `await_suspend` runs; `await_suspend` must then not touch the coroutine frame or the awaiter again. Returning the handle makes the compiler transfer only after `await_suspend` returns. |
| semaphore fairness | waiters are FIFO and `try_acquire()` / a new `acquire()` refuse while a waiter is queued | `tokio::sync::Semaphore` is fair (permits in request order); `std::counting_semaphore` allows barging. The queue-first policy matches `AsyncMutex` and makes a released permit reach the waiter it was promised to. |

### 2.6 A composition hands its driver back instead of waking it

- A composition has exactly one waiter - its own driver - so its wake-up is a **single-slot hand-off** (`detail::CompositionBaton`), not an event with a waiter list.
  The shape is folly's `coro::Baton` and cppcoro's `single_consumer_event`; the awaiter is `detail::ParkAwaiter`, and the verb pair
  `park` / `wake` / `unpark` is the one Rust's `thread::park` and Tokio's `Parker` use for the same three acts.
- A child that finishes offers its `final_suspend::await_suspend` the driver's handle and **returns it** (symmetric transfer); it never resumes the driver there.
  Why: [expr.await] suspends the coroutine before `await_suspend` is entered and permits another thread to resume or destroy it while
  `await_suspend` still runs, provided `await_suspend` does not touch the coroutine frame or the awaiter after publishing the handle.
  Returning the handle makes the compiler transfer only after `await_suspend` has returned, so the driver destroys the child only after that
  function's stack frame is gone; an inline resume from inside `await_suspend` would destroy a frame whose function is still executing.
- `CompositionBaton::park` / `wake` therefore keep two states rather than a flag to re-arm: a completion arriving while no driver is parked sets `pending_`, and the next park consumes it without suspending.
  `finishComposition` is then a plain `while (remaining != 0) co_await ParkAwaiter{state}` (StopAndWait only) followed by the finalizer drain, with no window between clearing a flag and waiting in which a completion could be lost.
- The rule is checked where it can still be observed: `~WhenChild` / `~WhenAnyChild` assert that the child's final `await_suspend` is not on the stack (`async-design.md` §6.4).
- A sibling may still be inside its own `final_suspend::await_suspend` (or another thread may have resumed the driver through
  cancellation) when one child completes. The shared state counts the children currently inside their final `await_suspend`
  (`finalizing`); only the last one to leave hands the driver back, and the driver drains that count before unwinding and
  destroying the children. The finalizer clears `in_await_suspend`, then makes the release `finalizing` decrement its last frame
  access and touches only shared state/stack locals afterwards; the driver's load of zero synchronizes with that last frame
  access, not merely with a later return.
- The drain wait is a two-variable handshake (`waiting_for_finalizers` versus `finalizing`): the driver publishes its request
  before loading the count, and the last finalizer decrements the count before reading the request. Both sides use
  `seq_cst`; `release`/`acquire` on two different atomics is the store-buffering pattern, where both sides can read the old
  values and the driver parks with no wake-up left.
- Cancellation still posts its wake-up (`detail::deferCompositionWake`): a `std::stop_callback` may not resume the driver either, for the same same-thread-destruction reason.
- The hand-off has a second half. The driver can be destroyed while parked - a `Destroy` parent, a `Scope` teardown - and a posted
  cancellation wake can still be queued behind it. The park slot is therefore *registered*, not merely written: `~ParkAwaiter` calls
  `CompositionBaton::unpark`, so a later `wake()` finds nothing and reports `noop_coroutine()` instead of handing back a freed frame.
  `unpark` clears the slot only when it still holds the handle being withdrawn, so it can never cancel a later park.

Serves G1 (one wake-up concept with one owner), G10 (the cost is one mutex acquisition per completion) and G11 (the invariant is asserted at the point where a violation becomes observable).

### 2.7 A hop that cannot be taken is reported, not dropped

- `ThreadPool::enqueue` is the pool's only entry point, and a stopped pool refuses it with `std::logic_error` at the call: the
  caller is handed no future for a task that will never run, so there is nothing to defer the answer to.
- `ThreadPoolScheduler::ScheduleAwaiter::await_suspend` lets that exception through. The awaiter's contract is “resume on a
  worker of this pool”, and there is no honest fallback: resuming inline silently moves the coroutine onto a thread the caller did not ask
  for, and returning without scheduling parks it forever. A throw is the module's existing answer to a programming error (awaiting an empty
  `Task`, `SharedTask::value()` before completion).
- A caller with no result to collect takes that same entry point and discards the future; the callable still runs, so one rule
  serves both uses.
- `runOn` / `run` queue their callable through the same entry point and report a refusal the same way - as this task's error. The work is
  queued from the body rather than reached through a hop, which is 2.10's doing.
- `whenAny` has no first element to report: both spellings throw `std::invalid_argument` for an empty list, where the void overload used
  to complete as a success while the typed one threw. `whenAll` keeps its identity answer - an empty all is already satisfied.

Serves G1 (one refusal, one spelling) and G4 (the failure mode is in the signature and the doc). It **violates G10** on the
fire-and-forget path: a scheduler hop now pays the `packaged_task` and its shared state, plus a future nobody reads, where the
`bool` sibling allocated nothing. That price buys one entry point and one rule (§7 D12); if a hop shows up in a profile, the
answer is a private allocation-free path inside `ThreadPoolScheduler`, not a second public verb.

### 2.8 `try*` reports what it did

- `AsyncQueue::tryPop` returns `std::optional<T>`: `nullopt` means “nothing was taken”, and a value means exactly one item left the queue.
- It therefore never reports a consumed-but-undeliverable element as “empty”, which the old `bool tryPop(T& out)` did: a throwing move
  became `false`, indistinguishable from an empty queue.
- Returning the value instead of assigning into a caller-provided sink narrows the requirement to what `pop()` already needs - `T`
  move-constructible - and drops the move-assignment and default-construction the out-parameter form implied.
- A throwing move still propagates, and the failure is never disguised as “there was nothing there”. In `pop()` the returned slot is
  move-constructed before `pop_front()`, and the element is removed only once that succeeded, so a throwing move leaves the element in the
  queue and frees no slot; `tryPop()` constructs the item the same way and wakes a parked pusher before its own return move.

Serves G4 (return value, requirement and failure mode agree) and G6 (the `try*` form of a suspending operation means the same thing on
both sides of the queue).

### 2.9 A single-pass generator has one position

- `Generator` is an input range: the position is the coroutine, so `begin()` may be called more than once. It resumes the body only on the
  first call (`started_`); later calls report the current position, which is the input-range rule (the iterators from one position compare
  equal and are invalidated by advancing).
- An exhausted generator yields `end()`. Its frame is parked at `final_suspend` and is `done()`, and resuming a done coroutine is undefined
  behaviour, so a second `begin()` after the range ran out reports an empty range instead of crashing.
- `Generator<T>` is constrained by `ProducedValue`, not `StorableValue`: a generator produces values, while `StorableValue` admits `void`
  for `Task`/`SharedTask`. `Generator<void>` is therefore rejected at the template boundary instead of failing inside `std::optional<void>`.

Serves G4 (the position rule is stated and enforced) and G12 (the constraint names what the concept is).

### 2.10 A composition frees only a suspended child

`CompositionPolicy::Destroy` frees the children a composition is done with. A coroutine frame may only be destroyed while it
is **suspended** (`[coroutine.handle.destroy]`), and a child some thread is executing is not suspended even though its
owner holds nothing but a handle. Three consequences, and the module's answer to each:

- **The module's own frames are never running while a composition owns them.** `runOn` / `run` hand the callable to the
  pool and park on a `TaskCompletionSource`, so the frame the composition may free is the one waiting, and a worker
  completes that wait. Before this the callable ran inside the child's own frame: the default
  `withTimeout(runOn(pool, f), d)` freed that frame from the timer thread while `f` was still executing on the worker
  (measured: heap-use-after-free on every run, the write landing in `TaskPromiseReturn::return_value`).
- **A queued resume is a claim, not a handle.** `detail::ResumeClaim` (`detail/ResumeClaim.hpp`) is the one single-slot
  claim: its owner arms it before queueing and withdraws it in its destructor, and the worker takes it back before
  resuming, so a hop or a hand-off that loses its race resumes nothing. `ThreadPoolScheduler::ScheduleAwaiter` and
  `detail::WakePeerAwaiter::HandOff` (`AsyncQueue.hpp`) both hold one.
- **What is left is the caller's contract, stated where the choice is made.** A child that runs its own code between
  suspensions is not suspended while it works, and nothing in the language lets a composition tell the two apart from a
  handle. So `CompositionPolicy::Destroy` says which children it may free (`Cancellation.hpp`), and a coroutine that hopped
  with `scheduleOn` and then kept working is not one of them.

The cost, stated: `Destroy` frees an abandoned `runOn` task's frame but not the work - the callable runs to its end on
its own thread and its result is dropped. That is what "forget the child" means when a thread cannot be reclaimed; it is
C#'s and Go's answer to the same problem, and tokio's drop is available there only because nothing else polls the future.

Serves `G10` (a frame's lifetime is costed where the frame is created) and `G11` (an unobservable race becomes a stated
contract with a test). It pays `G10` in the other direction: a `runOn` call now allocates a `TaskCompletionSource` state
and a payload block, which the bare hop did not.

Tests: `WithTimeoutTest.TimeoutWhileTheCallableRunsOnTheWorkerIsNotAFree` and
`ThreadPoolSchedulerTest.AnAbandonedHopIsNeverResumed` - both red under ASan before the change.

### 2.11 Two awaitable shapes, one lifetime rule

- **A direct awaiter is for an operation that hands the caller a resource tied to an object it was called on.**
  `AsyncMutex::lock()` / `scopedLock()`, `AsyncSemaphore::acquire()`, `AsyncReaderWriterLock::readLock()` / `writeLock()` and
  `AsyncManualResetEvent` return custom awaiters: no coroutine frame, no allocation, borrowed from the primitive, and the primitive must outlive the await or
  the guard it produces. This is the shape cppcoro (`async_mutex::lock_async` / `scoped_lock_async` returning operation objects) and
  folly::coro (`Mutex::co_lock` / `co_scoped_lock` returning an operation over an awaiter) use for their lock primitives; Rust's
  `Mutex::lock().await` returns an owned guard from an `async fn`, which is the language's equivalent of the same operation.
- **A lazy `Task<T>` is for an operation that produces a value or must outlive the primitive and be stored or composed.**
  `AsyncLatch::wait()`, `AsyncConditionVariable::wait()`, `AsyncQueue::push()` / `pop()` and the combinators return `Task<T>`:
  they copy their shared state at call time and can be waited on after the primitive object is destroyed.
- **Lock guards share one implementation and one surface.** `AsyncLockGuard`, `AsyncReaderGuard` and `AsyncWriterGuard` are aliases of
  `detail::BasicLockGuard<Lock, Unlock>` and all expose `unlock()`, `owns_lock()`, `mutex()`, `operator bool` and move ownership,
  matching `std::unique_lock` / `std::shared_lock` and folly's `LockBase`. A guard is obtained through the member operation
  (`AsyncMutex::scopedLock()`, `readLock()`, `writeLock()`); raw manual locking remains on `AsyncMutex::lock()` /
  `unlock()` for the std-style low-level path.

Serves `G1` (one guard concept and one implementation), `G4` (each operation's lifetime and result are visible in its signature),
`G6` (the three guard families no longer diverge), and `G12` (member operation names state lock ownership). It is a breaking
public API change from `lockAsync()` / `AsyncLockGuardAwaiter` / minimal guards: the free function and the divergent guard surface were
not carried forward.

### 2.12 Composition options are one value

- `whenAll()`, `whenAny()` and `withTimeout()` take `CompositionOptions{token, policy}` when options are stated. The default overloads
  (`whenAll(tasks...)`, `whenAny(tasks...)`, `withTimeout(task, timeout)`) remain for the common no-option call; an
  explicit-options call is the default call with `CompositionOptions` prepended (`whenAll(options, tasks...)`,
  `whenAny(options, std::vector<...>)`, `withTimeout(options, task, timeout)`), as `std::async(std::launch, F, Args...)` puts
  its policy first.
- `policy` is `std::optional<CompositionPolicy>`: unset means the operation's own default (`StopAndWait` for `whenAll`, `Destroy` for
  `whenAny` and `withTimeout`). That is the one place where the two functions' defaults differ, and it avoids duplicating four overloads
  per shape and an option-order flip (`(tasks, token, policy)` vs `(policy, token, tasks...)`).
- The option type follows `std::async(std::launch, F, Args...)`'s options-first convention, while the container/variadic default forms
  keep the data in the natural position; switching shape never reorders an option pair.

Serves `G1` (one options type), `G4` (default policy and cancellation are explicit), and `G6` (both container and variadic forms
state the same option order). The breaking migration is recorded in §9.3.

### 2.13 One implementation per mechanism

The 2026-12-16 structural pass removed duplicated implementations of the module's own rules. Each is now stated once and reused:

- **One intrusive waiter queue.** `detail::WaiterQueue<Node>` / `detail::WaiterLink<Node>` (`detail/WaiterQueue.hpp`) is the doubly-linked FIFO queue shared by `AsyncManualResetEvent`, `AsyncConditionVariable`, `AsyncMutex`, `AsyncSemaphore` and both waiter lists of `AsyncReaderWriterLock`; the 2026-12-17 pass moved `SharedTask`, `TaskCompletionSource` and `AsyncQueue` onto it as well, so every waiter list in the module is intrusive (`2.14`). The link rule (detaching the old head from its successor so a later unlink cannot write through a freed frame) lives in one `unlink`, and a node is by contract queued when unlinked (an assert, not a silent "not in the queue" return). tokio's sync primitives share one intrusive list the same way. `QueuePushAwaiter::await_suspend` drops the unreachable `capacity == 0` arm because `await_ready()` already returned true for an unbounded queue.
- **One admission predicate per primitive.** `AsyncMutex::tryAcquireLocked`, `AsyncSemaphore::tryAcquireLocked` and `AsyncReaderWriterLock::tryAcquireReadLocked` / `tryAcquireWriteLocked` hold the condition used by both the non-suspending `try*` call and `await_suspend`, so a permitted waiter cannot diverge between the two paths.
- **One finalizer hand-off and one finish phase.** `detail::leaveFinalSuspend` holds the final_suspend protocol (clear the debug flag, seq_cst-decrement `finalizing`, last finalizer hands the driver back) for both child types; `detail::finishComposition` holds the StopAndWait wait, the finalizer drain and the outcome report (cancellation first, then the first child failure) for all four drivers (2.16). `dequeueReaderLocked` returns a `WakeBatch` instead of a bool plus an out-parameter: an empty batch is the no-wake answer `resume()` already ignores. The shared finish coroutine costs one frame per composition (G10): a `Destroy` composition pays one it did not pay before, `StopAndWait` pays the frame `waitForChildren` already cost.
- **One blocking drive.** `detail::driveBlocking(task, wait)` is the body of both `Task::result()` and `runToCompletion()`; only the wait callback differs (block on the `WaitEvent`, or pump between slices).
- **One completion surface per source.** `detail::TaskCompletionSourceBase<T>` holds the state, the exception setters and `task()`; `TaskCompletionSource<T>` and `TaskCompletionSource<void>` add only `setResult()` / `trySetResult()`. The throwing and `try*` spellings call one internal `complete*` helper each, so the completion answer and the null-exception rejection cannot diverge; the public split mirrors .NET `TaskCompletionSource<T>`, where `SetResult` throws `InvalidOperationException` only when `TrySetResult` returned false.
- **A token wrapper is not a coroutine.** `withEnvironmentToken()` writes the task's environment and returns the task itself; a lazy task is still un-started, so no forwarding frame is needed (the same rule `whenAll(std::vector<Task<void>>)` states).
- **No defence without a contract.** Checks for states the documented contract excludes are gone: `TaskEnvironment::setToken` asserts its task is non-empty instead of silently ignoring an empty one, `TimerService::postWake` documents a non-null action (the queue is never handed anything else), `WaitTask`'s finalizer asserts its event pointer, and the waiters' unlink paths assert membership instead of returning. Where a caller can violate a precondition the debug assert is the answer, not a silent branch that turns the violation into a different outcome.

Serves G1 (one definition of each internal rule), G4 (signatures and headers state the contract), G6 (the same pattern on every primitive) and G12 (the shared mechanisms name their role). Pays G10 once: a `Destroy` composition now pays the one `finishComposition` frame it did not pay before (`StopAndWait` paid a frame already). Not G8: every extraction here replaced two or more live copies.

### 2.14 Names name the concept, and shared machinery lives under `detail/`

The 2026-12-17 naming and layout pass aligns the module's vocabulary with the role each name has
outside this tree and moves shared machinery under `detail/`:

- **Public names follow the industry term where one exists.** `AsyncManualResetEvent` names the
  manual-reset broadcast event cppcoro spells `async_manual_reset_event` and .NET spells
  `ManualResetEvent`; `AsyncEvent` did not say whether the event was manual- or auto-reset.
  `AsyncLatch::count_down()` mirrors `std::latch::count_down()` exactly as `try_lock`,
  `try_acquire`, `notify_one` and `notify_all` mirror their std names (D6); `countDown` was the one
  std-mirroring member spelled camelCase. `CompositionOptions` names what `whenAll`, `whenAny` and
  `withTimeout` share - the design's own term "composition" - where `WhenOptions` named two of its
  three users. `Scheduler` names the role a type with `schedule()` plays (P2300's `scheduler`
  concept), where `Schedulable` described something that can be scheduled. `ScopeExit` /
  `makeScopeExit` name the guard after C++26's `std::scope_exit` (and folly's `ScopeGuard`); an
  adverb was not a type name.
- **One header per concept.** The header that held only `transform` and `andThen` split into
  `Transform.hpp` and `AndThen.hpp`, matching `Retry.hpp` / `When.hpp` / `WithTimeout.hpp`.
  The composition engine (baton, children, finalizer hand-off, drivers) moved from `When.hpp` into
  `detail/Composition.hpp`, leaving `When.hpp` as `CompositionOptions` plus the `whenAll`/`whenAny`
  overload set; the typed vector drivers moved with it (`detail::whenAllVectorDriver` /
  `detail::whenAnyVectorDriver`).
- **Shared mechanisms under `detail/`.** `detail/TimerService.hpp` holds `TimerNode` and
  `TimerService`, so `Scope.hpp`, `AsyncQueue.hpp` and `detail/Composition.hpp` no longer
  include the public `Sleep.hpp` for a service (the scope's deferred wake, `detail::deferScopeWake`,
  lives in `Scope.hpp` beside its state, 2.15); `Sleep.hpp` keeps `detail::SleepAwaiter` and
  `sleepFor`. `detail/TaskPromise.hpp` holds the promise mix-ins, `TaskFinalAwaiter` and the task
  environment, and `detail/BlockingDrive.hpp` holds `WaitEvent` / `WaitTask` / `driveBlocking`, so
  `Task.hpp` reads as the `Task` handle and its awaiter.
- **One waiter mechanism and one claim mechanism.** Every waiter list is the intrusive
  `detail::WaiterQueue` (`detail/WaiterQueue.hpp`): `SharedTask`, `TaskCompletionSource` and
  `AsyncQueue` registered `std::coroutine_handle<>` in `std::vector`s and erased them with
  `std::erase`; they now hold their awaiter nodes in the same intrusive queue as the lock
  primitives, so registration allocates nothing and the "one out of the queue per round under the
  lock, resume outside" loop reads the same everywhere. The queued-resume claim §2.10 describes is
  one class, `detail::ResumeClaim` (`detail/ResumeClaim.hpp`), shared by
  `ThreadPoolScheduler::ScheduleAwaiter` and `detail::WakePeerAwaiter::HandOff`.
- **The timer's words are "stop" and "abandon".** `TimerService::requestStop` /
  `TimerNode::stop_requested` name the token-stop path (the word `std::stop_token` and
  `Scope::requestStop` use), and `TimerService::abandon` names the destructor path that drops a wait
  without resuming it; the old `abort` / `cancel` pair read as two names for cancellation.

Serves G1 (one definition per mechanism), G4 (a name states what the thing is), G6 (one spelling
for one concept) and G12 (files and names show the layering). No recurring cost: the split and
renames are compile-time only, and intrusive registration removes one allocation from each
`SharedTask` / `TaskCompletionSource` / `AsyncQueue` wait. The renames are breaking for callers and
are listed in §9.3.

### 2.15 Options come first, and each follow-up name states one fact

The follow-up 2026-12-17 pass closes the naming rows the earlier passes left open:

- **`withTimeout` states its options first.** Its explicit-options overload is now
  `withTimeout(CompositionOptions{token, policy}, task, timeout)` - the default `withTimeout(task, timeout)` call with
  `CompositionOptions` prepended, the rule `whenAll` / `whenAny` already follow (§2.12) - instead of appending the options
  after the timeout. The no-option form is its own overload, so the options argument never carries a default.
- **The queue's hand-off awaiter is named for what it is.** `detail::WakePeerAndContinue` became
  `detail::WakePeerAwaiter` (every awaiter in the module ends in `*Awaiter`), and `hasWokenPeer()` became
  `hasWaitingPeer()`: the flag records a parked peer the operation owes a wake to, not a wake that already happened.
- **`andThen` needs no trait.** `AndThen.hpp` mirrors `Transform.hpp`: two overloads (non-void / void) whose return type is
  `Task<typename std::invoke_result_t<F, T>::value_type>`, so the continuation's result type is read straight from the task
  it returns and a non-task continuation fails substitution at the call site. `AndThenResult` is gone; the doc comments name
  the pair the two functions mirror - C++23 `std::optional::transform` / `and_then`, Rust `FutureExt::map` / `then` - in
  place of the C# names that did not describe them.
- **The timer holds no second copy of its own state.** `TimerNode::scheduled` duplicated `in_timers` (the one fact
  `requestStop` needs) and is removed; `detail::deferWake` left `detail/TimerService.hpp` for
  `detail::deferScopeWake` in `Scope.hpp`, beside the `ScopeState` whose `done` event it wakes - the same placement as
  `detail::deferCompositionWake` in `detail/Composition.hpp`. `TimerService` only queues a wake-up; what the wake-up sets
  belongs to the owner.

Serves G1 (one fact, one field; one awaiter vocabulary), G4 (names state what the member records), G6 (all four
explicit-options forms prepend the options) and G12 (shared machinery names its owner). No recurring cost; the only
breaking change is the options overload's parameter order (§9.3).

### 2.16 One truth per fact: stale notes, missing checks and an outcome in one place

The third 2026-12-17 pass closes the places where a header, a comment or an invariant disagreed with the code:

- **The timer wait is over when `await_resume` runs.** `SleepAwaiter::await_resume()` clears `scheduled_` before it
  returns or throws: the timer already claimed the node (or `schedule()` never armed it), so `~SleepAwaiter` no longer
  calls `TimerService::abandon()` on a settled node and a completed sleep stops taking the process-wide timer mutex on
  destruction. The flag's note states that meaning now.
- **The lifetime invariants are checked where the violation becomes observable.** `AsyncSemaphore` and
  `AsyncReaderWriterLock` assert their destruction precondition in debug builds exactly as `AsyncMutex` and
  `AsyncManualResetEvent` do (destroying a primitive with waiters queued is a lifetime violation), and
  `AsyncSemaphore`'s constructor asserts the non-negative initial count `std::counting_semaphore` requires (a negative
  count would park every acquirer until enough permits had paid off the debt).
- **A waiter's destructor takes its lock only when it has something to withdraw.** `AsyncManualResetEvent::Awaiter` and
  `ConditionVariableAwaiter` now check `queued_` before locking, like the lock, shared-task, completion-source and queue
  awaiters; the inline (already-set / already-notified) path drops a mutex acquisition per await.
- **`finishComposition` is the one place a composition reports its outcome.** It rethrows `first_exception` after the
  cancellation throw, so all four drivers stop carrying their own three-line copy of the rethrow and the precedence
  (cancellation, then the first child failure) is stated once. The vector `whenAll` driver also asserts its result slots
  are filled before moving out, matching the tuple driver.
- **Stale notes and doc contradictions corrected.** `AsyncReaderWriterLock`'s invariant list named removed link fields
  (`writers_head_`, `readers_head_`, ...) and `AsyncSemaphore::release`'s note named `head_ == nullptr`; both now name the
  current fields (`writer_waiters_`, `waiting_readers_`, `granted_`, `tryAcquireLocked`). `AsyncQueue::tryPop` no longer
  claims the element "has left the queue" on a throwing move (it may still be there, moved from - §6.7 was already
  right); `Scope::join`'s note no longer claims cancellation "never leaves the internal event armed" (a deferred wake can
  arm it; the next `join()` re-arms before parking); `SharedTask::isCompleted()`'s note names `value()` as the non-void
  accessor rather than claiming it for a void task.
- **`resumeOn()` carries `[[nodiscard]]` like `schedule()`**, because discarding the returned awaitable skips the hop.
  `Task::result()` and `runToCompletion()` deliberately do not: their result is a blocking wait's value, and the suite's
  `EXPECT_THROW(task.result(), ...)` cases (or a caller that only waits) discard it legitimately - the `[[nodiscard]]`
  rule asks for a fact the caller must handle, not for a pointless-value marker (§7 D15).

Serves G1 (one place decides the outcome), G4 (the signatures and notes state the real contract), G6 (every primitive
checks its lifetime the same way) and G11 (a violated invariant fails where it becomes observable). No recurring cost:
the two new checks are debug-only asserts and the destructor guard removes a lock from the inline path.

### 2.17 One name, one contract: the remaining duplicate spellings

The 2026-12-17 follow-up closes the names that still said two different things or named the same fact twice, and removes
the template noise around the composition state:

- **A cached read is not `result()`.** `SharedTask::result()` becomes `value()` and `isReady()` becomes `isCompleted()`:
  `Task::result()` blocks, starts and consumes, while the shared read throws before completion and never blocks, so sharing
  the name hid the opposite contract. `std::optional::value()` supplies the "access that throws when absent" convention,
  and .NET's `Task.IsCompleted` the completion query `TaskCompletionSource::isCompleted()` already used (`G1`, `G4`).
- **The environment injection names its subject.** `withStopToken()` becomes `withEnvironmentToken()`, so it no longer
  reads as a synonym of `withCancellation()` (the same injection plus the already-cancelled pre-check). The module also
  spells the token `CancellationToken` throughout - the core alias of `std::stop_token` that `Cancellation.hpp` already
  includes - instead of switching between the alias and the standard name inside one module (`G4`, `G6`).
- **`Scope::join` stops borrowing `CancelPolicy`.** `CancelPolicy::Destroy` means "free the children a composition owns",
  while a scope's children are self-owned (they run to completion on their own) and only the wait can be abandoned;
  `JoinPolicy::Abandon` / `JoinPolicy::StopAndWait` (`Scope.hpp`) states that contract on its own type, and
  `CancelPolicy` loses its `Scope::join` exception paragraph (`G1`, `G4`, `G12`).
- **One vocabulary for the composition engine.** `detail::whenDriver` / `whenAllDriver` become `whenVoidDriver` /
  `whenAllTupleDriver` (matching `whenAllVectorDriver` / `whenAnyVectorDriver`), and `composeChild` / `composeChildResult`
  become `composeVoidChild` / `composeResultChild` (matching `composeAnyChild`); the typed `WhenAnyState` flag is
  `any_finished` like `WhenState`'s. `ParkAwaiter`, `deferCompositionWake`, `CompositionCancelCallback`, `finishComposition` and
  `leaveFinalSuspend` name `CompositionState` directly instead of templating on every derived state, and
  `composeResultChild` drops its unreachable void branch (`G1`, `G6`, `G12`).
- **Smaller seams.** `detail::makeWaitTask` takes its `Task<T>` by value: a coroutine copies only by-value parameters into
  its frame, so an rvalue-reference parameter would leave the frame pointing at the caller's `Task` (`G10`). `withTimeout`
  races through the variadic `whenAny` overload rather than building a vector, and every default `whenAll` / `whenAny`
  overload delegates to its `CompositionOptions{}` overload, so the defaults live in one place. `AsyncQueue` reports a
  closed queue through one `throwQueueClosed()` message for push and pop; `TimerNode::queued` becomes `early_queued`;
  `AsyncQueueState::takeWaiterLocked` shares one `takeFromLocked` helper. Stale comments (the "compiler miscompiles coroutine
  lambdas" claim in the tests and `WithTimeout.hpp`, and a remaining `When.hpp` reference in `Concepts.hpp`) are corrected
  to the closure-lifetime rule and the current header (`G1`, `G6`, `G11`).

Serves `G1` (one contract per name), `G4` (the name states the failure mode), `G6` (one spelling per concept) and `G12`
(the composition helpers name the shared state they touch). Cost: none; the changes are compile-time names and a by-value
parameter on the blocking drive.

### 2.18 The completed batch keeps its failure, and a pop owns its slot until the item is built

The 2026-12-23 audit closes five state-ownership holes around the lifecycle rules the module already states:

- **A `Scope` batch's failure is not erased by the next `spawn()` before `join()` reads it.** `Scope` resets a batch when
  `pending` reaches zero, but a child that finishes before the next `spawn()` left `first_exception` set and the next
  spawn cleared it - so `spawn(fail); spawn(ok); join()` silently succeeded. `ScopeState::outcome_reported` records that a
  `join()` has observed the completed batch; only that observed outcome is cleared when the next batch starts (`G1`, `G4`).
- **`SharedTask` caches a move-constructed value.** Writing the result with optional move assignment added a hidden
  move-assignment requirement the class never documented (a move-constructible-only value failed to compile). The slot is
  emplaced instead, matching `Task` and `TaskCompletionSource` (`G4`).
- **A `QueuePopAwaiter` builds the returned slot before it pops.** The old local optional was returned by value after
  `pop_front()`, so a compiler that moved the returned optional could throw after the slot was freed - the pop coroutine
  then failed before reaching `WakePeerAwaiter` and a parked bounded producer stayed stranded. The returned optional is now
  constructed in place first and `pop_front()` runs in a guard only when that construction succeeded; the successful return
  carries no move after the pop (`G10`, `G11`).
- **The blocking drive's completion event outlives the waiter thread.** `driveBlocking` made a stack `WaitEvent` and the
  finalizer called `set()` through a raw pointer; the waiting thread can wake inside `release()` and destroy that stack
  event while `release()` is still running. The event is now shared-owned by `driveBlocking` and `WaitTask`, and the
  finalizer keeps its own share through `set()` (§2.4, `G10`).
- **A posted wake's owner is released outside the timer lock.** `TimerService` used to destroy the `PostedWake` owner when
  its block ended after re-locking, so owner destructors (queue state, user values, task frames) ran under the timer mutex
  and could deadlock on a timer operation. The owner is reset immediately after the action, before re-locking (§2.2, `G10`).

Serves `G1` (one owner for the pending outcome and for the completion event), `G4` (documented type requirements match the
code) and `G11` (a failure cannot silently disappear or strand a waiter). No public API changed.

### 2.19 A one-shot result is consumed explicitly, and public boundaries name their value

The 2026-12-23 follow-up pass covers structure, naming and the body around the review-3 fixes without changing the
public API/ABI:

- **A move-only `TaskCompletionSource` result has one explicit consumer.** The second task used to read the moved-from
  optional (a probe printed `second: -1` for `std::unique_ptr<int>`). `TaskCompletionSourceAwaiter::await_resume()` now
  locks the state for a move-only `T`, moves the value out, clears the slot, and throws `std::logic_error` to a later
  consumer; a throwing move also clears the slot so it cannot be consumed twice. Copy-constructible values keep the
  lock-free per-consumer copy (`G4`, `G11`).
- **Value boundaries are constrained where callers name them.** `TaskCompletionSource<T>` takes `StorableValue` (its
  `void` specialization satisfies it), `AsyncQueue<T>` takes `ProducedValue` (non-void storable, so `AsyncQueue<void>`
  is rejected at the boundary), and `withCancellation<T>` matches `withEnvironmentToken<T>` with `StorableValue`.
  Unrepresentable types become constraint failures instead of errors inside `std::optional`/`std::deque` (`G4`, `G12`).
- **The composition machinery names `CompositionState`, not `When`.** `detail::WhenBaton` and
  `detail::WhenCancelCallback` become `detail::CompositionBaton` and `detail::CompositionCancelCallback`; the
  `whenAll`/`whenAny`-specific state and child types keep their `When` names (`G1`, `G6`, `G12`).
- **The blocking drive's finalizer does not shadow its field.** `WaitTask::FinalAwaiter::await_suspend()` keeps its
  local share as `wait_event` instead of `event`, which shadowed `promise_type::event` under Clang `-Wshadow`.
- **Fewer element moves on the completion and enqueue paths.** `completeWithValue()` and the `QueuePushAwaiter`
  constructor take their value by rvalue reference, and `runSharedTask()` caches the awaited value directly instead of
  through a wrapper optional; each path removes one move (and one throwing-move point) without widening any type
  requirement. The throwing-move sweeps still report every failure as the task's error (`G10`).
- **The completion-surface note matches the code.** §2.13 now states that `set*` and `trySet*` call shared `complete*`
  helpers; delegating `setResult` through `trySetResult(T)` would add a move to every completion, so the helpers are the
  common seam (`G1`).

Serves `G1`, `G4`, `G6`, `G10`, `G11` and `G12`; no public API/ABI change (unsupported result and element types are
now rejected at the template boundary instead of inside a container).

### 2.20 A move-only value boundary, constructor exception specs and the restored misuse guards

The 2026-12-24 boundary and contract pass closes the remaining gaps around the review-4 batch:

- **A value carried by `Task`, `SharedTask`, `Generator`, `AsyncQueue` or `TaskCompletionSource` must be
  move-constructible.** `StorableValue` previously checked only destructibility and shape, so an immovable type passed
  every template boundary and failed deep inside `std::optional::emplace` or the coroutine promise. It now requires
  `std::move_constructible<T>` for the non-void form (`G4`, `G12`).
- **`AsyncConditionVariable` construction is not `noexcept`.** Its shared waiter state is allocated with
  `std::make_shared` in the constructor; the explicit `noexcept` turned an allocation failure into `std::terminate`
  (the same defect class review 3 fixed for `AsyncQueue`). The constructor is defined explicitly and documents the
  allocation (`G4`, `G10`).
- **`resumeOn()` keeps its `[[nodiscard]]`.** The mechanical marker sweep removed it although design 2.16 and D15
  require it: discarding the returned awaitable silently skips the hop. It is restored (`G4`).
- **Contract notes that were missing or stale.** `withTimeout`'s four overloads now state that the task must be
  non-empty (the composition's `TaskEnvironment::setToken` asserts it); `runToCompletion` states that `pump()` must
  not throw; `TaskCompletionSource::setException(exception_ptr)` documents the null rejection; `SharedTask::isCompleted()`
  qualifies `value()` as the non-void accessor and `SharedTask::value()` documents its `std::logic_error` and stored
  exception; `detail::WaiterQueue::forEach` has a conditional `noexcept` matching its callback (`G4`, `G11`).
- **`TimerService`'s allocation exposure is recorded in the backlog.** §6.2 said the queue allocation failure is owed
  to the backlog while the backlog had no item; A5 now carries it.

Serves `G1` (boundaries and contracts say what the code does), `G4` (failure modes and requirements appear at the
signature), `G10` (a constructor that allocates does not claim `noexcept`) and `G12` (the constraints name what the
value must support). No public API shape, layout or ABI changed. `StorableValue` narrows the accepted type set to
types every producing surface already required (an immovable value failed inside them before), and
`AsyncConditionVariable()` loses its `noexcept` specification (a wider caller contract).

### 2.21 One handle word, one state word, and a contract in the helper name

The 2026-12-24 structure and naming follow-up aligns detail storage and helper names with the module's existing
vocabulary without changing behavior or the public surface:

- **Every intrusive waiter spells its coroutine handle `handle_`.** `AsyncSemaphore::AcquireAwaiter`,
  `AsyncMutex::LockAwaiter`, `AsyncReaderWriterLock::ReaderAwaiter`/`WriterAwaiter` and `detail::ResumeClaim` used
  `waiter_`, while `SharedTaskAwaiter`, `TaskCompletionSourceAwaiter`, the queue awaiters, `AsyncManualResetEvent::Awaiter`
  and `ConditionVariableAwaiter` used `handle_`; all now use `handle_`. Role-specific names stay where the role is the
  identity (`ParkAwaiter::driver_`), and `Task::Awaiter` keeps `handle_` as the owning frame handle (`G1`, `G6`).
- **`TaskCompletionSourceBase` owns its `state_`.** The protected member was named `impl_`, which suggested a PImpl
  hidden from callers; it is the shared completion state, and every other state-owning primitive member is `state_`.
  The base member and the derived `setResult()`/`trySetResult()` call sites now agree (`G1`, `G12`).
- **`ThreadPoolScheduler` holds its pool by reference.** Its only constructor takes `vn::ThreadPool&` and there is no
  default constructor, so `vn::ThreadPool* pool_{ nullptr }` was a second state that could never be null; the member is
  now `vn::ThreadPool& pool_`, matching `ScheduleAwaiter` (`G4`, `G12`).
- **A helper that requires the lock says `Locked`.** `AsyncReaderWriterLock::dequeueReader()` and
  `AsyncQueueState::takeFrom()` both document that the caller holds the mutex; they are now `dequeueReaderLocked()` and
  `takeFromLocked()`, matching `tryAcquire*Locked`, `takeWaitersLocked`, `takeWaiterLocked` and `enqueueLocked`
  (`G4`, `G6`).
- **`WaitTask` owns its frame through `start()` and `promise()`.** The detail wrapper exposed its public `handle` field
  to `driveBlocking`, unlike every other owning task wrapper; `handle_` is now private and the drive uses `start(event)`
  to store the event and resume the frame and `promise()` to read the outcome (`G4`, `G12`).
- **Smaller cleanups.** `WakePeerAwaiter::HandOff`'s constructor parameters (`queue_state`, `peer_kind`) no longer carry
  field-style trailing underscores; `Task` and `Generator` no longer repeat `public:` without an intervening access
  change; `withTimeout`'s no-option overload states its default `Destroy` policy instead of the stale "cooperative
  cancellation" wording (`G6`).

Serves `G1`, `G4`, `G6` and `G12`; no public signature, memory layout or behavior changed.

### 2.22 Public names align with their concepts and mainstream vocabulary

The 2026-12-24 naming alignment pass keeps `Task::result()` (the .NET-style blocking read is
documented and D4 already chose it) and closes the remaining public-name mismatches:

- **`CancelPolicy` becomes `CompositionPolicy`.** The enum decides what a composition does with the
  children it is no longer waiting for (`Destroy` / `StopAndWait`); a `whenAny` winner or a timeout
  uses it without any cancellation token. `CompositionPolicy` states that subject and pairs with
  `CompositionOptions::policy`; `Scope::join` keeps its separate `JoinPolicy` because a scope's
  children are self-owned (`G1`, `G4`, `G12`).
- **`AnyTask` is removed.** The alias was only `Task<void>` and its name suggested type erasure or an
  arbitrary result. Container overloads spell `std::vector<Task<void>>`; the detail helper
  `toAnyTasks` becomes `toVoidTasks`. `discard(Task<T>) -> Task<void>` remains the conversion from a
  result-bearing task (`G6`, `G12`).
- **`AsyncLatch::isReady()` becomes `try_wait()`.** The latch already mirrors `std::latch`'s
  `count_down()` and `wait()`; `try_wait()` completes that vocabulary with the same "count reached
  zero" answer (`G4`, `G6`).
- **`AsyncReaderWriterLock`'s internal try helpers use the read/write vocabulary.** The private
  predicates are `tryAcquireRead()` / `tryAcquireWrite()` and their locked forms
  `tryAcquireReadLocked()` / `tryAcquireWriteLocked()`, matching the public `readLock()` /
  `writeLock()` / `unlockRead()` / `unlockWrite()` family (`G6`, `G12`).
- **Scheduling and cancellation terms are mapped, not renamed.** `resumeOn()` is the
  single-coroutine hop (`co_await s.schedule()`, P2300's `schedule`/`transfer` act), unlike cppcoro's
  `resume_on(scheduler, awaitable)`; `scheduleOn(scheduler, task)` is the start-on shape (P2300's
  `on`). Token-level operations keep the standard `stop` vocabulary (`currentStopToken()`,
  `withEnvironmentToken()`, `requestStop()`, `StopAndWait`) while async touch points keep
  `CancellationToken` / `TaskCancelledException` (`withCancellation()`, `throwIfCancelled()`); the
  layer word is intentional, not a third concept (`G4`).

Serves `G4` (a name says what the entity is), `G6` (one spelling per concept) and `G12` (names show
ownership and vocabulary). The changes are source-level renames and alias removal; no behavior,
layout or ABI changed. `Task::result()` is unchanged; the sticky condition-variable notification,
`AsyncQueue`'s `capacity == 0` unbounded convention, `Scope`'s cancellation defaults and
`TaskCompletionSource`'s exception-based cancellation (no `setCanceled()`, D7) remain documented
deviations (`2.5`, `2.17`). `ScopeExit::dismiss()` keeps folly's verb (`2.14`).

## 3. Features

### 3.1 Feature index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | task types | `Task` / `SharedTask` / `DetachedTask` / `Scope` | landed |
| F2 | combinators | `whenAll` / `whenAny` / `withTimeout` / `retry` / `transform` / `andThen` / `makeScopeExit` | landed |
| F3 | synchronisation primitives | event/latch/mutex/cv/semaphore/rwlock/queue/TCS/sleep/yield | landed |
| F4 | scheduling and generator | `InlineScheduler` / `resumeOn` / `scheduleOn` / `ThreadPoolScheduler` / `Generator` | landed |
| F5 | composition policy | `CompositionPolicy::StopAndWait` / `Destroy` | landed |
| F6 | blocking drive | `Task::result()` / `runToCompletion(task, pump)` | landed |

### 3.1.1 F1 task types

- **Behaviour**: `Task<T>` is lazy and single-consumer; `SharedTask<T>` is copyable with a cached result; `DetachedTask` is eager and self-destroying;
  `Scope` owns dynamic child tasks.
- **Constraints** (C1): a `Task` must be driven by `co_await` or `result()`; a `SharedTask` result is cached once only.
- **Requirements** (R1): `Task<T&>` is not supported; return a pointer / `std::reference_wrapper` when a reference is wanted.
- **Acceptance** (T1): the Task/SharedTask/Scope cases in `test_async`.
- **Caveats** (N1): a `Scope` destructor does not wait; without `detach()` it only asks the children to stop, and a `co_await join()` is still needed to confirm they finished.

### 3.1.2 F2 combinators

- **Behaviour**: `whenAll` waits for all, `whenAny` for the first, `withTimeout` cancels on timeout, and `retry`/`transform`/`andThen`/`makeScopeExit`
  compose results. `whenAll` / `whenAny` / `withTimeout` take explicit `CompositionOptions{token, policy}`; `policy` unset uses the function's
  default.
- **Constraints** (C2): `whenAll` defaults to `CompositionPolicy::StopAndWait`; `whenAny` / `withTimeout` default to `CompositionPolicy::Destroy`. `Scope::join` has its own `JoinPolicy`: `Abandon` (the default) ends the wait and leaves the self-owned children running, `StopAndWait` asks them to stop and waits for them (`Scope.hpp`).
- **Requirements** (R2): a child that does not read the environment token holds `StopAndWait` up; pick `Destroy` explicitly when "never hang" matters. A cancellation is never retried: `retry` checks its token before each attempt, forwards it to the delay and rethrows `TaskCancelledException` at once.
- **Acceptance** (T2): `TaskTest.WhenAllStopAndWaitIsHeldByAChildThatIgnoresTheToken` and others.
- **Caveats** (N2): `Destroy` does not "request, then destroy"; a request only fires its own `stop_callback` when the frame is destroyed a few microseconds later. Which children it may free is 2.10's rule.

### 3.1.3 F3 synchronisation primitives

- **Behaviour**: event/latch/mutex/cv/semaphore/rwlock/queue/TCS/sleep/yield. `AsyncQueue::tryPop()` answers with the item or `nullopt`.
  `AsyncSemaphore` serves waiters FIFO (a queued waiter precedes a new `try_acquire()` or `acquire()`). `AsyncMutex::scopedLock()`
  and `AsyncReaderWriterLock::readLock()` / `writeLock()` return direct awaiters yielding the shared `BasicLockGuard` implementation
  (all guards expose `unlock()` / `owns_lock()` / `mutex()` / `operator bool`); `AsyncMutex::lock()` remains the manual `unlock()` pair.
  A cancelled or early-woken `sleepFor` removes its deadline entry at once (`TimerService::abandon` and the early-wake path), so a
  destroyed timer does not retain a map entry until its original deadline.
- **Constraints** (C3): one completion waking several waiters must follow §2.2; a destructor unregisters itself and is `noexcept`;
  `tryPop` reports a taken item as a value and a stranded one as an exception, never as `nullopt` (§2.8); the completing call holds
  its shared state for the whole resume loop, which is what lets the last waiter close the latch or condition variable it was
  waiting on, and `AsyncManualResetEvent` states the stricter contract instead because its list IS the object. Destroying the last granted
  reader of `AsyncReaderWriterLock` hands the lock to the next waiter (§6.5).
- **Requirements** (R3): no resume under a lock; no resume on the canceller's stack; a cross-thread wake goes through `TimerService::postWake()` and the owner's deferred wake (`detail::deferScopeWake()` for a scope, `detail::deferCompositionWake()` for a composition);
  `AsyncQueue`'s `push`/`pop` suspend themselves before handing off (`WakePeerAwaiter`), while `tryPush`/`tryPop`/`close`
  only post a wake, so a wake may be spurious and a waiter must re-check its condition.
- **Acceptance** (T3): each primitive's cases in `test_async`, plus ASan/TSan.
- **Caveats** (N3): `AsyncConditionVariable`'s sticky flag is a deliberate deviation; do not “fix” it back into a lost wake.

### 3.1.4 F4 scheduling and the generator

- **Behaviour**: `InlineScheduler` / `resumeOn` / `scheduleOn` / `ThreadPoolScheduler`; `Generator<T>` is a synchronous single-pass generator.
- **Constraints** (C4): `Generator` is not awaitable and its `T` satisfies `ProducedValue`; `ThreadPoolScheduler`'s `run` corresponds to
  C#'s `Task.Run`; a pool that refuses a hop is reported as `std::logic_error` (§2.7).
- **Requirements** (R4): a scheduler offers only `schedule()`/`resumeOn` and does not decide the thread policy for the caller - including
  when the pool refuses: the fallback is never “run it here”.
- **Acceptance** (T4): the Scheduler/Generator cases in `test_async`.
- **Caveats** (N4): the window between `sleepFor`'s timer-thread resume and the final check is the caller's contract.

### 3.1.5 F5 cancellation policy

- **Behaviour**: an external cancel triggers `CompositionPolicy`; `StopAndWait` calls `request_stop()` first and then waits for the last child to finish;
  `Destroy` destroys directly. `Scope::join` uses `JoinPolicy` instead: `Abandon` ends the wait and leaves the self-owned children
  running, `StopAndWait` asks them to stop and waits for them.
- **Constraints** (C5): cancellation is a **request** that the operation reports; `Destroy` does not “request, then destroy”.
- **Requirements** (R5): an injected token is visible only at the layer that was combined; a wrapper that does not forward it cuts the channel.
- **Acceptance** (T5): `TaskTest.WhenAllCancellation`, `ScopeTest.JoinCancellation…`.
- **Caveats** (N5): no direct resume inside `std::stop_callback`; everything goes through `TimerService::postWake()` and the owner's deferred wake (`detail::deferScopeWake()` / `detail::deferCompositionWake()`).

### 3.1.6 F6 blocking drive

- **Behaviour**: `Task::result()` drives synchronously; `runToCompletion(task, pump)` calls the pump per slice.
- **Constraints** (C6): `result()` blocks only and does not dispatch; `runToCompletion` takes the pump from the caller.
- **Requirements** (R6): blocking on an application thread must use `runToCompletion` + `deliverPostedCalls()`, never `result()`.
- **Acceptance** (T6): the `result()`/`runToCompletion` cases in `test_async`; appfw's synchronous plugin gate.
- **Caveats** (N6): `Task::result()` may be read once; a second read throws `std::logic_error`.

## 4. Public Interface

### 4.1 Headers and modules

| Interface / header | Contract | Notes |
| --- | --- | --- |
| `Task.hpp` / `SharedTask.hpp` / `DetachedTask.hpp` / `Scope.hpp` / `RunToCompletion.hpp` | task types, `JoinPolicy` and blocking drive (`detail/TaskPromise.hpp` holds the promise mix-ins, `detail/BlockingDrive.hpp` the shared blocking drive) | see F1 / F6 |
| `When.hpp` / `WithTimeout.hpp` / `Retry.hpp` / `Transform.hpp` / `AndThen.hpp` / `ScopeExit.hpp` | combinators (`CompositionOptions` for composition options; `detail/Composition.hpp` holds the composition engine) | see F2 |
| `AsyncManualResetEvent.hpp` / `AsyncLatch.hpp` / `AsyncMutex.hpp` / `AsyncConditionVariable.hpp` / `AsyncSemaphore.hpp` / `AsyncReaderWriterLock.hpp` / `AsyncQueue.hpp` / `TaskCompletionSource.hpp` | synchronisation primitives (`detail/LockGuard.hpp` holds the shared guard implementation, `detail/WaiterQueue.hpp` the shared intrusive waiter queue) | see F3 |
| `Scheduler.hpp` / `ThreadPoolScheduler.hpp` / `Generator.hpp` / `Concepts.hpp` | scheduling / generator / concepts (`detail/ResumeClaim.hpp` holds the shared queued-resume claim) | see F4 |
| `Sleep.hpp` / `Yield.hpp` | sleep and cooperative yield (`detail/TimerService.hpp` holds the process-wide timer service) | see F3 |
| `Cancellation.hpp` / `StopToken.hpp` / `CompositionPolicy` | composition child policy and task environment token (`StopToken.hpp` holds `currentStopToken()` and `withEnvironmentToken()`) | see F5 |
| `async_global.hpp` | namespace macros and the lifetime contract | see §2.1 |

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints (C#)

| # | Constraint |
| --- | --- |
| C1 | a `Task` must be driven; a `SharedTask` result is cached once; `Task<T&>` is not supported. |
| C2 | `whenAll` defaults to `CompositionPolicy::StopAndWait`; `whenAny`/`withTimeout` default to `CompositionPolicy::Destroy`; `Scope::join` uses `JoinPolicy`, whose default is `Abandon`. |
| C3 | one completion waking several waiters: one out of the queue per round under the lock, resume outside. |
| C4 | no resume under a lock; no resume on the canceller's stack; a cross-thread wake goes through `TimerService::postWake()` to the owner's deferred wake. |
| C5 | cancellation is a request; `Destroy` does not “request, then destroy”. |
| C6 | `result()` blocks without dispatching; `runToCompletion` takes the pump from the caller. |
| C7 | a capability that cannot do what it was asked reports it: a refused hop throws (§2.7), a stranded element is an exception and never `nullopt` (§2.8). |
| C8 | a composition frees only a child that is suspended: `runOn` / `run` keep their frame parked while the work runs, and a queued hop is a claim its awaiter withdraws (§2.10). |

### 5.2 Requirements (R#)

| # | Requirement |
| --- | --- |
| R1 | every awaiter carries its own unregister logic and its destructor is noexcept; a destroyed waiter is never resumed. |
| R2 | return handle wherever symmetric transfer is possible, never an inline resume. |
| R3 | an application's blocking gate uses `runToCompletion` + `deliverPostedCalls()`. |
| R4 | an injected cancellation token is visible only at the layer that was combined. |
| R5 | a `Scope` destructor does not wait; without `detach()` it asks the children to stop, and an explicit `join()` is what waits. |
| R6 | no implicit dispatch on `Task`, no global pump. |
| R7 | an RAII guard's constructor and move constructor are `noexcept` exactly when the callback's move is (`ScopeExit`); the move constructor dismisses the source before moving the callback, as folly's `ScopeGuard` does, so a throwing move leaves the source inactive. |
| R8 | a reference returned by `SharedTask::value()` / `co_await` stays valid while some handle to the same computation is alive; it does not outlive the last `SharedTask` copy. |

### 5.3 Invariants (N#)

| # | Invariant |
| --- | --- |
| N1 | a coroutine frame is never destroyed by another thread between swapping the waiter list out on the completing thread and resuming it one by one. |
| N2 | `AsyncManualResetEvent` decides its boundary with a generation number, not a tail pointer. |
| N3 | `AsyncConditionVariable`'s sticky flag keeps a notify that arrived with no waiter. |
| N4 | `TimerService` deliberately never destructs (a process-wide singleton plus a worker thread). |
| N5 | `SharedTask` takes its waiters out one at a time and never holds a handle across a resume. |
| N6 | `notify_all` releases the generation queued when the call started; a waiter that registers during the loop waits for the next notify. |
| N7 | a parked composition driver withdraws its handle in `~ParkAwaiter`; a later `wake()` reports `noop_coroutine()`. |
| N8 | `ThreadPoolScheduler::ScheduleAwaiter` resumes only a handle it still owns; an abandoned hop resumes nothing. |

## 6. Caveats and Traps

### 6.1 A synchronous resume inside `std::stop_callback`

- How it fails: the coroutine frame holding the callback is destroyed while the callback runs, and `~stop_callback` hits the standard's undefined case (measured: abort).
- How to detect it: a direct `done.set()` in `whenVoidDriver`/`whenAllTupleDriver`/`whenAny`/`Scope::join` turns the case red.
- How to prevent it: everything goes through `TimerService::postWake()` + the owner's deferred wake (`detail::deferScopeWake()` / `detail::deferCompositionWake()`), and the timer thread does the resume.

### 6.2 `TimerService`'s OOM exposure

- How it fails: `postWake`'s `deque::push_back` fails inside a `noexcept` callback.
- How to detect it: inject an allocation failure; it is the same spot as `requestStop()`'s `early_.push_back`.
- How to prevent it: switch to an intrusive queue when it must be zero-allocation; tracked as `../backlog/async.md` A5.

### 6.3 A `Scope` destructor does not wait

- How it fails: a child that ignores the stop token keeps running after the `Scope` is destroyed; the destructor does not wait for it.
- How to detect it: check `pendingChildren()`, or `co_await join()` explicitly on every path that needs the completion guarantee.
- How to prevent it: `join()` explicitly before leaving the scope; `detach()` says the destructor does not request a stop.

### 6.4 The frame-access rule inside `final_suspend::await_suspend`

- How it fails: `[expr.await]` suspends a coroutine before `await_suspend` is entered, and another thread may resume or destroy its
  frame before `await_suspend` returns. `await_suspend` may therefore not touch the coroutine frame or the awaiter after it
  publishes the handle (cppreference, "co_await": treat `*this` as destroyed after publication). The old composition wake-up
  wrote `h.promise().in_await_suspend` after `baton.wake()` and resumed the driver inline; the driver completed, destroyed the
  children, and the preempted sibling then wrote into its freed promise. That is a data race/UAF, and the ordering alone is not
  something current compilers or ASan report.
- How to detect it: `~WhenChild` / `~WhenAnyChild` assert through an atomic flag that the child's final `await_suspend` is not
  still touching its frame; the driver waits until the state's `finalizing` count reaches zero before destroying children. The
  finalizer writes `in_await_suspend = false`, then does its last frame access as the release `finalizing.fetch_sub`; the driver's
  load of zero synchronizes with that publication. The driver's drain wait and the last finalizer form a two-variable
  handshake (`waiting_for_finalizers` / `finalizing`) on which both sides use `seq_cst`; narrowing either side to
  release/acquire is the store-buffering pattern and can lose the wake-up on a weakly ordered machine.
  `tests/test_async`'s `WhenLifetimeTest` cases drive the two ways a child can wake a **parked** driver; putting
  `parked.resume()` back into `CompositionBaton::wake` turns them red.
- How to prevent it: §2.6 - hand the handle back, let the compiler suspend the child, and keep every frame access before the last
  publish.

### 6.5 A granted reader destroyed before resuming must hand the lock on

- How it fails: `AsyncReaderWriterLock::takeWaitersLocked` grants every queued reader at once (`readers_ += waiting_readers_`) and lets
  `resume()` wake them one at a time. A writer that arrives after the grant queues, because `tryAcquireWrite` sees `readers_ > 0`.
  A resumed reader whose completion is a `whenAny` winner destroys its still-suspended granted sibling through `~ReaderAwaiter`;
  if that drops `readers_` to zero, the mutex is free with the writer still queued. `unlockRead()` is not called on that path.
- How to detect it: `AsyncRwLockTest.AGrantedReaderDestroyedBeforeResumeHandsTheLockOn` holds a writer, queues two readers inside a
  `whenAny`, trips a writer waiter from the winner while the winner still holds its read lock, then completes: the loser is
  destroyed as a granted reader and the queued writer must run before the scenario returns.
- How to prevent it: `AsyncReaderWriterLock::dequeueReaderLocked` returns the `WakeBatch` from `takeWaitersLocked()` when the granted
  reader it subtracts was the last holder (`readers_ == 0 && !writer_`), and `~ReaderAwaiter` calls `resume(batch)` outside the lock.
  This is the same hand-off `unlockRead()` performs; deleting it turns the test above red.

### 6.6 A composition driver destroyed while parked

- How it fails: the driver's frame is destroyed (a `Destroy` parent, a `Scope` teardown) while its handle sits in `CompositionBaton::parked_`.
  A cancellation wake already posted to the timer thread keeps the *state* alive, so it runs, claims the stale handle and resumes a freed
  frame. Neither ASan nor the debug asserts see it, because the state that holds the handle is not part of the frame.
- How to detect it: `WhenLifetimeTest.ADestroyedParkWithdrawsItsHandle` parks a live probe frame, destroys the awaiter, and requires
  `wake()` to report `noop_coroutine()`. Removing `CompositionBaton::unpark` from `~ParkAwaiter` turns it red.
- How to prevent it: `~ParkAwaiter` withdraws the handle (§2.1, §2.6); the park slot is a registration, not a write into shared state.

### 6.7 The element a throwing move strands

- How it fails: `AsyncQueue::tryPop()` move-constructs the front element out of the deque. A throwing move leaves the element either still in the
  queue but partially moved from (the throw happens before `pop_front`) or destroyed with the returned `optional` (it happens on the way out).
  `pop()` constructs its returned slot before removing the element, so a throw there leaves the element (and its slot) in the queue; a
  successful pop still reaches its producer hand-off before any later move can throw.
- How to detect it: a type that throws on the Nth move (`ThrowingMove` in `tests/test_async`), with the counter swept across the moves;
  `AsyncQueueTest.APopWhoseMoveThrowsStillHandsItsFreedSlotToAProducer` also parks a producer and checks that a freed slot is not lost.
- How to prevent it: nothing makes a throwing move safe. The rule is only that the failure is *reported* - as the task's error from
  `pop()`, as a propagated exception from `tryPop()` - and never disguised as “the queue was empty” (§2.8), and that a slot which was
  removed is handed to its waiter.

### 6.8 A child that runs its own code is not suspended

- How it fails: a `Destroy` composition frees a frame another thread is executing. `[coroutine.handle.destroy]` requires a
  suspended coroutine, and nothing writes to the frame after the resume returns, so neither ASan nor the `in_await_suspend`
  assertion sees it unless the running code happens to touch the frame - which `runOn`'s callable did on every run.
- How to detect it: ASan over `withTimeout(runOn(pool, f), d)` with an `f` longer than the timeout (before `2.10`, a
  heap-use-after-free in `TaskPromiseReturn::return_value`). After it, the two cases 2.10 names are the gate.
- How to prevent it: keep user code out of a frame a composition owns (`runOn` / `run`), and state the precondition where the
  policy is chosen (`Cancellation.hpp`). Two residual shapes no design removes here: a caller's own coroutine that hops with
  `scheduleOn` and then keeps working, and the window between a pool-scheduled `await_suspend` publishing its handle and
  returning - shared by every awaiter in the tree that resumes through `ThreadPool` (`G10`: the price of not owning a thread).

## 7. Rejected Options

| # | Option | Why not | ADR |
| --- | --- | --- | --- |
| D1 | `Task<T&>` | the result is cached in an `optional`; supporting a reference would change Task/SharedTask/When, three places, for little gain. | — |
| D2 | a variadic `whenAll` that mixes void | it would drop the void slots from the result tuple, an API shape change, so it was not done. | — |
| D3 | an implicit global pump / `Task` dispatching itself | who gets advanced is the host's policy and async should not guess it. | — |
| D4 | `SyncWait.hpp` / `syncWait()` | a duplicate of `Task::result()`; the mechanism moved into `Task.hpp` and one name remains. <!-- drift-ok --> | — |
| D5 | `appfw::async::sleep()` | a duplicate of `vn::async::sleepFor()` with no caller. | — |
| D6 | turning `try_lock`/`try_acquire`/`owns_lock` into camelCase | they mirror `std::mutex`/`std::counting_semaphore`/`std::unique_lock`, and the rename would be a breaking change. | — |
| D7 | a `set_stopped` cancellation result channel (a three-state `Task` result) | it would make cancellation not-an-error, but `Task<T>`'s result, every combinator, `result()` and the cancellation cases all change, while the layers above already classify `TaskCancelledException` as "cancelled"; the local tightening of `withTimeout` is the change to make instead, and `CompositionPolicy` already expresses it. | — |
| D8 | an executor or thread-affinity parameter on `Task` (P2300's scheduler environment, asio's bound executor, folly's executor that propagates through every continuation) | it would make every coroutine carry a context most of them never use, and move the choice from the call site into the library. cppcoro chose the same absence and offers `resume_on` only, which is exactly `resumeOn` / `scheduleOn`; a caller that must land somewhere says so with a `co_await` (G8: no call site needs it today). | — |
| D9 | keeping `bool tryPop(T& out)` | G4: it requires move-assignment the API never states, and reports a stranded element as “nothing there”. `std::optional<T> tryPop()` carries the same information with fewer requirements and no lie (§2.8). | — |
| D10 | resuming inline when the pool refuses a hop | G4: it would silently drop the awaiter's only promise, the thread it lands on. A throw keeps the promise and turns a teardown race into a reported error (§2.7). | — |
| D11 | rejecting `co_await` on an rvalue `SharedTask` (`operator co_await() const&& = delete`) | it would forbid the safe forms (`auto v = co_await sharedTask(t);` copies the value) to prevent the unsafe one (`const T& v = co_await sharedTask(t);`). G8: a lifetime requirement (R8) is the narrower cost. | — |
| D12 | a `bool tryEnqueue` sibling next to `enqueue` | G1: it gave “refused” a second spelling, and its only consumer (`ThreadPoolScheduler::await_suspend`) turned it straight back into `std::logic_error` - so the pair read as throw/nothrow while neither was true. The per-hop cost the single entry point pays instead is stated in §2.7. | — || D13 | a wake pool that keeps user code off the timer thread | `G8`: it would add a second pool and re-establish the single-thread ordering `wakeAll` relies on, for two callers whose continuations are a short loop. The rule is stated on `sleepFor` instead (2.10's neighbour). | — |
| D14 | letting `Destroy` free a child the way tokio drops a future | `G10`: a dropped future is one nothing else polls, while here another thread may be executing the frame and freeing it is undefined. 2.10 frees what is suspended and lets the rest finish. | — |
| D15 | `[[nodiscard]]` on `Task::result()` / `runToCompletion()` | `G4`: discarding a blocking wait's value is pointless code a reviewer sees, not an unhandled fact (the suite's `EXPECT_THROW(task.result(), ...)` cases discard it legitimately); `resumeOn()` keeps the marker because a discarded awaitable means the hop never happened. | — |
## 8. Tests and Acceptance

| # | Criterion | Test case / command |
| --- | --- | --- |
| T1 | the normal / abandoned / destroyed paths of the task types | the Task/SharedTask/Scope cases in `test_async` |
| T2 | combinator cancellation and timeout | `TaskTest.WhenAllCancellation`, `WhenAllStopAndWaitIsHeldByAChildThatIgnoresTheToken` |
| T3 | no lost wake, no UAF, in the primitives | `test_async` + ASan/TSan |
| T4 | the blocking drive pumps exactly once, or not at all | the `result()`/`runToCompletion` cases in `test_async` |
| T5 | a mutation counter-check: reverting to the old spelling must turn it red | `git checkout -- <header>` → rebuild → run the target cases |
| T6 | a destroyed park leaves no handle behind | `WhenLifetimeTest.ADestroyedParkWithdrawsItsHandle` |
| T7 | `notify_all` releases one generation only, and returns | `AsyncConditionVariableTest.NotifyAllReleasesOnlyTheGenerationItWasCalledWith` |
| T8 | a refused hop is an exception, not a hang | `ThreadPoolSchedulerTest.SchedulingOnAStoppedPoolThrowsInsteadOfHanging`, `ThreadPoolTest.EnqueueOnAStoppedPoolThrows` |
| T9 | the generator's position rule and its constraint | `GeneratorTest.YieldsSequence`, `GeneratorTest.SecondBeginReportsTheCurrentPosition`, the `ProducedValue` `static_assert`s |
| T10 | an abandoned pool child is freed while its work still finishes on the worker | `WithTimeoutTest.TimeoutWhileTheCallableRunsOnTheWorkerIsNotAFree` |
| T11 | an abandoned hop resumes nothing | `ThreadPoolSchedulerTest.AnAbandonedHopIsNeverResumed` |
| T12 | a granted reader destroyed before resume hands the lock to a queued writer | `AsyncRwLockTest.AGrantedReaderDestroyedBeforeResumeHandsTheLockOn` |
| T13 | a released permit reaches a queued waiter before a new `try_acquire()` | `AsyncSemaphoreTest.ANewAcquirerDoesNotBargeAheadOfAQueuedWaiter` |
| T14 | a null exception is rejected by `trySetException()`, not reported as already completed | `TaskCompletionSourceTest.TrySetNullExceptionIsRejectedNotReportedAsAlreadyCompleted` |
| T15 | a throwing callback move leaves the source `ScopeExit` guard dismissed | `ScopeExitTest.AThrowingMoveLeavesTheSourceGuardDismissed` |
| T16 | the shared guard surface works on `AsyncMutex` | `AsyncMutexTest.ScopedLockYieldsTheSharedGuardApi` |
| T17 | the shared guard surface works on reader/writer guards and the lock is released by `unlock()` | `AsyncRwLockTest.GuardsExposeTheSharedGuardApi` |
| T18 | the shared waiter queue keeps FIFO order, unlinks arbitrary nodes and visits nodes in order | `WaiterQueueTest.KeepsFifoOrderAndUnlinksArbitraryNodes`, `WaiterQueueTest.ForEachVisitsEveryQueuedNodeInOrder` |
| T19 | `withEnvironmentToken` writes the environment without pre-checking the token | `StopTokenTest.WithEnvironmentTokenDoesNotPreCheckTheToken` |
| T20 | a queued-resume claim is single-shot and withdrawable | `ResumeClaimTest.TakeReturnsTheArmedHandleOnce`, `ResumeClaimTest.WithdrawDropsTheArmedHandle` |
| T21 | a failure from an unjoined batch is not lost when the next child is spawned | `ScopeTest.AChildFailureSurvivesTheNextSpawnUntilJoin` |
| T22 | `SharedTask` accepts a move-constructible-only value | `SharedTaskTest.SupportsAMoveOnlyValueWithoutMoveAssignment` |
| T23 | a throwing move in `pop()` never strands a producer waiting for the freed slot | `AsyncQueueTest.APopWhoseMoveThrowsStillHandsItsFreedSlotToAProducer` |
| T24 | a task completed from another thread leaves its blocking drive's completion event alive | `TaskTest.RunToCompletionPumpsUntilTheTaskFinishesElsewhere`, `ThreadPoolSchedulerTest.RunOnPool` |
| T25 | a move-only `TaskCompletionSource` result is consumed once and a second consumer throws | `TaskCompletionSourceTest.MoveOnlyValueThrowsOnSecondConsumer` |
| T26 | value-bearing public templates reject unrepresentable types at their boundary | the `TaskCompletionSourceAcceptsResult` / `AsyncQueueAcceptsElement` `static_assert`s in `tests/test_async/AsyncTest.cpp` |
| T27 | `StorableValue` and every value-bearing template reject an immovable value at the boundary | the `ImmovableValue` `static_assert`s in `tests/test_async/AsyncTest.cpp` |
| T28 | `AsyncConditionVariable` construction is not `noexcept` | the `is_nothrow_default_constructible_v` `static_assert` in `tests/test_async/AsyncTest.cpp` |

## 9. Status and Evolution

### 9.1 Current Status

Tasks, combinators, primitives and schedulers are in place; the cancellation policy closes on `StopAndWait`/`Destroy`; the task environment token and
`Scope`'s stop request are in place.

### 9.2 Known Gaps and Backlog

- Frame allocation is not done; the criterion it waits for is in `../backlog/async.md`.
- The timer thread still runs every continuation that follows a sleep or a wake (`sleepFor`, the queue's hand-off). The rule
  is stated there; a wake pool is `D13`, rejected for want of a consumer.
- `Generator` yields `const T&` only, so a generator of move-only values cannot hand ownership out (`std::generator`
  yields `T&&` for such a `T`). It waits for a consumer.
- The composition wake-up frame-access rule (§2.6, §6.4) and the granted-reader hand-off (§6.5) are covered by T12 and the
  `WhenLifetimeTest` cases; both were fixed in the 2026-12-16 pass. The naming and layout passes of 2026-12-17 are 2.14-2.17;
  the 2026-12-23 audit is 2.18 (T21-T24), its structure/naming/main-body follow-up is 2.19 (T25-T26), the
  2026-12-24 boundary/contract pass is 2.20 (T27-T28), the 2026-12-24 structure/naming follow-up is 2.21,
  and the 2026-12-24 naming alignment pass is 2.22.

### 9.3 Compatibility and Migration

There is no `SyncWait.hpp` / `syncWait()`; call sites use `x.result()`; <!-- drift-ok -->
There is no `appfw::async::sleep()`; use `vn::async::sleepFor()`. New code follows the headers in §4.

- `AsyncMutex::lockAsync()` and the top-level `AsyncLockGuardAwaiter` are removed; use the member `AsyncMutex::scopedLock()` and its nested
  `AsyncMutex::ScopedLockAwaiter`. `AsyncLockGuard`, `AsyncReaderGuard` and `AsyncWriterGuard` now share `detail::BasicLockGuard` and all
  expose `unlock()`, `owns_lock()`, `mutex()` and `operator bool`.
- `whenAll` / `whenAny` token/policy overloads and `withTimeout`'s trailing token/policy parameters are replaced by `CompositionOptions`; callers pass
  `CompositionOptions{token, policy}` as the first argument (design §2.12, §9.3).
- The 2026-12-17 naming pass renames `AsyncEvent` to `AsyncManualResetEvent`, `WhenOptions` to `CompositionOptions`,
  `Schedulable` to `Scheduler`, `Finally`/`makeFinally` to `ScopeExit`/`makeScopeExit`, and `AsyncLatch::countDown()` to
  `count_down()`. `AsyncEvent.hpp` became `AsyncManualResetEvent.hpp`, `Finally.hpp` became `ScopeExit.hpp`, and <!-- drift-ok -->
  `TaskCombinators.hpp` split into `Transform.hpp` / `AndThen.hpp`; the overload set of `whenAll` / `whenAny` is unchanged. <!-- drift-ok -->
- The explicit-options `withTimeout` overload takes `CompositionOptions` first, like `whenAll` / `whenAny`:
  `withTimeout(CompositionOptions{token, policy}, task, timeout)`; the no-option `withTimeout(task, timeout)` is unchanged.
  Detail renames: `detail::WakePeerAndContinue` to `detail::WakePeerAwaiter`, `detail::deferWake` to `detail::deferScopeWake`.
- The second 2026-12-17 naming pass renames `SharedTask::result()` to `SharedTask::value()` and `SharedTask::isReady()` to
  `SharedTask::isCompleted()`; `withStopToken()` to `withEnvironmentToken()`; and `Scope::join()`'s policy parameter to
  `JoinPolicy` (`JoinPolicy::Abandon` replaces `CancelPolicy::Destroy`). Detail renames: `detail::whenDriver` to
  `detail::whenVoidDriver`, `detail::whenAllDriver` to `detail::whenAllTupleDriver`, `detail::composeChild` to
  `detail::composeVoidChild`, `detail::composeChildResult` to `detail::composeResultChild`; `detail::ParkAwaiter` is no
  longer a template.
- The 2026-12-24 naming alignment pass renames `CancelPolicy` to `CompositionPolicy`, removes the `AnyTask` alias
  (use `Task<void>`; `detail::toAnyTasks` became `detail::toVoidTasks`), renames `AsyncLatch::isReady()` to
  `try_wait()`, and aligns the private `AsyncReaderWriterLock` try helpers with the read/write vocabulary
  (`tryAcquireRead` / `tryAcquireWrite` and their `Locked` forms). `Task::result()` is unchanged.

## 10. References

### 10.1 Code

- `src/base/async/sdk/vine/async/**`
- `src/base/core/sdk/vine/ThreadPool.hpp`
- `tests/test_async`

### 10.2 Documents and ADRs

- `.ai/memory/async.md`
- `../backlog/async.md`
- `../bugs/shared-task-batch-resume-uaf.md`
- `.ai/research/async-2026-12-23-review-3.md`
- `.ai/research/async-2026-12-23-review-4.md`
- `.ai/research/async-2026-12-24-review-5.md`
- `.ai/research/async-2026-12-24-review-6.md`
- `.ai/research/async-2026-12-24-review-7.md`

### 10.3 External Sources

- the corresponding semantics of cppcoro / folly / P2300 (see §2.5).
- the systems C2 was decided against: Trio's nursery and Kotlin's `coroutineScope` (cancel the siblings, then wait for
  all of them), Rust's `tokio::select!` (drop is cancellation, nothing is waited for) against `join!`, C#
  `Task.WhenAll` (a separate `Canceled` state, exceptions aggregated), and P2300 / asio (`set_stopped` plus a
  completion-condition parameter).
- the standard's undefined cases around `std::stop_token` / `std::stop_callback`.
- the standard's coroutine clauses the wake-up rules rest on: `[expr.await]` (a coroutine is suspended before `await_suspend` is
  called, its handle may be resumed or destroyed while `await_suspend` runs, and `await_suspend` must not touch the frame or awaiter
  after publishing it; cppreference, Coroutines / `co_await`) and `[coroutine.handle.destroy]` (a handle may only be destroyed while
  the coroutine is suspended).
- `tokio::sync::Semaphore` (fair: permits in request order) and `tokio::sync::RwLock` (fair / write-preferring FIFO) - the fairness
  policies §2.5 and §6.5 align with.
- .NET `TaskCompletionSource<TResult>.TrySetException`: `false` only for an already-completed task, and a null exception throws
  `ArgumentNullException` - the same split as `setException()` / `trySetException()` rejecting a null `exception_ptr` with
  `std::invalid_argument`.
- `folly::coro::Baton` — the sticky `post()` the condition variable's deviation follows, and the reason it has no lost-wakeup window: the
  baton *is* the mutex, so "release + register" is one operation rather than two.
- folly's `ScopeGuard` — its move constructor dismisses the source before moving the callable (`ScopeGuardImplBase` runs before the
  callable member); `ScopeExit` follows the same order so a throwing callback move leaves the source inactive.
- cppcoro's `async_manual_reset_event` / .NET's `ManualResetEvent`, `std::latch::count_down`,
  P2300's `scheduler` concept and C++26's `std::scope_exit` — the roles whose industry names 2.14 adopts.
